package com.mcinject.agent;

import java.net.URLClassLoader;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Finds the class loader that actually owns the running game classes.
 *
 * <p>Preferring the Forge/Fabric loader matters: loading Minecraft through the system loader a
 * second time would hand snippets a different Class object than the one the game is using.
 */
final class GameClassLoaderFinder {

    private static final String[] GAME_CLASSES = {
        "net.minecraft.client.main.Main",
        "net.minecraft.client.Minecraft",
        "net.minecraft.server.MinecraftServer",
    };

    private static final String[] GAME_RESOURCES = {
        "net/minecraft/client/main/Main.class",
        "net/minecraft/client/Minecraft.class",
        "net/minecraft/server/MinecraftServer.class",
    };

    static final class Discovery {
        final ClassLoader loader;
        final Class<?> gameClass;
        final String description;

        Discovery(ClassLoader loader, Class<?> gameClass, String description) {
            this.loader = loader;
            this.gameClass = gameClass;
            this.description = description;
        }
    }

    private static final class Candidate {
        final ClassLoader loader;
        int weight;
        String thread;

        Candidate(ClassLoader loader, int weight, String thread) {
            this.loader = loader;
            this.weight = weight;
            this.thread = thread;
        }
    }

    private GameClassLoaderFinder() {
    }

    static Discovery find(AgentLog log) {
        Map<ClassLoader, Candidate> candidates = new LinkedHashMap<ClassLoader, Candidate>();
        Thread[] threads = new Thread[Math.max(64, Thread.activeCount() * 2 + 16)];
        int n = Thread.enumerate(threads);
        for (int i = 0; i < n; i++) {
            Thread t = threads[i];
            if (t == null) {
                continue;
            }
            ClassLoader cl = null;
            try {
                cl = t.getContextClassLoader();
            } catch (Throwable ignored) {
                // ignore
            }
            if (cl != null) {
                merge(candidates, cl, threadWeight(t.getName()), t.getName());
            }
        }
        merge(candidates, ClassLoader.getSystemClassLoader(), 0, "system");

        List<ClassLoader> parents = new ArrayList<ClassLoader>();
        for (ClassLoader cl : new ArrayList<ClassLoader>(candidates.keySet())) {
            for (ClassLoader p = cl.getParent(); p != null; p = p.getParent()) {
                parents.add(p);
            }
        }
        for (ClassLoader p : parents) {
            merge(candidates, p, 0, "parent");
        }

        Candidate best = null;
        int bestScore = Integer.MIN_VALUE;
        for (Candidate c : candidates.values()) {
            if (!seesGame(c.loader)) {
                continue;
            }
            int score = c.weight + loaderScore(c.loader);
            if (score > bestScore) {
                bestScore = score;
                best = c;
            }
        }
        if (best == null) {
            ClassLoader sys = ClassLoader.getSystemClassLoader();
            if (log != null) {
                log.warn("no loader could see Minecraft classes; falling back to the system loader");
            }
            return new Discovery(sys, null, describe(sys, "system", null));
        }

        Class<?> gameClass = null;
        for (String name : GAME_CLASSES) {
            try {
                gameClass = Class.forName(name, false, best.loader);
                if (gameClass != null) {
                    break;
                }
            } catch (Throwable ignored) {
                // try the next name
            }
        }
        return new Discovery(best.loader, gameClass, describe(best.loader, best.thread, gameClass));
    }

    private static void merge(Map<ClassLoader, Candidate> map, ClassLoader loader, int weight,
            String thread) {
        if (loader == null) {
            return;
        }
        Candidate c = map.get(loader);
        if (c == null) {
            map.put(loader, new Candidate(loader, weight, thread));
        } else if (weight > c.weight) {
            c.weight = weight;
            c.thread = thread;
        }
    }

    private static int threadWeight(String name) {
        if (name == null) {
            return 0;
        }
        if (name.equals("Client thread") || name.equals("Render thread")) {
            return 40;
        }
        if (name.equals("main")) {
            return 30;
        }
        if (name.equals("Server thread")) {
            return 15;
        }
        return 0;
    }

    private static int loaderScore(ClassLoader loader) {
        String name = loader.getClass().getName();
        int score = 0;
        if (name.indexOf("LaunchClassLoader") >= 0) {
            score += 1000;
        }
        if (name.indexOf("Knot") >= 0) {
            score += 900;
        }
        if (name.indexOf("Fabric") >= 0) {
            score += 700;
        }
        if (loader != ClassLoader.getSystemClassLoader() && loader != ClassLoader.getSystemClassLoader().getParent()) {
            score += 50;
        }
        return score;
    }

    private static boolean seesGame(ClassLoader loader) {
        for (String r : GAME_RESOURCES) {
            try {
                if (loader.getResource(r) != null) {
                    return true;
                }
            } catch (Throwable ignored) {
                // ignore
            }
        }
        for (String c : GAME_CLASSES) {
            try {
                Class.forName(c, false, loader);
                return true;
            } catch (Throwable ignored) {
                // try the next one
            }
        }
        return false;
    }

    private static String describe(ClassLoader loader, String thread, Class<?> gameClass) {
        StringBuilder sb = new StringBuilder();
        sb.append(loader.getClass().getName()).append('@')
                .append(Integer.toHexString(System.identityHashCode(loader)));
        if (thread != null) {
            sb.append(" thread=").append(thread);
        }
        if (loader instanceof URLClassLoader) {
            sb.append(" urls=").append(((URLClassLoader) loader).getURLs().length);
        }
        if (gameClass != null) {
            sb.append(" class=").append(gameClass.getName());
        }
        return sb.toString();
    }
}
