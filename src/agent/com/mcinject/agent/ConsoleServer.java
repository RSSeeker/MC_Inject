package com.mcinject.agent;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Loopback console server. The console client (a separate process with its own window) sends one
 * line of Java per frame and receives the result; only one authenticated session is served at a
 * time so two terminals cannot interleave compiler state.
 */
final class ConsoleServer {

    private static final int MAX_REQUEST = 1024 * 1024;
    private static final int MAX_RESPONSE = 200000;

    private final McShellContext ctx;
    private final String token;
    private final ServerSocket server;
    private final List<String> classpath;
    private final AtomicBoolean busy = new AtomicBoolean(false);
    private final List<Socket> clients = Collections.synchronizedList(new ArrayList<Socket>());
    private volatile boolean closed;

    ConsoleServer(McShellContext ctx, List<String> classpath) throws IOException {
        this.ctx = ctx;
        this.classpath = classpath;
        this.token = randomToken();
        this.server = new ServerSocket(0, 16, InetAddress.getByName("127.0.0.1"));
    }

    int port() {
        return server.getLocalPort();
    }

    String token() {
        return token;
    }

    void start() {
        Thread t = new Thread(new Runnable() {
            @Override
            public void run() {
                acceptLoop();
            }
        }, "MCInject-Accept");
        t.setDaemon(true);
        t.start();
    }

    void close() {
        closed = true;
        try {
            server.close();
        } catch (Throwable ignored) {
            // already closed
        }
        synchronized (clients) {
            for (Socket s : new ArrayList<Socket>(clients)) {
                closeQuietly(s);
            }
        }
    }

    private void acceptLoop() {
        while (!closed) {
            Socket socket;
            try {
                socket = server.accept();
            } catch (Throwable t) {
                break;
            }
            clients.add(socket);
            final Socket accepted = socket;
            Thread handler = new Thread(new Runnable() {
                @Override
                public void run() {
                    handle(accepted);
                }
            }, "MCInject-Session");
            handler.setDaemon(true);
            handler.start();
        }
    }

    private void handle(Socket socket) {
        PrintWriter sessionLog = null;
        try {
            socket.setTcpNoDelay(true);
            socket.setSoTimeout(15000);
            DataInputStream in = new DataInputStream(socket.getInputStream());
            DataOutputStream out = new DataOutputStream(socket.getOutputStream());

            String auth = readText(in, 4096);
            String expected = "AUTH " + token;
            if (auth == null || !constantTimeEquals(auth.trim(), expected)) {
                ctx.log().warn("console auth rejected from " + socket.getRemoteSocketAddress());
                writeFrame(out, ShellSession.ERR, "认证失败\n");
                return;
            }
            if (!busy.compareAndSet(false, true)) {
                writeFrame(out, ShellSession.ERR, "已有终端连接，请先关闭旧窗口\n");
                return;
            }
            socket.setSoTimeout(0);
            writeFrame(out, ShellSession.OK, greeting());

            try {
                File logFile = new File(ctx.payloadDir(),
                        "session-" + ctx.pid() + "-" + System.currentTimeMillis() + ".log");
                sessionLog = new PrintWriter(
                        new OutputStreamWriter(new FileOutputStream(logFile, true), "UTF-8"), true);
                sessionLog.println("connected " + new Date());
            } catch (Throwable ignored) {
                sessionLog = null;
            }

            ShellSession session = new ShellSession(ctx, classpath, sessionLog);
            while (!closed) {
                String line = readText(in, MAX_REQUEST);
                if (line == null) {
                    break;
                }
                ShellSession.Reply reply = session.handle(line);
                writeFrame(out, reply.code, reply.text);
                if (reply.code == ShellSession.EXIT) {
                    break;
                }
            }
        } catch (Throwable t) {
            ctx.log().warn("console session ended: " + t);
        } finally {
            if (sessionLog != null) {
                sessionLog.println("disconnected " + new Date());
                sessionLog.close();
            }
            busy.set(false);
            clients.remove(socket);
            closeQuietly(socket);
        }
    }

    private String greeting() {
        return "MCInject " + Bootstrap.VERSION + " — Java 终端已连接\n"
                + "pid=" + ctx.pid()
                + "  java=" + System.getProperty("java.version")
                + "  loader=" + ctx.gameLoader().getClass().getName() + "\n"
                + "输入 .help 查看命令，.exit 关闭。\n";
    }

    private static void writeFrame(DataOutputStream out, int code, String text) throws IOException {
        String capped = cap(text, MAX_RESPONSE);
        byte[] data = capped.getBytes("UTF-8");
        synchronized (out) {
            out.writeByte(code);
            out.writeInt(data.length);
            out.write(data);
            out.flush();
        }
    }

    private static String readText(DataInputStream in, int max) throws IOException {
        int len = in.readInt();
        if (len < 0 || len > max) {
            throw new IOException("bad frame length " + len);
        }
        byte[] data = new byte[len];
        in.readFully(data);
        return new String(data, "UTF-8");
    }

    static String cap(String text, int maxBytes) {
        if (text == null) {
            return "";
        }
        if (utf8Length(text) <= maxBytes) {
            return text;
        }
        int low = 0;
        int high = text.length();
        while (low < high) {
            int mid = (low + high + 1) / 2;
            if (utf8Length(text.substring(0, mid)) <= maxBytes) {
                low = mid;
            } else {
                high = mid - 1;
            }
        }
        return text.substring(0, low) + "\n[输出过长，已截断]\n";
    }

    private static int utf8Length(String s) {
        try {
            return s.getBytes("UTF-8").length;
        } catch (Throwable t) {
            return s.length();
        }
    }

    private static boolean constantTimeEquals(String a, String b) {
        try {
            return MessageDigest.isEqual(a.getBytes("UTF-8"), b.getBytes("UTF-8"));
        } catch (Throwable t) {
            return a.equals(b);
        }
    }

    private static String randomToken() {
        byte[] raw = new byte[16];
        new SecureRandom().nextBytes(raw);
        StringBuilder sb = new StringBuilder(32);
        for (byte b : raw) {
            sb.append(Character.forDigit((b >> 4) & 0xF, 16)).append(Character.forDigit(b & 0xF, 16));
        }
        return sb.toString();
    }

    private static void closeQuietly(Socket s) {
        try {
            s.close();
        } catch (Throwable ignored) {
            // best effort
        }
    }
}
