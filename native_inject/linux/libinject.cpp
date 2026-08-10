// linux/libinject.cpp —— 被 ptrace 注入器 dlopen 进 Minecraft 进程的 .so
//
// dlopen 会执行本文件的构造函数：里面只做一件事——创建并分离一个线程，
// 由该线程完成“附加 JVM + defineClass 注入 Java 载荷”。
// 构造函数本身必须尽快返回，让 dlopen 结束、tracer 恢复目标线程。
#include <pthread.h>
#include <unistd.h>

#include "../shared/payload_loader.h"

namespace {

void* Worker(void*) {
    // 等 dlopen 完全返回、目标线程恢复后再干活
    sleep(1);
    InjectJavaPayload("");  // 默认读取本 .so 同目录的 InjectedPayload.class
    return nullptr;
}

}  // namespace

extern "C" __attribute__((constructor)) void LibInit(void) {
    pthread_t t{};
    if (pthread_create(&t, nullptr, Worker, nullptr) == 0) pthread_detach(t);
}
