/*
 * MCInject.exe - injects payload.dll into a running 64-bit Minecraft JVM and opens a Java shell.
 *
 *   MCInject.exe                     GUI process picker
 *   MCInject.exe --list              list java.exe / javaw.exe processes
 *   MCInject.exe --pid 1234          inject into the given pid
 *   MCInject.exe -nogui              console picker
 *   MCInject.exe --no-console        suppress the terminal window (service only)
 *
 * payload.dll and agent.jar are embedded as RCDATA resources and extracted to
 * <exe dir>\.mcinject\payload\1.0.0 before every injection. Nothing is written
 * outside the executable's own directory.
 */

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>
#include <wctype.h>
#include <io.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "resource.h"

#define MCINJECT_VERSION   L"1.0.0"
#define PAYLOAD_SUBDIR     L".mcinject\\payload\\1.0.0"
#define MAX_PROCS          256
#define WM_INJECT_DONE     (WM_APP + 1)

#define IDC_PROCESS_LIST   1001
#define IDC_REFRESH        1002
#define IDC_INJECT         1003
#define IDC_CLOSE          1004
#define IDC_NO_CONSOLE     1005
#define IDC_PID_EDIT       1006
#define IDC_PID_INJECT     1007
#define IDC_PID_LABEL      1008
#define IDC_SHOW_ALL       1009
#define TIMER_REFRESH      1

static BOOL g_cli;
static int  g_seen_processes;

/* 注入成功后由 do_inject 记录，供同一终端里的交互终端使用 */
static WCHAR g_payload_dir[MAX_PATH];
static int   g_session_port;
static char  g_session_token[128];
static void  remember_session(DWORD pid);

/* ------------------------------------------------------------------ output */

static void out(const WCHAR *format, ...)
{
    WCHAR text[4096];
    char utf8[16384];
    va_list ap;
    int count;

    if (!g_cli) {
        return;
    }
    va_start(ap, format);
    _vsnwprintf_s(text, 4096, _TRUNCATE, format, ap);
    va_end(ap);

    count = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, (int)sizeof(utf8) - 1, NULL, NULL);
    if (count > 1) {
        fwrite(utf8, 1, (size_t)(count - 1), stdout);
    }
    fflush(stdout);
}

static void win_error(WCHAR *target, size_t capacity, const WCHAR *what, DWORD code)
{
    WCHAR *message = NULL;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                  FORMAT_MESSAGE_IGNORE_INSERTS;

    FormatMessageW(flags, NULL, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   (LPWSTR)&message, 0, NULL);
    if (message != NULL) {
        size_t length = wcslen(message);
        while (length > 0) {
            WCHAR c = message[length - 1];
            if (c != L'\r' && c != L'\n' && c != L' ' && c != L'.') {
                break;
            }
            message[--length] = L'\0';
        }
        _snwprintf_s(target, capacity, _TRUNCATE, L"%s 失败: %s (错误 %lu)", what, message,
                     (unsigned long)code);
        LocalFree(message);
    } else {
        _snwprintf_s(target, capacity, _TRUNCATE, L"%s 失败 (错误 %lu)", what, (unsigned long)code);
    }
}

static void win_error_path(WCHAR *target, size_t capacity, const WCHAR *what,
                           const WCHAR *path, DWORD code)
{
    WCHAR *message = NULL;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                  FORMAT_MESSAGE_IGNORE_INSERTS;
    WCHAR reason[512];

    reason[0] = L'\0';
    FormatMessageW(flags, NULL, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   (LPWSTR)&message, 0, NULL);
    if (message != NULL) {
        size_t length = wcslen(message);
        while (length > 0) {
            WCHAR c = message[length - 1];
            if (c != L'\r' && c != L'\n' && c != L' ' && c != L'.') {
                break;
            }
            message[--length] = L'\0';
        }
        _snwprintf_s(reason, 512, _TRUNCATE, L"%s", message);
        LocalFree(message);
    }
    _snwprintf_s(target, capacity, _TRUNCATE, L"%s 失败: %s [%s] (错误 %lu)", what, path, reason,
                 (unsigned long)code);
}

/* ------------------------------------------------------------------ files */

typedef struct {
    WCHAR dir[MAX_PATH];
    WCHAR dll[MAX_PATH];
    WCHAR jar[MAX_PATH];
} PAYLOAD;

static void trim_trailing_separator(WCHAR *path)
{
    size_t length = wcslen(path);

    while (length > 3 && (path[length - 1] == L'\\' || path[length - 1] == L'/')) {
        path[--length] = L'\0';
    }
}

