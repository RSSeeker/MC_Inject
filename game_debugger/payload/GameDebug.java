package com.example.debug;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;

/**
 * 被注入进 Minecraft 类加载器的 Java 调试助手（仅供学习 / 本地调试 / 反作弊测试）。
 *
 * 两类能力：
 * 1) 一次性命令：读/写血量、饥饿、坐标、经验、游戏模式、任意静态字段、实体雷达；
 * 2) 修改引擎：后台线程每 50ms 持续应用 god / fly / noclip / speed / aura。
 *
 * 反作弊视角：单机（整合服务端）下客户端修改大多会被接受；联机时服务器
 * 会校验移动/血量/模式并回滚或踢出——这些 mod 正好用来观察“客户端权威 vs
 * 服务端权威”的边界。请只在受控环境测试，不要用于公共服务器。
 */
public final class GameDebug {

    /** 自测用可变静态字段：验证“写入”链路，不碰游戏状态。 */
    public static int TEST_COUNTER = 0;

    // ---------------- 修改引擎状态 ----------------
    private static volatile boolean godOn = false;
    private static volatile boolean flyOn = false;
    private static volatile boolean noclipOn = false;
    private static volatile double speedMult = 0;
    private static volatile boolean auraOn = false;
    private static volatile double auraRange = 5.0;
    private static volatile boolean instamineOn = false;
    private static volatile boolean nofallOn = false;
    private static volatile boolean airOn = false;
    private static volatile boolean foodlockOn = false;
    private static volatile double flySpeedMult = 0;
    private static Thread engineThread;

    static {
        startEngine();
    }

    public static String call(String cmd) {
        try {
            cmd = cmd == null ? "" : cmd.trim();
            if (cmd.isEmpty()) return "empty";
            String[] p = cmd.split("\\s+");
            switch (p[0].toLowerCase()) {
                case "help":     return help();
                case "counter":  return counterCmd(p);
                case "info":     return info();
                case "health":   return healthCmd(p);
                case "food":     return foodCmd(p);
                case "pos":      return posCmd(p);
                case "static":   return staticCmd(p);
                case "threads":  return threadsInfo();
                case "mapping":  return mappingInfo();
                // ---- 修改引擎 ----
                case "mods":     return modsStatus();
                case "god":      return toggleCmd(p, "god");
                case "fly":      return toggleCmd(p, "fly");
                case "noclip":   return toggleCmd(p, "noclip");
                case "speed":    return speedCmd(p);
                case "aura":     return auraCmd(p);
                case "instamine":return toggleCmd(p, "instamine");
                case "nofall":   return toggleCmd(p, "nofall");
                case "air":      return toggleCmd(p, "air");
                case "foodlock": return toggleCmd(p, "foodlock");
                case "flyspeed": return flyspeedCmd(p);
                case "heal":     return healCmd(p);
                case "feed":     return feedCmd(p);
                case "xp":       return xpCmd(p);
                case "gamemode": return gamemodeCmd(p);
                case "entities": return entitiesCmd(p);
                default:         return "unknown command: " + p[0] + "\n" + help();
            }
        } catch (Throwable t) {
            return "ERR: " + t;
        }
    }

    private static String help() {
        return "commands:\n"
             + "  help / counter / static <class> <field> [value] / threads / mapping\n"
             + "  info / health <float> / food <int> / pos <x> <y> <z>\n"
             + "  heal [amount] / feed [amount] / xp <levels> / gamemode <0|1|2|3>\n"
             + "  entities [radius]              entity radar\n"
             + "  mods                           show engine state\n"
             + "  god on|off                     auto-refill health (client+singleplayer server)\n"
             + "  fly on|off                     creative flight\n"
             + "  noclip on|off                  noPhysics + no gravity\n"
             + "  speed <mult> | speed off       movement multiplier\n"
             + "  aura on [range] | aura off     auto-attack nearby entities\n"
             + "  instamine on|off               creative instant break\n"
             + "  nofall on|off                  zero fall damage (fallDistance reset)\n"
             + "  air on|off                     keep air supply full\n"
             + "  foodlock on|off                keep food level at 20\n"
             + "  flyspeed <mult> | off          walking/flying speed multiplier";
    }

