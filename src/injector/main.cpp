// injector —— Minecraft 注入器（仅供学习）
//
// 作用：把 hook_dll.dll 远程加载进 Minecraft Java 版进程（javaw.exe）。
// 原理：OpenProcess -> VirtualAllocEx -> WriteProcessMemory
//       -> CreateRemoteThread(LoadLibraryW) -> DLL 的 DllMain 被远程调用。
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

struct TargetInfo {
    DWORD pid = 0;
    std::wstring exe;
    std::wstring path;
};

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0,
                                nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr,
                        nullptr);
    return s;
}

// 控制台输出（支持中文，重定向到文件时也能工作）
void Out(const std::wstring& text) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        DWORD written = 0;
        WriteConsoleW(h, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr);
    } else {
        // 重定向 / 管道输出：显式转成 UTF-8，避免控制台代码页问题
        std::string utf8 = WideToUtf8(text);
        fwrite(utf8.data(), 1, utf8.size(), stderr);
        fflush(stderr);
    }
}

std::wstring LastErrorText(DWORD code) {
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring msg = (n > 0 && buf) ? std::wstring(buf, n) : L"未知错误";
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n')) msg.pop_back();
    return msg;
}

std::wstring QueryProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"(无法读取路径)";
    wchar_t buf[MAX_PATH]{};
    DWORD size = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(h, 0, buf, &size);
    CloseHandle(h);
    return ok ? std::wstring(buf, size) : L"(无法读取路径)";
}

std::vector<TargetInfo> FindProcesses(const std::wstring& exeName) {
    std::vector<TargetInfo> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, exeName.c_str()) == 0) {
            TargetInfo t;
            t.pid = pe.th32ProcessID;
            t.exe = pe.szExeFile;
            t.path = QueryProcessPath(t.pid);
            out.push_back(std::move(t));
        }
    }
    CloseHandle(snap);
    return out;
}

TargetInfo FindProcessByPid(DWORD pid) {
    TargetInfo t;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return t;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == pid) {
            t.pid = pe.th32ProcessID;
            t.exe = pe.szExeFile;
            t.path = QueryProcessPath(t.pid);
            break;
        }
    }
    CloseHandle(snap);
    return t;
}

bool Is32Bit(DWORD pid, bool& yes) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    BOOL wow = FALSE;
    BOOL ok = IsWow64Process(h, &wow);
    CloseHandle(h);
    if (!ok) return false;
    yes = (wow != FALSE);
    return true;
}

bool InjectDll(DWORD pid, const std::wstring& dllPath) {
    HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!process) {
        // 权限不足时退回最小权限集（足够完成注入）
        process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    }
    if (!process) {
        DWORD err = GetLastError();
        Out(L"无法打开目标进程（错误 " + std::to_wstring(err) + L": " + LastErrorText(err) +
            L"）。如果游戏以管理员身份运行，请也用管理员身份运行注入器。\n");
        return false;
    }

    // 1. 在目标进程内分配内存，用于存放 DLL 的完整路径
    SIZE_T size = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remoteMem = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        DWORD err = GetLastError();
        Out(L"VirtualAllocEx 失败（错误 " + std::to_wstring(err) + L": " + LastErrorText(err) + L"）。\n");
        CloseHandle(process);
        return false;
    }

    // 2. 把路径写进目标进程的内存
    if (!WriteProcessMemory(process, remoteMem, dllPath.c_str(), size, nullptr)) {
        DWORD err = GetLastError();
        Out(L"WriteProcessMemory 失败（错误 " + std::to_wstring(err) + L": " + LastErrorText(err) + L"）。\n");
        VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
        CloseHandle(process);
        return false;
    }

    // 3. 远程线程调用 kernel32!LoadLibraryW，返回值就是 DLL 的模块句柄
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLibraryW =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryW"));
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibraryW, remoteMem, 0, nullptr);
    if (!thread) {
        DWORD err = GetLastError();
        Out(L"CreateRemoteThread 失败（错误 " + std::to_wstring(err) + L": " + LastErrorText(err) +
            L"）。请确认目标进程与注入器都是 64 位，且权限足够。\n");
        VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
        CloseHandle(process);
        return false;
    }

    // 4. 等待远程线程结束，取出 LoadLibraryW 的返回值
    WaitForSingleObject(thread, INFINITE);
    DWORD hModule = 0;
    GetExitCodeThread(thread, &hModule);
    CloseHandle(thread);
    VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
    CloseHandle(process);

    if (!hModule) {
        Out(L"注入失败：远程 LoadLibraryW 返回 NULL（常见原因：DLL 依赖缺失、位数不匹配）。\n");
        return false;
    }
    Out(L"注入成功：hook_dll.dll 已加载进目标进程。\n");
    return true;
}

