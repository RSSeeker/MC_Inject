package com.mcinject.agent;

import java.io.PrintWriter;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.Date;
import java.util.List;
import java.util.Properties;
import java.util.regex.Pattern;

/** One interactive console session: line buffering, imports, dot commands and evaluation. */
final class ShellSession {

    static final int OK = 0;
    static final int ERR = 1;
    static final int MORE = 2;
    static final int EXIT = 3;

    private static final Pattern IMPORT = Pattern.compile(
            "^import\\s+(static\\s+)?([A-Za-z_$][A-Za-z0-9_$]*\\.)*([A-Za-z_$][A-Za-z0-9_$]*|\\*)\\s*;\\s*$");

    private final McShellContext ctx;
    private final JavaShell shell;
    private final PrintWriter sessionLog;
    private final StringBuilder pending = new StringBuilder();
    private final SimpleDateFormat stamp = new SimpleDateFormat("HH:mm:ss");

    ShellSession(McShellContext ctx, List<String> classpath, PrintWriter sessionLog) {
        this.ctx = ctx;
        this.shell = new JavaShell(ctx, classpath);
        this.sessionLog = sessionLog;
    }

    static final class Reply {
        final int code;
        final String text;

        Reply(int code, String text) {
            this.code = code;
            this.text = text;
        }
    }

    Reply handle(String line) {
        String t = line == null ? "" : line.trim();
        if (t.length() == 0 && pending.length() == 0) {
            return new Reply(OK, "");
        }
        if (pending.length() == 0 && t.length() > 0) {
            String lower = t.toLowerCase();
            if (lower.equals(".exit") || lower.equals(".quit")) {
                return new Reply(EXIT, "bye\n");
            }
            if (t.startsWith(".")) {
                return dot(t);
            }
            if (t.startsWith("import ")) {
                return importLine(t);
            }
        }
        pending.append(t).append('\n');
        if (!balanced(pending.toString())) {
            return new Reply(MORE, "");
        }
        String code = pending.toString();
        pending.setLength(0);
        if (code.trim().length() == 0) {
            return new Reply(OK, "");
        }
        log(">>> " + code.trim().replace("\n", " \\n "));
        long started = System.currentTimeMillis();
        JavaShell.Result result;
        try {
            result = shell.eval(code);
        } catch (Throwable t2) {
            result = new JavaShell.Result(false, "[内部错误] " + t2 + "\n");
        }
        long elapsed = System.currentTimeMillis() - started;
        log("<<< " + (result.ok ? "OK" : "ERR") + " " + elapsed + "ms " + flatten(result.text));
        String text = result.text;
        if (result.ok && elapsed >= 200) {
            text = text + "(" + elapsed + " ms)\n";
        }
        return new Reply(result.ok ? OK : ERR, text);
    }

    private Reply importLine(String line) {
        if (!IMPORT.matcher(line).matches()) {
            return new Reply(ERR, "导入语法错误，示例: import java.util.List;\n");
        }
        shell.addImport(line);
        log("import " + line);
        return new Reply(OK, "已导入: " + line + "\n");
    }

