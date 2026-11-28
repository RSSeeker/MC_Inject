package com.mcinject.agent;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.PrintStream;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.lang.reflect.Array;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import org.eclipse.jdt.internal.compiler.batch.Main;

/**
 * Compiles one Java snippet with the in-process ECJ compiler, loads it and runs it inside the game
 * JVM. Snippets are recompiled for every input so the user can freely alternate between expressions
 * and statements.
 */
final class JavaShell {

    private static final String PKG = "mcinject.shell";
    private static final Object STREAM_LOCK = new Object();
    private static final Pattern LINE_REF = Pattern.compile("\\(at line (\\d+)\\)");
    private static final Pattern SUMMARY = Pattern.compile("^\\d+ (problem|problems?)\\b.*$");
    private static final Pattern RETURNS_OR_THROWS =
            Pattern.compile("(?s).*\\b(return|throw)\\b[^;{}]*;\\s*$");
    private static final int MAX_TEXT = 24000;

    private static final String[] FIXED_IMPORTS = {
        "import java.lang.reflect.*;",
        "import java.util.*;",
        "import java.util.function.*;",
        "import java.io.*;",
        "import java.nio.*;",
        "import java.nio.file.*;",
        "import java.nio.charset.*;",
        "import java.net.*;",
        "import java.util.concurrent.*;",
        "import com.mcinject.agent.*;",
        "import static com.mcinject.agent.ShellUtil.*;",
    };

    private final McShellContext ctx;
    private final SnippetLoader loader;
    private final String classpath;
    private final List<String> classpathEntries;
    private final List<String> imports = new ArrayList<String>();
    private int seq;

    JavaShell(McShellContext ctx, List<String> classpathEntries) {
        this.ctx = ctx;
        this.classpathEntries = new ArrayList<String>(classpathEntries);
        StringBuilder sb = new StringBuilder();
        for (String s : classpathEntries) {
            if (sb.length() > 0) {
                sb.append(File.pathSeparatorChar);
            }
            sb.append(s);
        }
        this.classpath = sb.toString();
        this.loader = new SnippetLoader(JavaShell.class.getClassLoader(), ctx.gameLoader());
    }

    List<String> classpathEntries() {
        return Collections.unmodifiableList(classpathEntries);
    }

    void addImport(String line) {
        imports.add(line);
    }

    void clearImports() {
        imports.clear();
    }

    List<String> imports() {
        return new ArrayList<String>(imports);
    }

    static final class Result {
        final boolean ok;
        final String text;

        Result(boolean ok, String text) {
            this.ok = ok;
            this.text = text;
        }
    }

    private static final class CompileOutcome {
        boolean ok;
        byte[] bytes;
        String className;
        String error;
        int bodyLine;
    }

    Result eval(String raw) {
        String code = raw == null ? "" : raw.trim();
        if (code.isEmpty()) {
            return new Result(true, "");
        }
        boolean endsBlock = code.endsWith(";") || code.endsWith("}");
        boolean expression = false;
        CompileOutcome co;
        if (endsBlock) {
            co = compile(code, false);
        } else {
            co = compile(code, true);
            if (co.ok) {
                expression = true;
            } else {
                co = compile(code, false);
            }
        }
        if (!co.ok) {
            return new Result(false, co.error);
        }
        return execute(co, expression);
    }

