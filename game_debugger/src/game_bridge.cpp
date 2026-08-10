// game_bridge.cpp —— 注入到 Minecraft 的调试 DLL（仅供学习 / 本地调试）
//
// 流程：
//   DllMain 创建工作线程 ->
//   1) 附加到 JVM（JNI_GetCreatedJavaVMs + AttachCurrentThreadAsDaemon）
//   2) 用 defineClass 把 GameDebug.class 定义进游戏类加载器
//      （JDK<=24 走 sun.misc.Unsafe.defineClass；JDK25+ 回退 ClassLoader.defineClass）
//   3) 在 127.0.0.1:27615 开启本地 TCP 调试通道：
//      收到一行命令 -> 调 GameDebug.call(String) -> 把结果发回客户端
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "mini_jni.h"

namespace {

constexpr int kPort = 27615;

// ---------------- 日志（%TEMP%\game_debugger.log） ----------------
std::string TempLogPath() {
    char tmp[MAX_PATH] = {};
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    std::string p = (n > 0) ? std::string(tmp, n) : ".";
    if (p.empty() || (p.back() != '\\' && p.back() != '/')) p += '\\';
    return p + "game_debugger.log";
}

void Log(const std::string& line) {
    FILE* f = fopen(TempLogPath().c_str(), "ab");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04u-%02u-%02u %02u:%02u:%02u] %s\n", st.wYear, st.wMonth, st.wDay, st.wHour,
            st.wMinute, st.wSecond, line.c_str());
    fclose(f);
}

std::string ModuleDir() {
    HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&ModuleDir), &h);
    char path[MAX_PATH] = {};
    GetModuleFileNameA(h, path, MAX_PATH);
    std::string p(path);
    size_t pos = p.find_last_of("\\/");
    if (pos != std::string::npos) p.erase(pos);
    return p;
}

bool ReadFile(const std::string& path, std::vector<unsigned char>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    out.resize(size > 0 ? static_cast<size_t>(size) : 0);
    if (!out.empty()) fread(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}

// ---------------- JNI 函数表封装 ----------------
struct JniFns {
    JNIEnv* env = nullptr;
    jclass (JNICALL* findClass)(JNIEnv*, const char*);
    jthrowable (JNICALL* exceptionOccurred)(JNIEnv*);
    jmethodID (JNICALL* getStaticMethod)(JNIEnv*, jclass, const char*, const char*);
    jmethodID (JNICALL* getMethod)(JNIEnv*, jclass, const char*, const char*);
    jfieldID (JNICALL* getStaticField)(JNIEnv*, jclass, const char*, const char*);
    jobject (JNICALL* getStaticObjField)(JNIEnv*, jclass, jfieldID);
    jobject (JNICALL* callStaticObject)(JNIEnv*, jclass, jmethodID, ...);
    jobject (JNICALL* callObject)(JNIEnv*, jobject, jmethodID, ...);
    jstring (JNICALL* newStringUtf)(JNIEnv*, const char*);
    jbyteArray (JNICALL* newByteArray)(JNIEnv*, jsize);
    void (JNICALL* setByteArrayRegion)(JNIEnv*, jbyteArray, jsize, jsize, const jbyte*);
    void (JNICALL* deleteLocal)(JNIEnv*, jobject);
    jboolean (JNICALL* exceptionCheck)(JNIEnv*);
    void (JNICALL* exceptionDescribe)(JNIEnv*);
    void (JNICALL* exceptionClear)(JNIEnv*);
};

JniFns LoadJniFns(JNIEnv* env) {
    JniFns f;
    f.env = env;
    f.findClass = JniFn<jclass(JNICALL*)(JNIEnv*, const char*)>(env, JNI_FindClass);
    f.exceptionOccurred = JniFn<jthrowable(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionOccurred);
    f.getStaticMethod = JniFn<jmethodID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetStaticMethodID);
    f.getMethod = JniFn<jmethodID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetMethodID);
    f.getStaticField = JniFn<jfieldID(JNICALL*)(JNIEnv*, jclass, const char*, const char*)>(
        env, JNI_GetStaticFieldID);
    f.getStaticObjField =
        JniFn<jobject(JNICALL*)(JNIEnv*, jclass, jfieldID)>(env, JNI_GetStaticObjectField);
    f.callStaticObject =
        JniFn<jobject(JNICALL*)(JNIEnv*, jclass, jmethodID, ...)>(env, JNI_CallStaticObjectMethod);
    f.callObject = JniFn<jobject(JNICALL*)(JNIEnv*, jobject, jmethodID, ...)>(env, JNI_CallObjectMethod);
    f.newStringUtf = JniFn<jstring(JNICALL*)(JNIEnv*, const char*)>(env, JNI_NewStringUTF);
    f.newByteArray = JniFn<jbyteArray(JNICALL*)(JNIEnv*, jsize)>(env, JNI_NewByteArray);
    f.setByteArrayRegion =
        JniFn<void(JNICALL*)(JNIEnv*, jbyteArray, jsize, jsize, const jbyte*)>(env, JNI_SetByteArrayRegion);
    f.deleteLocal = JniFn<void(JNICALL*)(JNIEnv*, jobject)>(env, JNI_DeleteLocalRef);
    f.exceptionCheck = JniFn<jboolean(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionCheck);
    f.exceptionDescribe = JniFn<void(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionDescribe);
    f.exceptionClear = JniFn<void(JNICALL*)(JNIEnv*)>(env, JNI_ExceptionClear);
    return f;
}

