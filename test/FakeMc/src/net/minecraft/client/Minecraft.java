package net.minecraft.client;

/**
 * 仿造的 Minecraft 客户端类，用于验证 ShellUtil.mc() 和类加载器探测。
 */
public class Minecraft {
    private static final Minecraft INSTANCE = new Minecraft();

    public final String version;
    public Object thePlayer;

    private Minecraft() {
        this.version = "1.21.4-fake";
        this.thePlayer = new FakePlayer("Steve");
    }

    public static Minecraft getMinecraft() {
        return INSTANCE;
    }

    public Object getThePlayer() {
        return thePlayer;
    }

    public String getVersion() {
        return version;
    }

    @Override
    public String toString() {
        return "Minecraft[" + version + "]";
    }

    public static final class FakePlayer {
        private final String name;

        public FakePlayer(String name) {
            this.name = name;
        }

        public String getName() {
            return name;
        }

        @Override
        public String toString() {
            return name;
        }
    }
}