    private CompileOutcome compile(String code, boolean expression) {
        CompileOutcome co = new CompileOutcome();
        String className = "McSnippet" + (++seq);
        co.className = className;
        String body;
        if (expression) {
            body = "return (" + code + ");";
        } else {
            body = code.endsWith(";") || code.endsWith("}") ? code : code + ";";
            // 语句模式的片段也必须满足 Object 返回值：显式 return/throw 结尾的代码不再补充
            if (!RETURNS_OR_THROWS.matcher(body).matches()) {
                body = body + "\n        return null;";
            }
        }

        List<String> lines = new ArrayList<String>();
        lines.add("package " + PKG + ";");
        lines.add("");
        for (String imp : FIXED_IMPORTS) {
            lines.add(imp);
        }
        for (String imp : imports) {
            lines.add(imp);
        }
        lines.add("");
        lines.add("public final class " + className + " {");
        lines.add("    public static Object run(com.mcinject.agent.McShellContext ctx) throws Throwable {");
        co.bodyLine = lines.size() + 1;

        StringBuilder source = new StringBuilder();
        for (String line : lines) {
            source.append(line).append('\n');
        }
        source.append(body).append('\n');
        source.append("    }\n}\n");

        File tmp = null;
        try {
            tmp = Files.createTempDirectory("mcinject-shell-").toFile();
            File srcDir = new File(tmp, "src");
            File outDir = new File(tmp, "classes");
            if (!srcDir.mkdirs() || !outDir.mkdirs()) {
                co.error = "[编译失败] 无法创建临时目录";
                return co;
            }
            File srcFile = new File(srcDir, className + ".java");
            FileOutputStream fos = new FileOutputStream(srcFile);
            try {
                fos.write(source.toString().getBytes("UTF-8"));
            } finally {
                fos.close();
            }

            StringWriter messages = new StringWriter();
            PrintWriter pw = new PrintWriter(messages);
            boolean ok;
            try {
                Main compiler = new Main(pw, pw, false, null, null);
                List<String> args = new ArrayList<String>();
                args.add("-source");
                args.add("1.8");
                args.add("-target");
                args.add("1.8");
                args.add("-nowarn");
                args.add("-proc:none");
                args.add("-encoding");
                args.add("UTF-8");
                args.add("-d");
                args.add(outDir.getAbsolutePath());
                if (classpath.length() > 0) {
                    args.add("-classpath");
                    args.add(classpath);
                }
                args.add(srcFile.getAbsolutePath());
                ok = compiler.compile(args.toArray(new String[args.size()]));
            } catch (Throwable t) {
                co.error = "[编译器内部错误] " + t;
                return co;
            } finally {
                pw.flush();
            }

            if (!ok) {
                co.error = "[编译失败] " + clean(messages.toString(), tmp, className, co.bodyLine);
                return co;
            }
            File classFile = new File(outDir, PKG.replace('.', '/') + "/" + className + ".class");
            if (!classFile.isFile()) {
                co.error = "[编译失败] 编译器没有生成 class 文件";
                return co;
            }
            co.bytes = Files.readAllBytes(classFile.toPath());
            co.ok = true;
            return co;
        } catch (Throwable t) {
            co.error = "[编译失败] " + t;
            return co;
        } finally {
            deleteTree(tmp);
        }
    }

    private Result execute(CompileOutcome co, boolean expression) {
        ByteArrayOutputStream outBuf = new ByteArrayOutputStream();
        ByteArrayOutputStream errBuf = new ByteArrayOutputStream();
        PrintStream oldOut = System.out;
        PrintStream oldErr = System.err;
        Object value = null;
        Throwable thrown = null;
        synchronized (STREAM_LOCK) {
            try {
                System.setOut(new PrintStream(outBuf, true, "UTF-8"));
                System.setErr(new PrintStream(errBuf, true, "UTF-8"));
                Class<?> type = loader.define(PKG + "." + co.className, co.bytes);
                Method method = type.getMethod("run", McShellContext.class);
                value = method.invoke(null, ctx);
            } catch (InvocationTargetException e) {
                thrown = e.getCause() == null ? e : e.getCause();
            } catch (Throwable t) {
                thrown = t;
            } finally {
                System.out.flush();
                System.err.flush();
                System.setOut(oldOut);
                System.setErr(oldErr);
            }
        }

        StringBuilder sb = new StringBuilder();
        String stdout = decode(outBuf);
        if (stdout.length() > 0) {
            sb.append(stdout);
            if (!stdout.endsWith("\n")) {
                sb.append('\n');
            }
        }
        String stderr = decode(errBuf);
        if (stderr.length() > 0) {
            sb.append("[stderr]\n").append(stderr);
            if (!stderr.endsWith("\n")) {
                sb.append('\n');
            }
        }
        if (thrown != null) {
            sb.append("[异常] ").append(thrown.toString()).append('\n');
            sb.append(stackTrace(thrown));
        } else if (expression) {
            sb.append("=> ").append(render(value)).append('\n');
        }
        String text = sb.toString();
        if (text.length() > MAX_TEXT) {
            text = text.substring(0, MAX_TEXT) + "\n...[输出已截断]";
        }
        return new Result(thrown == null, text);
    }