void PrintUsage(const std::wstring& exe) {
    Out(L"用法: " + exe + L" [选项]\n");
    Out(L"  --list             列出目标进程（默认查找 javaw.exe）\n");
    Out(L"  --name <进程名>    指定目标进程名（默认 javaw.exe）\n");
    Out(L"  --pid <PID>        指定目标进程 PID（推荐，最精确）\n");
    Out(L"  --dll <路径>       指定要注入的 DLL（默认与 injector.exe 同目录）\n");
    Out(L"  --help             显示帮助\n\n");
    Out(L"示例:\n");
    Out(L"  injector.exe --list\n");
    Out(L"  injector.exe --pid 12345\n");
}

}  // namespace

int main() {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    std::wstring exeName = L"javaw.exe";
    std::wstring dllPath;
    DWORD pid = 0;
    bool listOnly = false;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        auto value = [&]() -> std::wstring {
            if (i + 1 < argc) return argv[++i];
            return L"";
        };
        if (a == L"--list") {
            listOnly = true;
        } else if (a == L"--name") {
            exeName = value();
        } else if (a == L"--pid") {
            pid = static_cast<DWORD>(_wtoi(value().c_str()));
        } else if (a == L"--dll") {
            dllPath = value();
        } else if (a == L"--help" || a == L"-h" || a == L"/?") {
            PrintUsage(argv[0]);
            LocalFree(argv);
            return 0;
        } else {
            Out(L"未知参数: " + a + L"\n\n");
            PrintUsage(argv[0]);
            LocalFree(argv);
            return 2;
        }
    }
    LocalFree(argv);

    // 默认 DLL 路径 = injector.exe 同目录下的 hook_dll.dll
    if (dllPath.empty()) {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::wstring dir(self);
        size_t pos = dir.find_last_of(L'\\');
        if (pos != std::wstring::npos) dir.resize(pos + 1);
        dllPath = dir + L"hook_dll.dll";
    }
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Out(L"找不到 DLL: " + dllPath + L"\n请先运行 build.ps1 构建，或使用 --dll 指定路径。\n");
        return 1;
    }

    TargetInfo target;
    if (pid) {
        target = FindProcessByPid(pid);
        if (!target.pid) {
            Out(L"没有找到 PID=" + std::to_wstring(pid) + L" 的进程。\n");
            return 1;
        }
    } else {
        std::vector<TargetInfo> targets = FindProcesses(exeName);
        if (targets.empty()) {
            Out(L"没有找到进程 " + exeName +
                L"。请先启动 Minecraft Java 版（可先运行 injector.exe --list 看看）。\n");
            return 1;
        }
        if (listOnly) {
            for (const auto& t : targets)
                Out(L"PID " + std::to_wstring(t.pid) + L"\t" + t.exe + L"\t" + t.path + L"\n");
            return 0;
        }
        target = targets.front();
        if (targets.size() > 1)
            Out(L"提示：找到多个 " + exeName + L" 进程，默认注入第一个；建议用 --pid 指定。\n");
    }

    bool is32 = false;
    if (Is32Bit(target.pid, is32) && is32) {
        Out(L"目标进程是 32 位，而本项目编译出的 DLL 是 64 位，无法注入（位数必须一致）。\n");
        return 1;
    }

    Out(L"目标进程: PID=" + std::to_wstring(target.pid) + L"  " + target.path + L"\n");
    Out(L"注入 DLL : " + dllPath + L"\n\n");

    bool ok = InjectDll(target.pid, dllPath);
    if (ok) {
        Out(L"\nDLL 工作线程已启动。运行日志：\n");
        Out(L"  %TEMP%\\mc_inject_dll.log\n");
        Out(L"System.out 的输出会出现在游戏控制台 / 游戏日志里。\n");
    }
    return ok ? 0 : 1;
}
