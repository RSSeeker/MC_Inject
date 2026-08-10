# MC_Inject —— Minecraft 进程注入学习项目

> ⚠️ 本项目**仅供学习**进程注入、JVM 附加（JNI）等系统/安全知识。
> 它**不包含任何作弊功能**（无透视、无自动瞄准、无飞行等），只演示
> “DLL 注入 + 附加 JVM + 调用 Java 方法”这条链路本身。
>
> 注入游戏进程会违反 Minecraft EULA / 启动器条款，在线服务器使用可能被封号；
> 同时 `CreateRemoteThread + LoadLibrary` 是经典注入模式，杀毒软件大概率会误报。
> 请只在你自己启动的进程上做实验，不要用于任何在线游戏或他人机器。

## 它能做什么

1. `injector.exe` 找到 Minecraft Java 版进程（`javaw.exe`），把 `hook_dll.dll` 远程注入进去；
2. `hook_dll.dll` 在游戏进程内找到 `jvm.dll`，附加到正在运行的 JVM；
3. 通过 JNI 从外部调用游戏 JVM 里的 Java 代码：
   - 读取并打印 JVM 版本；
   - 在游戏内调用 `System.out.println(...)` 输出一行；
   - 探测 Minecraft 客户端类（`net.minecraft.class_310` / `net.minecraft.client.Minecraft`）是否存在。

## 原理

```
injector.exe
  │  OpenProcess / VirtualAllocEx / WriteProcessMemory
  │  CreateRemoteThread(LoadLibraryW)          ← 远程线程
  ▼
javaw.exe（Minecraft）
  │  LoadLibraryW("hook_dll.dll") → DllMain
  │  DllMain 启动工作线程（避免 loader lock）
  ▼
工作线程
  │  GetModuleHandle("jvm.dll")
  │  JNI_GetCreatedJavaVMs() → 拿到 JavaVM
  │  AttachCurrentThreadAsDaemon() → 拿到 JNIEnv
  ▼
通过 JNI 调用 Java 代码（System.getProperty / System.out.println / Class.forName）
```

关键点：

- **进程注入**：`CreateRemoteThread` 让目标进程自己调用 `LoadLibraryW`，从而加载我们
  的 DLL。这是最经典也最容易理解的注入方式。
- **附加 JVM**：不需要重启游戏。每个 JVM 进程都加载了 `jvm.dll`，它导出的
  `JNI_GetCreatedJavaVMs` 能拿到当前进程里已创建的 JVM，然后原生线程可以通过
  `AttachCurrentThreadAsDaemon` 变成 JVM 线程并拿到 `JNIEnv`。
- **JNI 函数表**：项目里 [mini_jni.h](src/hook_dll/mini_jni.h) 是手写的精简 JNI 声明，
  函数表索引对照 JDK 21 官方 `jni.h` 逐一核实。真实项目直接用 JDK 的 `<jni.h>` 即可。

## 项目结构

```
MC_Inject/
├── CMakeLists.txt
├── build.ps1                    # 一键构建
├── src/
│   ├── injector/main.cpp        # 注入器（远程线程 + LoadLibraryW）
│   └── hook_dll/
│       ├── dllmain.cpp          # 注入的 DLL（附加 JVM + JNI 演示）
│       └── mini_jni.h           # 精简 JNI 声明（附索引说明）
└── test/
    ├── TestApp.java             # 测试用 Java 程序
    └── run_test.ps1             # 无 Minecraft 的端到端验证脚本
```

> 还有另一个项目 [native_inject](native_inject/README.md)：Linux 用
> **ptrace 注入**（远程执行 dlopen），Windows 用**远程线程 DLL 注入**，
> 注入后通过 JNI 拿到 JVM，再用 `Unsafe.defineClass` /
> `ClassLoader.defineClass` 把 Java 载荷塞进 Minecraft 的类加载器。

