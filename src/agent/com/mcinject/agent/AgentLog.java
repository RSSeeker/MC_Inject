package com.mcinject.agent;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.text.SimpleDateFormat;
import java.util.Date;

/**
 * Tiny logger. The file lives in %LOCALAPPDATA%\MCInject\logs so a failed injection can always be
 * diagnosed even when the game window never shows anything.
 */
public final class AgentLog {

    private final File file;
    private final PrintWriter writer;
    private final Object lock = new Object();
    private final SimpleDateFormat stamp = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss.SSS");

    private AgentLog(File file, PrintWriter writer) {
        this.file = file;
        this.writer = writer;
    }

    public static AgentLog open(File dir, int pid) {
        try {
            if (dir == null) {
                return new AgentLog(null, null);
            }
            if (!dir.isDirectory() && !dir.mkdirs()) {
                return new AgentLog(null, null);
            }
            String name = "agent-" + pid + "-"
                    + new SimpleDateFormat("yyyyMMdd-HHmmss").format(new Date()) + ".log";
            File f = new File(dir, name);
            PrintWriter w = new PrintWriter(
                    new OutputStreamWriter(new FileOutputStream(f, true), "UTF-8"), true);
            AgentLog log = new AgentLog(f, w);
            log.info("agent log opened: " + f.getAbsolutePath());
            return log;
        } catch (Throwable t) {
            return new AgentLog(null, null);
        }
    }

    public File file() {
        return file;
    }

    private void write(String level, String msg, Throwable t) {
        synchronized (lock) {
            String line = stamp.format(new Date()) + " [" + level + "] " + msg;
            if (writer != null) {
                writer.println(line);
                if (t != null) {
                    t.printStackTrace(writer);
                }
                writer.flush();
            }
            System.err.println("[MCInject] " + line);
            if (t != null) {
                t.printStackTrace(System.err);
            }
        }
    }

    public void info(String msg) {
        write("INFO", msg, null);
    }

    public void warn(String msg) {
        write("WARN", msg, null);
    }

    public void error(String msg) {
        write("ERROR", msg, null);
    }

    public void error(String msg, Throwable t) {
        write("ERROR", msg, t);
    }

    public void debug(String msg) {
        write("DEBUG", msg, null);
    }
}
