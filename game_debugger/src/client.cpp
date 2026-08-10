// client.cpp —— game_debugger 控制台客户端
// 用法：
//   client.exe help
//   client.exe info
//   client.exe health 20
//   不带参数进入交互模式
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_port = 27615;

std::string SendCommand(const std::string& cmd) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return "WSAStartup failed";
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return "socket failed";

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<u_short>(g_port));
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return "连接失败：游戏未注入，或调试通道还没开启（等 1~2 秒再试）";
    }

    send(s, cmd.data(), static_cast<int>(cmd.size()), 0);
    shutdown(s, SD_SEND);

    std::string out;
    char buf[65536];
    int n = 0;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) out.append(buf, n);
    closesocket(s);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            g_port = std::atoi(argv[++i]);
        }
    }

    if (argc > 1 && std::strcmp(argv[1], "--port") != 0) {
        // 一次性命令：把所有参数拼起来
        std::string cmd;
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--port") == 0) {
                ++i;  // 跳过端口值
                continue;
            }
            if (!cmd.empty()) cmd += ' ';
            cmd += argv[i];
        }
        printf("%s\n", SendCommand(cmd).c_str());
        return 0;
    }

    // 交互模式
    printf("game_debugger client (127.0.0.1:%d)，输入 help 查看命令，quit 退出\n", g_port);
    char line[4096];
    for (;;) {
        printf("dbg> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        std::string cmd(line);
        while (!cmd.empty() && (cmd.back() == '\n' || cmd.back() == '\r')) cmd.pop_back();
        if (cmd.empty()) continue;
        if (cmd == "quit" || cmd == "exit") break;
        printf("%s\n", SendCommand(cmd).c_str());
    }
    return 0;
}
