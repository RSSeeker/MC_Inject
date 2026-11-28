# MCInject

一个**单文件**的 Minecraft Java 注入器：把内置的 DLL 注入正在运行的 Minecraft 进程，然后在**同一个终端窗口**里直接执行任意 Java 代码。

- **单文件**：只有 `MCInject.exe` 一个文件，`payload.dll` 与 `agent.jar` 都作为资源内嵌，运行时自己释放到可写目录。
- **纯终端**：启动即进入进程选择界面（方向键选择），注入后原地变成 Java 交互终端，不弹第二个窗口。
- **默认提权**：普通启动会通过 UAC 以管理员身份重启自己（远程线程注入需要权限），加 `--no-elevate` 可跳过。

注入方式和参考项目（`VapeV4.21`）一致：`CreateRemoteThread` + `LoadLibraryW` 加载载荷 DLL，DLL 通过 JNI 附加到已存在的 JavaVM，再用 `URLClassLoader` 载入 Java 载荷。

```
MCInject.exe（终端）
  ├─ 释放 payload.dll / agent.jar   →  <exe 所在目录>\.mcinject\payload\1.0.0
  ├─ OpenProcess / VirtualAllocEx / WriteProcessMemory / CreateRemoteThread(LoadLibraryW)
  └─ 直接连 127.0.0.1:<随机端口>，在同一个终端里收发命令
游戏进程
  ├─ payload.dll   JNI_GetCreatedJavaVMs → AttachCurrentThreadAsDaemon
  ├─ URLClassLoader(agent.jar) → com.mcinject.agent.Bootstrap.run(...)
  ├─ 发现游戏类加载器（Forge LaunchClassLoader / Fabric Knot）
  └─ 监听 127.0.0.1:<随机端口>（一次性随机令牌鉴权）
        ECJ 在进程内编译片段 → 自定义 ClassLoader 加载 → 立即执行
```

## 构建

依赖：

- JDK 21（编译 agent 时用 `--release 8`，产物是 Java 8 字节码）
- Visual Studio 生成工具（MSVC x64，含 `cl.exe` 与 `rc.exe`）
- `third_party\ecj-3.21.0.jar`（Eclipse 编译器，用于在游戏进程内编译片段）

```powershell
# 下载编译器（只需一次）
Invoke-WebRequest https://repo1.maven.org/maven2/org/eclipse/jdt/ecj/3.21.0/ecj-3.21.0.jar -OutFile third_party\ecj-3.21.0.jar

# 一键构建：agent.jar + payload.dll + MCInject.exe
powershell -ExecutionPolicy Bypass -File build.ps1
```

产物：

| 文件 | 说明 |
| --- | --- |
| `build\MCInject.exe` | 单文件注入器，已内嵌 `payload.dll` 与 `agent.jar`（约 3.3 MB） |
| `build\payload.dll` | 注入载荷（只依赖 `KERNEL32.dll`） |
| `build\agent.jar` | Java 载荷，内含 agent 与 ECJ |

## 使用

直接双击 `MCInject.exe`（会请求管理员权限），终端里出现进程列表：

```
 ↑↓ 选择   Enter 注入   R 刷新   M 输入 PID   A 显示全部进程
 N 注入后进入终端: 是   Q 退出
```

- `↑` / `↓` 选择，`Enter` 注入并在当前终端进入 Java 终端；`Q` / `Esc` 退出。
- `R` 刷新（每秒也会自动刷新），`A` 在“只看 Java 进程 / 全部进程”之间切换。
- `M` 直接输入任务管理器里看到的 PID —— 完全绕开进程枚举，安全软件拦枚举时也能用。
- `N` 切换注入后是否进入终端（关掉就只启动服务）。

命令行：

