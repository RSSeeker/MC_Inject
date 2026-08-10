// windows/hook_dll.cpp —— 被远程线程加载进 Minecraft 进程的 DLL
//
// DllMain 只做最轻量的事：创建并分离一个工作线程（避免 loader lock 里做重活）。
// 工作线程调用 payload_loader：附加 JVM -> defineClass 注入 Java 载荷 -> init()。
#include <windows.h>

#include "../shared/payload_loader.h"

namespace {

DWORD WINAPI Worker(LPVOID) {
    Sleep(1000);
    InjectJavaPayload("");  // 默认读取本 DLL 同目录的 InjectedPayload.class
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
