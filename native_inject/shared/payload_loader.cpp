// payload_loader.cpp —— 跨平台“JVM 附加 + defineClass 注入”核心
// 流程：找到已加载的 jvm -> 附加当前线程 -> 读 .class 字节 ->
//       (Unsafe.defineClass 或 ClassLoader.defineClass) -> 调用 init()
#include "payload_loader.h"
#include "mini_jni.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

// ---------------- 平台抽象 ----------------
#ifdef _WIN32
void* LoadedModule(const char* name) { return static_cast<void*>(GetModuleHandleA(name)); }
void* Symbol(void* mod, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(mod), name));
}
#else
void* LoadedModule(const char* name) { return dlopen(name, RTLD_NOW | RTLD_NOLOAD); }
void* Symbol(void* mod, const char* name) { return dlsym(mod, name); }
#endif

// 本模块所在目录（.so / .dll），用于定位 InjectedPayload.class
std::string ModuleDir() {
#ifdef _WIN32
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
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&ModuleDir), &info) && info.dli_fname) {
        std::string p(info.dli_fname);
        size_t pos = p.find_last_of('/');
        if (pos != std::string::npos) p.erase(pos);
        return p;
    }
    return ".";
#endif
}

void Log(const std::string& line) {
    std::string path;
#ifdef _WIN32
    char tmp[MAX_PATH] = {};
    DWORD n = GetTempPathA(MAX_PATH, tmp);
    path = (n > 0) ? std::string(tmp, n) : ".";
    if (path.empty() || (path.back() != '\\' && path.back() != '/')) path += '\\';
    path += "native_inject_dll.log";
#else
    path = "/tmp/native_inject.log";
#endif
    FILE* f = fopen(path.c_str(), "ab");
    if (!f) return;
    char ts[32] = {};
    time_t t = time(nullptr);
    struct tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
    fprintf(f, "[%s] %s\n", ts, line.c_str());
    fclose(f);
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
    void (JNICALL* callStaticVoid)(JNIEnv*, jclass, jmethodID, ...);
    jobject (JNICALL* callObject)(JNIEnv*, jobject, jmethodID, ...);
    void (JNICALL* callVoid)(JNIEnv*, jobject, jmethodID, ...);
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
    f.callStaticVoid =
        JniFn<void(JNICALL*)(JNIEnv*, jclass, jmethodID, ...)>(env, JNI_CallStaticVoidMethod);
    f.callObject = JniFn<jobject(JNICALL*)(JNIEnv*, jobject, jmethodID, ...)>(env, JNI_CallObjectMethod);
    f.callVoid = JniFn<void(JNICALL*)(JNIEnv*, jobject, jmethodID, ...)>(env, JNI_CallVoidMethod);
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

// 把当前挂起的 Java 异常消息写进原生日志，便于排查
void LogCurrentException(JniFns& f, const char* context) {
    if (!f.exceptionCheck(f.env)) return;
    jthrowable ex = f.exceptionOccurred(f.env);
    std::string msg = context;
    if (ex) {
        jclass throwableCls = f.findClass(f.env, "java/lang/Throwable");
        jmethodID toString = f.getMethod(f.env, throwableCls, "toString", "()Ljava/lang/String;");
        jobject str = f.callObject(f.env, ex, toString);
        auto getChars = JniFn<const char*(JNICALL*)(JNIEnv*, jstring, jboolean*)>(
            f.env, JNI_GetStringUTFChars);
        auto release = JniFn<void(JNICALL*)(JNIEnv*, jstring, const char*)>(
            f.env, JNI_ReleaseStringUTFChars);
        jboolean isCopy = JNI_FALSE;
        const char* chars = str ? getChars(f.env, static_cast<jstring>(str), &isCopy) : nullptr;
        if (chars) {
            msg += ": ";
            msg += chars;
            release(f.env, static_cast<jstring>(str), chars);
        }
        f.deleteLocal(f.env, str);
        f.deleteLocal(f.env, ex);
    }
    f.exceptionClear(f.env);
    Log(msg);
}

// 拿到“目标类加载器”：
// 1) 当前线程的 ContextClassLoader；为空则用系统类加载器；
// 2) 用该加载器探测 Minecraft 主类，再取它真正所属的 ClassLoader
//    （Fabric 等环境下 MC 类可能由自定义加载器加载）。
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
        LogCurrentException(f, "未找到 Minecraft 类");
        Log(std::string("未找到 Minecraft 类: ") + mcName);
        f.deleteLocal(f.env, jname);
    }
    return loader;
}

