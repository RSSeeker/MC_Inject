package com.mcinject.agent;

import java.io.File;

/** Everything a snippet may want to know about the hosting game process. */
public final class McShellContext {

    private final int pid;
    private final File payloadDir;
    private final AgentLog log;
    private final ClassLoader gameLoader;
    private final Class<?> gameClass;
    private final String dllPath;
    private final String jarPath;
    private final long startMillis = System.currentTimeMillis();

    McShellContext(int pid, File payloadDir, AgentLog log, ClassLoader gameLoader, Class<?> gameClass,
            String dllPath, String jarPath) {
        this.pid = pid;
        this.payloadDir = payloadDir;
        this.log = log;
        this.gameLoader = gameLoader;
        this.gameClass = gameClass;
        this.dllPath = dllPath;
        this.jarPath = jarPath;
    }

    public int pid() {
        return pid;
    }

    public File payloadDir() {
        return payloadDir;
    }

    public AgentLog log() {
        return log;
    }

    public ClassLoader gameLoader() {
        return gameLoader;
    }

    public Class<?> gameClass() {
        return gameClass;
    }

    public String dllPath() {
        return dllPath;
    }

    public String jarPath() {
        return jarPath;
    }

    public long uptimeMillis() {
        return System.currentTimeMillis() - startMillis;
    }
}
