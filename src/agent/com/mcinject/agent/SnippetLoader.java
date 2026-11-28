package com.mcinject.agent;

/**
 * Class loader for freshly compiled snippets. Snippet classes are injected with define(), all other
 * lookups go to the game loader first (so Minecraft classes keep their runtime identity) and to the
 * agent loader second (so McShellContext/ShellUtil resolve even when the game loader knows nothing
 * about them).
 */
final class SnippetLoader extends ClassLoader {

    private static final String SNIPPET_PREFIX = "mcinject.shell.";

    private final ClassLoader agentLoader;
    private final ClassLoader gameLoader;

    SnippetLoader(ClassLoader agentLoader, ClassLoader gameLoader) {
        super(null);
        this.agentLoader = agentLoader;
        this.gameLoader = gameLoader;
    }

    Class<?> define(String name, byte[] bytes) {
        return defineClass(name, bytes, 0, bytes.length);
    }

    @Override
    protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
        Class<?> c = findLoadedClass(name);
        if (c == null && name.startsWith(SNIPPET_PREFIX)) {
            // Snippet classes only ever come from define(); never from a parent.
            throw new ClassNotFoundException(name);
        }
        if (c == null) {
            if (gameLoader != null) {
                try {
                    c = gameLoader.loadClass(name);
                } catch (ClassNotFoundException ignored) {
                    // fall through
                } catch (LinkageError ignored) {
                    // fall through
                }
            }
            if (c == null && agentLoader != null) {
                try {
                    c = agentLoader.loadClass(name);
                } catch (ClassNotFoundException ignored) {
                    // fall through
                }
            }
            if (c == null) {
                c = ClassLoader.getSystemClassLoader().loadClass(name);
            }
        }
        if (resolve) {
            resolveClass(c);
        }
        return c;
    }
}
