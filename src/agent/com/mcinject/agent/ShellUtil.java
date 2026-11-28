package com.mcinject.agent;

import java.lang.reflect.Array;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Reflection conveniences exposed to snippets via {@code import static com.mcinject.agent.ShellUtil.*}.
 * Everything here is best effort: Minecraft is obfuscated in most versions, so snippets usually use
 * these helpers together with string field/method names.
 */
public final class ShellUtil {

    private static volatile ClassLoader GAME_LOADER;

    private ShellUtil() {
    }

    static void setLoader(ClassLoader loader) {
        GAME_LOADER = loader;
    }

    public static ClassLoader loader() {
        return GAME_LOADER;
    }

    /** Resolves a class through the game loader first, then the agent loader. */
    public static Class<?> cls(String name) {
        if (name == null) {
            throw new IllegalArgumentException("class name is null");
        }
        ClassLoader game = GAME_LOADER;
        if (game != null) {
            try {
                return Class.forName(name, false, game);
            } catch (Throwable ignored) {
                // fall through to the agent loader
            }
        }
        try {
            return Class.forName(name, false, ShellUtil.class.getClassLoader());
        } catch (Throwable t) {
            throw new RuntimeException("类未找到: " + name, t);
        }
    }

    public static Object get(Object target, String field) {
        if (target == null) {
            throw new IllegalArgumentException("目标对象为 null");
        }
        Class<?> type = target instanceof Class ? (Class<?>) target : target.getClass();
        Field f = findField(type, field);
        if (f == null) {
            throw new RuntimeException("字段未找到: " + field + " (在 " + type.getName() + ")");
        }
        try {
            f.setAccessible(true);
            return f.get(target instanceof Class ? null : target);
        } catch (Throwable t) {
            throw new RuntimeException("读取字段失败: " + field + " -> " + t, t);
        }
    }

    public static void set(Object target, String field, Object value) {
        if (target == null) {
            throw new IllegalArgumentException("目标对象为 null");
        }
        Class<?> type = target instanceof Class ? (Class<?>) target : target.getClass();
        Field f = findField(type, field);
        if (f == null) {
            throw new RuntimeException("字段未找到: " + field + " (在 " + type.getName() + ")");
        }
        try {
            f.setAccessible(true);
            f.set(target instanceof Class ? null : target, value);
        } catch (Throwable t) {
            throw new RuntimeException("写入字段失败: " + field + " -> " + t, t);
        }
    }

    public static Object call(Object target, String method, Object... args) {
        if (target == null) {
            throw new IllegalArgumentException("目标对象为 null");
        }
        boolean staticCall = target instanceof Class;
        Class<?> type = staticCall ? (Class<?>) target : target.getClass();
        Method m = findMethod(type, method, args, staticCall);
        if (m == null) {
            throw new RuntimeException("方法未找到: " + method + "(" + argTypes(args) + ") 在 " + type.getName());
        }
        try {
            m.setAccessible(true);
            return m.invoke(staticCall ? null : target, args);
        } catch (InvocationTargetException e) {
            throw rethrow(e.getCause() == null ? e : e.getCause());
        } catch (Throwable t) {
            throw new RuntimeException("调用失败: " + method + " -> " + t, t);
        }
    }

    public static Object callStatic(Object type, String method, Object... args) {
        if (!(type instanceof Class)) {
            throw new IllegalArgumentException("callStatic 需要 Class 对象");
        }
        return call(type, method, args);
    }

    public static Object newInstance(String className, Object... args) {
        Class<?> c = cls(className);
        try {
            for (java.lang.reflect.Constructor<?> ctor : c.getDeclaredConstructors()) {
                if (ctor.getParameterTypes().length != args.length) {
                    continue;
                }
                if (!parametersMatch(ctor.getParameterTypes(), args)) {
                    continue;
                }
                ctor.setAccessible(true);
                return ctor.newInstance(args);
            }
        } catch (Throwable t) {
            throw new RuntimeException("构造失败: " + className, t);
        }
        throw new RuntimeException("找不到匹配的构造函数: " + className);
    }

    /** Best effort access to the client instance (mapped names used by Forge/Fabric). */
    public static Object mc() {
        try {
            Class<?> c = cls("net.minecraft.client.Minecraft");
            for (String name : new String[] {"getMinecraft", "getInstance"}) {
                try {
                    Object v = call(c, name);
                    if (v != null) {
                        return v;
                    }
                } catch (Throwable ignored) {
                    // try next
                }
            }
        } catch (Throwable ignored) {
            // not available
        }
        return null;
    }