    private Reply dot(String t) {
        int sp = t.indexOf(' ');
        String cmd = (sp < 0 ? t : t.substring(0, sp)).toLowerCase();
        String rest = sp < 0 ? "" : t.substring(sp + 1).trim();
        try {
            if (cmd.equals(".help")) {
                return new Reply(OK, help());
            }
            if (cmd.equals(".pid")) {
                return new Reply(OK, "pid = " + ctx.pid() + "\n");
            }
            if (cmd.equals(".java")) {
                return new Reply(OK, "java.version = " + System.getProperty("java.version")
                        + "\njava.vendor  = " + System.getProperty("java.vendor")
                        + "\njava.home    = " + System.getProperty("java.home")
                        + "\n状态         = " + (isHeadless() ? "headless" : "gui") + "\n");
            }
            if (cmd.equals(".loader")) {
                StringBuilder sb = new StringBuilder();
                ClassLoader cl = ctx.gameLoader();
                while (cl != null) {
                    sb.append(cl.getClass().getName()).append('@')
                            .append(Integer.toHexString(System.identityHashCode(cl))).append('\n');
                    cl = cl.getParent();
                }
                return new Reply(OK, "游戏加载器链:\n" + sb);
            }
            if (cmd.equals(".cp")) {
                List<String> entries = shell.classpathEntries();
                StringBuilder sb = new StringBuilder("classpath (").append(entries.size()).append("):\n");
                int limit = Math.min(entries.size(), 80);
                for (int i = 0; i < limit; i++) {
                    sb.append("  ").append(entries.get(i)).append('\n');
                }
                if (entries.size() > limit) {
                    sb.append("  ... (").append(entries.size() - limit).append(" 个更多)\n");
                }
                return new Reply(OK, sb.toString());
            }
            if (cmd.equals(".class")) {
                require(rest, ".class <全限定类名>");
                return new Reply(OK, ShellUtil.describeClass(ShellUtil.cls(rest)) + "\n");
            }
            if (cmd.equals(".methods")) {
                require(rest, ".methods <全限定类名>");
                List<String> methods = ShellUtil.describeMethodsOf(ShellUtil.cls(rest));
                StringBuilder sb = new StringBuilder("方法 (").append(methods.size()).append("):\n");
                int limit = Math.min(methods.size(), 400);
                for (int i = 0; i < limit; i++) {
                    sb.append("  ").append(methods.get(i)).append('\n');
                }
                return new Reply(OK, sb.toString());
            }
            if (cmd.equals(".fields")) {
                require(rest, ".fields <全限定类名>");
                List<String> fields = ShellUtil.describeFieldsOf(ShellUtil.cls(rest));
                StringBuilder sb = new StringBuilder("字段 (").append(fields.size()).append("):\n");
                int limit = Math.min(fields.size(), 400);
                for (int i = 0; i < limit; i++) {
                    sb.append("  ").append(fields.get(i)).append('\n');
                }
                return new Reply(OK, sb.toString());
            }
            if (cmd.equals(".props")) {
                Properties props = System.getProperties();
                List<String> keys = new ArrayList<String>();
                for (Object key : props.keySet()) {
                    String k = String.valueOf(key);
                    if (rest.length() == 0 || k.startsWith(rest)) {
                        keys.add(k);
                    }
                }
                Collections.sort(keys);
                StringBuilder sb = new StringBuilder();
                for (String k : keys) {
                    sb.append(k).append(" = ").append(props.getProperty(k)).append('\n');
                }
                return new Reply(OK, sb.length() == 0 ? "(无)\n" : sb.toString());
            }
            if (cmd.equals(".threads")) {
                Thread[] threads = new Thread[Math.max(64, Thread.activeCount() * 2 + 16)];
                int n = Thread.enumerate(threads);
                List<String> lines = new ArrayList<String>();
                for (int i = 0; i < n; i++) {
                    Thread th = threads[i];
                    if (th == null) {
                        continue;
                    }
                    lines.add(th.getName() + "  [" + th.getState() + "]"
                            + (th.isDaemon() ? " daemon" : "") + " prio=" + th.getPriority());
                }
                Collections.sort(lines, new Comparator<String>() {
                    @Override
                    public int compare(String a, String b) {
                        return a.compareToIgnoreCase(b);
                    }
                });
                StringBuilder sb = new StringBuilder("线程 (").append(lines.size()).append("):\n");
                for (String l : lines) {
                    sb.append("  ").append(l).append('\n');
                }
                return new Reply(OK, sb.toString());
            }
            if (cmd.equals(".gc")) {
                System.gc();
                return new Reply(OK, "gc 已触发\n");
            }
            if (cmd.equals(".uptime")) {
                return new Reply(OK, "uptime = " + ctx.uptimeMillis() + " ms\n");
            }
            if (cmd.equals(".imports")) {
                List<String> list = shell.imports();
                StringBuilder sb = new StringBuilder("导入 (").append(list.size()).append("):\n");
                for (String imp : list) {
                    sb.append("  ").append(imp).append('\n');
                }
                return new Reply(OK, list.isEmpty() ? "(无)\n" : sb.toString());
            }
            if (cmd.equals(".reset")) {
                shell.clearImports();
                pending.setLength(0);
                return new Reply(OK, "已清空导入和未完成的输入\n");
            }
            if (cmd.equals(".dir")) {
                return new Reply(OK, ctx.payloadDir().getAbsolutePath() + "\n");
            }
            if (cmd.equals(".log")) {
                return new Reply(OK, (ctx.log().file() == null ? "(无日志文件)" : ctx.log().file().getAbsolutePath()) + "\n");
            }
            return new Reply(ERR, "未知命令: " + cmd + "（输入 .help）\n");
        } catch (Throwable t2) {
            return new Reply(ERR, "[命令失败] " + t2 + "\n");
        }
    }

