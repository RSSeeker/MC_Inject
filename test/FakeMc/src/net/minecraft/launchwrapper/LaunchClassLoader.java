package net.minecraft.launchwrapper;

import java.net.URL;
import java.net.URLClassLoader;

/**
 * 仿造的 LaunchClassLoader：只为验证注入后的类加载器探测是否优先选择它。
 * 真实 Forge 1.7.10-1.12.2 的 LaunchClassLoader 也继承 URLClassLoader。
 */
public class LaunchClassLoader extends URLClassLoader {
    public LaunchClassLoader(URL[] urls, ClassLoader parent) {
        super(urls, parent);
    }

    @Override
    public String toString() {
        return "net.minecraft.launchwrapper.LaunchClassLoader (fake)";
    }
}