static BOOL ensure_directory(const WCHAR *path)
{
    WCHAR temp[MAX_PATH];
    WCHAR *cursor;

    if (wcslen(path) >= MAX_PATH) {
        return FALSE;
    }
    lstrcpynW(temp, path, MAX_PATH);
    trim_trailing_separator(temp);
    for (cursor = temp + 3; *cursor != L'\0'; ++cursor) {
        if (*cursor == L'\\') {
            *cursor = L'\0';
            CreateDirectoryW(temp, NULL);
            *cursor = L'\\';
        }
    }
    if (CreateDirectoryW(temp, NULL)) {
        return TRUE;
    }
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

static BOOL dir_writable(const WCHAR *dir)
{
    WCHAR probe[MAX_PATH];
    HANDLE file;

    _snwprintf_s(probe, MAX_PATH, _TRUNCATE, L"%s\\.writetest", dir);
    file = CreateFileW(probe, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    CloseHandle(file);
    return TRUE;
}

/* <exe dir>\.mcinject\payload\1.0.0 —— 唯一的载荷目录，不写用户目录 */
static BOOL payload_dir_self(PAYLOAD *payload, WCHAR *error, size_t capacity)
{
    WCHAR exe[MAX_PATH];
    WCHAR *slash;
    DWORD length = GetModuleFileNameW(NULL, exe, MAX_PATH);

    if (length == 0 || length >= MAX_PATH) {
        _snwprintf_s(error, capacity, _TRUNCATE, L"无法确定程序所在目录");
        return FALSE;
    }
    slash = wcsrchr(exe, L'\\');
    if (slash != NULL) {
        *slash = L'\0';
    }
    _snwprintf_s(payload->dir, MAX_PATH, _TRUNCATE, L"%s\\%s", exe, PAYLOAD_SUBDIR);
    if (ensure_directory(payload->dir) && dir_writable(payload->dir)) {
        return TRUE;
    }
    win_error_path(error, capacity, L"创建载荷目录", payload->dir, GetLastError());
    return FALSE;
}

static BOOL session_file_exists(const WCHAR *dir, DWORD pid)
{
    WCHAR path[MAX_PATH];

    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\session-%lu.properties", dir,
                 (unsigned long)pid);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

/* --attach 用：只找已有的会话文件，不写入、不解包 */
static BOOL find_payload_dir(DWORD pid, PAYLOAD *payload)
{
    WCHAR ignored[512];

    if (!payload_dir_self(payload, ignored, 512)) {
        return FALSE;
    }
    return session_file_exists(payload->dir, pid);
}

static BOOL file_matches(const WCHAR *path, const BYTE *data, DWORD size)
{
    HANDLE file;
    LARGE_INTEGER length;
    DWORD total = 0;
    BOOL same = TRUE;
    BYTE buffer[8192];

    file = CreateFileW(path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!GetFileSizeEx(file, &length) || length.QuadPart != (LONGLONG)size) {
        CloseHandle(file);
        return FALSE;
    }
    while (same && total < size) {
        DWORD want = size - total;
        DWORD got = 0;
        if (want > sizeof(buffer)) {
            want = (DWORD)sizeof(buffer);
        }
        if (!ReadFile(file, buffer, want, &got, NULL) || got == 0) {
            same = FALSE;
            break;
        }
        if (memcmp(buffer, data + total, got) != 0) {
            same = FALSE;
        }
        total += got;
    }
    if (same && total != size) {
        same = FALSE;
    }
    CloseHandle(file);
    return same;
}

static BOOL extract_resource(int id, const WCHAR *target, WCHAR *error, size_t capacity)
{
    HRSRC resource;
    DWORD size;
    const BYTE *data;
    WCHAR temp[MAX_PATH];
    HANDLE file;
    DWORD written = 0;
    BOOL ok;

    resource = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (resource == NULL) {
        _snwprintf_s(error, capacity, _TRUNCATE, L"安装包缺少内嵌资源 %d", id);
        return FALSE;
    }
    size = SizeofResource(NULL, resource);
    data = (const BYTE *)LockResource(LoadResource(NULL, resource));
    if (data == NULL || size == 0) {
        _snwprintf_s(error, capacity, _TRUNCATE, L"内嵌资源 %d 无法读取", id);
        return FALSE;
    }
    if (file_matches(target, data, size)) {
        return TRUE;
    }

    _snwprintf_s(temp, MAX_PATH, _TRUNCATE, L"%s.new", target);
    file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        win_error(error, capacity, L"创建临时文件", GetLastError());
        return FALSE;
    }
    ok = WriteFile(file, data, size, &written, NULL) && written == size;
    FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
        _snwprintf_s(error, capacity, _TRUNCATE, L"写入 %s 失败", temp);
        DeleteFileW(temp);
        return FALSE;
    }
    if (!MoveFileExW(temp, target, MOVEFILE_REPLACE_EXISTING)) {
        DWORD code = GetLastError();
        if (file_matches(target, data, size)) {
            DeleteFileW(temp);
            return TRUE;
        }
        win_error(error, capacity, L"替换文件", code);
        DeleteFileW(temp);
        return FALSE;
    }
    return TRUE;
}

