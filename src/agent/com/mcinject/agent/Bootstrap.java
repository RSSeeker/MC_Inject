package com.mcinject.agent;

import java.io.File;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Entry point called from payload.dll. Starts the loopback console server, writes a status file the
 * injector polls, and opens a separate console window for the interactive Java shell.
 */
public final class Bootstrap {

    public static final String VERSION = "1.0.0";

    private static final AtomicBoolean STARTED = new AtomicBoolean(false);

    private Bootstrap() {
    }

    public static void run(String dllPath, String jarPath, int pid) {
        if (!STARTED.compareAndSet(false, true)) {
            return;
        }
        File dll = new File(dllPath == null ? "" : dllPath).getAbsoluteFile();
        File payloadDir = dll.getParentFile();
        if (payloadDir == null) {
            payloadDir = new File(".").getAbsoluteFile();
        }
        File up = payloadDir.getParentFile();
        File root = up != null && up.getParentFile() != null ? up.getParentFile() : payloadDir;
        File logDir = new File(root, "logs");
        AgentLog log = AgentLog.open(logDir, pid);

        try {
            log.info("bootstrap start: pid=" + pid + " dll=" + dll.getAbsolutePath()
                    + " jar=" + jarPath + " java=" + System.getProperty("java.version"));

            File marker = new File(payloadDir, "no-console-" + pid + ".flag");
            boolean headless = marker.isFile() || Boolean.getBoolean("mcinject.headless");
            if (marker.isFile()) {
                marker.delete();
            }
            if (headless) {
                System.setProperty("mcinject.headless", "true");
            }

            boolean nativeLoaded = false;
            try {
                System.load(dll.getAbsolutePath());
                nativeLoaded = true;
                log.info("native payload loaded into the JVM");
            } catch (Throwable t) {
                log.warn("System.load failed, will use the cmd fallback: " + t);
            }

            GameClassLoaderFinder.Discovery discovery = GameClassLoaderFinder.find(log);
            log.info("game loader: " + discovery.description);
            ShellUtil.setLoader(discovery.loader);

            List<String> classpath = ClasspathSupport.collect(discovery.loader, discovery.gameClass, jarPath);
            log.info("classpath entries: " + classpath.size());

            McShellContext ctx = new McShellContext(pid, payloadDir, log, discovery.loader,
                    discovery.gameClass, dll.getAbsolutePath(), jarPath);
            ConsoleServer server = new ConsoleServer(ctx, classpath);
            server.start();
            int port = server.port();
            String token = server.token();
            writeSession(ctx, port, token);
            log.info("console server listening on 127.0.0.1:" + port);

            if (!headless && !nativeLoaded) {
                // No native library means no reliable window creation; try hard anyway below.
                log.warn("native library unavailable; console window uses the cmd fallback");
            }

            if (headless) {
                writeStatus(payloadDir, pid, "OK " + port + " HEADLESS");
                log.info("headless mode: no console window requested");
            } else if (spawnConsole(ctx, port, token)) {
                writeStatus(payloadDir, pid, "OK " + port);
                log.info("console window requested");
            } else {
                writeStatus(payloadDir, pid, "ERR 无法创建终端窗口，服务端仍在 127.0.0.1:" + port);
                log.error("could not create the console window");
            }
        } catch (Throwable t) {
            log.error("bootstrap failed", t);
            String msg = t.getClass().getSimpleName() + (t.getMessage() == null ? "" : ": " + t.getMessage());
            msg = msg.replace('\n', ' ').replace('\r', ' ');
            if (msg.length() > 220) {
                msg = msg.substring(0, 220);
            }
            writeStatus(payloadDir, pid, "ERR " + msg);
        }
    }

    private static boolean spawnConsole(McShellContext ctx, int port, String token) {
        String javaExe = javaExe();
        String title = "MC Inject Console - pid " + ctx.pid();
        String jar = ctx.jarPath();
        try {
            if (NativeBridge.spawnConsole(javaExe, jar, port, token, title,
                    ctx.payloadDir().getAbsolutePath())) {
                ctx.log().info("console window spawned through payload.dll");
                return true;
            }
            ctx.log().warn("NativeBridge.spawnConsole returned false");
        } catch (Throwable t) {
            ctx.log().warn("native console spawn failed: " + t);
        }
        try {
            ProcessBuilder pb = new ProcessBuilder("cmd.exe", "/c", "start", "", javaExe,
                    "-cp", jar, "com.mcinject.console.ConsoleClient",
                    String.valueOf(port), token);
            pb.directory(ctx.payloadDir());
            pb.start();
            ctx.log().info("console window spawned through cmd start");
            return true;
        } catch (Throwable t) {
            ctx.log().warn("cmd start failed: " + t);
        }
        try {
            File bat = new File(ctx.payloadDir(), "console-" + ctx.pid() + ".bat");
            String encoding = System.getProperty("sun.jnu.encoding");
            if (encoding == null || encoding.length() == 0) {
                encoding = "GBK";
            }
            StringBuilder sb = new StringBuilder();
            sb.append("@echo off\r\n");
            sb.append("title MC Inject Console\r\n");
            sb.append('"').append(javaExe).append("\" -cp \"").append(jar)
                    .append("\" com.mcinject.console.ConsoleClient ")
                    .append(port).append(' ').append(token).append("\r\n");
            sb.append("if errorlevel 1 pause\r\n");
            java.nio.file.Files.write(bat.toPath(), sb.toString().getBytes(encoding));
            ProcessBuilder pb = new ProcessBuilder("cmd.exe", "/c", "start", "", bat.getAbsolutePath());
            pb.directory(ctx.payloadDir());
            pb.start();
            ctx.log().info("console window spawned through batch fallback");
            return true;
        } catch (Throwable t) {
            ctx.log().warn("batch fallback failed: " + t);
        }
        return false;
    }

    private static String javaExe() {
        String home = System.getProperty("java.home");
        File exe = new File(home, "bin/java.exe");
        if (exe.isFile()) {
            return exe.getAbsolutePath();
        }
        File exe2 = new File(home, "bin/java");
        if (exe2.isFile()) {
            return exe2.getAbsolutePath();
        }
        return "java.exe";
    }

    private static void writeSession(McShellContext ctx, int port, String token) {
        StringBuilder sb = new StringBuilder();
        sb.append("# MCInject session\n");
        sb.append("pid=").append(ctx.pid()).append('\n');
        sb.append("host=127.0.0.1\n");
        sb.append("port=").append(port).append('\n');
        sb.append("token=").append(token).append('\n');
        sb.append("java.version=").append(System.getProperty("java.version")).append('\n');
        sb.append("java.home=").append(System.getProperty("java.home")).append('\n');
        sb.append("loader=").append(ctx.gameLoader().getClass().getName()).append('\n');
        sb.append("jar=").append(ctx.jarPath()).append('\n');
        try {
            AtomicFiles.write(new File(ctx.payloadDir(), "session-" + ctx.pid() + ".properties"),
                    sb.toString());
        } catch (Throwable t) {
            ctx.log().warn("could not write the session file: " + t);
        }
    }

    private static void writeStatus(File payloadDir, int pid, String text) {
        try {
            AtomicFiles.write(new File(payloadDir, "status-" + pid + ".txt"), text + "\n");
        } catch (Throwable ignored) {
            // the injector will time out and show its own error
        }
    }
}
