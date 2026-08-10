#pragma once

#include <string>

// 在当前进程内附加到已运行的 JVM，并调用 defineClass 把 Java 载荷
// （InjectedPayload.class）注入到 Minecraft 的类加载器，然后执行其 static init()。
//
// classFileUtf8 为空时，默认读取“本模块（.so / .dll）同目录”下的
// InjectedPayload.class。
//
// 日志：
//   Windows -> %TEMP%\native_inject_dll.log
//   Linux   -> /tmp/native_inject.log
bool InjectJavaPayload(const std::string& classFileUtf8 = "");