static BOOL prepare_payload(PAYLOAD *payload, WCHAR *error, size_t capacity)
{
    if (!payload_dir_self(payload, error, capacity)) {
        return FALSE;
    }
    _snwprintf_s(payload->dll, MAX_PATH, _TRUNCATE, L"%s\\payload.dll", payload->dir);
    _snwprintf_s(payload->jar, MAX_PATH, _TRUNCATE, L"%s\\agent.jar", payload->dir);
    if (!extract_resource(IDR_PAYLOAD_DLL, payload->dll, error, capacity)) {
        return FALSE;
    }
    if (!extract_resource(IDR_AGENT_JAR, payload->jar, error, capacity)) {
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ processes */

typedef struct {
    DWORD pid;
    WCHAR exe[MAX_PATH];
    WCHAR title[256];
    BOOL x86;
} PROCESS_ENTRY;

typedef struct {
    DWORD pid;
    WCHAR *title;
    size_t capacity;
} TITLE_QUERY;

static BOOL CALLBACK title_callback(HWND window, LPARAM parameter)
{
    TITLE_QUERY *query = (TITLE_QUERY *)parameter;
    DWORD pid = 0;

    GetWindowThreadProcessId(window, &pid);
    if (pid != query->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) != NULL) {
        return TRUE;
    }
    if (GetWindowTextW(window, query->title, (int)query->capacity) > 0) {
        return FALSE;
    }
    return TRUE;
}

static void find_title(DWORD pid, WCHAR *title, size_t capacity)
{
    TITLE_QUERY query;
    query.pid = pid;
    query.title = title;
    query.capacity = capacity;
    title[0] = L'\0';
    EnumWindows(title_callback, (LPARAM)&query);
}

/* java.exe / javaw.exe，以及被启动器改过名字的 java 系可执行文件（javaw2.exe、java17.exe ...） */
static BOOL is_java_name(const WCHAR *name)
{
    const WCHAR *cursor;

    if (_wcsicmp(name, L"java.exe") == 0 || _wcsicmp(name, L"javaw.exe") == 0) {
        return TRUE;
    }
    for (cursor = name; *cursor != L'\0'; ++cursor) {
        if (towlower(*cursor) == L'j' && _wcsnicmp(cursor, L"java", 4) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

/* 用 QueryFullProcessImageNameW 取可执行文件名 */
static BOOL pid_image_name(DWORD pid, WCHAR *exe, size_t capacity)
{
    WCHAR path[1024];
    DWORD size = (DWORD)(sizeof(path) / sizeof(path[0]));
    WCHAR *base;
    HANDLE process;

    path[0] = L'\0';
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == NULL) {
        return FALSE;
    }
    if (!QueryFullProcessImageNameW(process, 0, path, &size)) {
        CloseHandle(process);
        return FALSE;
    }
    CloseHandle(process);
    base = wcsrchr(path, L'\\');
    base = (base != NULL) ? base + 1 : path;
    if (base[0] == L'\0') {
        return FALSE;
    }
    lstrcpynW(exe, base, (int)capacity);
    return TRUE;
}

static void describe_entry(PROCESS_ENTRY *item, DWORD pid, const WCHAR *exe)
{
    HANDLE process;

    memset(item, 0, sizeof(*item));
    item->pid = pid;
    lstrcpynW(item->exe, exe, MAX_PATH);
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process != NULL) {
        BOOL wow = FALSE;
        if (IsWow64Process(process, &wow)) {
            item->x86 = wow;
        }
        CloseHandle(process);
    }
    find_title(pid, item->title, 256);
}

/*
 * Toolhelp 的进程快照在受限环境里可能只返回很少的进程，甚至一条都读不到。
 * 这时用 psapi!EnumProcesses 再试一次，两条路径都拿不到再放弃。
 */
static int enum_java_psapi(PROCESS_ENTRY *list, int maximum, BOOL java_only)
{
    DWORD pids[2048];
    DWORD needed = 0;
    DWORD count = 0;
    int found = 0;
    DWORD i;

    if (!EnumProcesses(pids, sizeof(pids), &needed)) {
        return 0;
    }
    count = needed / sizeof(DWORD);
    if (count > (DWORD)(sizeof(pids) / sizeof(pids[0]))) {
        count = (DWORD)(sizeof(pids) / sizeof(pids[0]));
    }
    for (i = 0; i < count && found < maximum; ++i) {
        WCHAR exe[MAX_PATH];
        if (pids[i] == 0 || pids[i] == GetCurrentProcessId()) {
            continue;
        }
        if (!pid_image_name(pids[i], exe, MAX_PATH)) {
            continue;
        }
        if (java_only && !is_java_name(exe)) {
            continue;
        }
        describe_entry(&list[found], pids[i], exe);
        ++found;
    }
    return found;
}

static int enum_processes(PROCESS_ENTRY *list, int maximum, BOOL java_only)
{
    HANDLE snapshot;
    PROCESSENTRY32W entry;
    int count = 0;
    int seen = 0;

    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        memset(&entry, 0, sizeof(entry));
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry)) {
            do {
                ++seen;
                if (count >= maximum) {
                    break;
                }
                if (entry.th32ProcessID == 0 || entry.th32ProcessID == GetCurrentProcessId()) {
                    continue;
                }
                if (java_only && !is_java_name(entry.szExeFile)) {
                    continue;
                }
                describe_entry(&list[count], entry.th32ProcessID, entry.szExeFile);
                ++count;
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }

    if (count == 0) {
        count = enum_java_psapi(list, maximum, java_only);
    }
    g_seen_processes = seen;
    return count;
}

static int enum_java(PROCESS_ENTRY *list, int maximum)
{
    return enum_processes(list, maximum, TRUE);
}

/* ------------------------------------------------------------------ injection */

static BOOL inject_dll(DWORD pid, const WCHAR *dll, WCHAR *error, size_t capacity)
{
    HANDLE process;
    BOOL ok = FALSE;
    SIZE_T bytes;
    void *remote = NULL;
    FARPROC load_library;
    HANDLE thread = NULL;
    DWORD exit_code = 0;
    DWORD wait_result;

    process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                          PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                          FALSE, pid);
    if (process == NULL) {
        win_error(error, capacity, L"打开目标进程（可尝试以管理员身份运行）", GetLastError());
        return FALSE;
    }

    {
        BOOL wow = FALSE;
        if (IsWow64Process(process, &wow) && wow) {
            _snwprintf_s(error, capacity, _TRUNCATE, L"目标进程是 32 位 Java，本工具只支持 64 位 Java");
            CloseHandle(process);
            return FALSE;
        }
    }

    bytes = (wcslen(dll) + 1) * sizeof(WCHAR);
    remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == NULL) {
        win_error(error, capacity, L"在目标进程中分配内存", GetLastError());
        CloseHandle(process);
        return FALSE;
    }
    if (!WriteProcessMemory(process, remote, dll, bytes, NULL)) {
        win_error(error, capacity, L"写入目标进程内存", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return FALSE;
    }

    load_library = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    if (load_library == NULL) {
        _snwprintf_s(error, capacity, _TRUNCATE, L"找不到 LoadLibraryW");
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return FALSE;
    }

    thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)load_library, remote,
                                0, NULL);
    if (thread == NULL) {
        win_error(error, capacity, L"创建远程线程", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return FALSE;
    }

    wait_result = WaitForSingleObject(thread, 30000);
    if (wait_result == WAIT_OBJECT_0) {
        GetExitCodeThread(thread, &exit_code);
        ok = exit_code != 0;
        if (!ok) {
            _snwprintf_s(error, capacity, _TRUNCATE,
                         L"LoadLibraryW 在目标进程中返回失败（位数不匹配，或 DLL 被安全软件拦截）");
        }
    } else {
        _snwprintf_s(error, capacity, _TRUNCATE, L"远程线程在 30 秒内没有结束");
    }

    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);
    return ok;
}