    private static String decode(ByteArrayOutputStream buf) {
        try {
            return new String(buf.toByteArray(), "UTF-8");
        } catch (Throwable t) {
            return new String(buf.toByteArray());
        }
    }

    private static String render(Object value) {
        return render(value, 0);
    }

    private static String render(Object value, int depth) {
        if (value == null) {
            return "null";
        }
        if (depth > 4) {
            return "...";
        }
        Class<?> type = value.getClass();
        if (type.isArray()) {
            int n = Array.getLength(value);
            StringBuilder sb = new StringBuilder();
            sb.append(simple(type)).append("[").append(n).append("] {");
            int limit = Math.min(n, 64);
            for (int i = 0; i < limit; i++) {
                if (i > 0) {
                    sb.append(", ");
                }
                sb.append(render(Array.get(value, i), depth + 1));
            }
            if (n > limit) {
                sb.append(", ...");
            }
            sb.append("}");
            return sb.toString();
        }
        if (value instanceof CharSequence) {
            return "\"" + escape(value.toString()) + "\"";
        }
        if (value instanceof Character) {
            return "'" + escape(String.valueOf(value)) + "'";
        }
        String text = String.valueOf(value);
        if (text.length() > 4000) {
            text = text.substring(0, 4000) + "...";
        }
        return text;
    }

    private static String simple(Class<?> type) {
        if (type.isArray()) {
            return simple(type.getComponentType()) + "[]";
        }
        String s = type.getSimpleName();
        return s.length() > 0 ? s : type.getName();
    }

    private static String escape(String s) {
        StringBuilder sb = new StringBuilder(s.length() + 16);
        int limit = Math.min(s.length(), 4000);
        for (int i = 0; i < limit; i++) {
            char c = s.charAt(i);
            switch (c) {
                case '\\':
                    sb.append("\\\\");
                    break;
                case '"':
                    sb.append("\\\"");
                    break;
                case '\n':
                    sb.append("\\n");
                    break;
                case '\r':
                    sb.append("\\r");
                    break;
                case '\t':
                    sb.append("\\t");
                    break;
                default:
                    sb.append(c);
            }
        }
        if (s.length() > limit) {
            sb.append("...");
        }
        return sb.toString();
    }

    private static String stackTrace(Throwable t) {
        StringWriter sw = new StringWriter();
        PrintWriter pw = new PrintWriter(sw);
        t.printStackTrace(pw);
        pw.flush();
        String s = sw.toString();
        if (s.length() > 4000) {
            s = s.substring(0, 4000) + "\n...[堆栈已截断]";
        }
        return s;
    }

    private static String clean(String raw, File tmp, String className, int bodyLine) {
        String text = raw.replace("\r", "").trim();
        String prefix = tmp.getAbsolutePath();
        text = text.replace(prefix + File.separator, "").replace(prefix, "");
        text = text.replace(className + ".java", "<snippet>");
        text = text.replace("src" + File.separator + "<snippet>", "<snippet>");
        text = text.replace("src/<snippet>", "<snippet>");
        StringBuilder sb = new StringBuilder();
        String[] lines = text.split("\n");
        for (String line : lines) {
            String t = line.trim();
            if (t.isEmpty() || t.startsWith("----------") || SUMMARY.matcher(t).matches()) {
                continue;
            }
            sb.append(line).append('\n');
        }
        return rewriteLineNumbers(sb.toString(), bodyLine);
    }

    private static String rewriteLineNumbers(String text, int bodyLine) {
        Matcher m = LINE_REF.matcher(text);
        StringBuffer sb = new StringBuffer();
        while (m.find()) {
            int line = Integer.parseInt(m.group(1));
            int relative = line - bodyLine + 1;
            if (relative < 1) {
                relative = line;
            }
            m.appendReplacement(sb, "(第 " + relative + " 行)");
        }
        m.appendTail(sb);
        return sb.toString();
    }

    private static void deleteTree(File file) {
        if (file == null) {
            return;
        }
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteTree(child);
            }
        }
        file.delete();
    }
}
