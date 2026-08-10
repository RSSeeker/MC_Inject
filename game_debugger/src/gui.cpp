// gui.cpp —— Minecraft 进程调试器（图形界面，仅供学习 / 本地调试）
//
// 功能：
//   1) 列出 javaw.exe 进程，一键“注入并连接”；
//   2) 图形化读取/修改玩家血量、饥饿、坐标；
//   3) 通用静态字段读写；
//   4) 日志框显示命令与返回结果；
//   5) 自带 --selftest <pid> 无界面自检模式（写 %TEMP%\game_debugger_gui_test.txt）。
//
// 后台协议与 client.exe 相同：连接 127.0.0.1:27615，发一行命令，收结果。
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "embedded_files.h"

namespace {

constexpr int kPort = 27615;

void LogText(const std::wstring& text);

HINSTANCE g_hInst = nullptr;
HWND g_hwnd = nullptr;
HFONT g_font = nullptr;

HWND g_combo = nullptr;
HWND g_status = nullptr;
HWND g_editHealth = nullptr;
HWND g_editFood = nullptr;
HWND g_editX = nullptr;
HWND g_editY = nullptr;
HWND g_editZ = nullptr;
HWND g_editCls = nullptr;
HWND g_editField = nullptr;
HWND g_editValue = nullptr;
HWND g_log = nullptr;
HWND g_editCmd = nullptr;

enum {
    IDC_PROC = 1001,
    IDC_REFRESH,
    IDC_INJECT,
    IDC_STATUS,
    IDC_HEALTH,
    IDC_SET_HEALTH,
    IDC_FOOD,
    IDC_SET_FOOD,
    IDC_X,
    IDC_Y,
    IDC_Z,
    IDC_SET_POS,
    IDC_INFO,
    IDC_CLS,
    IDC_FIELD,
    IDC_VALUE,
    IDC_GET_STATIC,
    IDC_SET_STATIC,
    IDC_LOG,
    IDC_CMD_EDIT,
    IDC_CMD_SEND,
    WUM_INJECT_DONE = WM_APP + 1,
    WUM_STATUS = WM_APP + 2,
    WUM_LOG = WM_APP + 3,
};

// ---------------- 工具函数 ----------------
std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0,
                                nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr,
                        nullptr);
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::wstring GetExeDir() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L'\\');
    if (pos != std::wstring::npos) p.erase(pos + 1);
    return p;
}

// 运行时目录：把内嵌的 debug_hook.dll / GameDebug.class 释放到这里
std::wstring GetRuntimeDir() {
    wchar_t tmp[MAX_PATH] = {};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    std::wstring dir(tmp, n);
    return dir + L"game_debugger_runtime\\";
}

bool WriteEmbeddedFile(const std::wstring& path, const unsigned char* data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, static_cast<DWORD>(size), &written, nullptr);
    CloseHandle(f);
    return ok && written == size;
}

bool EnsureRuntimeFiles() {
    std::wstring dir = GetRuntimeDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    // 旧文件可能被上个游戏进程占用，删除失败就忽略，写入会再报错
    DeleteFileW((dir + L"debug_hook.dll").c_str());
    DeleteFileW((dir + L"GameDebug.class").c_str());
    bool ok = WriteEmbeddedFile(dir + L"debug_hook.dll", embedded::gDebugHook,
                                embedded::gDebugHookSize) &&
              WriteEmbeddedFile(dir + L"GameDebug.class", embedded::gGameDebug,
                                embedded::gGameDebugSize);
    if (ok) LogText(L"[内嵌] debug_hook.dll + GameDebug.class 已释放到 " + dir + L"\r\n");
    return ok;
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

// ---------------- 进程枚举 ----------------
struct ProcInfo {
    DWORD pid = 0;
    std::wstring path;
};

std::vector<ProcInfo> FindJavaw() {
    std::vector<ProcInfo> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"javaw.exe") == 0) {
            ProcInfo info;
            info.pid = pe.th32ProcessID;
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid);
            if (h) {
                wchar_t path[MAX_PATH] = {};
                DWORD size = MAX_PATH;
                if (QueryFullProcessImageNameW(h, 0, path, &size)) info.path = path;
                CloseHandle(h);
            }
            out.push_back(std::move(info));
        }
    }
    CloseHandle(snap);
    return out;
}