void ClearException(JniFns& f) {
    if (f.exceptionCheck(f.env)) {
        f.exceptionDescribe(f.env);
        f.exceptionClear(f.env);
    }
}

// 取“目标类加载器”：优先 Minecraft 主类所属的加载器，其次系统/上下文加载器
jobject GetTargetClassLoader(JniFns& f) {
    jclass threadCls = f.findClass(f.env, "java/lang/Thread");
    jmethodID currentThread =
        f.getStaticMethod(f.env, threadCls, "currentThread", "()Ljava/lang/Thread;");
    jobject thread = f.callStaticObject(f.env, threadCls, currentThread);
    jmethodID getCcl = f.getMethod(f.env, threadCls, "getContextClassLoader", "()Ljava/lang/ClassLoader;");
    jobject loader = f.callObject(f.env, thread, getCcl);

    if (!loader) {
        jclass loaderCls = f.findClass(f.env, "java/lang/ClassLoader");
        jmethodID getSys =
            f.getStaticMethod(f.env, loaderCls, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
        loader = f.callStaticObject(f.env, loaderCls, getSys);
        Log("ContextClassLoader 为空，改用系统类加载器");
    }

    jclass classCls = f.findClass(f.env, "java/lang/Class");
    jmethodID forName = f.getStaticMethod(
        f.env, classCls, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;");
    jmethodID getClassLoader = f.getMethod(f.env, classCls, "getClassLoader", "()Ljava/lang/ClassLoader;");

    const char* mcCandidates[] = {"net.minecraft.client.Minecraft", "net.minecraft.class_310"};
    for (const char* mcName : mcCandidates) {
        jstring jname = f.newStringUtf(f.env, mcName);
        jobject mcCls = f.callStaticObject(f.env, classCls, forName, jname, JNI_FALSE, loader);
        if (mcCls) {
            jobject mcLoader = f.callObject(f.env, mcCls, getClassLoader);
            if (mcLoader) {
                Log(std::string("使用 Minecraft 主类所属的 ClassLoader (") + mcName + ")");
                loader = mcLoader;
            }
            f.deleteLocal(f.env, mcCls);
            f.deleteLocal(f.env, jname);
            break;
        }
        ClearException(f);
        f.deleteLocal(f.env, jname);
    }
    return loader;
}

// 双路径 defineClass（JDK<=24 Unsafe / JDK25+ ClassLoader）
bool DefineClass(JniFns& f, jobject loader, const std::string& name,
                 const std::vector<unsigned char>& bytes, jclass& outClass) {
    jstring jname = f.newStringUtf(f.env, name.c_str());
    jbyteArray jbytes = f.newByteArray(f.env, static_cast<jsize>(bytes.size()));
    f.setByteArrayRegion(f.env, jbytes, 0, static_cast<jsize>(bytes.size()),
                         reinterpret_cast<const jbyte*>(bytes.data()));

    jclass unsafeCls = f.findClass(f.env, "sun/misc/Unsafe");
    jmethodID unsafeDefine = nullptr;
    jobject unsafeObj = nullptr;
    if (unsafeCls) {
        jfieldID theUnsafe = f.getStaticField(f.env, unsafeCls, "theUnsafe", "Lsun/misc/Unsafe;");
        unsafeObj = f.getStaticObjField(f.env, unsafeCls, theUnsafe);
        unsafeDefine = f.getStaticMethod(
            f.env, unsafeCls, "defineClass",
            "(Ljava/lang/String;[BIILjava/lang/ClassLoader;Ljava/security/ProtectionDomain;)Ljava/lang/Class;");
    }
    if (unsafeCls && unsafeDefine && unsafeObj) {
        jobject cls = f.callStaticObject(f.env, unsafeCls, unsafeDefine, jname, jbytes, (jint)0,
                                         (jint)bytes.size(), loader, nullptr);
        if (cls) {
            outClass = static_cast<jclass>(cls);
            Log("Unsafe.defineClass 成功");
            return true;
        }
        ClearException(f);
        Log("Unsafe.defineClass 失败，尝试回退");
    } else {
        if (unsafeCls) ClearException(f);
        Log("Unsafe.defineClass 不存在（JDK 25+ 已移除），改用 ClassLoader.defineClass");
    }

    jclass loaderCls = f.findClass(f.env, "java/lang/ClassLoader");
    jmethodID clDefine =
        f.getMethod(f.env, loaderCls, "defineClass", "(Ljava/lang/String;[BII)Ljava/lang/Class;");
    jobject cls = f.callObject(f.env, loader, clDefine, jname, jbytes, (jint)0, (jint)bytes.size());
    if (!cls) {
        ClearException(f);
        Log("ClassLoader.defineClass 也失败");
        return false;
    }
    outClass = static_cast<jclass>(cls);
    Log("ClassLoader.defineClass 成功");
    return true;
}

// ---------------- JVM 附加 ----------------
JavaVM* GetJavaVM() {
    HMODULE jvm = GetModuleHandleW(L"jvm.dll");
    if (!jvm) {
        Log("未找到 jvm.dll（目标进程不是 JVM？）");
        return nullptr;
    }
    auto getVms = reinterpret_cast<jint(JNICALL*)(JavaVM**, jsize, jsize*)>(
        GetProcAddress(jvm, "JNI_GetCreatedJavaVMs"));
    if (!getVms) {
        Log("jvm.dll 没有导出 JNI_GetCreatedJavaVMs");
        return nullptr;
    }
    JavaVM* vm = nullptr;
    jsize count = 0;
    if (getVms(&vm, 1, &count) != JNI_OK || !vm) {
        Log("JNI_GetCreatedJavaVMs 失败");
        return nullptr;
    }
    return vm;
}

// ---------------- 命令桥（把客户端命令转发给 Java 侧 GameDebug.call） ----------------
std::string CallCommand(JniFns& f, jclass gd, jmethodID call, const std::string& cmd) {
    jstring jcmd = f.newStringUtf(f.env, cmd.c_str());
    jobject jres = f.callStaticObject(f.env, gd, call, jcmd);
    f.deleteLocal(f.env, jcmd);
    if (!jres) {
        f.exceptionDescribe(f.env);
        f.exceptionClear(f.env);
        return "ERR: java exception";
    }
    auto getChars = JniFn<const char*(JNICALL*)(JNIEnv*, jstring, jboolean*)>(
        f.env, JNI_GetStringUTFChars);
    auto release = JniFn<void(JNICALL*)(JNIEnv*, jstring, const char*)>(
        f.env, JNI_ReleaseStringUTFChars);
    jboolean isCopy = JNI_FALSE;
    const char* chars = getChars(f.env, static_cast<jstring>(jres), &isCopy);
    std::string out = chars ? chars : "";
    release(f.env, static_cast<jstring>(jres), chars);
    f.deleteLocal(f.env, jres);
    return out;
}

// ---------------- 本地 TCP 调试通道 ----------------
std::string RecvAll(SOCKET s) {
    std::string data;
    char buf[4096];
    for (;;) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        data.append(buf, n);
    }
    while (!data.empty() && (data.back() == '\n' || data.back() == '\r' || data.back() == ' '))
        data.pop_back();
    return data;
}

void ServerLoop(JniFns& f, jclass gd, jmethodID call) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        Log("WSAStartup 失败");
        return;
    }
    SOCKET srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == INVALID_SOCKET) {
        Log("socket 失败");
        return;
    }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    // 可选端口覆盖：DLL 同目录下放一个 debug_port.txt（内容为端口号），
    // 用于多实例测试，避免与已注入的旧通道抢 27615。
    int port = kPort;
    FILE* pf = fopen((ModuleDir() + "\\debug_port.txt").c_str(), "r");
    if (pf) {
        int p = 0;
        if (fscanf(pf, "%d", &p) == 1 && p > 0 && p < 65536) port = p;
        fclose(pf);
        Log("使用自定义端口: " + std::to_string(port));
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 只监听本机回环
    addr.sin_port = htons(static_cast<u_short>(port));
    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        Log("bind 127.0.0.1:" + std::to_string(port) + " 失败（可能已经注入过一次？）");
        closesocket(srv);
        return;
    }
    if (listen(srv, 4) == SOCKET_ERROR) {
        Log("listen 失败");
        closesocket(srv);
        return;
    }
    Log("调试通道已开启: 127.0.0.1:" + std::to_string(port));

    for (;;) {
        SOCKET cli = accept(srv, nullptr, nullptr);
        if (cli == INVALID_SOCKET) continue;
        std::string cmd = RecvAll(cli);
        std::string resp = cmd.empty() ? "(empty)" : CallCommand(f, gd, call, cmd);
        send(cli, resp.data(), static_cast<int>(resp.size()), 0);
        closesocket(cli);
    }
}

