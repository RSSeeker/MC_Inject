package com.example;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;

/**
 * 通过 defineClass 注入进 Minecraft 类加载器的 Java 载荷（仅供学习）。
 *
 * 只做演示：打印信息 + 探测 Minecraft 主类是否可见 + 写一个标记文件。
 * 不修改游戏数据、不实现任何作弊功能。你可以自由改写 init()。
 */
public final class InjectedPayload {

    public static void init() {
        StringBuilder sb = new StringBuilder();
        sb.append("[InjectedPayload] loaded via native injection + defineClass\n");
        sb.append("thread=").append(Thread.currentThread().getName()).append('\n');
        sb.append("loader=").append(InjectedPayload.class.getClassLoader()).append('\n');

        // 探测：从我们被定义进的类加载器视角，能否看到 Minecraft 主类
        try {
            Class<?> mc = Class.forName("net.minecraft.client.Minecraft");
            sb.append("Minecraft class visible: ").append(mc.getName()).append('\n');
        } catch (Throwable t) {
            sb.append("Minecraft class not visible: ").append(t).append('\n');
        }

        // 直接输出到 JVM 标准输出（游戏会写进 latest.log）
        System.out.print(sb);

        // 写标记文件，方便无头测试脚本验证
        try {
            String tmp = System.getProperty("java.io.tmpdir");
            Files.write(Paths.get(tmp, "native_inject_payload.txt"),
                        sb.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception e) {
            System.out.println("[InjectedPayload] cannot write marker file: " + e);
        }
    }

    private InjectedPayload() {}
}