    // ---------------- 修改引擎 ----------------
    private static void startEngine() {
        if (engineThread != null && engineThread.isAlive()) return;
        engineThread = new Thread(GameDebug::engineLoop, "GameDebugEngine");
        engineThread.setDaemon(true);
        engineThread.start();
    }

    private static void engineLoop() {
        for (;;) {
            try {
                Thread.sleep(50);
            } catch (InterruptedException e) {
                return;
            }
            try {
                if (!godOn && !flyOn && !noclipOn && speedMult <= 0 && !auraOn && !instamineOn &&
                    !nofallOn && !airOn && !foodlockOn && flySpeedMult <= 0)
                    continue;
                Object player = tryGetPlayer();
                if (player == null) continue;
                if (godOn) godTick(player);
                if (flyOn) flyTick(player);
                if (noclipOn) noclipTick(player);
                if (speedMult > 0) speedTick(player);
                if (auraOn) auraTick(player);
                if (instamineOn) instamineTick(player);
                if (nofallOn) nofallTick(player);
                if (airOn) airTick(player);
                if (foodlockOn) foodlockTick(player);
                if (flySpeedMult > 0) flyspeedTick(player);
            } catch (Throwable ignored) {
                // 引擎必须静默容错，不能影响游戏
            }
        }
    }