```
MCInject.exe                          终端界面：选进程 → 注入 → 直接在终端里执行 Java
MCInject.exe --pid 12345              直接注入指定 PID
MCInject.exe --list                   列出 Java 进程（找不到时退出码 1）
MCInject.exe --no-shell               只启动游戏内服务，不进入终端
MCInject.exe --script <文件>          注入后按脚本执行命令再退出
MCInject.exe --attach --pid 12345     不注入，直接连到已有会话
MCInject.exe --dir <目录>             指定载荷目录（配合 --attach）
MCInject.exe --no-elevate             不请求管理员权限
MCInject.exe --version / --help
```

`--list` 先走 `CreateToolhelp32Snapshot`，快照为空时用 `EnumProcesses` 兜底，输出里的“枚举到 N 个进程”用来区分“真的没开游戏”和“枚举被限制”。

注入成功后：

```
载荷目录: D:\你的路径\MCInject\.mcinject\payload\1.0.0
正在注入 PID 12345 ...
DLL 已加载，等待游戏内服务启动 ...
注入成功，游戏内服务已启动: OK 49321 HEADLESS
连接游戏内服务 127.0.0.1:49321 ...
MCInject 1.0.0 — Java 终端已连接
pid=12345  java=21.0.13  loader=net.minecraft.launchwrapper.LaunchClassLoader
输入 .help 查看命令，.exit 关闭。

mc> 1+1
=> 2
```

### Java 终端

提示符 `mc>`，直接输入 Java：

```
mc> 1+1
=> 2
mc> System.getProperty("java.version")
=> "21.0.13"
mc> Minecraft.getMinecraft().getVersion()
=> "1.21.4"
mc> mc(Minecraft.class).player
=> EntityPlayerSP['Player'/123, l='world', ...]
mc> for (int i = 0; i < 3; i++) System.out.println("tick " + i);
tick 0
tick 1
tick 2
mc> import java.util.*;
mc> new ArrayList<>(Arrays.asList(1, 2, 3)).stream().mapToInt(Integer::intValue).sum()
=> 6
```

规则：

- 以 `;` 或 `}` 结尾按**语句块**执行；否则先按**表达式**求值（自动 `return (...)`），失败再退回语句模式。
- 没有写 `return` 的语句片段会自动补 `return null;`，所以 `System.out.println(...)` 这类调用也能直接用。
- 片段在游戏进程内用 ECJ 编译成 Java 8 字节码（语言级别 Java 8，不能用 `var`、`switch` 表达式等新语法）。
- 编译类路径 = 游戏的 `java.class.path` + 各加载器的 URL + 游戏主类所在位置 + `agent.jar`，可以直接引用 Minecraft / Forge / Fabric 的类。
- 代码通过自定义 `ClassLoader` 加载，优先委托给**游戏类加载器**，其次才是 agent 自己的加载器。
- 执行期间的 `System.out` / `System.err` 会被捕获并回显。

### 点命令

| 命令 | 作用 |
| --- | --- |
| `.help` | 命令列表 |
| `.pid` | 当前进程 PID |
| `.java` | JVM 版本、java.home、内存 |
| `.loader` | 游戏类加载器链 |
| `.cp` | 编译类路径（前 40 项） |
| `.class <名字>` | 查找并描述类 |
| `.methods <类>` | 列出方法 |
| `.fields <类>` | 列出字段 |
| `.props [过滤]` | 系统属性 |
| `.threads` | 线程列表 |
| `.gc` | 触发 GC |
| `.uptime` | 注入后的运行时长 |
| `.imports` / `.reset` | 查看 / 清空已累积的 import |
| `.dir` | 载荷目录与会话文件位置 |
| `.log` | 当前日志文件路径 |
| `.exit` | 断开连接（游戏内服务继续运行） |

### 辅助方法

片段里可以直接调用 `com.mcinject.agent.ShellUtil` 的静态方法（已 `import static`）：

