package net.minecraft.client.main;

import java.lang.management.ManagementFactory;
import java.net.URL;
import java.net.URLClassLoader;

import javax.swing.JFrame;
import javax.swing.SwingUtilities;

import net.minecraft.client.Minecraft;
import net.minecraft.launchwrapper.LaunchClassLoader;

/**
 * 仿造的 Minecraft 启动入口：开一个可见窗口（这样注入器的 GUI 列表能看到它），
 * 把 LaunchClassLoader 设为线程上下文类加载器（验证加载器探测优先级），然后常驻。
 */
public class Main {
    public static void main(String[] args) throws Exception {
        String pid = ManagementFactory.getRuntimeMXBean().getName();
        pid = pid.contains("@") ? pid.substring(0, pid.indexOf('@')) : pid;

        URL classes = Main.class.getProtectionDomain().getCodeSource().getLocation();
        LaunchClassLoader loader = new LaunchClassLoader(new URL[]{classes},
                Main.class.getClassLoader());
        Thread.currentThread().setContextClassLoader(loader);

        String title = args.length > 0 ? args[0] : "Minecraft 1.21.4";
        System.out.println("FAKEMC pid=" + pid + " java=" + System.getProperty("java.version")
                + " loader=" + loader);

        SwingUtilities.invokeLater(new Runnable() {
            @Override
            public void run() {
                JFrame frame = new JFrame(title);
                frame.setDefaultCloseOperation(JFrame.EXIT_ON_CLOSE);
                frame.setSize(420, 200);
                frame.setLocationRelativeTo(null);
                frame.setVisible(true);
            }
        });

        // 让注入器/测试脚本有稳定的目标进程
        Minecraft.getMinecraft();
        Thread.sleep(Long.MAX_VALUE);
    }
}
