// mini_jni.h —— 仅供学习的最小 JNI 声明
//
// 说明：这不是 Oracle 的官方 jni.h，而是根据公开的 JNI 规范手工编写的
// 精简版本，只包含本演示用到的类型和函数。
//
// JNI 的函数表（JNINativeInterface / JNIInvokeInterface）布局由 JVM 规范
// 固定，几十年来从未改变。下面用到的索引已经逐一对照本机
// JDK 21 的官方 jni.h（include/jni.h）核实过：
//   FindClass=6  GetMethodID=33  CallVoidMethod=61  GetStaticMethodID=113
//   CallStaticObjectMethod=114  GetStaticFieldID=144  GetStaticObjectField=145
//   NewStringUTF=167  GetStringUTFChars=169  ReleaseStringUTFChars=170
//   ExceptionCheck=228
//
// 真实项目里请直接使用 JDK 自带的 <jni.h>（include/jni.h + include/win32/jni_md.h）。
#pragma once

#include <windows.h>

#ifndef JNICALL
#define JNICALL __stdcall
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
using jmethodID = void*;
using jfieldID = void*;
using jthrowable = void*;

constexpr jboolean JNI_FALSE = 0;
constexpr jboolean JNI_TRUE = 1;
constexpr jint JNI_OK = 0;
constexpr jint JNI_ERR = -1;

// ---------- JNIEnv 函数表 ----------
// 布局与官方 jni.h 完全一致：前 4 项是保留项，之后按固定顺序排列。
// 我们用 void* fn[] 表示“整张函数表”，再按索引取函数，这样既精简又直观。
struct JNINativeInterface_ {
    void* reserved[4];
    void* fn[231];  // 索引 4..234，覆盖官方完整函数表
};
using JNIEnv = const JNINativeInterface_*;

// 各函数在表中的索引（对照 JDK 21 官方 jni.h 核实）
enum JNIFuncIndex {
    JNI_FindClass              = 6,
    JNI_ExceptionDescribe      = 16,
    JNI_ExceptionClear         = 17,
    JNI_DeleteLocalRef         = 23,
    JNI_GetMethodID            = 33,
    JNI_CallObjectMethod       = 34,
    JNI_CallVoidMethod         = 61,
    JNI_GetStaticMethodID      = 113,
    JNI_CallStaticObjectMethod = 114,
    JNI_GetStaticFieldID       = 144,
    JNI_GetStaticObjectField   = 145,
    JNI_NewStringUTF           = 167,
    JNI_GetStringUTFChars      = 169,
    JNI_ReleaseStringUTFChars  = 170,
    JNI_ExceptionCheck         = 228,
};

// 从函数表中取出指定索引的 JNI 函数（void* -> 函数指针，各主流编译器均支持）
template <typename T>
inline T JniFn(JNIEnv* env, int index) {
    // JNIEnv 本身是指向函数表的指针，JNI 函数的第一个参数是 JNIEnv*
    // （即“指向函数表指针的指针”），所以这里先解一层引用。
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