    private static void godTick(Object player) {
        try {
            float max = maxHealth(player);
            Object cur = callGet(player, new String[] {"getHealth", "method_6062"});
            if (!(cur instanceof Number) || ((Number) cur).floatValue() < max - 0.01f) {
                callSet(player, new String[] {"setHealth", "method_18814"}, float.class, max);
            }
            // 单机整合服务端：同时改服务端玩家，血量才真正锁住
            Object sp = serverPlayer();
            if (sp != null && sp != player) {
                Object spCur = callGet(sp, new String[] {"getHealth", "method_6062"});
                if (!(spCur instanceof Number) || ((Number) spCur).floatValue() < max - 0.01f) {
                    callSet(sp, new String[] {"setHealth", "method_18814"}, float.class, max);
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static void flyTick(Object player) {
        try {
            setAbility(player, "mayfly", true);
            setAbility(player, "flying", true);
        } catch (Throwable ignored) {
        }
    }

    private static void noclipTick(Object player) {
        try {
            setPublicField(player, "noPhysics", true);
            callSet(player, new String[] {"setNoGravity", "method_5773"}, boolean.class, true);
        } catch (Throwable ignored) {
        }
    }

    private static void speedTick(Object player) {
        try {
            Object m = callGet(player, new String[] {"getDeltaMovement", "method_18798"});
            double x = ((Number) getPublicField(m, "x")).doubleValue();
            double y = ((Number) getPublicField(m, "y")).doubleValue();
            double z = ((Number) getPublicField(m, "z")).doubleValue();
            callSet(player, new String[] {"setDeltaMovement", "method_18799"},
                    new Class<?>[] {double.class, double.class, double.class},
                    new Object[] {x * speedMult, y, z * speedMult});
        } catch (Throwable ignored) {
        }
    }

    private static void auraTick(Object player) {
        try {
            Object level = getLevel(player);
            List<?> entities = allEntities(level);
            double[] pos = playerPos(player);
            double r2 = auraRange * auraRange;
            Class<?> entityCls = gameClass("net.minecraft.world.entity.Entity");
            for (Object e : entities) {
                if (e == player) continue;
                if (!(Boolean) callGet(e, new String[] {"isAlive", "method_6081"})) continue;
                double d = ((Number) callGet(e, new String[] {"distanceToSqr", "method_19418"},
                        new Class<?>[] {double.class, double.class, double.class},
                        new Object[] {pos[0], pos[1], pos[2]})).doubleValue();
                if (d <= r2) {
                    callSet(player, new String[] {"attack", "method_6092"},
                            new Class<?>[] {entityCls}, new Object[] {e});
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static void instamineTick(Object player) {
        try {
            setAbility(player, "instabuild", true);
        } catch (Throwable ignored) {
        }
    }

    private static void nofallTick(Object player) {
        try {
            setPublicField(player, "fallDistance", 0.0);
        } catch (Throwable ignored) {
        }
    }

    private static void airTick(Object player) {
        try {
            int max = ((Number) callGet(player, new String[] {"getMaxAirSupply", "method_6093"}))
                          .intValue();
            callSet(player, new String[] {"setAirSupply", "method_6094"}, int.class, max);
        } catch (Throwable ignored) {
        }
    }

    private static void foodlockTick(Object player) {
        try {
            Object fd = callGet(player, new String[] {"getFoodData", "method_17916"});
            callSet(fd, new String[] {"setFoodLevel", "method_7515"}, int.class, 20);
        } catch (Throwable ignored) {
        }
    }

    private static void flyspeedTick(Object player) {
        try {
            Object ab = callGet(player, new String[] {"getAbilities", "method_6112"});
            float v = (float) flySpeedMult;
            callSet(ab, new String[] {"setFlyingSpeed", "method_6117"}, float.class, v);
            callSet(ab, new String[] {"setWalkingSpeed", "method_6118"}, float.class, v);
        } catch (Throwable ignored) {
        }
    }

    private static String modsStatus() {
        return "god=" + (godOn ? "ON" : "off") + "  fly=" + (flyOn ? "ON" : "off") + "  noclip="
             + (noclipOn ? "ON" : "off") + "  speed=" + (speedMult > 0 ? "x" + speedMult : "off")
             + "  aura=" + (auraOn ? "ON(r=" + auraRange + ")" : "off") + "  instamine="
             + (instamineOn ? "ON" : "off") + "  nofall=" + (nofallOn ? "ON" : "off") + "  air="
             + (airOn ? "ON" : "off") + "  foodlock=" + (foodlockOn ? "ON" : "off") + "  flyspeed="
             + (flySpeedMult > 0 ? String.valueOf(flySpeedMult) : "off");
    }

    private static String toggleCmd(String[] p, String name) {
        boolean on = p.length > 1 && p[1].equalsIgnoreCase("on");
        switch (name) {
            case "god":    godOn = on;    break;
            case "fly":    flyOn = on;    break;
            case "noclip": noclipOn = on; break;
            case "instamine": instamineOn = on; break;
            case "nofall": nofallOn = on; break;
            case "air": airOn = on; break;
            case "foodlock": foodlockOn = on; break;
            default: break;
        }
        return name + " -> " + (on ? "ON" : "OFF");
    }

    private static String speedCmd(String[] p) {
        if (p.length < 2) return "usage: speed <mult> | speed off";
        if (p[1].equalsIgnoreCase("off")) {
            speedMult = 0;
            return "speed -> OFF";
        }
        speedMult = Double.parseDouble(p[1]);
        return "speed -> x" + speedMult;
    }

    private static String auraCmd(String[] p) {
        if (p.length < 2) return "usage: aura on [range] | aura off";
        if (p[1].equalsIgnoreCase("off")) {
            auraOn = false;
            return "aura -> OFF";
        }
        auraOn = true;
        if (p.length >= 3) auraRange = Double.parseDouble(p[2]);
        return "aura -> ON (range " + auraRange + ")";
    }

    private static String flyspeedCmd(String[] p) {
        if (p.length < 2) return "usage: flyspeed <mult> | flyspeed off";
        if (p[1].equalsIgnoreCase("off")) {
            flySpeedMult = 0;
            return "flyspeed -> OFF";
        }
        flySpeedMult = Double.parseDouble(p[1]);
        return "flyspeed -> " + flySpeedMult;
    }

    // ---------------- 类加载器（Fabric 双加载器问题） ----------------
    private static ClassLoader gameLoader() {
        try {
            for (Thread t : Thread.getAllStackTraces().keySet()) {
                String n = t.getName();
                if (n != null && (n.contains("Render") || n.contains("Server"))) {
                    ClassLoader cl = t.getContextClassLoader();
                    if (cl != null) return cl;
                }
            }
        } catch (Throwable ignored) {
        }
        return GameDebug.class.getClassLoader();
    }

    private static Class<?> gameClass(String name) throws ClassNotFoundException {
        return Class.forName(name, false, gameLoader());
    }

    // ---------------- 游戏对象访问 ----------------
    private static Object mcInstance() throws Exception {
        Class<?> mc = gameClass("net.minecraft.client.Minecraft");
        for (String name : new String[] {"getInstance", "getMinecraft", "method_1476"}) {
            try {
                Method m = mc.getMethod(name);
                m.setAccessible(true);
                return m.invoke(null);
            } catch (NoSuchMethodException e) {
            }
        }
        throw new RuntimeException("cannot find Minecraft.getInstance");
    }

    private static Object player(Object mc) throws Exception {
        try {
            Field f = mc.getClass().getDeclaredField("player");
            f.setAccessible(true);
            Object p = f.get(mc);
            if (p != null) return p;
        } catch (NoSuchFieldException e) {
        }
        for (String name : new String[] {"getPlayer", "method_1778"}) {
            try {
                Method m = mc.getClass().getMethod(name);
                m.setAccessible(true);
                Object p = m.invoke(mc);
                if (p != null) return p;
            } catch (NoSuchMethodException e) {
            }
        }
        // 老版本（1.12 及以前）的玩家字段叫 thePlayer
        try {
            Field f = mc.getClass().getDeclaredField("thePlayer");
            f.setAccessible(true);
            Object p = f.get(mc);
            if (p != null) return p;
        } catch (NoSuchFieldException e) {
            // 继续
        }
        throw new RuntimeException("cannot get player (are you in a world?)");
    }

    private static Object tryGetPlayer() {
        try {
            return player(mcInstance());
        } catch (Throwable t) {
            return null;
        }
    }

    private static Object serverPlayer() throws Exception {
        Object mc = mcInstance();
        Object srv = callGet(mc, new String[] {"getSingleplayerServer", "method_21650"});
        if (srv == null) return null;
        Object list = callGet(srv, new String[] {"getPlayerList", "method_3819"});
        Object cp = player(mc);
        Object uuid = callGet(cp, new String[] {"getUUID", "method_5621"});
        return callGet(list, new String[] {"getPlayer", "method_21651"},
                       new Class<?>[] {UUID.class}, new Object[] {uuid});
    }

    private static Object getLevel(Object entity) throws Exception {
        try {
            return getPublicField(entity, "level");
        } catch (NoSuchFieldException e) {
            return callGet(entity, new String[] {"level", "method_3817"});
        }
    }

    private static double[] playerPos(Object player) throws Exception {
        Object pos = callGet(player, new String[] {"position", "method_18797"});
        return new double[] {((Number) getPublicField(pos, "x")).doubleValue(),
                             ((Number) getPublicField(pos, "y")).doubleValue(),
                             ((Number) getPublicField(pos, "z")).doubleValue()};
    }

    private static List<?> allEntities(Object level) throws Exception {
        Class<?> levelCls = gameClass("net.minecraft.world.level.Level");
        Method m = levelCls.getDeclaredMethod("getEntities");
        m.setAccessible(true);
        Object getter = m.invoke(level);
        Method all = getter.getClass().getMethod("getAll");
        List<Object> out = new ArrayList<>();
        for (Object e : (Iterable<?>) all.invoke(getter)) out.add(e);
        return out;
    }

    // ---------------- 反射工具 ----------------
    private static Object callGet(Object target, String[] names) throws Exception {
        return callGet(target, names, new Class<?>[0], new Object[0]);
    }

    private static Object callGet(Object target, String[] names, Class<?>[] argTypes, Object[] args)
            throws Exception {
        for (String name : names) {
            try {
                Method m = target.getClass().getMethod(name, argTypes);
                m.setAccessible(true);
                return m.invoke(target, args);
            } catch (NoSuchMethodException e) {
            }
        }
        throw new NoSuchMethodException("none of " + String.join("/", names) + " on "
                                        + target.getClass().getName());
    }

    private static Object callSet(Object target, String[] names, Class<?> argType, Object value)
            throws Exception {
        return callSet(target, names, new Class<?>[] {argType}, new Object[] {value});
    }

    private static Object callSet(Object target, String[] names, Class<?>[] argTypes, Object[] values)
            throws Exception {
        for (String name : names) {
            try {
                Method m = target.getClass().getMethod(name, argTypes);
                m.setAccessible(true);
                m.invoke(target, values);
                return name;
            } catch (NoSuchMethodException e) {
            }
        }
        throw new NoSuchMethodException("none of " + String.join("/", names) + " on "
                                        + target.getClass().getName());
    }

    private static Object getPublicField(Object obj, String name) throws Exception {
        return obj.getClass().getField(name).get(obj);
    }

    private static void setPublicField(Object obj, String name, Object value) throws Exception {
        obj.getClass().getField(name).set(obj, value);
    }

    private static void setAbility(Object player, String field, boolean value) throws Exception {
        Object ab = callGet(player, new String[] {"getAbilities", "method_6112"});
        ab.getClass().getField(field).set(ab, value);
    }

    private static float maxHealth(Object player) throws Exception {
        Object v = callGet(player, new String[] {"getMaxHealth", "method_6063"});
        return ((Number) v).floatValue();
    }

    // ---------------- 一次性命令 ----------------
    private static String counterCmd(String[] p) {
        if (p.length < 2) return "TEST_COUNTER = " + TEST_COUNTER;
        switch (p[1].toLowerCase()) {
            case "get": return "TEST_COUNTER = " + TEST_COUNTER;
            case "set": TEST_COUNTER = Integer.parseInt(p[2]); return "TEST_COUNTER = " + TEST_COUNTER;
            case "add": TEST_COUNTER += Integer.parseInt(p[2]); return "TEST_COUNTER = " + TEST_COUNTER;
            default: return "usage: counter [get|set <int>|add <int>]";
        }
    }

    private static String info() throws Exception {
        Object player = player(mcInstance());
        StringBuilder sb = new StringBuilder();
        sb.append("player class: ").append(player.getClass().getName()).append('\n');
        sb.append("health: ").append(callGet(player, new String[] {"getHealth", "method_6062"})).append('/')
          .append(maxHealth(player)).append('\n');
        try {
            Object fd = callGet(player, new String[] {"getFoodData", "method_17916"});
            sb.append("food level: ")
              .append(callGet(fd, new String[] {"getFoodLevel", "method_7514"})).append('\n');
        } catch (NoSuchMethodException e) {
            sb.append("food level: n/a\n");
        }
        double[] pos = playerPos(player);
        sb.append(String.format("pos: %.2f, %.2f, %.2f%n", pos[0], pos[1], pos[2]));
        Object sp = serverPlayer();
        sb.append("singleplayer server player: ").append(sp == null ? "null" : sp.getClass().getSimpleName())
          .append('\n');
        return sb.toString();
    }

    private static String healthCmd(String[] p) throws Exception {
        if (p.length < 2) return "usage: health <float>";
        Object player = player(mcInstance());
        float v = Float.parseFloat(p[1]);
        callSet(player, new String[] {"setHealth", "method_18814"}, float.class, v);
        return "health -> " + v;
    }

    private static String foodCmd(String[] p) throws Exception {
        if (p.length < 2) return "usage: food <int>";
        Object fd = callGet(player(mcInstance()), new String[] {"getFoodData", "method_17916"});
        int v = Integer.parseInt(p[1]);
        callSet(fd, new String[] {"setFoodLevel", "method_7515"}, int.class, v);
        return "food -> " + v;
    }

    private static String posCmd(String[] p) throws Exception {
        if (p.length < 4) return "usage: pos <x> <y> <z>";
        Object player = player(mcInstance());
        double x = Double.parseDouble(p[1]);
        double y = Double.parseDouble(p[2]);
        double z = Double.parseDouble(p[3]);
        callSet(player, new String[] {"setPos", "method_19538"},
                new Class<?>[] {double.class, double.class, double.class},
                new Object[] {x, y, z});
        return "pos -> " + x + ", " + y + ", " + z;
    }

    private static String healCmd(String[] p) throws Exception {
        Object player = player(mcInstance());
        float v = p.length >= 2 ? Float.parseFloat(p[1]) : maxHealth(player);
        callSet(player, new String[] {"setHealth", "method_18814"}, float.class, v);
        Object sp = serverPlayer();
        if (sp != null && sp != player) {
            callSet(sp, new String[] {"setHealth", "method_18814"}, float.class, v);
        }
        return "heal -> " + v + (sp != null ? " (client + singleplayer server)" : " (client only)");
    }

    private static String feedCmd(String[] p) throws Exception {
        Object fd = callGet(player(mcInstance()), new String[] {"getFoodData", "method_17916"});
        int v = p.length >= 2 ? Integer.parseInt(p[1]) : 20;
        callSet(fd, new String[] {"setFoodLevel", "method_7515"}, int.class, v);
        return "food -> " + v;
    }

    private static String xpCmd(String[] p) throws Exception {
        if (p.length < 2) return "usage: xp <levels>";
        int v = Integer.parseInt(p[1]);
        setPublicField(player(mcInstance()), "experienceLevel", v);
        return "experienceLevel -> " + v;
    }

    private static String gamemodeCmd(String[] p) throws Exception {
        if (p.length < 2) return "usage: gamemode <0|1|2|3>  (0=survival 1=creative 2=adventure 3=spectator)";
        int id = Integer.parseInt(p[1]);
        Class<?> gt = gameClass("net.minecraft.world.level.GameType");
        Method byId = gt.getMethod("byId", int.class);
        byId.setAccessible(true);
        Object type = byId.invoke(null, id);
        Object gm = getPublicField(mcInstance(), "gameMode");
        callSet(gm, new String[] {"setLocalMode"}, new Class<?>[] {gt}, new Object[] {type});
        return "gamemode -> " + type + " (client-side; 服务器以服务端为准)";
    }

    private static String entitiesCmd(String[] p) throws Exception {
        double r = p.length >= 2 ? Double.parseDouble(p[1]) : 16;
        Object player = player(mcInstance());
        List<?> entities = allEntities(getLevel(player));
        double[] pos = playerPos(player);
        double r2 = r * r;
        StringBuilder sb = new StringBuilder();
        int n = 0;
        for (Object e : entities) {
            if (e == player) continue;
            double d = ((Number) callGet(e, new String[] {"distanceToSqr", "method_19418"},
                    new Class<?>[] {double.class, double.class, double.class},
                    new Object[] {pos[0], pos[1], pos[2]})).doubleValue();
            if (d > r2) continue;
            if (++n > 30) {
                sb.append("...\n");
                break;
            }
            String name;
            try {
                Object comp = callGet(e, new String[] {"getName", "method_5445"});
                name = String.valueOf(callGet(comp, new String[] {"getString", "method_35775"}));
            } catch (Throwable t) {
                name = e.getClass().getSimpleName();
            }
            String hp = "?";
            try {
                hp = String.valueOf(callGet(e, new String[] {"getHealth", "method_6062"}));
            } catch (Throwable ignored) {
            }
            sb.append(String.format("%.1fm  %-28s hp=%-4s %s%n", Math.sqrt(d), name, hp,
                                    e.getClass().getSimpleName()));
        }
        if (n == 0) sb.append("no entities in range\n");
        return sb.toString();
    }

    private static String staticCmd(String[] p) throws Exception {
        if (p.length < 3) return "usage: static <class> <field> [value]";
        Class<?> c;
        try {
            c = gameClass(p[1]);
        } catch (ClassNotFoundException e) {
            c = Class.forName(p[1]);
        }
        Field f = c.getDeclaredField(p[2]);
        f.setAccessible(true);
        if (p.length < 4) return String.valueOf(f.get(null));

        Class<?> t = f.getType();
        Object v;
        if (t == int.class)          v = Integer.parseInt(p[3]);
        else if (t == long.class)    v = Long.parseLong(p[3]);
        else if (t == float.class)   v = Float.parseFloat(p[3]);
        else if (t == double.class)  v = Double.parseDouble(p[3]);
        else if (t == boolean.class) v = Boolean.parseBoolean(p[3]);
        else if (t == String.class)  v = join(p, 3);
        else                         v = null;
        f.set(null, v);
        return "set -> " + f.get(null);
    }

    private static String join(String[] p, int from) {
        StringBuilder sb = new StringBuilder();
        for (int i = from; i < p.length; ++i) {
            if (i > from) sb.append(' ');
            sb.append(p[i]);
        }
        return sb.toString();
    }

    private static String threadsInfo() {
        StringBuilder sb = new StringBuilder();
        for (Thread t : Thread.getAllStackTraces().keySet()) {
            ClassLoader cl = t.getContextClassLoader();
            sb.append(t.getName()).append(" -> ")
              .append(cl == null ? "null" : cl.getClass().getName()).append('\n');
        }
        return sb.toString();
    }

    private static String mappingInfo() {
        StringBuilder sb = new StringBuilder();
        try {
            Class<?> mc = gameClass("net.minecraft.client.Minecraft");
            sb.append("Minecraft class: FOUND\n");
            sb.append("  loader: ").append(mc.getClassLoader()).append('\n');
            sb.append("  instance: ").append(mcInstance()).append('\n');
            sb.append("  getInstance: ").append(hasMethod(mc, "getInstance", "method_1476")).append('\n');
            Object inst = mcInstance();
            if (inst == null) {
                sb.append("  (instance 仍为 null —— 类加载器不对或游戏未初始化)\n");
                return sb.toString();
            }
            sb.append("  field player: ").append(hasField(inst.getClass(), "player")).append('\n');
            Object player = player(inst);
            sb.append("player class: ").append(player.getClass().getName()).append('\n');
            sb.append("  getHealth: ").append(hasMethod(player.getClass(), "getHealth", "method_6062")).append('\n');
            sb.append("  setHealth: ").append(hasMethod(player.getClass(), "setHealth", "method_18814")).append('\n');
            sb.append("  getFoodData: ").append(hasMethod(player.getClass(), "getFoodData", "method_17916")).append('\n');
            sb.append("  setPos: ").append(hasMethod(player.getClass(), "setPos", "method_19538")).append('\n');
            sb.append("  getAbilities: ").append(hasMethod(player.getClass(), "getAbilities", "method_6112")).append('\n');
            sb.append("  getDeltaMovement: ")
              .append(hasMethod(player.getClass(), "getDeltaMovement", "method_18798")).append('\n');
            sb.append("  attack: ").append(hasMethod(player.getClass(), "attack", "method_6092")).append('\n');
        } catch (Throwable t) {
            sb.append("Minecraft not accessible: ").append(t).append('\n');
        }
        return sb.toString();
    }

    private static String hasMethod(Class<?> c, String... names) {
        for (String n : names) {
            for (Method m : c.getMethods()) {
                if (m.getName().equals(n)) return n;
            }
        }
        return "NONE";
    }

    private static String hasField(Class<?> c, String... names) {
        for (String n : names) {
            try {
                c.getDeclaredField(n);
                return n;
            } catch (NoSuchFieldException e) {
            }
        }
        return "NONE";
    }

    private GameDebug() {}
}