static void status_file_path(const WCHAR *dir, DWORD pid, WCHAR *target, size_t capacity)
{
    _snwprintf_s(target, capacity, _TRUNCATE, L"%s\\status-%lu.txt", dir, (unsigned long)pid);
}

static BOOL read_status(const WCHAR *dir, DWORD pid, WCHAR *text, size_t capacity)
{
    WCHAR path[MAX_PATH];
    HANDLE file;
    char buffer[4096];
    DWORD got = 0;
    int converted;

    text[0] = L'\0';
    status_file_path(dir, pid, path, MAX_PATH);
    file = CreateFileW(path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!ReadFile(file, buffer, (DWORD)sizeof(buffer) - 1, &got, NULL)) {
        got = 0;
    }
    CloseHandle(file);
    buffer[got] = '\0';
    converted = MultiByteToWideChar(CP_UTF8, 0, buffer, -1, text, (int)capacity);
    if (converted <= 0) {
        text[0] = L'\0';
        return FALSE;
    }
    {
        size_t length = wcslen(text);
        while (length > 0 && iswspace(text[length - 1])) {
            text[--length] = L'\0';
        }
    }
    return text[0] != L'\0';
}

static int do_inject(DWORD pid, BOOL no_console, WCHAR *message, size_t capacity)
{
    PAYLOAD payload;
    WCHAR error[512];
    WCHAR status_path[MAX_PATH];
    WCHAR flag[MAX_PATH];
    WCHAR status[2048];
    HANDLE file;
    int attempt;
    BOOL flag_written = FALSE;

    message[0] = L'\0';
    status[0] = L'\0';

    if (!prepare_payload(&payload, error, 512)) {
        _snwprintf_s(message, capacity, _TRUNCATE, L"%s", error);
        return 1;
    }
    out(L"载荷目录: %s\n", payload.dir);

    status_file_path(payload.dir, pid, status_path, MAX_PATH);
    DeleteFileW(status_path);

    if (no_console) {
        _snwprintf_s(flag, MAX_PATH, _TRUNCATE, L"%s\\no-console-%lu.flag", payload.dir,
                     (unsigned long)pid);
        file = CreateFileW(flag, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
            flag_written = TRUE;
        }
    }

    out(L"正在注入 PID %lu ...\n", (unsigned long)pid);
    if (!inject_dll(pid, payload.dll, error, 512)) {
        _snwprintf_s(message, capacity, _TRUNCATE, L"%s", error);
        if (flag_written) {
            DeleteFileW(flag);
        }
        return 2;
    }
    out(L"DLL 已加载，等待游戏内服务启动 ...\n");

    for (attempt = 0; attempt < 125; ++attempt) {
        if (read_status(payload.dir, pid, status, 2048)) {
            break;
        }
        Sleep(200);
    }
    if (status[0] == L'\0') {
        _snwprintf_s(message, capacity, _TRUNCATE,
                     L"注入完成，但没有收到状态文件。请查看 %s\\payload.log（以及同级 logs 目录）",
                     payload.dir);
        if (flag_written) {
            DeleteFileW(flag);
        }
        return 3;
    }
    if (wcsncmp(status, L"OK ", 3) == 0) {
        if (wcsstr(status, L"HEADLESS") != NULL) {
            _snwprintf_s(message, capacity, _TRUNCATE, L"注入成功，游戏内服务已启动: %s", status);
        } else {
            _snwprintf_s(message, capacity, _TRUNCATE, L"注入成功，游戏内终端已打开: %s", status);
        }
        wcscpy_s(g_payload_dir, MAX_PATH, payload.dir);
        remember_session(pid);
        return 0;
    }
    _snwprintf_s(message, capacity, _TRUNCATE, L"注入失败: %s", status);
    if (flag_written) {
        DeleteFileW(flag);
    }
    return 4;
}

/* ------------------------------------------------------------------ listing */

static int print_processes(PROCESS_ENTRY *list, int maximum)
{
    int count = enum_java(list, maximum);
    int i;

    if (count == 0) {
        if (g_seen_processes > 0) {
            out(L"没有找到正在运行的 java.exe / javaw.exe 进程（枚举到 %d 个进程）。\n",
                g_seen_processes);
        } else {
            out(L"没有找到正在运行的 java.exe / javaw.exe 进程（进程枚举被限制）。\n");
        }
        out(L"可以直接用 --pid <PID> 指定目标进程。\n");
        return 0;
    }
    out(L"  #   PID     位数  进程          窗口标题\n");
    out(L"--------------------------------------------------------------\n");
    for (i = 0; i < count; ++i) {
        out(L"%3d  %-7lu %-5s %-13s %s\n", i + 1, (unsigned long)list[i].pid,
            list[i].x86 ? L"32 位" : L"64 位", list[i].exe,
            list[i].title[0] != L'\0' ? list[i].title : L"-");
    }
    return count;
}

/* ------------------------------------------------------------------ terminal ui */

static BOOL g_vt;

static BOOL handle_is_console(HANDLE handle)
{
    DWORD mode = 0;

    return handle != INVALID_HANDLE_VALUE && handle != NULL && GetConsoleMode(handle, &mode) != 0;
}

static BOOL stdin_is_console(void)
{
    return handle_is_console((HANDLE)_get_osfhandle(_fileno(stdin)));
}

static BOOL stdout_is_console(void)
{
    return handle_is_console((HANDLE)_get_osfhandle(_fileno(stdout)));
}

static void enable_vt(void)
{
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;

    if (handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode)) {
        g_vt = SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
    }
}

static void term_clear(void)
{
    if (g_vt) {
        fputs("\x1b[2J\x1b[H", stdout);
        fflush(stdout);
    }
}

static void term_home(void)
{
    if (g_vt) {
        fputs("\x1b[H", stdout);
    }
}