// 把 .class 字节定义到目标类加载器。
// 路径一：sun.misc.Unsafe.defineClass（JDK <= 24 存在）；
// 路径二：ClassLoader.defineClass（protected 方法，JNI 调用不受 Java 访问控制限制，
//         JDK 25+ 上 Unsafe.defineClass 已移除，走这里）。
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
        LogCurrentException(f, "Unsafe.defineClass 失败");
        Log("Unsafe.defineClass 失败，尝试回退");
    } else {
        if (unsafeCls) LogCurrentException(f, "Unsafe.defineClass 不存在");
        Log("Unsafe.defineClass 不存在（JDK 25+ 已移除），改用 ClassLoader.defineClass");
    }

    jclass loaderCls = f.findClass(f.env, "java/lang/ClassLoader");
    jmethodID clDefine = f.getMethod(f.env, loaderCls, "defineClass", "(Ljava/lang/String;[BII)Ljava/lang/Class;");
    jobject cls = f.callObject(f.env, loader, clDefine, jname, jbytes, (jint)0, (jint)bytes.size());
    if (!cls) {
        LogCurrentException(f, "ClassLoader.defineClass 失败");
        Log("ClassLoader.defineClass 也失败");
        return false;
    }
    outClass = static_cast<jclass>(cls);
    Log("ClassLoader.defineClass 成功");
    return true;
}

bool RunPayload(JniFns& f, const std::string& classFile) {
    std::vector<unsigned char> bytes;
    if (!ReadFile(classFile, bytes) || bytes.empty()) {
        Log("无法读取载荷 class 文件: " + classFile);
        return false;
    }
    Log("已读取载荷: " + classFile + " (" + std::to_string(bytes.size()) + " bytes)");

    jobject loader = GetTargetClassLoader(f);

    jclass payload = nullptr;
    if (!DefineClass(f, loader, "com.example.InjectedPayload", bytes, payload)) return false;

    jmethodID init = f.getStaticMethod(f.env, payload, "init", "()V");
    if (!init) {
        ClearException(f);
        Log("载荷类里没有 static init()");
        return false;
    }
    f.callStaticVoid(f.env, payload, init);
    Log("已调用 InjectedPayload.init()");
    return true;
}

}  // namespace

bool InjectJavaPayload(const std::string& classFileUtf8) {
    Log("====== payload_loader 开始 ======");

    // 1. 找到当前进程里已加载的 JVM
#ifdef _WIN32
    void* jvm = LoadedModule("jvm.dll");
#else
    void* jvm = LoadedModule("libjvm.so");
#endif
    if (!jvm) {
        Log("未找到 jvm 模块（目标进程不是 JVM？）");
        return false;
    }
    auto getVms = reinterpret_cast<jint(JNICALL*)(JavaVM**, jsize, jsize*)>(
        Symbol(jvm, "JNI_GetCreatedJavaVMs"));
    if (!getVms) {
        Log("jvm 模块缺少 JNI_GetCreatedJavaVMs 导出");
        return false;
    }
    JavaVM* vm = nullptr;
    jsize count = 0;
    if (getVms(&vm, 1, &count) != JNI_OK || !vm) {
        Log("JNI_GetCreatedJavaVMs 失败");
        return false;
    }

    // 2. 附加当前线程到 JVM
    JNIEnv* env = nullptr;
    if (vm->functions->AttachCurrentThreadAsDaemon(vm, reinterpret_cast<void**>(&env), nullptr) != JNI_OK ||
        !env) {
        Log("AttachCurrentThreadAsDaemon 失败");
        return false;
    }
    Log("已附加到 JVM");

    JniFns f = LoadJniFns(env);

    // 3. 默认载荷路径：本模块同目录下的 InjectedPayload.class
    std::string classFile = classFileUtf8;
    if (classFile.empty()) {
#ifdef _WIN32
        classFile = ModuleDir() + "\\InjectedPayload.class";
#else
        classFile = ModuleDir() + "/InjectedPayload.class";
#endif
    }

    bool ok = RunPayload(f, classFile);

    vm->functions->DetachCurrentThread(vm);
    Log(ok ? "===== payload_loader 成功 =====" : "===== payload_loader 失败 =====");
    return ok;
}
