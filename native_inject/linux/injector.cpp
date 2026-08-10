// linux/injector.cpp —— ptrace 注入器（x86_64，仅供学习）
//
// 原理：
//   1) PTRACE_ATTACH 挂起目标进程，保存原寄存器；
//   2) 把一段 shellcode（movabs rax, dlopen; call rax; int3）和 .so 路径
//      写到目标当前 RIP 处的内存；
//   3) 修改寄存器（rip 指向 shellcode，rdi=路径，rsi=加载标志），
//      PTRACE_CONT 让目标线程自己执行 dlopen；
//   4) shellcode 里的 int3 触发 SIGTRAP 回到我们手里，
//      恢复原内存与原寄存器，PTRACE_DETACH。
//
// 假设：目标与本程序使用同一个 glibc（共享库在 Linux 上对所有进程映射
// 地址一致），因此本进程里 dlsym("dlopen") 的地址在目标进程同样有效。
//
// 用法：./injector <pid> <libnative_inject.so 的绝对路径>
#include <sys/ptrace.h>
#include <sys/user.h>
#include <sys/wait.h>

#include <unistd.h>
#include <signal.h>
#include <dlfcn.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cstdint>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "用法: %s <pid> <libnative_inject.so 绝对路径>\n", argv[0]);
        return 1;
    }
    const pid_t pid = static_cast<pid_t>(strtol(argv[1], nullptr, 10));
    const std::string soPath = argv[2];

    // 1. 附加（目标需同一 uid，且未被其他进程跟踪；Yama ptrace_scope 可能拦截）
    if (ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) == -1) {
        perror("PTRACE_ATTACH");
        return 1;
    }
    int status = 0;
    if (waitpid(pid, &status, 0) == -1) {
        perror("waitpid(attach)");
        return 1;
    }
    if (!WIFSTOPPED(status)) {
        fprintf(stderr, "目标没有停下来\n");
        ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return 1;
    }
    printf("已附加 PID %d\n", (int)pid);

    // 2. 保存原寄存器
    struct user_regs_struct orig{}, inject{};
    if (ptrace(PTRACE_GETREGS, pid, nullptr, &orig) == -1) {
        perror("PTRACE_GETREGS");
        goto detach;
    }

    // 3. dlopen 地址（同一 glibc 下与目标进程一致）
    void* dlopenAddr = dlsym(RTLD_DEFAULT, "dlopen");
    if (!dlopenAddr) {
        fprintf(stderr, "dlsym(dlopen) 失败\n");
        goto restore_detach;
    }
    printf("dlopen @ 0x%llx\n", (unsigned long long)(uintptr_t)dlopenAddr);

    // 4. shellcode: movabs rax,<dlopen>; call rax; int3
    std::vector<unsigned char> sc(13, 0);
    sc[0] = 0x48;
    sc[1] = 0xB8;  // movabs rax, imm64
    uint64_t dl = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dlopenAddr));
    std::memcpy(&sc[2], &dl, sizeof(dl));
    sc[10] = 0xFF;
    sc[11] = 0xD0;  // call rax
    sc[12] = 0xCC;  // int3 -> 让 tracer 重新拿到控制权

    const uint64_t scAddr = orig.rip;
    const uint64_t pathAddr = scAddr + sc.size();
    const size_t regionBytes = sc.size() + soPath.size() + 1;
    const size_t words = (regionBytes + 7) / 8;

    // 5. 保存将被覆盖的内存，写入 shellcode 和路径
    std::vector<unsigned long> saved(words, 0);
    size_t savedCount = 0;
    for (size_t i = 0; i < words; ++i) {
        errno = 0;
        long w = ptrace(PTRACE_PEEKDATA, pid, reinterpret_cast<void*>(scAddr + i * 8), nullptr);
        if (w == -1 && errno) {
            perror("PTRACE_PEEKDATA");
            goto restore_detach;
        }
        saved[i] = static_cast<unsigned long>(w);
        savedCount = i + 1;
    }
    auto pokeBytes = [&](uint64_t addr, const unsigned char* data, size_t len) -> bool {
        for (size_t i = 0; i < len; i += 8) {
            unsigned long chunk = 0;
            for (size_t j = 0; j < 8 && i + j < len; ++j)
                chunk |= static_cast<unsigned long>(data[i + j]) << (8 * j);
            if (ptrace(PTRACE_POKEDATA, pid, reinterpret_cast<void*>(addr + i),
                       reinterpret_cast<void*>(chunk)) == -1) {
                perror("PTRACE_POKEDATA");
                return false;
            }
        }
        return true;
    };
    if (!pokeBytes(scAddr, sc.data(), sc.size())) goto restore_detach;
    std::vector<unsigned char> pathBuf(soPath.begin(), soPath.end());
    pathBuf.push_back(0);
    if (!pokeBytes(pathAddr, pathBuf.data(), pathBuf.size())) goto restore_detach;

    // 6. 设置寄存器：rip 指向 shellcode；rdi=路径；rsi=RTLD_NOW|RTLD_GLOBAL
    inject = orig;
    inject.rip = scAddr;
    inject.rdi = pathAddr;
    inject.rsi = static_cast<unsigned long>(RTLD_NOW | RTLD_GLOBAL);
    if (ptrace(PTRACE_SETREGS, pid, nullptr, &inject) == -1) {
        perror("PTRACE_SETREGS");
        goto restore_detach;
    }

    // 7. 继续执行，等待 int3 触发 SIGTRAP
    if (ptrace(PTRACE_CONT, pid, nullptr, nullptr) == -1) {
        perror("PTRACE_CONT");
        goto restore_detach;
    }
    bool trapped = false;
    for (int i = 0; i < 20; ++i) {
        status = 0;
        if (waitpid(pid, &status, 0) == -1) {
            perror("waitpid(run)");
            break;
        }
        if (WIFEXITED(status) || WIFSIGNALED(status)) {
            fprintf(stderr, "目标进程退出/崩溃\n");
            break;
        }
        if (WIFSTOPPED(status) && WSTOPSIG(status) == SIGTRAP) {
            trapped = true;
            break;
        }
        if (WIFSTOPPED(status)) {
            // 其他信号（如 JVM 的定时信号）转发后继续
            ptrace(PTRACE_CONT, pid, nullptr, reinterpret_cast<void*>(
                       static_cast<long>(WSTOPSIG(status))));
        }
    }

    struct user_regs_struct after{};
    if (ptrace(PTRACE_GETREGS, pid, nullptr, &after) == 0) {
        if (trapped && after.rax != 0)
            printf("dlopen 成功，模块句柄 0x%llx\n", (unsigned long long)after.rax);
        else
            fprintf(stderr, "dlopen 返回 NULL 或未触发 SIGTRAP，注入可能失败\n");
    }

restore_detach:
    // 8. 恢复被覆盖的内存和原寄存器，分离（分离即恢复运行）
    for (size_t i = 0; i < savedCount; ++i)
        ptrace(PTRACE_POKEDATA, pid, reinterpret_cast<void*>(scAddr + i * 8),
               reinterpret_cast<void*>(saved[i]));
    ptrace(PTRACE_SETREGS, pid, nullptr, &orig);
detach:
    ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
    printf("已分离\n");
    return 0;
}