static void term_cursor(BOOL visible)
{
    if (g_vt) {
        fputs(visible ? "\x1b[?25h" : "\x1b[?25l", stdout);
        fflush(stdout);
    }
}

static int term_rows(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);

    if (handle != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(handle, &info)) {
        return info.srWindow.Bottom - info.srWindow.Top + 1;
    }
    return 25;
}

static void print_utf8(const WCHAR *text)
{
    char buffer[4096];
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, buffer, (int)sizeof(buffer), NULL, NULL);

    if (size > 0) {
        fputs(buffer, stdout);
    }
}

typedef struct {
    PROCESS_ENTRY items[MAX_PROCS];
    int count;
    int cursor;
    int top;
    BOOL show_all;
    BOOL no_shell;
    WCHAR status[256];
} PICKER;

static void picker_refresh(PICKER *state, DWORD keep)
{
    int i;
    int index = -1;

    state->count = enum_processes(state->items, MAX_PROCS, !state->show_all);
    if (keep != 0) {
        for (i = 0; i < state->count; ++i) {
            if (state->items[i].pid == keep) {
                index = i;
                break;
            }
        }
    }
    if (index >= 0) {
        state->cursor = index;
    }
    if (state->cursor >= state->count) {
        state->cursor = state->count > 0 ? state->count - 1 : 0;
    }
    if (state->cursor < 0) {
        state->cursor = 0;
    }
}

static void picker_draw(PICKER *state)
{
    int rows = term_rows();
    int visible = rows - 9;
    int i;
    char exe[128];
    char title[200];

    if (visible < 5) {
        visible = 5;
    }
    if (state->cursor < state->top) {
        state->top = state->cursor;
    }
    if (state->cursor >= state->top + visible) {
        state->top = state->cursor - visible + 1;
    }

    term_home();
    printf(" MCInject 1.0.0 - 选择要注入的进程%s\n", state->show_all ? "（全部进程）" : "");
    printf(" 共 %d 个%s进程", state->count, state->show_all ? "" : " Java ");
    if (state->count == 0 && g_seen_processes > 0) {
        printf("（系统里共有 %d 个进程）", g_seen_processes);
    }
    printf("\n ------------------------------------------------------------------\n");

    for (i = 0; i < visible; ++i) {
        int index = state->top + i;
        if (index >= state->count) {
            printf("\n");
            continue;
        }
        WideCharToMultiByte(CP_UTF8, 0, state->items[index].exe, -1, exe, (int)sizeof(exe), NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, state->items[index].title, -1, title, (int)sizeof(title), NULL,
                            NULL);
        if (title[0] == '\0') {
            lstrcpyA(title, "-");
        }
        printf("%s%2d  %-14s %6lu  %s  %s\n", index == state->cursor ? " > " : "   ", index + 1,
               exe, (unsigned long)state->items[index].pid,
               state->items[index].x86 ? "32位" : "64位", title);
    }

    printf(" ------------------------------------------------------------------\n");
    printf(" ↑↓ 选择   Enter 注入   R 刷新   M 输入 PID   A %s\n",
           state->show_all ? "只看 Java 进程" : "显示全部进程");
    printf(" N 注入后进入终端: %s   Q 退出\n", state->no_shell ? "否" : "是");
    if (state->status[0] != L'\0') {
        printf(" ");
        print_utf8(state->status);
        printf("\n");
    }
    fflush(stdout);
}

static BOOL read_key_timeout(DWORD timeout, WORD *key)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    INPUT_RECORD record;
    DWORD got = 0;

    if (WaitForSingleObject(input, timeout) != WAIT_OBJECT_0) {
        return FALSE;
    }
    for (;;) {
        if (!ReadConsoleInputW(input, &record, 1, &got) || got == 0) {
            return FALSE;
        }
        if (record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown) {
            *key = record.Event.KeyEvent.wVirtualKeyCode;
            return TRUE;
        }
    }
}

static DWORD prompt_pid(void)
{
    WCHAR buffer[16];
    int length = 0;
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);

    printf("\n  输入 PID（回车确认，Esc 取消）: ");
    fflush(stdout);
    for (;;) {
        INPUT_RECORD record;
        DWORD got = 0;
        WORD key;
        WCHAR character;

        if (!ReadConsoleInputW(input, &record, 1, &got) || got == 0) {
            return 0;
        }
        if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown) {
            continue;
        }
        key = record.Event.KeyEvent.wVirtualKeyCode;
        character = record.Event.KeyEvent.uChar.UnicodeChar;
        if (key == VK_ESCAPE) {
            printf("\n");
            return 0;
        }
        if (key == VK_RETURN) {
            printf("\n");
            break;
        }
        if (key == VK_BACK) {
            if (length > 0) {
                --length;
                fputs("\b \b", stdout);
                fflush(stdout);
            }
            continue;
        }
        if (character >= L'0' && character <= L'9' && length < 9) {
            buffer[length++] = character;
            putchar((int)character);
            fflush(stdout);
        }
    }
    buffer[length] = L'\0';
    return (DWORD)_wtoi(buffer);
}