> 还有一个 [game_debugger](game_debugger/README.md)：注入后开启本地
> TCP 调试通道，用控制台客户端读取/修改游戏数据（血量、饥饿、坐标、
> 任意静态字段），纯本地调试用途。

## 构建

需要：MinGW-w64 的 `g++`（64 位）+ `cmake` + `ninja`。

```powershell
cd D:\vscode\MC_Inject
.\build.ps1
```

产物在 `build\` 下：`injector.exe` 和 `hook_dll.dll`。

## 使用

### 方法一：对真实的 Minecraft（Java 版）注入

1. 用官方启动器（或 HMCL / PCL）启动 Minecraft，进入主菜单即可；
2. 查看进程：
   ```powershell
   .\build\injector.exe --list
   ```
3. 注入（推荐用 PID）：
   ```powershell
   .\build\injector.exe --pid <javaw.exe 的 PID>
   ```
   或者按进程名：
   ```powershell
   .\build\injector.exe --name javaw.exe
   ```
4. 查看结果：
   - DLL 运行日志：`%TEMP%\mc_inject_dll.log`
   - `System.out` 的输出：启动器的控制台 / `logs/latest.log`

### 方法二：不启动 Minecraft，用测试程序验证

```powershell
.\build\injector.exe --list --name java.exe   # 先看有没有 java 进程
.\test\run_test.ps1                            # 全自动：启动测试 JVM → 注入 → 打印日志
```

`run_test.ps1` 会启动一个只运行 2 分钟的 `TestApp` JVM，注入后把
`hook_dll` 的运行日志（`%TEMP%\mc_inject_dll.log`）打印出来，里面能看到
“附加 JVM → 读取版本 → 调用 System.out → 探测 Minecraft 类”的每一步。
TestApp 自己的输出则直接显示在终端里。

### 命令行参数

| 参数 | 说明 |
| --- | --- |
| `--list` | 列出目标进程（默认找 `javaw.exe`） |
| `--name <进程名>` | 指定进程名，默认 `javaw.exe` |
| `--pid <PID>` | 指定进程 PID（最精确） |
| `--dll <路径>` | 指定要注入的 DLL，默认与 `injector.exe` 同目录 |
| `--help` | 帮助 |

## 常见问题

- **注入失败：无法打开目标进程（错误 5 拒绝访问）**：游戏可能以管理员权限运行，
  请用管理员权限运行注入器；或者反过来让游戏以普通权限运行。
- **找不到 javaw.exe**：先启动 Minecraft；第三方启动器可能把进程名改成别的，
  用 `--list --name java.exe` 看看实际名字。
- **提示“32 位 / 64 位不匹配”**：注入 DLL 的位数必须与目标进程一致。本项目的
  构建产物是 64 位，只能注入 64 位进程（现代 Minecraft 都是 64 位）。
- **杀毒软件报毒/拦截**：`CreateRemoteThread + LoadLibrary` 是教科书级注入模式，
  被误报是意料之中的事。本项目代码全部开源可审计，请自行判断是否信任；
  不要尝试绕过杀软，那是另一个性质的工程。
- **日志里写“未找到 jvm.dll”**：目标进程不是 JVM（Java 进程），检查 PID 是否选对。

## 学习建议与延伸

- 想理解注入的更多变体：`SetWindowsHookEx`、APC 注入、手动映射（manual map）等；
- 想理解 JVM：读 JVM 规范的 [JNI 章节](https://docs.oracle.com/javase/specs/jni/)，以及
  `jvm.dll` 的导出符号（可用 `dumpbin /exports` 或 `objdump -p` 查看）；
- 想深入 Minecraft 内部：官方启动器下载的版本 jar 可以用
  [Vineflower](https://github.com/Vineflower/vineflower) 等反编译器打开看类名与结构。

## 声明

本项目仅用于学习与本地实验。请遵守 Minecraft EULA、所在服务器规则和当地法律。
使用本项目产生的任何后果由使用者自行承担。
