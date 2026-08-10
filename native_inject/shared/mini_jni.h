// mini_jni.h —— 仅供学习的最小 JNI 声明（跨平台：Windows / Linux）
//
// 这不是 Oracle 的官方 jni.h，而是根据公开 JNI 规范手工编写的精简版本。
// JNI 函数表（JNINativeInterface / JNIInvokeInterface）布局由 JVM 规范固定，
// 下面用到的索引已对照 JDK 21 官方 jni.h 逐一核实：
//   FindClass=6  ExceptionDescribe=16  ExceptionClear=17  DeleteLocalRef=23
//   GetMethodID=33  CallObjectMethod=34  CallVoidMethod=61
//   GetStaticMethodID=113  CallStaticObjectMethod=114  CallStaticVoidMethod=141
//   GetStaticFieldID=144  GetStaticObjectField=145  NewStringUTF=167
//   GetStringUTFChars=169  ReleaseStringUTFChars=170  NewByteArray=176
//   SetByteArrayRegion=208  ExceptionCheck=228
// 真实项目请直接使用 JDK 自带的 <jni.h>。
#pragma once

#ifdef _WIN32
#define JNICALL __stdcall
#else
#define JNICALL
#endif

// ---------- 基础类型 ----------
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

// ---------- JNIEnv 函数表 ----------
struct JNINativeInterface_ {
    void* reserved[4];
    void* fn[231];  // 索引 4..234，覆盖官方完整函数表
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

// JNIEnv 本身是指向函数表的指针，JNI 函数第一个参数是 JNIEnv*，先解一层引用
template <typename T>
inline T JniFn(JNIEnv* env, int index) {
    return reinterpret_cast<T>((*env)->fn[index - 4]);
}

// ---------- JavaVM（JNIInvokeInterface）----------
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
