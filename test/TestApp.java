import java.lang.management.ManagementFactory;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * 测试用 Java 程序：模拟一个“运行中的 JVM”。
 * 没有 Minecraft 时，也可以用注入器往它里面注入，验证整条链路。
 */
public class TestApp {
    public static void main(String[] args) throws Exception {
        String pid = ManagementFactory.getRuntimeMXBean().getName().split("@")[0];
        // Write PID to a temp file so the test script can read it reliably
        Files.write(Paths.get(System.getProperty("java.io.tmpdir"), "mc_inject_test.pid"),
                    pid.getBytes());
        System.out.println("TestApp pid=" + pid + "  (注入命令: injector.exe --pid " + pid + ")");
        System.out.println("JVM version: " + System.getProperty("java.version"));
        System.out.println("TestApp 正在运行，等待注入……");
        Thread.sleep(120_000);
    }
}
