// mini_jni.h —— 仅供学习的最小 JNI 声明
// 函数表索引已对照 JDK 21 官方 jni.h 核实。
#pragma once

#ifdef _WIN32
#define JNICALL __stdcall
#else
#define JNICALL
#endif

using jboolean = unsigned char;
using jbyte = signed char;
using jshort = short;
using jint = int;
using jlong = long long;
using jfloat = float;
using jdouble = double;
using jsize = int;

using jobject = void*;
using jclass = void*;
using jstring = void*;
using jbyteArray = void*;
using jmethodID = void*;
using jfieldID = void*;
using jthrowable = void*;

constexpr jboolean JNI_FALSE = 0;
constexpr jboolean JNI_TRUE = 1;
constexpr jint JNI_OK = 0;
constexpr jint JNI_ERR = -1;

struct JNINativeInterface_ {
    void* reserved[4];
    void* fn[231];
};
using JNIEnv = const JNINativeInterface_*;

enum JNIFuncIndex {
    JNI_FindClass              = 6,
    JNI_ExceptionOccurred      = 15,
    JNI_ExceptionDescribe      = 16,
    JNI_ExceptionClear         = 17,
    JNI_DeleteLocalRef         = 23,
    JNI_GetMethodID            = 33,
    JNI_CallObjectMethod       = 34,
    JNI_CallVoidMethod         = 61,
    JNI_GetStaticMethodID      = 113,
    JNI_CallStaticObjectMethod = 114,
    JNI_CallStaticVoidMethod   = 141,
    JNI_GetStaticFieldID       = 144,
    JNI_GetStaticObjectField   = 145,
    JNI_NewStringUTF           = 167,
    JNI_GetStringUTFChars      = 169,
    JNI_ReleaseStringUTFChars  = 170,
    JNI_NewByteArray           = 176,
    JNI_SetByteArrayRegion     = 208,
    JNI_ExceptionCheck         = 228,
};

template <typename T>
inline T JniFn(JNIEnv* env, int index) {
    return reinterpret_cast<T>((*env)->fn[index - 4]);
}

struct JavaVM_;
using JavaVM = JavaVM_;

struct JNIInvokeInterface_ {
    void* reserved[3];
    jint (JNICALL* DestroyJavaVM)(JavaVM* vm);
    jint (JNICALL* AttachCurrentThread)(JavaVM* vm, void** penv, void* args);
    jint (JNICALL* DetachCurrentThread)(JavaVM* vm);
    jint (JNICALL* GetEnv)(JavaVM* vm, void** penv, jint version);
    jint (JNICALL* AttachCurrentThreadAsDaemon)(JavaVM* vm, void** penv, void* args);
};

struct JavaVM_ {
    const JNIInvokeInterface_* functions;
};