/* TRUE 表示选好了；FALSE 表示用户退出 */
static BOOL pick_process(DWORD *pid, BOOL *no_shell)
{
    PICKER state;
    WORD key;

    memset(&state, 0, sizeof(state));
    term_clear();
    term_cursor(FALSE);
    picker_refresh(&state, 0);
    picker_draw(&state);

    for (;;) {
        if (!read_key_timeout(1000, &key)) {
            picker_refresh(&state, state.count > 0 ? state.items[state.cursor].pid : 0);
            picker_draw(&state);
            continue;
        }
        switch (key) {
        case VK_UP:
            if (state.cursor > 0) {
                --state.cursor;
            }
            break;
        case VK_DOWN:
            if (state.cursor + 1 < state.count) {
                ++state.cursor;
            }
            break;
        case VK_HOME:
            state.cursor = 0;
            break;
        case VK_END:
            state.cursor = state.count > 0 ? state.count - 1 : 0;
            break;
        case VK_PRIOR:
            state.cursor -= term_rows() - 9;
            if (state.cursor < 0) {
                state.cursor = 0;
            }
            break;
        case VK_NEXT:
            state.cursor += term_rows() - 9;
            if (state.cursor >= state.count) {
                state.cursor = state.count > 0 ? state.count - 1 : 0;
            }
            break;
        case 'R':
            picker_refresh(&state, state.count > 0 ? state.items[state.cursor].pid : 0);
            break;
        case 'A':
            state.show_all = !state.show_all;
            picker_refresh(&state, 0);
            break;
        case 'N':
            state.no_shell = !state.no_shell;
            break;
        case 'M': {
            DWORD manual = prompt_pid();
            if (manual != 0) {
                *pid = manual;
                *no_shell = state.no_shell;
                term_cursor(TRUE);
                term_clear();
                return TRUE;
            }
            break;
        }
        case VK_RETURN:
            if (state.count == 0) {
                lstrcpynW(state.status, L"列表是空的：按 M 直接输入 PID，或先启动游戏再按 R 刷新。", 256);
                break;
            }
            *pid = state.items[state.cursor].pid;
            *no_shell = state.no_shell;
            term_cursor(TRUE);
            term_clear();
            return TRUE;
        case 'Q':
        case VK_ESCAPE:
            term_cursor(TRUE);
            term_clear();
            return FALSE;
        default:
            break;
        }
        picker_draw(&state);
    }
}

/* ------------------------------------------------------------------ shell client */

static BOOL send_all(SOCKET socket_handle, const char *data, int length)
{
    while (length > 0) {
        int sent = send(socket_handle, data, length, 0);
        if (sent <= 0) {
            return FALSE;
        }
        data += sent;
        length -= sent;
    }
    return TRUE;
}

static BOOL send_text(SOCKET socket_handle, const char *utf8)
{
    int length = (int)strlen(utf8);
    unsigned char header[4];

    header[0] = (unsigned char)((length >> 24) & 0xFF);
    header[1] = (unsigned char)((length >> 16) & 0xFF);
    header[2] = (unsigned char)((length >> 8) & 0xFF);
    header[3] = (unsigned char)(length & 0xFF);
    return send_all(socket_handle, (const char *)header, 4) && send_all(socket_handle, utf8, length);
}

static BOOL recv_all(SOCKET socket_handle, char *data, int length)
{
    while (length > 0) {
        int got = recv(socket_handle, data, length, 0);
        if (got <= 0) {
            return FALSE;
        }
        data += got;
        length -= got;
    }
    return TRUE;
}

/* 返回文本长度，-1 表示连接结束 */
static int recv_frame(SOCKET socket_handle, int *code, char *buffer, int capacity)
{
    unsigned char header[5];
    int length;

    if (!recv_all(socket_handle, (char *)header, 5)) {
        return -1;
    }
    *code = header[0];
    length = ((int)header[1] << 24) | ((int)header[2] << 16) | ((int)header[3] << 8) | header[4];
    if (length < 0 || length >= capacity) {
        return -1;
    }
    if (!recv_all(socket_handle, buffer, length)) {
        return -1;
    }
    buffer[length] = '\0';
    return length;
}

static SOCKET shell_connect(int port)
{
    int attempt;

    for (attempt = 0; attempt < 40; ++attempt) {
        SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in address;

        if (socket_handle == INVALID_SOCKET) {
            return INVALID_SOCKET;
        }
        memset(&address, 0, sizeof(address));
        address.sin_family = AF_INET;
        address.sin_port = htons((unsigned short)port);
        InetPtonA(AF_INET, "127.0.0.1", &address.sin_addr);
        if (connect(socket_handle, (struct sockaddr *)&address, sizeof(address)) == 0) {
            return socket_handle;
        }
        closesocket(socket_handle);
        Sleep(100);
    }
    return INVALID_SOCKET;
}

static void remember_session(DWORD pid)
{
    WCHAR path[MAX_PATH];
    char buffer[4096];
    HANDLE file;
    DWORD got = 0;
    char *cursor;

    g_session_port = 0;
    g_session_token[0] = '\0';
    _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\session-%lu.properties", g_payload_dir,
                 (unsigned long)pid);
    file = CreateFileW(path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    if (!ReadFile(file, buffer, (DWORD)sizeof(buffer) - 1, &got, NULL)) {
        got = 0;
    }
    CloseHandle(file);
    buffer[got] = '\0';
    cursor = strstr(buffer, "port=");
    if (cursor != NULL) {
        g_session_port = atoi(cursor + 5);
    }
    cursor = strstr(buffer, "token=");
    if (cursor != NULL) {
        sscanf_s(cursor + 6, "%127s", g_session_token, (unsigned int)sizeof(g_session_token));
    }
}

static BOOL read_line(char *buffer, int capacity)
{
    static BOOL switched = FALSE;

    buffer[0] = '\0';
    if (stdin_is_console()) {
        WCHAR line[4096];
        size_t length;

        if (!switched) {
            _setmode(_fileno(stdin), _O_U16TEXT);
            switched = TRUE;
        }
        if (fgetws(line, 4096, stdin) == NULL) {
            return FALSE;
        }
        length = wcslen(line);
        while (length > 0 && (line[length - 1] == L'\n' || line[length - 1] == L'\r')) {
            line[--length] = L'\0';
        }
        return WideCharToMultiByte(CP_UTF8, 0, line, -1, buffer, capacity, NULL, NULL) > 0;
    }
    if (fgets(buffer, capacity, stdin) == NULL) {
        return FALSE;
    }
    {
        size_t length = strlen(buffer);
        while (length > 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r')) {
            buffer[--length] = '\0';
        }
    }
    return TRUE;
}

