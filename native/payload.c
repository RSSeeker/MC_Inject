/*
 * payload.dll - loaded into the Minecraft JVM by MCInject.exe.
 *
 * DllMain starts a worker thread that locates the already running JavaVM, loads agent.jar through a
 * URLClassLoader and calls com.mcinject.agent.Bootstrap.run(dllPath, jarPath, pid).
 *
 * The same module also implements the JNI method NativeBridge.spawnConsole, which opens a separate
 * console window for the interactive shell.
 */

#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <jni.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

#define MCINJECT_MAX_PATH 1024
#define MCINJECT_VERSION L"1.0.0"

static WCHAR g_dir[MCINJECT_MAX_PATH];
static WCHAR g_dll[MCINJECT_MAX_PATH];
static DWORD g_pid;

static void build_path(WCHAR *out, const WCHAR *name)
{
    _snwprintf_s(out, MCINJECT_MAX_PATH, _TRUNCATE, L"%s\\%s", g_dir, name);
}

static void log_line(const char *format, ...)
{
    WCHAR path[MCINJECT_MAX_PATH];
    char text[2048];
    va_list ap;
    FILE *file;

    build_path(path, L"payload.log");
    va_start(ap, format);
    _vsnprintf_s(text, sizeof(text), _TRUNCATE, format, ap);
    va_end(ap);

    file = _wfopen(path, L"a, ccs=UTF-8");
    if (file == NULL) {
        return;
    }
    fwprintf(file, L"[%lu] %hs\n", (unsigned long)GetCurrentProcessId(), text);
    fclose(file);
}

static void write_status(const char *text)
{
    WCHAR name[64];
    WCHAR path[MCINJECT_MAX_PATH];
    WCHAR temp[MCINJECT_MAX_PATH];
    FILE *file;

    _snwprintf_s(name, 64, _TRUNCATE, L"status-%lu.txt", (unsigned long)g_pid);
    build_path(path, name);
    _snwprintf_s(temp, MCINJECT_MAX_PATH, _TRUNCATE, L"%s.tmp", path);

    file = _wfopen(temp, L"wb");
    if (file == NULL) {
        return;
    }
    fputs(text, file);
    fputc('\n', file);
    fclose(file);
    MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING);
}

/* ------------------------------------------------------------------ JNI helpers */

static HMODULE find_jvm_module(void)
{
    HMODULE module = GetModuleHandleA("jvm.dll");
    HANDLE snapshot;
    MODULEENTRY32W entry;
    BOOL more;

    if (module != NULL) {
        return module;
    }
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                       GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) {
        return NULL;
    }
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    more = Module32FirstW(snapshot, &entry);
    while (more) {
        if (_wcsicmp(entry.szModule, L"jvm.dll") == 0) {
            CloseHandle(snapshot);
            return (HMODULE)entry.modBaseAddr;
        }
        more = Module32NextW(snapshot, &entry);
    }
    CloseHandle(snapshot);
    return NULL;
}

static void describe_and_clear(JNIEnv *env, const char *stage)
{
    jthrowable throwable = (*env)->ExceptionOccurred(env);
    jclass cls;
    jmethodID toString;
    jstring text;
    const char *chars;

    if (throwable == NULL) {
        log_line("no pending exception at %s", stage);
        return;
    }
    (*env)->ExceptionClear(env);
    cls = (*env)->GetObjectClass(env, throwable);
    toString = (*env)->GetMethodID(env, cls, "toString", "()Ljava/lang/String;");
    text = (jstring)(*env)->CallObjectMethod(env, throwable, toString);
    chars = text == NULL ? NULL : (*env)->GetStringUTFChars(env, text, NULL);
    log_line("java exception at %s: %s", stage, chars == NULL ? "<null>" : chars);
    if (chars != NULL) {
        char message[512];
        _snprintf_s(message, sizeof(message), _TRUNCATE, "ERR java exception at %s: %s", stage, chars);
        write_status(message);
        (*env)->ReleaseStringUTFChars(env, text, chars);
    } else {
        write_status("ERR java exception");
    }
    (*env)->ExceptionClear(env);
}

static jstring new_string(JNIEnv *env, const WCHAR *text)
{
    return (*env)->NewString(env, (const jchar *)text, (jsize)wcslen(text));
}