// ---------------- 注入（与 injector.cpp 相同逻辑） ----------------
bool InjectDll(DWORD pid, const std::wstring& dllPath) {
    HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!process) {
        process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    }
    if (!process) return false;

    SIZE_T size = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remoteMem = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        CloseHandle(process);
        return false;
    }
    if (!WriteProcessMemory(process, remoteMem, dllPath.c_str(), size, nullptr)) {
        VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
        CloseHandle(process);
        return false;
    }
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLibraryW =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryW"));
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibraryW, remoteMem, 0, nullptr);
    if (!thread) {
        VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
        CloseHandle(process);
        return false;
    }
    WaitForSingleObject(thread, INFINITE);
    DWORD hModule = 0;
    GetExitCodeThread(thread, &hModule);
    CloseHandle(thread);
    VirtualFreeEx(process, remoteMem, 0, MEM_RELEASE);
    CloseHandle(process);
    return hModule != 0;
}

// ---------------- 与调试通道通信 ----------------
bool EnsureWsa() {
    static bool inited = false;
    if (!inited) {
        WSADATA wsa{};
        inited = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }
    return inited;
}

bool TryConnect() {
    if (!EnsureWsa()) return false;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return false;
    // 非阻塞连接，避免定时器阻塞 UI 线程导致拖动卡顿
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(kPort);
    connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    timeval tv{};
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    int sel = select(0, nullptr, &fds, nullptr, &tv);
    closesocket(s);
    return sel > 0;
}

std::string SendCommand(const std::string& cmd) {
    if (!EnsureWsa()) return "WSAStartup failed";
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return "socket failed";
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(kPort);
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return "连接失败：调试通道未开启";
    }
    send(s, cmd.data(), static_cast<int>(cmd.size()), 0);
    shutdown(s, SD_SEND);
    std::string out;
    char buf[65536];
    int n = 0;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) out.append(buf, n);
    closesocket(s);
    return out;
}

// ---------------- 界面辅助 ----------------
HWND MakeCtrl(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y,
              int w, int h, HMENU id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, id,
                             g_hInst, nullptr);
    if (c && g_font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return c;
}

void LogText(const std::wstring& text) {
    if (!g_log) return;
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    SendMessageW(g_log, WM_VSCROLL, SB_BOTTOM, 0);
    // 限制日志长度，防止无限增长
    if (len > 60000) SetWindowTextW(g_log, L"[日志已截断]\r\n");
}

void SetStatus(const std::wstring& text) {
    if (g_status) SetWindowTextW(g_status, text.c_str());
}

void LogCmd(const std::wstring& cmd, const std::string& resp) {
    LogText(L"> " + cmd + L"\r\n" + Utf8ToWide(resp) + L"\r\n\r\n");
}

std::wstring GetEditText(HWND edit) {
    int len = GetWindowTextLengthW(edit);
    std::wstring s(static_cast<size_t>(len), L'\0');
    if (len > 0) GetWindowTextW(edit, &s[0], len + 1);
    return s;
}

void RefreshProcessList() {
    SendMessageW(g_combo, CB_RESETCONTENT, 0, 0);
    auto procs = FindJavaw();
    for (const auto& p : procs) {
        std::wstring label = std::to_wstring(p.pid) + L"  " + p.path;
        int idx = static_cast<int>(SendMessageW(g_combo, CB_ADDSTRING, 0,
                                                reinterpret_cast<LPARAM>(label.c_str())));
        SendMessageW(g_combo, CB_SETITEMDATA, idx, static_cast<LPARAM>(p.pid));
    }
    if (!procs.empty()) {
        SendMessageW(g_combo, CB_SETCURSEL, 0, 0);
        SetStatus(L"找到 " + std::to_wstring(procs.size()) + L" 个 javaw.exe 进程");
    } else {
        SetStatus(L"没有找到 javaw.exe，请先启动 Minecraft");
    }
}

DWORD GetSelectedPid() {
    int sel = static_cast<int>(SendMessageW(g_combo, CB_GETCURSEL, 0, 0));
    if (sel == CB_ERR) return 0;
    return static_cast<DWORD>(SendMessageW(g_combo, CB_GETITEMDATA, sel, 0));
}

// ---------------- 注入线程（不阻塞界面） ----------------
struct InjectCtx {
    DWORD pid = 0;
};

DWORD WINAPI InjectThread(LPVOID param) {
    auto* ctx = static_cast<InjectCtx*>(param);
    std::wstring dll = GetRuntimeDir() + L"debug_hook.dll";
    bool ok = InjectDll(ctx->pid, dll);
    PostMessageW(g_hwnd, WUM_INJECT_DONE, ok ? 1 : 0, 0);
    delete ctx;
    return 0;
}