    private static void require(String value, String usage) {
        if (value == null || value.length() == 0) {
            throw new IllegalArgumentException("用法: " + usage);
        }
    }

    private static boolean isHeadless() {
        return Boolean.parseBoolean(System.getProperty("mcinject.headless", "false"));
    }

    private String help() {
        return "MCInject Java 终端\n"
                + "直接输入 Java 表达式或语句，例如:\n"
                + "  1 + 2\n"
                + "  System.getProperty(\"java.version\")\n"
                + "  int x = 5;\n"
                + "  for (int i = 0; i < 3; i++) { System.out.println(i); }\n"
                + "import 语句会被记住: import java.util.*;\n"
                + "\n点命令:\n"
                + "  .help            显示本帮助\n"
                + "  .pid             当前游戏进程 pid\n"
                + "  .java            运行时版本 / 是否为 headless\n"
                + "  .loader          游戏 ClassLoader 链\n"
                + "  .cp              编译 classpath\n"
                + "  .class <类名>    类结构\n"
                + "  .methods <类名>  方法列表\n"
                + "  .fields <类名>   字段列表\n"
                + "  .props [前缀]    系统属性\n"
                + "  .threads         线程列表\n"
                + "  .gc              触发 GC\n"
                + "  .uptime          注入后运行时长\n"
                + "  .imports         已保存的 import\n"
                + "  .reset           清空 import 与未完成输入\n"
                + "  .dir             注入目录\n"
                + "  .log             日志文件\n"
                + "  .exit            断开并关闭窗口\n"
                + "\n提示: 反射辅助方法通过 import static com.mcinject.agent.ShellUtil.* 提供，\n"
                + "      例如 cls(\"net.minecraft.client.Minecraft\")、call(obj, \"方法名\")、get(obj, \"字段名\")。\n";
    }

    private void log(String text) {
        if (sessionLog == null) {
            return;
        }
        String line = stamp.format(new Date()) + " " + flatten(text);
        sessionLog.println(line);
        sessionLog.flush();
    }

    private static String flatten(String text) {
        if (text == null) {
            return "";
        }
        String s = text.replace("\r", "").replace("\n", " \\n ");
        return s.length() > 2000 ? s.substring(0, 2000) + "..." : s;
    }

    /** Returns true when every '{' has a matching '}', ignoring strings and comments. */
    static boolean balanced(String source) {
        int depth = 0;
        boolean lineComment = false;
        boolean blockComment = false;
        boolean string = false;
        boolean character = false;
        boolean escape = false;
        for (int i = 0; i < source.length(); i++) {
            char c = source.charAt(i);
            char n = i + 1 < source.length() ? source.charAt(i + 1) : '\0';
            if (lineComment) {
                if (c == '\n') {
                    lineComment = false;
                }
                continue;
            }
            if (blockComment) {
                if (c == '*' && n == '/') {
                    blockComment = false;
                    i++;
                }
                continue;
            }
            if (string) {
                if (escape) {
                    escape = false;
                } else if (c == '\\') {
                    escape = true;
                } else if (c == '"') {
                    string = false;
                }
                continue;
            }
            if (character) {
                if (escape) {
                    escape = false;
                } else if (c == '\\') {
                    escape = true;
                } else if (c == '\'') {
                    character = false;
                }
                continue;
            }
            if (c == '/' && n == '/') {
                lineComment = true;
                i++;
            } else if (c == '/' && n == '*') {
                blockComment = true;
                i++;
            } else if (c == '"') {
                string = true;
            } else if (c == '\'') {
                character = true;
            } else if (c == '{') {
                depth++;
            } else if (c == '}') {
                depth--;
                if (depth < 0) {
                    return true;
                }
            }
        }
        return depth == 0;
    }
}
