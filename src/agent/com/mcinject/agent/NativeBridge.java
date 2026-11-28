package com.mcinject.agent;

/**
 * The only native entry point used by the agent. Implementation lives in payload.dll and creates a
 * brand new console window running the console client with the game's own java.exe.
 */
public final class NativeBridge {

    private NativeBridge() {
    }

    /**
     * @param javaExe    absolute path to the java.exe of the game runtime
     * @param classPath  class path containing agent.jar
     * @param port       loopback port of the in-process console server
     * @param token      session token
     * @param title      console window title
     * @param workingDir working directory for the child process
     * @return true if the process was created
     */
    public static native boolean spawnConsole(String javaExe, String classPath, int port,
            String token, String title, String workingDir);
}