static char *g_script_data;
static size_t g_script_length;
static size_t g_script_position;

static BOOL open_script(const WCHAR *path)
{
    HANDLE file;
    LARGE_INTEGER size;
    DWORD got = 0;
    char *data;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > (8 << 20)) {
        CloseHandle(file);
        return FALSE;
    }
    data = (char *)malloc((size_t)size.QuadPart + 1);
    if (data == NULL) {
        CloseHandle(file);
        return FALSE;
    }
    if (!ReadFile(file, data, (DWORD)size.QuadPart, &got, NULL)) {
        got = 0;
    }
    CloseHandle(file);
    if (got == 0) {
        free(data);
        return FALSE;
    }
    data[got] = '\0';
    g_script_data = data;
    g_script_length = got;
    g_script_position = 0;
    if ((unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB &&
        (unsigned char)data[2] == 0xBF) {
        g_script_position = 3;
    }
    return TRUE;
}

static void close_script(void)
{
    if (g_script_data != NULL) {
        free(g_script_data);
        g_script_data = NULL;
    }
    g_script_length = 0;
    g_script_position = 0;
}

/* 从脚本里取下一行；返回 FALSE 表示脚本结束 */
static BOOL next_script_line(char *buffer, int capacity)
{
    size_t used = 0;

    if (g_script_data == NULL || g_script_position >= g_script_length) {
        return FALSE;
    }
    while (g_script_position < g_script_length) {
        char character = g_script_data[g_script_position++];
        if (character == '\n') {
            break;
        }
        if (character == '\r') {
            continue;
        }
        if (used + 1 < (size_t)capacity) {
            buffer[used++] = character;
        }
    }
    buffer[used] = '\0';
    return TRUE;
}

static BOOL read_command(char *buffer, int capacity)
{
    if (g_script_data != NULL) {
        if (!next_script_line(buffer, capacity)) {
            return FALSE;
        }
        printf("mc> %s\n", buffer);
        fflush(stdout);
        return TRUE;
    }
    printf("mc> ");
    fflush(stdout);
    return read_line(buffer, capacity);
}

static int run_shell(DWORD pid, const WCHAR *script_path)
{
    SOCKET socket_handle;
    char *buffer;
    char auth[160];
    char line[4096];
    int code = 0;
    BOOL sent_exit = FALSE;

    if (script_path != NULL) {
        if (!open_script(script_path)) {
            printf("无法打开脚本文件: %ls\n", script_path);
            return 1;
        }
    }

    if (g_session_port == 0 || g_session_token[0] == '\0') {
        printf("没有找到会话信息 session-%lu.properties，无法连接。\n", (unsigned long)pid);
        return 1;
    }
    buffer = (char *)malloc(262144);
    if (buffer == NULL) {
        return 1;
    }
    printf("连接游戏内服务 127.0.0.1:%d ...\n", g_session_port);
    socket_handle = shell_connect(g_session_port);
    if (socket_handle == INVALID_SOCKET) {
        printf("连接失败：游戏进程可能已经退出。\n");
        free(buffer);
        return 1;
    }
    sprintf_s(auth, sizeof(auth), "AUTH %s", g_session_token);
    if (!send_text(socket_handle, auth)) {
        printf("认证发送失败。\n");
        closesocket(socket_handle);
        free(buffer);
        return 1;
    }
    if (recv_frame(socket_handle, &code, buffer, 262144) < 0) {
        printf("服务端没有响应。\n");
        closesocket(socket_handle);
        free(buffer);
        return 1;
    }
    fputs(buffer, stdout);
    fflush(stdout);

    for (;;) {
        if (!read_command(line, (int)sizeof(line))) {
            if (g_script_data != NULL && !sent_exit) {
                lstrcpyA(line, ".exit");
                sent_exit = TRUE;
                printf("mc> .exit\n");
                fflush(stdout);
            } else {
                if (g_script_data == NULL) {
                    printf("\n[MCInject] 输入结束，断开连接。\n");
                }
                break;
            }
        }
        if (line[0] == '\0') {
            continue;
        }
        if (!send_text(socket_handle, line)) {
            printf("[MCInject] 连接已断开。\n");
            break;
        }
        for (;;) {
            if (recv_frame(socket_handle, &code, buffer, 262144) < 0) {
                printf("[MCInject] 连接已断开。\n");
                closesocket(socket_handle);
                free(buffer);
                return 1;
            }
            fputs(buffer, stdout);
            fflush(stdout);
            if (code != 2) {
                break;
            }
        }
        if (code == 3) {
            break;
        }
    }
    closesocket(socket_handle);
    free(buffer);
    if (g_script_data != NULL) {
        close_script();
    }
    return 0;
}

/* ------------------------------------------------------------------ elevation */

static BOOL is_admin(void)
{
    SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
    PSID administrators = NULL;
    BOOL admin = FALSE;

    if (!AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                  DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administrators)) {
        return FALSE;
    }
    if (!CheckTokenMembership(NULL, administrators, &admin)) {
        admin = FALSE;
    }
    FreeSid(administrators);
    return admin;
}

static BOOL relaunch_elevated(int argc, WCHAR **argv)
{
    WCHAR exe[MAX_PATH];
    WCHAR parameters[4096];
    SHELLEXECUTEINFOW info;
    int i;

    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) {
        return FALSE;
    }
    parameters[0] = L'\0';
    for (i = 1; i < argc; ++i) {
        if (i > 1) {
            wcscat_s(parameters, 4096, L" ");
        }
        wcscat_s(parameters, 4096, L"\"");
        wcscat_s(parameters, 4096, argv[i]);
        wcscat_s(parameters, 4096, L"\"");
    }

    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = exe;
    info.lpParameters = parameters[0] != L'\0' ? parameters : NULL;
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        return FALSE;
    }
    if (info.hProcess != NULL) {
        CloseHandle(info.hProcess);
    }
    return TRUE;
}