// ---------------- 自检模式 ----------------
void WriteTestResult(const std::string& text) {
    char tmp[MAX_PATH] = {};
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    std::string path = (n > 0) ? std::string(tmp, n) : ".";
    path += "game_debugger_gui_test.txt";
    FILE* f = fopen(path.c_str(), "wb");
    if (f) {
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
}

int Selftest(DWORD pid) {
    if (!EnsureRuntimeFiles()) {
        WriteTestResult("cannot extract embedded files");
        return 1;
    }
    std::wstring dll = GetRuntimeDir() + L"debug_hook.dll";
    if (!InjectDll(pid, dll)) {
        WriteTestResult("inject failed");
        return 1;
    }
    bool up = false;
    for (int i = 0; i < 24; ++i) {
        Sleep(500);
        if (TryConnect()) {
            up = true;
            break;
        }
    }
    if (!up) {
        WriteTestResult("debug channel not open");
        return 1;
    }
    std::string r1 = SendCommand("counter set 42");
    std::string r2 = SendCommand("counter get");
    std::string out = "counter set 42 -> " + r1 + "\ncounter get -> " + r2;
    WriteTestResult(out);
    return r2.find("42") != std::string::npos ? 0 : 1;
}

// ---------------- 窗口过程 ----------------
void OnInjectDone(bool ok) {
    if (ok) {
        SetStatus(L"注入完成，等待调试通道开启…");
        LogText(L"[注入成功] debug_hook.dll 已加载\r\n");
    } else {
        SetStatus(L"注入失败（权限不足？位数不匹配？）");
        LogText(L"[注入失败] 请确认目标进程是 64 位、权限足够\r\n");
    }
}

void OnCommand(int id) {
    switch (id) {
        case IDC_REFRESH:
            RefreshProcessList();
            break;
        case IDC_INJECT: {
            DWORD pid = GetSelectedPid();
            if (!pid) {
                SetStatus(L"请先选择目标进程");
                break;
            }
            if (!EnsureRuntimeFiles()) {
                SetStatus(L"释放内嵌文件失败");
                LogText(L"[错误] 无法写入 " + GetRuntimeDir() + L"\r\n");
                break;
            }
            SetStatus(L"正在注入 PID " + std::to_wstring(pid) + L" …");
            auto* ctx = new InjectCtx{pid};
            HANDLE t = CreateThread(nullptr, 0, InjectThread, ctx, 0, nullptr);
            if (t) CloseHandle(t);
            break;
        }
        case IDC_SET_HEALTH:
            LogCmd(L"health " + GetEditText(g_editHealth),
                   SendCommand("health " + WideToUtf8(GetEditText(g_editHealth))));
            break;
        case IDC_SET_FOOD:
            LogCmd(L"food " + GetEditText(g_editFood),
                   SendCommand("food " + WideToUtf8(GetEditText(g_editFood))));
            break;
        case IDC_SET_POS: {
            std::string cmd = "pos " + WideToUtf8(GetEditText(g_editX)) + " " +
                              WideToUtf8(GetEditText(g_editY)) + " " +
                              WideToUtf8(GetEditText(g_editZ));
            LogCmd(Utf8ToWide(cmd), SendCommand(cmd));
            break;
        }
        case IDC_INFO:
            LogCmd(L"info", SendCommand("info"));
            break;
        case IDC_GET_STATIC: {
            std::string cmd = "static " + WideToUtf8(GetEditText(g_editCls)) + " " +
                              WideToUtf8(GetEditText(g_editField));
            LogCmd(Utf8ToWide(cmd), SendCommand(cmd));
            break;
        }
        case IDC_SET_STATIC: {
            std::string cmd = "static " + WideToUtf8(GetEditText(g_editCls)) + " " +
                              WideToUtf8(GetEditText(g_editField)) + " " +
                              WideToUtf8(GetEditText(g_editValue));
            LogCmd(Utf8ToWide(cmd), SendCommand(cmd));
            break;
        }
        case IDC_CMD_SEND: {
            std::wstring cmd = GetEditText(g_editCmd);
            LogCmd(cmd, SendCommand(WideToUtf8(cmd)));
            break;
        }
        default:
            break;
    }
}

// 后台监控线程：轮询调试通道 + 自动 mapping，全部网络操作不碰 UI 线程
DWORD WINAPI MonitorThread(LPVOID) {
    bool connected = false;
    for (;;) {
        Sleep(1500);
        bool up = TryConnect();
        if (up == connected) continue;
        connected = up;
        PostMessageW(g_hwnd, WUM_STATUS, up ? 1 : 0, 0);
        if (up) {
            // 连接刚建立：自动跑一次 mapping（后台执行，结果回贴到日志）
            std::string mapping = SendCommand("mapping");
            auto* text = new std::wstring(L"> mapping\r\n" + Utf8ToWide(mapping) + L"\r\n\r\n");
            PostMessageW(g_hwnd, WUM_LOG, 0, reinterpret_cast<LPARAM>(text));
        }
    }
    return 0;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH, L"Microsoft YaHei UI");

            MakeCtrl(hwnd, L"STATIC", L"目标进程:", 0, 10, 10, 70, 20, nullptr);
            g_combo = MakeCtrl(hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 80, 8, 200,
                               220, reinterpret_cast<HMENU>(IDC_PROC));
            MakeCtrl(hwnd, L"BUTTON", L"刷新", BS_PUSHBUTTON, 290, 8, 60, 24,
                     reinterpret_cast<HMENU>(IDC_REFRESH));
            MakeCtrl(hwnd, L"BUTTON", L"一键注入并连接", BS_PUSHBUTTON, 355, 8, 115, 24,
                     reinterpret_cast<HMENU>(IDC_INJECT));
            g_status = MakeCtrl(hwnd, L"STATIC", L"未注入", 0, 10, 38, 460, 20, nullptr);

            // 区域标题 + 分隔线（不用 BS_GROUPBOX：其标题固定画在边框上）
            MakeCtrl(hwnd, L"STATIC", L"玩家数据", SS_LEFT, 12, 62, 80, 22, nullptr);
            MakeCtrl(hwnd, L"STATIC", L"", SS_ETCHEDHORZ, 92, 72, 376, 2, nullptr);
            MakeCtrl(hwnd, L"STATIC", L"血量", 0, 20, 84, 40, 20, nullptr);
            g_editHealth = MakeCtrl(hwnd, L"EDIT", L"20", WS_BORDER | ES_AUTOHSCROLL, 65, 82, 55,
                                    22, reinterpret_cast<HMENU>(IDC_HEALTH));
            MakeCtrl(hwnd, L"BUTTON", L"设置", BS_PUSHBUTTON, 125, 81, 55, 24,
                     reinterpret_cast<HMENU>(IDC_SET_HEALTH));
            MakeCtrl(hwnd, L"STATIC", L"饥饿", 0, 195, 84, 40, 20, nullptr);
            g_editFood = MakeCtrl(hwnd, L"EDIT", L"10", WS_BORDER | ES_AUTOHSCROLL, 240, 82, 55,
                                  22, reinterpret_cast<HMENU>(IDC_FOOD));
            MakeCtrl(hwnd, L"BUTTON", L"设置", BS_PUSHBUTTON, 300, 81, 55, 24,
                     reinterpret_cast<HMENU>(IDC_SET_FOOD));

            MakeCtrl(hwnd, L"STATIC", L"坐标 X/Y/Z", 0, 20, 116, 70, 20, nullptr);
            g_editX = MakeCtrl(hwnd, L"EDIT", L"0", WS_BORDER | ES_AUTOHSCROLL, 95, 114, 55, 22,
                               reinterpret_cast<HMENU>(IDC_X));
            g_editY = MakeCtrl(hwnd, L"EDIT", L"64", WS_BORDER | ES_AUTOHSCROLL, 155, 114, 55, 22,
                               reinterpret_cast<HMENU>(IDC_Y));
            g_editZ = MakeCtrl(hwnd, L"EDIT", L"0", WS_BORDER | ES_AUTOHSCROLL, 215, 114, 55, 22,
                               reinterpret_cast<HMENU>(IDC_Z));
            MakeCtrl(hwnd, L"BUTTON", L"传送", BS_PUSHBUTTON, 275, 113, 55, 24,
                     reinterpret_cast<HMENU>(IDC_SET_POS));
            MakeCtrl(hwnd, L"BUTTON", L"读取玩家信息", BS_PUSHBUTTON, 345, 113, 110, 24,
                     reinterpret_cast<HMENU>(IDC_INFO));

            MakeCtrl(hwnd, L"STATIC", L"静态字段（反射读写）", SS_LEFT, 12, 177, 180, 22, nullptr);
            MakeCtrl(hwnd, L"STATIC", L"", SS_ETCHEDHORZ, 200, 187, 268, 2, nullptr);
            MakeCtrl(hwnd, L"STATIC", L"类", 0, 20, 197, 30, 20, nullptr);
            g_editCls = MakeCtrl(hwnd, L"EDIT", L"net.minecraft.client.Minecraft", WS_BORDER |
                                     ES_AUTOHSCROLL, 55, 195, 180, 22,
                                 reinterpret_cast<HMENU>(IDC_CLS));
            MakeCtrl(hwnd, L"STATIC", L"字段", 0, 245, 197, 30, 20, nullptr);
            g_editField = MakeCtrl(hwnd, L"EDIT", L"instance", WS_BORDER | ES_AUTOHSCROLL, 290,
                                   195, 80, 22, reinterpret_cast<HMENU>(IDC_FIELD));
            MakeCtrl(hwnd, L"STATIC", L"值", 0, 380, 197, 30, 20, nullptr);
            g_editValue = MakeCtrl(hwnd, L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 410, 195, 50,
                                   22, reinterpret_cast<HMENU>(IDC_VALUE));
            MakeCtrl(hwnd, L"BUTTON", L"读取", BS_PUSHBUTTON, 55, 224, 60, 24,
                     reinterpret_cast<HMENU>(IDC_GET_STATIC));
            MakeCtrl(hwnd, L"BUTTON", L"写入", BS_PUSHBUTTON, 120, 224, 60, 24,
                     reinterpret_cast<HMENU>(IDC_SET_STATIC));

            MakeCtrl(hwnd, L"STATIC", L"日志", SS_LEFT, 12, 265, 60, 22, nullptr);
            MakeCtrl(hwnd, L"STATIC", L"", SS_ETCHEDHORZ, 60, 275, 408, 2, nullptr);
            g_log = MakeCtrl(hwnd, L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY |
                                 WS_VSCROLL | ES_AUTOVSCROLL, 20, 285, 440, 245,
                             reinterpret_cast<HMENU>(IDC_LOG));

            // 自由命令输入（god on / speed 2 / aura on 5 / entities ...）
            MakeCtrl(hwnd, L"STATIC", L"命令", SS_LEFT, 12, 538, 40, 20, nullptr);
            g_editCmd = MakeCtrl(hwnd, L"EDIT", L"mods", WS_BORDER | ES_AUTOHSCROLL, 55, 536, 330,
                                 22, reinterpret_cast<HMENU>(IDC_CMD_EDIT));
            MakeCtrl(hwnd, L"BUTTON", L"发送", BS_PUSHBUTTON, 390, 535, 70, 24,
                     reinterpret_cast<HMENU>(IDC_CMD_SEND));

            // 网络监控放到后台线程，避免阻塞 UI（拖动卡顿）
            HANDLE monitor = CreateThread(nullptr, 0, MonitorThread, nullptr, 0, nullptr);
            if (monitor) CloseHandle(monitor);
            RefreshProcessList();
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            SetBkColor(hdc, GetSysColor(COLOR_BTNFACE));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_COMMAND:
            if (lParam && HIWORD(wParam) == BN_CLICKED) OnCommand(LOWORD(wParam));
            return 0;
        case WUM_STATUS:
            if (wParam) {
                SetStatus(L"已连接调试通道 127.0.0.1:27615");
                LogText(L"[已连接] 调试通道可用\r\n");
            } else {
                SetStatus(L"调试通道未连接");
            }
            return 0;
        case WUM_LOG: {
            auto* text = reinterpret_cast<std::wstring*>(lParam);
            if (text) {
                LogText(*text);
                delete text;
            }
            return 0;
        }
        case WUM_INJECT_DONE:
            OnInjectDone(wParam != 0);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (g_font) DeleteObject(g_font);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int RunGui() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"GameDebuggerWnd";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Minecraft 进程调试器",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
                                    WS_VISIBLE | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 520, 660,
                                nullptr, nullptr, g_hInst, nullptr);
    if (!hwnd) return 1;

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    g_hInst = GetModuleHandleW(nullptr);
    // 声明 DPI 感知，避免窗口被系统位图拉伸导致边框/文字模糊
    SetProcessDPIAware();
    if (argc >= 3 && std::strcmp(argv[1], "--selftest") == 0) {
        return Selftest(static_cast<DWORD>(std::atoi(argv[2])));
    }
    return RunGui();
}