    /**
     * 带类型的客户端实例：{@code mc(Minecraft.class)} 就能直接调用映射后的成员，
     * 而 {@link #mc()} 只能返回 Object（agent 无法在编译期依赖游戏类）。
     */
    public static <T> T mc(Class<T> type) {
        return type.cast(mc());
    }

    public static Object player() {
        Object minecraft = mc();
        if (minecraft == null) {
            return null;
        }
        for (String name : new String[] {"player", "thePlayer"}) {
            try {
                Object v = get(minecraft, name);
                if (v != null) {
                    return v;
                }
            } catch (Throwable ignored) {
                // try next
            }
        }
        return null;
    }

    public static Object world() {
        Object minecraft = mc();
        if (minecraft == null) {
            return null;
        }
        for (String name : new String[] {"level", "world", "theWorld"}) {
            try {
                Object v = get(minecraft, name);
                if (v != null) {
                    return v;
                }
            } catch (Throwable ignored) {
                // try next
            }
        }
        return null;
    }

    public static String hex(byte[] data) {
        if (data == null) {
            return "null";
        }
        StringBuilder sb = new StringBuilder(data.length * 2);
        for (byte b : data) {
            sb.append(Character.forDigit((b >> 4) & 0xF, 16)).append(Character.forDigit(b & 0xF, 16));
        }
        return sb.toString();
    }

    public static String type(Object value) {
        return value == null ? "null" : value.getClass().getName();
    }

    // ---------------------------------------------------------------- descriptions

    public static String describeClass(Class<?> c) {
        StringBuilder sb = new StringBuilder();
        String mods = Modifier.toString(c.getModifiers());
        if (mods.length() > 0) {
            sb.append(mods).append(' ');
        }
        if (c.isInterface()) {
            sb.append("interface ");
        } else if (c.isEnum()) {
            sb.append("enum ");
        } else {
            sb.append("class ");
        }
        sb.append(c.getName());
        if (c.getSuperclass() != null && c.getSuperclass() != Object.class) {
            sb.append(" extends ").append(c.getSuperclass().getName());
        }
        Class<?>[] interfaces = c.getInterfaces();
        if (interfaces.length > 0) {
            sb.append(" implements ");
            for (int i = 0; i < interfaces.length; i++) {
                if (i > 0) {
                    sb.append(", ");
                }
                sb.append(interfaces[i].getName());
            }
        }
        sb.append('\n');

        List<Field> fields = declaredFields(c);
        sb.append("字段 (").append(fields.size()).append("):\n");
        int fieldLimit = Math.min(fields.size(), 200);
        for (int i = 0; i < fieldLimit; i++) {
            sb.append("  ").append(describeField(fields.get(i))).append('\n');
        }
        if (fields.size() > fieldLimit) {
            sb.append("  ... (").append(fields.size() - fieldLimit).append(" 个更多)\n");
        }

        List<Method> methods = declaredMethods(c);
        sb.append("方法 (").append(methods.size()).append("):\n");
        int methodLimit = Math.min(methods.size(), 300);
        for (int i = 0; i < methodLimit; i++) {
            sb.append("  ").append(describeMethod(methods.get(i))).append('\n');
        }
        if (methods.size() > methodLimit) {
            sb.append("  ... (").append(methods.size() - methodLimit).append(" 个更多)\n");
        }
        return sb.toString();
    }

    public static List<String> describeFieldsOf(Class<?> c) {
        List<String> out = new ArrayList<String>();
        for (Field f : declaredFields(c)) {
            out.add(describeField(f));
        }
        return out;
    }

    public static List<String> describeMethodsOf(Class<?> c) {
        List<String> out = new ArrayList<String>();
        for (Method m : declaredMethods(c)) {
            out.add(describeMethod(m));
        }
        return out;
    }

    public static String describeField(Field f) {
        return Modifier.toString(f.getModifiers()) + " " + simpleName(f.getType()) + " " + f.getName();
    }

    public static String describeMethod(Method m) {
        StringBuilder sb = new StringBuilder();
        String mods = Modifier.toString(m.getModifiers());
        if (mods.length() > 0) {
            sb.append(mods).append(' ');
        }
        sb.append(simpleName(m.getReturnType())).append(' ').append(m.getName()).append('(');
        Class<?>[] ps = m.getParameterTypes();
        for (int i = 0; i < ps.length; i++) {
            if (i > 0) {
                sb.append(", ");
            }
            sb.append(simpleName(ps[i]));
        }
        sb.append(')');
        return sb.toString();
    }

    public static String simpleName(Class<?> c) {
        if (c == null) {
            return "?";
        }
        if (c.isArray()) {
            return simpleName(c.getComponentType()) + "[]";
        }
        String s = c.getSimpleName();
        return s.length() > 0 ? s : c.getName();
    }

