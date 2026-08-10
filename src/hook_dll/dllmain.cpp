// hook_dll —— 被注入到 Minecraft(javaw.exe) 进程中的 DLL（仅供学习）
//
// 流程：DllMain 只做最轻量的事（启动一个工作线程），避免在 loader lock
// 里做重活；工作线程找到 jvm.dll -> 附加到正在运行的 JVM -> 通过 JNI
// 调用 Java 代码（打印 JVM 版本、System.out 输出一行、探测 Minecraft 类）。
// 本 DLL 不包含任何作弊功能，只演示“注入 + 附加 JVM + 调用 Java”链路。
#include <windows.h>

#include <cstdio>
#include <string>

#include "mini_jni.h"

namespace {

HINSTANCE g_dll = nullptr;

// ---------- 日志（写入 %TEMP%\mc_inject_dll.log） ----------
std::wstring Now() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[64]{};
    swprintf(buf, 64, L"%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

void Log(const std::wstring& line) {
    wchar_t temp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, temp);
    if (n == 0) return;
    std::wstring path(temp, n);
    if (path.empty() || path.back() != L'\\') path += L'\\';
    path += L"mc_inject_dll.log";

    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::wstring text = L"[" + Now() + L"] " + line + L"\r\n";
    DWORD written = 0;
    WriteFile(f, text.c_str(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(f);
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

// ---------- JVM 附加 ----------
// 在进程内找 jvm.dll（Minecraft 运行时一定加载了它），取已创建的 JVM 实例。
JavaVM* GetJavaVM() {
    HMODULE jvm = GetModuleHandleW(L"jvm.dll");
    if (!jvm) {
        Log(L"未找到 jvm.dll（目标进程不是 JVM？）");
        return nullptr;
    }

    auto getVms = reinterpret_cast<jint(JNICALL*)(JavaVM**, jsize, jsize*)>(
        GetProcAddress(jvm, "JNI_GetCreatedJavaVMs"));
    if (!getVms) {
        Log(L"jvm.dll 没有导出 JNI_GetCreatedJavaVMs");
        return nullptr;
    }

    JavaVM* vm = nullptr;
    jsize count = 0;
    jint rc = getVms(&vm, 1, &count);
    if (rc != JNI_OK || !vm) {
        Log(L"JNI_GetCreatedJavaVMs 返回 " + std::to_wstring(rc));
        return nullptr;
    }
    Log(L"已从 jvm.dll 获取到 JVM 实例");
    return vm;
}

std::string JStringToUtf8(JNIEnv* env, jstring s) {
    if (!s) return "";
    auto getChars = JniFn<const char*(JNICALL*)(JNIEnv*, jstring, jboolean*)>(env, JNI_GetStringUTFChars);
    auto release = JniFn<void(JNICALL*)(JNIEnv*, jstring, const char*)>(env, JNI_ReleaseStringUTFChars);
    jboolean isCopy = JNI_FALSE;
    const char* chars = getChars(env, s, &isCopy);
    std::string out = chars ? chars : "";
    release(env, s, chars);
    return out;
}

void ClearException(JNIEnv* env) {
    auto check = JniFn<jboolean(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionCheck);
    auto describe = JniFn<void(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionDescribe);
    auto clear = JniFn<void(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionClear);
    if (check(env)) {
        describe(env);  // 栈轨迹会打印到 JVM 的 stderr，游戏日志里能看到
        clear(env);
    }
}

// 把用到的 JNI 函数指针收进一个结构体，避免到处写冗长的模板调用
struct JniFns {
    JNIEnv* env = nullptr;
    jclass (JNICALL* findClass)(JNIEnv*, const char*);
    jmethodID (JNICALL* getStaticMethod)(JNIEnv*, jclass, const char*, const char*);
    jobject (JNICALL* callStaticObject)(JNIEnv*, jclass, jmethodID, ...);
    jstring (JNICALL* newStringUtf)(JNIEnv*, const char*);
    jfieldID (JNICALL* getStaticField)(JNIEnv*, jclass, const char*, const char*);
    jobject (JNICALL* getStaticObjField)(JNIEnv*, jclass, jfieldID);
    jmethodID (JNICALL* getMethod)(JNIEnv*, jclass, const char*, const char*);
    jobject (JNICALL* callObject)(JNIEnv*, jobject, jmethodID, ...);
    void (JNICALL* callVoid)(JNIEnv*, jobject, jmethodID, ...);
    void (JNICALL* deleteLocal)(JNIEnv*, jobject);
};

JniFns LoadJniFns(JNIEnv* env) {
    JniFns f;
    f.env = env;
    f.findClass = JniFn<jclass(JNICALL*)(JNIEnv*, const char*)>(env, JNI_FindClass);
    f.getStaticMethod = JniFn<jmethodID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetStaticMethodID);
    f.callStaticObject =
        JniFn<jobject(JNICALL*)(JNIEnv*, jclass, jmethodID, ...)>(env, JNI_CallStaticObjectMethod);
    f.newStringUtf = JniFn<jstring(JNICALL*)(JNIEnv*, const char*)>(env, JNI_NewStringUTF);
    f.getStaticField = JniFn<jfieldID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetStaticFieldID);
    f.getStaticObjField =
        JniFn<jobject(JNICALL*)(JNIEnv*, jclass, jfieldID)>(env, JNI_GetStaticObjectField);
    f.getMethod = JniFn<jmethodID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetMethodID);
    f.callObject = JniFn<jobject(JNICALL*)(JNIEnv*, jobject, jmethodID, ...)>(env, JNI_CallObjectMethod);
    f.callVoid = JniFn<void(JNICALL*)(JNIEnv*, jobject, jmethodID, ...)>(env, JNI_CallVoidMethod);
    f.deleteLocal = JniFn<void(JNICALL*)(JNIEnv*, jobject)>(env, JNI_DeleteLocalRef);
    return f;
}

// 用 ContextClassLoader（必要时退回系统类加载器）加载 Minecraft 客户端类，
// 只做“类是否存在”的探测，不调用任何游戏内方法、不修改任何状态。
void ProbeMinecraftClass(const JniFns& f) {
    jclass threadCls = f.findClass(f.env, "java/lang/Thread");
    if (!threadCls) {
        ClearException(f.env);
        return;
    }
    jmethodID currentThread = f.getStaticMethod(f.env, threadCls, "currentThread", "()Ljava/lang/Thread;");
    jobject thread = f.callStaticObject(f.env, threadCls, currentThread);

    jmethodID getCcl = f.getMethod(f.env, threadCls, "getContextClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = f.callObject(f.env, thread, getCcl);

    // 原生附加线程可能没有 context class loader，退回系统类加载器
    if (!loader) {
        jclass loaderCls = f.findClass(f.env, "java/lang/ClassLoader");
        jmethodID getSys =
            f.getStaticMethod(f.env, loaderCls, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
        loader = f.callStaticObject(f.env, loaderCls, getSys);
    }

    jclass classCls = f.findClass(f.env, "java/lang/Class");
    jmethodID forName = f.getStaticMethod(
        f.env, classCls, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");

    // 官方客户端里 Minecraft 主类是混淆名 net.minecraft.class_310；
    // 在开发 / 反混淆环境下叫 net.minecraft.client.Minecraft。两个都试一下。
    const char* candidates[] = {
        "net.minecraft.class_310",
        "net.minecraft.client.Minecraft",
    };
    for (const char* name : candidates) {
        jstring jname = f.newStringUtf(f.env, name);
        jobject cls = f.callStaticObject(f.env, classCls, forName, jname, JNI_FALSE, loader);
        if (cls) {
            Log(L"游戏进程中成功加载 Minecraft 类: " + Utf8ToWide(name));
            f.deleteLocal(f.env, cls);
            f.deleteLocal(f.env, jname);
            f.deleteLocal(f.env, loader);
            f.deleteLocal(f.env, thread);
            return;
        }
        Log(L"尝试加载 " + Utf8ToWide(name) + L" 失败（当前不是该命名环境）");
        ClearException(f.env);
        f.deleteLocal(f.env, jname);
    }
    Log(L"未探测到 Minecraft 客户端类——目标进程可能不是 Minecraft，或游戏类尚未加载");
}

// 附加到 JVM 后的演示：读版本、System.out 输出、探测 Minecraft 类
void DemoJava(const JniFns& f) {
    jclass systemCls = f.findClass(f.env, "java/lang/System");
    if (!systemCls) {
        ClearException(f.env);
        Log(L"FindClass(java/lang/System) 失败");
        return;
    }

    // 1) System.getProperty("java.version")
    jmethodID getProp =
        f.getStaticMethod(f.env, systemCls, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;");
    jstring key = f.newStringUtf(f.env, "java.version");
    jstring ver = static_cast<jstring>(f.callStaticObject(f.env, systemCls, getProp, key));
    if (ver) {
        Log(L"JVM 版本: " + Utf8ToWide(JStringToUtf8(f.env, ver)));
        f.deleteLocal(f.env, ver);
    } else {
        ClearException(f.env);
    }
    f.deleteLocal(f.env, key);

    // 2) System.out.println(...)
    jfieldID outField = f.getStaticField(f.env, systemCls, "out", "Ljava/io/PrintStream;");
    jobject out = f.getStaticObjField(f.env, systemCls, outField);
    jclass psCls = f.findClass(f.env, "java/io/PrintStream");
    jmethodID println = f.getMethod(f.env, psCls, "println", "(Ljava/lang/String;)V");
    jstring msg = f.newStringUtf(f.env, "Hello from injected DLL -> Minecraft (learning demo)");
    f.callVoid(f.env, out, println, msg);
    Log(L"已在 JVM 内调用 System.out.println(...)，输出会出现在游戏控制台/日志里");
    f.deleteLocal(f.env, msg);
    f.deleteLocal(f.env, out);

    // 3) 探测 Minecraft 客户端类
    ProbeMinecraftClass(f);
}

DWORD WINAPI Worker(LPVOID) {
    // 等 1 秒让 loader 稳定，避免在 DllMain 的 loader lock 里做重活
    Sleep(1000);

    wchar_t dllPath[MAX_PATH]{};
    GetModuleFileNameW(g_dll, dllPath, MAX_PATH);
    Log(L"hook_dll 已注入，PID=" + std::to_wstring(GetCurrentProcessId()) + L"，DLL=" +
        std::wstring(dllPath));

    JavaVM* vm = GetJavaVM();
    if (!vm) return 0;

    JNIEnv* env = nullptr;
    jint rc = vm->functions->AttachCurrentThreadAsDaemon(vm, reinterpret_cast<void**>(&env), nullptr);
    if (rc != JNI_OK || !env) {
        Log(L"AttachCurrentThreadAsDaemon 失败 rc=" + std::to_wstring(rc));
        return 0;
    }
    Log(L"已附加到 JVM");

    JniFns f = LoadJniFns(env);
    DemoJava(f);

    vm->functions->DetachCurrentThread(vm);
    Log(L"JNI 演示完成，已分离线程");
    return 0;
}

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE hDll, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_dll = hDll;
        DisableThreadLibraryCalls(hDll);
        HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