```java
mc()                     // net.minecraft.client.Minecraft 实例（Object）
mc(Minecraft.class)      // 带类型，可直接访问映射后的成员
player() / world()       // 当前玩家 / 世界
cls("net.minecraft.world.World")            // 用游戏加载器找类
get(obj, "fieldName") / set(obj, "fieldName", value)
call(obj, "methodName", arg1, arg2)
callStatic(Class, "methodName", ...)
newInstance(cls, args...)
type(obj) / hex(bytes) / describeClass(cls)
```

## 目录结构

```
native\
  payload.c        载荷 DLL：JNI 附加、加载 agent.jar
  injector.c       MCInject.exe：终端界面、进程枚举、资源释放、注入、终端客户端、提权
  injector.rc      把 payload.dll / agent.jar 作为 RCDATA 嵌入
  injector.manifest
src\agent\com\mcinject\
  agent\           Bootstrap、ConsoleServer、JavaShell（ECJ 编译执行）、ShellUtil、ShellSession…
  console\         ConsoleClient（可选：独立进程里的终端客户端）
test\
  FakeMc\          假 Minecraft（LaunchClassLoader + Minecraft + main.Main）
  PayloadHost\     用 System.load 模拟注入，验证整条载荷链路
  run_payload_test.ps1
  e2e-script.txt / dot-script.txt
build.ps1          一键构建
```

## 测试

```powershell
# Java 21
powershell -ExecutionPolicy Bypass -File test\run_payload_test.ps1 -Label jdk21

# Java 8
powershell -ExecutionPolicy Bypass -File test\run_payload_test.ps1 -Label jre8 `
  -JavaExe "C:\Program Files\Java\jre1.8.0_513\bin\java.exe"
```

两段测试：

1. **headless 载荷**：宿主 JVM 加载 `payload.dll`，等待 `status-<pid>.txt`，校验 `session-*.properties`，再用 `ConsoleClient --script` 执行脚本，检查 `=> 2`、系统属性、`System.out` 捕获、游戏类加载器、`Minecraft[1.21.4-fake]` 等输出。
2. **MCInject.exe 终端**：再起一个宿主，用 `MCInject.exe --attach --pid <pid> --dir <载荷目录> --script …` 在终端里跑同一套命令，断言连接提示、求值结果、输出捕获与退出码。

`status-<pid>.txt`（`OK <port>` / `OK <port> HEADLESS` / `ERR ...`）、`session-<pid>.properties`、`payload.log` 都在载荷目录里，注入失败时先看它们。

## 已验证范围

- `build.ps1` 从零构建通过（`-Clean`），产物见上表。
- `test\run_payload_test.ps1` 在 **Java 21.0.13** 与 **Java 8（1.8.0_513）** 上各跑一遍，两阶段全绿。
- 单文件验证：把 `MCInject.exe` 单独复制到空目录运行，能自行释放 `payload.dll` 与 `agent.jar`，不依赖同目录任何文件。
- 所有点命令在 `test\dot-script.txt` 中逐一执行通过。
- 当前开发沙箱禁止 `OpenProcess` 的写内存权限，并限制了 `CreateToolhelp32Snapshot` 的可见进程，因此 **远程线程注入本身、UAC 提权后的实际注入、`--list` 的枚举结果无法在这里验证**；它们需要在普通桌面环境确认。载荷链路走 `test\PayloadHost`（`System.load` + 假 Minecraft 类加载器），与真实注入后的代码路径一致。

## 说明与限制

- 只支持 **64 位 Java**；目标是 32 位时直接报错退出。
- 远程线程注入需要相应权限；被安全软件拦截时 `LoadLibraryW` 会失败，注入器会显示明确原因。
- 控制台只监听 `127.0.0.1`，并校验 32 位十六进制随机令牌（写在 `session-<pid>.properties`）。
- 只在自己拥有或已被授权的进程上使用；在任何多人服务器上使用都属于违反服务器规则的行为。
- 仓库里还保留着早期学习用的 CMake 示例（`src\injector`、`src\hook_dll`、`CMakeLists.txt`），与当前的单文件注入器无关。
