# game_debugger —— Minecraft 进程内调试工具（仅供学习 / 本地调试）

[![build](https://github.com/RSSeeker/MC_Inject/actions/workflows/build-release.yml/badge.svg)](https://github.com/RSSeeker/MC_Inject/actions/workflows/build-release.yml)

> ⚠️ **仅供学习与本地调试**。本工具能读取/修改游戏内存里的数据，
> 用在线服务器作弊违反 Minecraft EULA，可能被封号并破坏其他玩家的体验。
> 请只在本地单机或自己的测试环境使用，改动数据的后果自行承担。

## 它做什么

把 `debug_hook.dll` 注入到 Minecraft（javaw.exe）进程后：

1. DLL 附加到正在运行的 JVM；
2. 用 `defineClass` 把 Java 调试助手（`GameDebug.class`）定义进游戏类加载器；
3. 在 `127.0.0.1:27615` 开一个**仅本机可连**的 TCP 调试通道；
4. 你用 `client.exe` 发命令，DLL 转发给 `GameDebug.call()`，Java 侧用反射
   读写游戏数据，结果原样返回。

```
client.exe --命令--> 127.0.0.1:27615 --> debug_hook.dll（JNI 桥）
                                          └--> GameDebug（定义在游戏类加载器里，反射读写数据）
```

## 构建

```powershell
cd D:\vscode\MC_Inject\game_debugger
.\build.ps1
```

产物在 `build\`：`injector.exe`、`debug_hook.dll`、`client.exe`、`GameDebug.class`。

**单文件分发**：`build\gui.exe` 已经内嵌了 `debug_hook.dll` 和
`GameDebug.class`（构建时自动生成 `src/embedded_files.h` 并编入），
运行时释放到 `%TEMP%\game_debugger_runtime\` 再注入。**只要拷走 gui.exe
一个文件就能用**，不需要旁边的 DLL/class。`injector.exe`/`client.exe`/
`debug_hook.dll` 仅供开发调试使用。

**Java 8+ 兼容**：载荷 `GameDebug.class` 用 `--release 8` 编译（class
版本 52），任何 Java 8+ 的 JVM 都能加载；JNI 附加本身没有版本要求。
JDK 25+ 自动走 `ClassLoader.defineClass` 回退，老 JDK 走
`Unsafe.defineClass`，两者都已内置。

**自动构建**：GitHub Actions（`.github/workflows/build-release.yml`）
每次推送到 `main` 自动构建并上传 `gui.exe` 工件；推送 `v*` 标签时
自动发布 Release 并附带 exe。本地构建命令不变：`.\build.ps1`。

## 使用

1. 启动 Minecraft（Java 版），进入存档/世界；
2. 注入：
   ```powershell
   .\build\injector.exe --list
   .\build\injector.exe --pid <javaw.exe 的 PID>
   ```
3. 等 1~2 秒让调试通道开启，然后：
   ```powershell
   .\build\client.exe help              # 查看所有命令
   .\build\client.exe info              # 读取玩家血量/饥饿/坐标
   .\build\client.exe health 20         # 设置血量
   .\build\client.exe food 10           # 设置饥饿值
   .\build\client.exe pos 100 64 100    # 传送
   .\build\client.exe                   # 不带参数进入交互模式
   ```

## 图形界面（gui.exe）

```powershell
.\build\gui.exe
```

窗口操作：

1. 点 **刷新** 列出所有 `javaw.exe` 进程（会自动选中第一个）；
2. 点 **一键注入并连接**——自动注入 `debug_hook.dll`、等待调试通道开启；
3. 状态栏显示连接状态；连接成功后会自动跑一次 `mapping` 并显示在日志里；
4. 在“玩家数据”区直接改血量/饥饿/坐标，点对应按钮生效；
5. “静态字段”区填类名+字段名，可读取或写入任意静态字段；
6. 所有命令的返回都显示在“日志”区。

GUI 带无界面自检模式，供脚本验证（不需要弹窗）：

```powershell
.\build\gui.exe --selftest <pid>
# 结果写入 %TEMP%\game_debugger_gui_test.txt
```

## 命令

| 命令 | 说明 |
| --- | --- |
| `help` | 帮助 |
| `counter [get\|set <int>\|add <int>]` | 自测计数器：验证写入链路，不碰游戏状态 |
| `info` | 读取玩家 health / food / pos |
| `health <float>` | 设置玩家血量 |
| `food <int>` | 设置饥饿值 |
| `pos <x> <y> <z>` | 设置玩家坐标（传送） |
| `static <class> <field> [value]` | 读写任意类的静态字段 |
| `mapping` | 探测当前版本命中了哪些方法名（不同版本映射不同） |
| `mods` | 查看修改引擎状态 |
| `god on\|off` | 上帝模式：自动回满血（客户端 + 单机服务端） |
| `fly on\|off` | 飞行（创造性飞行能力） |
| `noclip on\|off` | 穿墙（noPhysics + 无重力） |
| `speed <倍数>\|off` | 移动加速（每 tick 放大水平速度） |
| `aura on [范围]\|off` | 杀戮光环：自动攻击范围内实体 |
| `instamine on\|off` | 秒挖（创造性 instabuild 能力） |
| `nofall on\|off` | 防摔（每 tick 清零 fallDistance） |
| `air on\|off` | 锁氧气（保持空气值满） |
| `foodlock on\|off` | 锁饥饿（保持 20） |
| `flyspeed <倍数>\|off` | 行走/飞行速度倍率（改 Abilities） |
| `heal [数值]` / `feed [数值]` / `xp <等级>` | 瞬发回血/喂食/经验 |
| `gamemode <0\|1\|2\|3>` | 切换游戏模式（客户端侧） |
| `entities [半径]` | 实体雷达：列出附近实体名称/距离/血量 |

这些是**修改引擎**类功能：注入后 `GameDebug` 会在游戏进程里跑一个常驻线程
（每 50ms 应用一次状态），`god/fly/noclip/speed/aura` 都是开关式，用
`mods` 查看当前状态。GUI 底部新增了「命令」输入框，可以直接输入这些命令。

## 反作弊测试视角

这些修改非常适合观察“客户端权威 vs 服务端权威”的分界线：

- **单机（整合服务端）**：`god` 会同时改客户端和服务端玩家实体，血量真正锁住；
  `fly`/`speed` 客户端预测生效，整合服务端基本不校验；
- **联机**：血量、位置、游戏模式由服务器权威决定，客户端改了会被回滚，移动异常
  可能被反作弊插件检测/踢出——`entities`、`mapping` 这类只读命令在联机下无害，
  改状态类命令就是反作弊的“攻击面”。
- 要正经测试反作弊，请在**受控的测试服务器**（装 AntiCheat 类插件）上做，不要用
  公共服务器；测试前知会服务器所有者。

## 版本兼容性（重要）

Minecraft 不同版本/映射环境（Mojang 映射、Yarn、Fabric intermediary、混淆版）
方法名不同。`GameDebug.java` 里每个访问器都准备了候选名（Mojang 名 +
常见 Fabric intermediary 名），用 `mapping` 命令可以看哪些名字在当前版本
命中。如果没命中，改 `payload/GameDebug.java` 里的候选名重新构建即可。

实测（26.1.2-Fabric，JDK 25）：类名和方法名都是 Mojang 映射名
（`Minecraft.getInstance()` 直接命中），反射链路可用。

## 无 Minecraft 的链路验证

```powershell
.\test\run_test.ps1
```

启动一个测试 JVM，注入后自动执行 `help` / `counter set 42` / `static` 命令，
验证“注入 → 附加 JVM → defineClass → TCP 通道 → 读写”整条链路。

## 日志与排错

- DLL 日志：`%TEMP%\game_debugger.log`
- `client.exe` 提示“连接失败”：还没注入成功或通道未开（等 1~2 秒），
  或端口 27615 已被占用（重复注入导致，重启游戏即可）
- `info` 报 `NullPointerException`：`Minecraft.getInstance()` 为 null，
  说明游戏客户端尚未初始化（主菜单一般也非 null；若长期为 null，
  游戏进程可能已异常，重启游戏后重新注入）
- 杀毒软件可能误报注入 DLL，代码全部开源可审计
- 多个进程同时注入会抢 27615 端口：DLL 同目录放一个 `debug_port.txt`
  （内容为端口号）可以改用其它端口（测试脚本就是这么做的）

## 目录结构

```
game_debugger/
├── CMakeLists.txt / build.ps1
├── src/
│   ├── injector.cpp      # 远程线程 DLL 注入器
│   ├── game_bridge.cpp   # 注入的 DLL：JVM 附加 + TCP 通道 + JNI 桥
│   ├── client.cpp        # 控制台客户端（命令行 / 交互模式）
│   ├── gui.cpp           # 图形界面（Win32，一键注入 + 图形化读写）
│   └── mini_jni.h        # 精简 JNI 声明
├── payload/GameDebug.java  # Java 调试助手（反射读写）
└── test/                 # 无 Minecraft 的端到端测试
```

## 声明

仅用于学习与本地实验。请遵守 Minecraft EULA、所在服务器规则和当地法律。
