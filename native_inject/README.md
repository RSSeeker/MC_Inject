# native_inject —— 原生层注入学习项目（ptrace / 远程线程 DLL）

> ⚠️ **仅供学习**进程注入、JNI 与 JVM 内部机制。**不包含任何作弊功能**
> （无透视、无自动瞄准、无飞行等），只演示“把代码送进游戏进程并让
> Java 类加载器定义一个新类”这条链路。
>
> 注入游戏进程违反 Minecraft EULA / 启动器条款，在线服务器使用可能被封号；
> 杀毒软件对注入模式大概率误报。请只在你自己的进程上实验。

## 两条原生注入链路

```
Linux（ptrace）
  injector（ptrace 挂起目标）
    └─ 目标线程执行 shellcode: dlopen("libnative_inject.so")
         └─ .so 构造函数 pthread_create 工作线程
              └─ 找到 libjvm.so -> JNI_GetCreatedJavaVMs -> AttachCurrentThread
                   └─ 读 InjectedPayload.class
                        └─ Unsafe.defineClass / ClassLoader.defineClass
                             └─ 调用 InjectedPayload.init()

Windows（远程线程 DLL 注入）
  injector.exe
    └─ VirtualAllocEx + WriteProcessMemory + CreateRemoteThread(LoadLibraryW)
         └─ hook_dll.dll 的 DllMain 创建工作线程
              └─ 找到 jvm.dll -> JNI_GetCreatedJavaVMs -> AttachCurrentThread
                   └─ 读 InjectedPayload.class
                        └─ Unsafe.defineClass / ClassLoader.defineClass
                             └─ 调用 InjectedPayload.init()
```

两端共享同一个 `shared/payload_loader.cpp`，只是“如何把原生代码送进进程”不同：
Linux 用 ptrace 让目标自己 `dlopen`，Windows 用远程线程 `LoadLibrary`。

## 目录结构

```
native_inject/
├── shared/
│   ├── mini_jni.h            # 手写精简 JNI 声明（索引已核对 JDK 21 官方头）
│   ├── payload_loader.h/cpp  # 附加 JVM + defineClass 注入 + 调用 init()
│   └── InjectedPayload.java  # Java 载荷（演示用，可自由改写）
├── linux/
│   ├── injector.cpp          # ptrace 注入器（x86_64）
│   ├── libinject.cpp         # 被 dlopen 的 .so（构造函数起线程）
│   ├── CMakeLists.txt
│   └── build.sh
├── windows/
│   ├── injector.cpp          # 远程线程 DLL 注入器
│   ├── hook_dll.cpp          # 被注入的 DLL（DllMain 起线程）
│   ├── CMakeLists.txt
│   └── build.ps1
└── test/
    ├── TestApp.java          # 无 Minecraft 也能测的测试 JVM
    └── run_test.ps1          # Windows 端到端测试
```

## defineClass 的两条路径（为什么需要回退）

老 JDK（≤ 24）里有 `sun.misc.Unsafe.defineClass`，可以直接把字节码定义到
任意类加载器。**JDK 25 起它被移除了**（实测 JDK 25 / 26 的 `Unsafe` 已无任何
`define*` 方法），所以本项目的 `DefineClass()` 按顺序尝试：

1. `sun.misc.Unsafe.defineClass(String, byte[], int, int, ClassLoader, ProtectionDomain)`
2. `ClassLoader.defineClass(String, byte[], int, int)` —— protected 方法，
   但 JNI 调用不受 Java 访问控制限制，JDK 25+ 上仍然有效。

你的 Minecraft（26.1.2-Fabric，JDK 25）会走第二条路径。

## Windows：构建与测试

```powershell
cd D:\vscode\MC_Inject\native_inject\windows
.\build.ps1
```

对真实 Minecraft：

```powershell
.\build\injector.exe --list
.\build\injector.exe --pid <javaw.exe 的 PID>
```

无 Minecraft 的端到端测试（启动测试 JVM → 注入 → 看日志和载荷标记）：

```powershell
.\test\run_test.ps1
```

结果看两处：

- 原生日志：`%TEMP%\native_inject_dll.log`
- 载荷输出：`%TEMP%\native_inject_payload.txt`（载荷写死的位置）以及游戏日志
  （`System.out` 会进 `latest.log`）

## Linux：构建与测试

```bash
cd native_inject/linux
./build.sh
```

先启动 Minecraft（或任意 Java 程序）：

```bash
# 目标 PID
pgrep -f 'KnotClient|java'
# 注入（libinject.so 要与 InjectedPayload.class 同目录）
sudo ./build/injector <pid> "$PWD/build/libnative_inject.so"
```

结果看 `/tmp/native_inject.log` 和载荷标记文件（`java.io.tmpdir` 下）。

Linux 侧注意：

- 本机未实机验证（开发机是 Windows），代码按 x86_64 + glibc 编写；
- `ptrace` 要求同一 uid 或 root；`kernel.yama.ptrace_scope` 可能阻止附加
  非子进程（可临时 `sysctl kernel.yama.ptrace_scope=0`）；
- 依赖“同一 glibc 在所有进程映射地址一致”的假设（共享库 ASLR 是全系统统一
  随机化，所以成立）；
- 注入时目标线程会短暂执行我们的 shellcode，理论上有极小的概率碰到目标
  正在持有锁的情况导致卡顿；对学习场景可接受，工程级工具一般用
  manual map / 更稳妥的注入点。

## 常见问题

- **日志说“未找到 jvm 模块”**：注入的进程不是 JVM，或位数不对。
- **Windows 注入报错 5（拒绝访问）**：游戏以管理员运行，注入器也要管理员；
  或者在你自己的终端里运行（本项目的沙箱环境会限制跨进程访问）。
- **“Unsafe.defineClass 不存在 / 失败，改用 ClassLoader.defineClass”**：
  正常现象，JDK 25+ 就是走回退路径。
- **杀毒误报**：`CreateRemoteThread + LoadLibrary` / ptrace shellcode 都是
  教科书级注入模式，被误报是意料之中。代码全部开源可审计。

## 实测记录（Windows）

本项目的 Windows 链路已在本机完成端到端验证：

- 测试 JVM：JDK 25 与 JDK 26 各注入一次，均成功
  （`Unsafe.defineClass` 缺失 → 回退 `ClassLoader.defineClass` → `init()` 执行）；
- 真实游戏：26.1.2-Fabric（JDK 25.0.4，PCL 启动），注入后载荷被定义进
  Minecraft 类加载器，标记文件输出 `Minecraft class visible: net.minecraft.client.Minecraft`。

注意：载荷的 `System.out` 输出能否出现在 `latest.log` 取决于游戏的 stdout
捕获线程状态，不保证可见；所以载荷同时会写标记文件
（`java.io.tmpdir` 下的 `native_inject_payload.txt`），以它为准。

Linux 侧（ptrace）代码已按 x86_64 + glibc 编写，但开发机是 Windows，
**未实机验证**，请在 Linux 上按上文步骤测试。

## 声明

本项目仅用于学习与本地实验。请遵守 Minecraft EULA、所在服务器规则和当地法律。
使用本项目产生的任何后果由使用者自行承担。