DWORD WINAPI Worker(LPVOID) {
    Sleep(1000);  // 等 loader 稳定，避免在 DllMain 的 loader lock 里做重活
    Log("===== game_bridge 开始 =====");

    JavaVM* vm = GetJavaVM();
    if (!vm) return 0;
    JNIEnv* env = nullptr;
    if (vm->functions->AttachCurrentThreadAsDaemon(vm, reinterpret_cast<void**>(&env), nullptr) !=
            JNI_OK ||
        !env) {
        Log("AttachCurrentThreadAsDaemon 失败");
        return 0;
    }
    Log("已附加到 JVM");
    JniFns f = LoadJniFns(env);

    std::string classFile = ModuleDir() + "\\GameDebug.class";
    std::vector<unsigned char> bytes;
    if (!ReadFile(classFile, bytes) || bytes.empty()) {
        Log("无法读取 " + classFile + "（请先运行 build.ps1 生成）");
        return 0;
    }
    Log("已读取 " + classFile + " (" + std::to_string(bytes.size()) + " bytes)");

    jobject loader = GetTargetClassLoader(f);
    jclass gd = nullptr;
    if (!DefineClass(f, loader, "com.example.debug.GameDebug", bytes, gd)) {
        Log("GameDebug 定义失败");
        return 0;
    }
    Log("GameDebug 已定义进类加载器");

    jmethodID call = f.getStaticMethod(f.env, gd, "call", "(Ljava/lang/String;)Ljava/lang/String;");
    if (!call) {
        Log("GameDebug 缺少 static call(String)String");
        ClearException(f);
        return 0;
    }

    ServerLoop(f, gd, call);
    return 0;
}

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE hDll, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hDll);
        HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
