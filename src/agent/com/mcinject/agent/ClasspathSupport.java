package com.mcinject.agent;

import java.io.File;
import java.lang.reflect.Method;
import java.net.URL;
import java.net.URLClassLoader;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;

/** Builds the compile class path used by ECJ from every source available at runtime. */
final class ClasspathSupport {

    private ClasspathSupport() {
    }

    static List<String> collect(ClassLoader gameLoader, Class<?> gameClass, String agentJar) {
        LinkedHashSet<String> out = new LinkedHashSet<String>();
        String cp = System.getProperty("java.class.path", "");
        if (cp.length() > 0) {
            for (String part : cp.split(File.pathSeparator, -1)) {
                if (part.length() > 0) {
                    add(out, part);
                }
            }
        }
        addLoader(out, gameLoader);
        for (ClassLoader cl = gameLoader; cl != null; cl = cl.getParent()) {
            addLoader(out, cl);
        }
        addCodeSource(out, gameClass);
        if (agentJar != null && agentJar.length() > 0) {
            out.add(agentJar);
        }
        return new ArrayList<String>(out);
    }

    private static void addLoader(LinkedHashSet<String> out, ClassLoader loader) {
        if (loader == null) {
            return;
        }
        URL[] urls = null;
        if (loader instanceof URLClassLoader) {
            urls = ((URLClassLoader) loader).getURLs();
        } else {
            try {
                Method m = loader.getClass().getMethod("getURLs");
                if (m.getReturnType() == URL[].class) {
                    urls = (URL[]) m.invoke(loader);
                }
            } catch (Throwable ignored) {
                // not a URL exposing loader
            }
        }
        if (urls != null) {
            for (URL u : urls) {
                String path = toPath(u);
                if (path != null && path.length() > 0) {
                    add(out, path);
                }
            }
        }
    }

    private static void addCodeSource(LinkedHashSet<String> out, Class<?> type) {
        if (type == null) {
            return;
        }
        try {
            java.security.CodeSource cs = type.getProtectionDomain().getCodeSource();
            if (cs != null && cs.getLocation() != null) {
                String path = toPath(cs.getLocation());
                if (path != null && path.length() > 0) {
                    add(out, path);
                }
            }
        } catch (Throwable ignored) {
            // no code source
        }
    }

    /** 统一成绝对路径，避免同一目录以相对/绝对两种写法重复出现在 classpath 里。 */
    private static void add(LinkedHashSet<String> out, String path) {
        File file = new File(path);
        if (!file.isAbsolute()) {
            file = file.getAbsoluteFile();
        }
        out.add(file.getPath());
    }

    private static String toPath(URL url) {
        if (url == null) {
            return null;
        }
        try {
            if ("file".equalsIgnoreCase(url.getProtocol())) {
                return new File(url.toURI()).getPath();
            }
        } catch (Throwable ignored) {
            // fall through
        }
        return null;
    }
}