    private static List<Field> declaredFields(Class<?> c) {
        Map<String, Field> map = new LinkedHashMap<String, Field>();
        for (Class<?> k = c; k != null; k = k.getSuperclass()) {
            try {
                for (Field f : k.getDeclaredFields()) {
                    if (!map.containsKey(f.getName())) {
                        map.put(f.getName(), f);
                    }
                }
            } catch (Throwable ignored) {
                // inaccessible / missing types
            }
        }
        return new ArrayList<Field>(map.values());
    }

    private static List<Method> declaredMethods(Class<?> c) {
        Map<String, Method> map = new LinkedHashMap<String, Method>();
        for (Class<?> k = c; k != null; k = k.getSuperclass()) {
            try {
                for (Method m : k.getDeclaredMethods()) {
                    String key = m.getName() + "(" + argTypes(m.getParameterTypes()) + ")";
                    if (!map.containsKey(key)) {
                        map.put(key, m);
                    }
                }
            } catch (Throwable ignored) {
                // inaccessible / missing types
            }
        }
        List<Method> list = new ArrayList<Method>(map.values());
        java.util.Collections.sort(list, new Comparator<Method>() {
            @Override
            public int compare(Method a, Method b) {
                int r = a.getName().compareTo(b.getName());
                return r != 0 ? r : argTypes(a.getParameterTypes()).compareTo(argTypes(b.getParameterTypes()));
            }
        });
        return list;
    }

    // ---------------------------------------------------------------- reflection internals

    private static Field findField(Class<?> c, String name) {
        for (Class<?> k = c; k != null; k = k.getSuperclass()) {
            try {
                for (Field f : k.getDeclaredFields()) {
                    if (f.getName().equals(name)) {
                        return f;
                    }
                }
            } catch (Throwable ignored) {
                // keep looking
            }
        }
        return null;
    }

    private static Method findMethod(Class<?> c, String name, Object[] args, boolean staticCall) {
        if (args == null) {
            args = new Object[0];
        }
        for (Class<?> k = c; k != null; k = k.getSuperclass()) {
            try {
                for (Method m : k.getDeclaredMethods()) {
                    if (!m.getName().equals(name) || m.getParameterTypes().length != args.length) {
                        continue;
                    }
                    if (staticCall != Modifier.isStatic(m.getModifiers())) {
                        continue;
                    }
                    if (parametersMatch(m.getParameterTypes(), args)) {
                        return m;
                    }
                }
            } catch (Throwable ignored) {
                // keep looking
            }
        }
        try {
            for (Method m : c.getMethods()) {
                if (!m.getName().equals(name) || m.getParameterTypes().length != args.length) {
                    continue;
                }
                if (staticCall != Modifier.isStatic(m.getModifiers())) {
                    continue;
                }
                if (parametersMatch(m.getParameterTypes(), args)) {
                    return m;
                }
            }
        } catch (Throwable ignored) {
            // no public methods
        }
        return null;
    }

    private static boolean parametersMatch(Class<?>[] params, Object[] args) {
        for (int i = 0; i < params.length; i++) {
            Object a = args[i];
            Class<?> p = params[i];
            if (a == null) {
                if (p.isPrimitive()) {
                    return false;
                }
            } else if (p.isPrimitive()) {
                if (!wrap(p).isInstance(a)) {
                    return false;
                }
            } else if (!p.isAssignableFrom(a.getClass())) {
                return false;
            }
        }
        return true;
    }

    private static Class<?> wrap(Class<?> p) {
        if (p == int.class) {
            return Integer.class;
        }
        if (p == long.class) {
            return Long.class;
        }
        if (p == boolean.class) {
            return Boolean.class;
        }
        if (p == double.class) {
            return Double.class;
        }
        if (p == float.class) {
            return Float.class;
        }
        if (p == short.class) {
            return Short.class;
        }
        if (p == byte.class) {
            return Byte.class;
        }
        if (p == char.class) {
            return Character.class;
        }
        return p;
    }

    private static RuntimeException rethrow(Throwable t) {
        if (t instanceof RuntimeException) {
            return (RuntimeException) t;
        }
        if (t instanceof Error) {
            throw (Error) t;
        }
        return new RuntimeException(t);
    }

    private static String argTypes(Object[] args) {
        if (args == null || args.length == 0) {
            return "";
        }
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < args.length; i++) {
            if (i > 0) {
                sb.append(", ");
            }
            sb.append(args[i] == null ? "null" : simpleName(args[i].getClass()));
        }
        return sb.toString();
    }

    private static String argTypes(Class<?>[] types) {
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < types.length; i++) {
            if (i > 0) {
                sb.append(", ");
            }
            sb.append(simpleName(types[i]));
        }
        return sb.toString();
    }
}
