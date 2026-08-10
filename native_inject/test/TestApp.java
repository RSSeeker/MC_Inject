import java.lang.management.ManagementFactory;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * 测试用 Java 程序：模拟一个“运行中的 JVM”。
 * 没有 Minecraft 时，也可以用它验证注入 + defineClass 整条链路。
 */
public class TestApp {
    public static void main(String[] args) throws Exception {
        String pid = ManagementFactory.getRuntimeMXBean().getName().split("@")[0];
        Files.write(Paths.get(System.getProperty("java.io.tmpdir"), "mc_inject_test.pid"),
                    pid.getBytes());
        System.out.println("TestApp pid=" + pid);
        System.out.println("JVM version: " + System.getProperty("java.version"));
        System.out.println("TestApp running, waiting for injection...");
        Thread.sleep(120_000);
    }
}
