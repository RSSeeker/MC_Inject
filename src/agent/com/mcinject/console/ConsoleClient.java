package com.mcinject.console;

import java.io.BufferedReader;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.List;

/**
 * The program that runs inside the console window. It talks to ConsoleServer inside the game JVM,
 * sends one line of Java at a time and prints whatever the shell returns.
 */
public final class ConsoleClient {

    private static final int MAX_FRAME = 4 * 1024 * 1024;

    private ConsoleClient() {
    }

    public static void main(String[] args) {
        int rc;
        try {
            rc = run(args);
        } catch (Throwable t) {
            System.out.println("[MCInject] 客户端错误: " + t);
            rc = 2;
        }
        System.exit(rc);
    }

    public static int run(String[] args) throws Exception {
        if (args.length < 2) {
            usage();
            return 2;
        }
        int port;
        String token;
        try {
            port = Integer.parseInt(args[0].trim());
            token = args[1].trim();
        } catch (Throwable t) {
            usage();
            return 2;
        }
        String script = null;
        for (int i = 2; i < args.length; i++) {
            if ("--script".equals(args[i]) && i + 1 < args.length) {
                script = args[++i];
            } else if ("--help".equals(args[i]) || "-h".equals(args[i])) {
                usage();
                return 0;
            }
        }

        Socket socket = connect(port, 8000);
        if (socket == null) {
            System.out.println("[MCInject] 无法连接 127.0.0.1:" + port);
            System.out.println("           游戏可能已退出，或注入尚未完成。");
            return 2;
        }

        try {
            DataInputStream in = new DataInputStream(socket.getInputStream());
            DataOutputStream out = new DataOutputStream(socket.getOutputStream());
            send(out, "AUTH " + token);
            Frame frame = read(in);
            print(frame.text);
            if (frame.code != 0) {
                return frame.code == 1 ? 1 : 2;
            }
            if (script != null) {
                return runScript(in, out, script);
            }
            return repl(in, out);
        } finally {
            try {
                socket.close();
            } catch (IOException ignored) {
                // best effort
            }
        }
    }

    private static int runScript(DataInputStream in, DataOutputStream out, String script)
            throws Exception {
        Path path = Paths.get(script);
        List<String> lines = Files.readAllLines(path, java.nio.charset.Charset.forName("UTF-8"));
        int rc = 0;
        for (String line : lines) {
            if (line.length() == 0) {
                continue;
            }
            send(out, line);
            Frame frame = read(in);
            if (frame.code == 2) {
                continue;
            }
            print(frame.text);
            if (frame.code == 1) {
                rc = 1;
            }
            if (frame.code == 3) {
                break;
            }
        }
        try {
            send(out, ".exit");
            read(in);
        } catch (Throwable ignored) {
            // session may already be gone
        }
        return rc;
    }

    private static int repl(DataInputStream in, DataOutputStream out) throws Exception {
        BufferedReader reader = new BufferedReader(new InputStreamReader(System.in));
        int lastCode = 0;
        while (true) {
            System.out.print(lastCode == 2 ? "... " : "mc> ");
            System.out.flush();
            String line;
            try {
                line = reader.readLine();
            } catch (IOException e) {
                line = null;
            }
            if (line == null) {
                break;
            }
            if (line.trim().length() == 0 && lastCode != 2) {
                continue;
            }
            send(out, line);
            Frame frame = read(in);
            if (frame.code == 2) {
                lastCode = 2;
                continue;
            }
            lastCode = frame.code;
            print(frame.text);
            if (frame.code == 3) {
                return 0;
            }
        }
        System.out.println();
        System.out.println("[MCInject] 连接已断开（游戏进程或终端服务已结束）。");
        System.out.println("按回车键关闭窗口...");
        try {
            reader.readLine();
        } catch (Throwable ignored) {
            // nothing else to do
        }
        return 0;
    }

    private static Socket connect(int port, int timeoutMillis) {
        long deadline = System.currentTimeMillis() + timeoutMillis;
        while (System.currentTimeMillis() < deadline) {
            Socket socket = new Socket();
            try {
                socket.connect(new InetSocketAddress(InetAddress.getByName("127.0.0.1"), port), 1000);
                return socket;
            } catch (Throwable t) {
                try {
                    socket.close();
                } catch (Throwable ignored) {
                    // best effort
                }
                try {
                    Thread.sleep(200);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    return null;
                }
            }
        }
        return null;
    }

    private static void send(DataOutputStream out, String text) throws IOException {
        byte[] data = text.getBytes("UTF-8");
        out.writeInt(data.length);
        out.write(data);
        out.flush();
    }

    private static Frame read(DataInputStream in) throws IOException {
        int code = in.readUnsignedByte();
        int len = in.readInt();
        if (code > 3 || len < 0 || len > MAX_FRAME) {
            throw new IOException("协议错误 code=" + code + " len=" + len);
        }
        byte[] data = new byte[len];
        in.readFully(data);
        return new Frame(code, new String(data, "UTF-8"));
    }

    private static void print(String text) {
        if (text != null && text.length() > 0) {
            System.out.print(text);
            if (!text.endsWith("\n")) {
                System.out.println();
            }
            System.out.flush();
        }
    }

    private static void usage() {
        System.out.println("MCInject 控制台客户端");
        System.out.println("用法: ConsoleClient <port> <token> [--script <文件>]");
    }

    private static final class Frame {
        final int code;
        final String text;

        Frame(int code, String text) {
            this.code = code;
            this.text = text;
        }
    }
}