static DWORD WINAPI bootstrap_thread(LPVOID parameter)
{
    HMODULE self = (HMODULE)parameter;
    WCHAR jar[MCINJECT_MAX_PATH];
    HMODULE jvm_module;
    jint(JNICALL *get_vms)(JavaVM **, jsize, jsize *);
    JavaVM *vm = NULL;
    JNIEnv *env = NULL;
    jsize count = 0;
    jclass cls_url;
    jclass cls_loader;
    jclass cls_class;
    jclass cls_file;
    jclass cls_uri;
    jmethodID file_ctor;
    jmethodID to_uri;
    jmethodID to_url_method;
    jmethodID new_instance;
    jmethodID class_for_name;
    jobject jar_file;
    jobject uri;
    jobject url;
    jobjectArray urls;
    jobject loader;
    jclass cls_bootstrap;
    jmethodID run_method;
    jstring dll_text;
    jstring jar_text;

    Sleep(80); /* let DllMain finish and release the loader lock */

    g_pid = GetCurrentProcessId();
    if (GetModuleFileNameW(self, g_dll, MCINJECT_MAX_PATH) == 0) {
        lstrcpynW(g_dll, L"payload.dll", MCINJECT_MAX_PATH);
    }
    lstrcpynW(g_dir, g_dll, MCINJECT_MAX_PATH);
    {
        WCHAR *slash = wcsrchr(g_dir, L'\\');
        if (slash != NULL) {
            *slash = L'\0';
        }
    }
    build_path(jar, L"agent.jar");

    log_line("payload attached: dll=%ls", g_dll);

    jvm_module = find_jvm_module();
    if (jvm_module == NULL) {
        log_line("jvm.dll is not loaded in this process");
        write_status("ERR jvm.dll not loaded in the target process");
        return 1;
    }
    get_vms = (jint(JNICALL *)(JavaVM **, jsize, jsize *))(void *)GetProcAddress(jvm_module,
                                                                                "JNI_GetCreatedJavaVMs");
    if (get_vms == NULL) {
        log_line("JNI_GetCreatedJavaVMs is missing from jvm.dll");
        write_status("ERR JNI_GetCreatedJavaVMs is missing from jvm.dll");
        return 1;
    }
    if (get_vms(&vm, 1, &count) != JNI_OK || count < 1 || vm == NULL) {
        log_line("no JavaVM has been created yet");
        write_status("ERR no running JavaVM was found in the target process");
        return 1;
    }
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThreadAsDaemon(vm, (void **)&env, NULL) != JNI_OK || env == NULL) {
            log_line("AttachCurrentThreadAsDaemon failed");
            write_status("ERR could not attach the payload thread to the JVM");
            return 1;
        }
    } else if (env == NULL) {
        log_line("GetEnv returned no environment");
        write_status("ERR could not obtain the JNI environment");
        return 1;
    }

    /* agent.jar 是 Windows 路径，必须经 File.toURI().toURL() 变成合法的 file: URL */
    cls_file = (*env)->FindClass(env, "java/io/File");
    if (cls_file == NULL) {
        describe_and_clear(env, "FindClass(java.io.File)");
        return 1;
    }
    cls_uri = (*env)->FindClass(env, "java/net/URI");
    if (cls_uri == NULL) {
        describe_and_clear(env, "FindClass(java.net.URI)");
        return 1;
    }
    file_ctor = (*env)->GetMethodID(env, cls_file, "<init>", "(Ljava/lang/String;)V");
    to_uri = (*env)->GetMethodID(env, cls_file, "toURI", "()Ljava/net/URI;");
    to_url_method = (*env)->GetMethodID(env, cls_uri, "toURL", "()Ljava/net/URL;");
    cls_url = (*env)->FindClass(env, "java/net/URL");
    if (cls_url == NULL || file_ctor == NULL || to_uri == NULL || to_url_method == NULL) {
        describe_and_clear(env, "agent.jar URL helpers");
        return 1;
    }
    jar_file = (*env)->NewObject(env, cls_file, file_ctor, new_string(env, jar));
    if (jar_file == NULL) {
        describe_and_clear(env, "new File(agent.jar)");
        return 1;
    }
    uri = (*env)->CallObjectMethod(env, jar_file, to_uri);
    if (uri == NULL) {
        describe_and_clear(env, "File.toURI()");
        return 1;
    }
    url = (*env)->CallObjectMethod(env, uri, to_url_method);
    if (url == NULL) {
        describe_and_clear(env, "URI.toURL()");
        return 1;
    }
    urls = (*env)->NewObjectArray(env, 1, cls_url, url);
    cls_loader = (*env)->FindClass(env, "java/net/URLClassLoader");
    if (cls_loader == NULL) {
        describe_and_clear(env, "FindClass(URLClassLoader)");
        return 1;
    }
    new_instance = (*env)->GetStaticMethodID(env, cls_loader, "newInstance",
                                             "([Ljava/net/URL;)Ljava/net/URLClassLoader;");
    loader = (*env)->CallStaticObjectMethod(env, cls_loader, new_instance, urls);
    if (loader == NULL) {
        describe_and_clear(env, "URLClassLoader.newInstance");
        return 1;
    }

    cls_class = (*env)->FindClass(env, "java/lang/Class");
    class_for_name = (*env)->GetStaticMethodID(env, cls_class, "forName",
                                               "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
    cls_bootstrap = (jclass)(*env)->CallStaticObjectMethod(
            env, cls_class, class_for_name, new_string(env, L"com.mcinject.agent.Bootstrap"),
            JNI_TRUE, loader);
    if (cls_bootstrap == NULL) {
        describe_and_clear(env, "Class.forName(Bootstrap)");
        return 1;
    }
    run_method = (*env)->GetStaticMethodID(env, cls_bootstrap, "run",
                                           "(Ljava/lang/String;Ljava/lang/String;I)V");
    if (run_method == NULL) {
        describe_and_clear(env, "Bootstrap.run method");
        return 1;
    }
    dll_text = new_string(env, g_dll);
    jar_text = new_string(env, jar);
    log_line("invoking Bootstrap.run(pid=%lu)", (unsigned long)g_pid);
    (*env)->CallStaticVoidMethod(env, cls_bootstrap, run_method, dll_text, jar_text, (jint)g_pid);
    if ((*env)->ExceptionCheck(env)) {
        describe_and_clear(env, "Bootstrap.run");
    } else {
        log_line("Bootstrap.run returned");
    }
    return 0;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    HANDLE thread;

    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        thread = CreateThread(NULL, 0, bootstrap_thread, module, 0, NULL);
        if (thread != NULL) {
            CloseHandle(thread);
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------ NativeBridge */

static void append_text(WCHAR *buffer, size_t capacity, const WCHAR *text)
{
    size_t used = wcslen(buffer);
    if (used < capacity - 1) {
        _snwprintf_s(buffer + used, capacity - used, _TRUNCATE, L"%s", text);
    }
}

static void append_quoted(WCHAR *buffer, size_t capacity, const WCHAR *text)
{
    if (wcschr(text, L' ') != NULL || wcschr(text, L'\t') != NULL) {
        append_text(buffer, capacity, L"\"");
        append_text(buffer, capacity, text);
        append_text(buffer, capacity, L"\"");
    } else {
        append_text(buffer, capacity, text);
    }
}

static void copy_java_string(JNIEnv *env, jstring text, WCHAR *out, size_t capacity)
{
    const jchar *chars;
    size_t length;

    out[0] = L'\0';
    if (text == NULL) {
        return;
    }
    chars = (*env)->GetStringChars(env, text, NULL);
    if (chars == NULL) {
        return;
    }
    length = (size_t)(*env)->GetStringLength(env, text);
    if (length > capacity - 1) {
        length = capacity - 1;
    }
    memcpy(out, chars, length * sizeof(WCHAR));
    out[length] = L'\0';
    (*env)->ReleaseStringChars(env, text, chars);
}

JNIEXPORT jboolean JNICALL
Java_com_mcinject_agent_NativeBridge_spawnConsole(JNIEnv *env, jclass cls, jstring java_exe,
                                                  jstring class_path, jint port, jstring token,
                                                  jstring title, jstring working_dir)
{
    WCHAR exe[MCINJECT_MAX_PATH];
    WCHAR jar[MCINJECT_MAX_PATH];
    WCHAR secret[256];
    WCHAR caption[512];
    WCHAR directory[MCINJECT_MAX_PATH];
    WCHAR command[4096];
    WCHAR number[32];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    BOOL ok;

    (void)cls;
    copy_java_string(env, java_exe, exe, MCINJECT_MAX_PATH);
    copy_java_string(env, class_path, jar, MCINJECT_MAX_PATH);
    copy_java_string(env, token, secret, 256);
    copy_java_string(env, title, caption, 512);
    copy_java_string(env, working_dir, directory, MCINJECT_MAX_PATH);
    if (exe[0] == L'\0') {
        return JNI_FALSE;
    }

    command[0] = L'\0';
    append_quoted(command, 4096, exe);
    append_text(command, 4096, L" -cp ");
    append_quoted(command, 4096, jar);
    append_text(command, 4096, L" com.mcinject.console.ConsoleClient ");
    _snwprintf_s(number, 32, _TRUNCATE, L"%d ", (int)port);
    append_text(command, 4096, number);
    append_quoted(command, 4096, secret);

    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;
    startup.lpTitle = caption[0] == L'\0' ? L"MC Inject Console" : caption;

    memset(&process, 0, sizeof(process));
    ok = CreateProcessW(exe, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL,
                        directory[0] == L'\0' ? NULL : directory, &startup, &process);
    if (!ok) {
        log_line("CreateProcessW failed: %lu", (unsigned long)GetLastError());
        return JNI_FALSE;
    }
    log_line("console process started: pid=%lu", (unsigned long)process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return JNI_TRUE;
}