/* ------------------------------------------------------------------ entry */

static void cli_usage(void)
{
    printf("MCInject 1.0.0 - Minecraft Java 注入器\n\n");
    printf("用法:\n");
    printf("  MCInject.exe                终端界面，选进程 → 注入 → 直接进入 Java 终端\n");
    printf("  MCInject.exe --pid <PID>    直接注入指定进程\n");
    printf("  MCInject.exe --list         列出 Java 进程\n");
    printf("  MCInject.exe --no-shell     注入后不进入终端（只启动服务）\n");
    printf("  MCInject.exe --script <文件> 注入后执行脚本里的命令，然后退出\n");
    printf("  MCInject.exe --attach --pid <PID>  不注入，直接连到已有会话\n");
    printf("  MCInject.exe --dir <目录>           指定载荷目录（配合 --attach）\n");
    printf("  MCInject.exe --no-elevate   不请求管理员权限\n");
    printf("  MCInject.exe --help         显示帮助\n");
    printf("  MCInject.exe --version      显示版本\n\n");
    printf("默认会请求管理员权限（UAC），因为远程线程注入需要相应权限。\n");
}

static int attach_shell(DWORD pid, const WCHAR *script_path, const WCHAR *dir_override)
{
    PAYLOAD payload;

    if (dir_override != NULL) {
        wcscpy_s(payload.dir, MAX_PATH, dir_override);
        if (!session_file_exists(payload.dir, pid)) {
            printf("目录 %ls 里没有 PID %lu 的会话文件。\n", payload.dir, (unsigned long)pid);
            return 1;
        }
    } else if (!find_payload_dir(pid, &payload)) {
        printf("PID %lu 没有找到 MCInject 会话，可能还没有注入过。\n", (unsigned long)pid);
        return 1;
    }
    wcscpy_s(g_payload_dir, MAX_PATH, payload.dir);
    remember_session(pid);
    if (g_session_port == 0) {
        printf("会话文件里没有端口信息，无法连接。\n");
        return 1;
    }
    return run_shell(pid, script_path);
}

static int inject_and_shell(DWORD pid, BOOL no_shell, const WCHAR *script_path)
{
    WCHAR message[2048];
    int code = do_inject(pid, TRUE, message, 2048);

    print_utf8(message);
    printf("\n");
    fflush(stdout);
    if (code != 0) {
        return code;
    }
    if (no_shell) {
        printf("服务已在后台运行，可以再次运行 MCInject.exe --pid %lu 进入终端。\n",
               (unsigned long)pid);
        return 0;
    }
    return run_shell(pid, script_path);
}

int wmain(int argc, WCHAR **argv)
{
    BOOL list_only = FALSE;
    BOOL no_shell = FALSE;
    BOOL no_elevate = FALSE;
    BOOL attach_only = FALSE;
    BOOL help = FALSE;
    BOOL version = FALSE;
    DWORD pid = 0;
    WCHAR *script_path = NULL;
    WCHAR *dir_override = NULL;
    int i;
    int result;
    WSADATA wsa;

    g_cli = TRUE;
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    enable_vt();

    for (i = 1; i < argc; ++i) {
        if (!_wcsicmp(argv[i], L"--list")) {
            list_only = TRUE;
        } else if (!_wcsicmp(argv[i], L"--no-shell") || !_wcsicmp(argv[i], L"--no-console")) {
            no_shell = TRUE;
        } else if (!_wcsicmp(argv[i], L"--no-elevate")) {
            no_elevate = TRUE;
        } else if (!_wcsicmp(argv[i], L"--attach")) {
            attach_only = TRUE;
        } else if (!_wcsicmp(argv[i], L"--help") || !_wcsicmp(argv[i], L"-h") ||
                   !_wcsicmp(argv[i], L"/?")) {
            help = TRUE;
        } else if (!_wcsicmp(argv[i], L"--version") || !_wcsicmp(argv[i], L"-v")) {
            version = TRUE;
        } else if (!_wcsicmp(argv[i], L"--pid")) {
            if (i + 1 < argc) {
                pid = (DWORD)_wtoi(argv[++i]);
            }
        } else if (!_wcsicmp(argv[i], L"--dir")) {
            if (i + 1 < argc) {
                dir_override = argv[++i];
            }
        } else if (!_wcsicmp(argv[i], L"--script")) {
            if (i + 1 < argc) {
                script_path = argv[++i];
            }
        }
    }

    if (help) {
        cli_usage();
        return 0;
    }
    if (version) {
        printf("MCInject 1.0.0\n");
        return 0;
    }
    if (list_only) {
        PROCESS_ENTRY list[MAX_PROCS];
        return print_processes(list, MAX_PROCS) > 0 ? 0 : 1;
    }

    if (!no_elevate && !is_admin()) {
        if (relaunch_elevated(argc, argv)) {
            return 0;
        }
        printf("需要管理员权限才能注入进程。\n");
        printf("请右键“以管理员身份运行”，或加 --no-elevate 跳过提权。\n");
        return 5;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        printf("Winsock 初始化失败。\n");
        return 1;
    }

    if (pid != 0) {
        result = attach_only ? attach_shell(pid, script_path, dir_override)
                             : inject_and_shell(pid, no_shell, script_path);
    } else if (!stdin_is_console()) {
        printf("当前不是交互式终端，请用 --pid <PID> 指定目标进程。\n");
        result = 1;
    } else {
        DWORD chosen = 0;
        BOOL chosen_no_shell = FALSE;
        if (!pick_process(&chosen, &chosen_no_shell)) {
            result = 0;
        } else {
            result = inject_and_shell(chosen, chosen_no_shell || no_shell, script_path);
        }
    }
    WSACleanup();
    return result;
}
