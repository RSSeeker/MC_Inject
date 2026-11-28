import java.io.File;
import java.lang.management.ManagementFactory;
import java.net.URL;
import java.net.URLClassLoader;

/**
 * 测试用宿主：模拟一个已经在运行的 Minecraft JVM —— 先把 LaunchClassLoader 设为 TCCL，
 * 再用 System.load 载入 payload.dll，其余流程（附加 JVM、启动控制台服务、弹出终端）与真实注入完全一致。
 *
 * 用法: java -cp classes PayloadHost <payload.dll 路径>
 */
public final class PayloadHost {
    public static void main(String[] args) throws Exception {
        if (args.length < 1) {
            System.out.println("usage: PayloadHost <payload.dll>");
            System.exit(2);
        }
        String name = ManagementFactory.getRuntimeMXBean().getName();
        String pid = name.contains("@") ? name.substring(0, name.indexOf('@')) : name;
        System.out.println("HOSTPID=" + pid);
        System.out.println("HOSTJAVA=" + System.getProperty("java.version"));

        ClassLoader base = PayloadHost.class.getClassLoader();
        URL fake = new File("test/FakeMc/classes").getAbsoluteFile().toURI().toURL();
        Class<?> lcl = Class.forName("net.minecraft.launchwrapper.LaunchClassLoader");
        URLClassLoader game = (URLClassLoader) lcl
                .getConstructor(URL[].class, ClassLoader.class)
                .newInstance(new URL[]{fake}, base);
        Thread.currentThread().setContextClassLoader(game);
        // 触发一次游戏类加载，保证探测逻辑能看到真实类
        Class.forName("net.minecraft.client.main.Main", false, game);

        System.out.println("HOSTLOADER=" + game);
        System.load(new File(args[0]).getAbsolutePath());
        System.out.println("HOSTLOADED");
        Thread.sleep(Long.MAX_VALUE);
    }
}
