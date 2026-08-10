cmake_minimum_required(VERSION 3.15)
project(game_debugger LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 注入器（把 debug_hook.dll 远程加载进目标进程）
add_executable(injector src/injector.cpp)
target_link_libraries(injector PRIVATE kernel32 shell32)
target_link_options(injector PRIVATE -static-libgcc -static-libstdc++)

# 注入的调试 DLL（附加 JVM + 本地 TCP 调试通道）
add_library(debug_hook SHARED src/game_bridge.cpp)
set_target_properties(debug_hook PROPERTIES PREFIX "" OUTPUT_NAME debug_hook)
target_include_directories(debug_hook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(debug_hook PRIVATE kernel32 ws2_32)
target_link_options(debug_hook PRIVATE -static-libgcc -static-libstdc++)

# 控制台调试客户端
add_executable(client src/client.cpp)
target_link_libraries(client PRIVATE ws2_32)
target_link_options(client PRIVATE -static-libgcc -static-libstdc++)

# 图形界面调试器（Win32，无第三方依赖）
add_executable(gui WIN32 src/gui.cpp)
target_link_libraries(gui PRIVATE kernel32 user32 gdi32 ws2_32)
target_link_options(gui PRIVATE -static-libgcc -static-libstdc++ -mwindows)
# gui 单独在第二阶段构建（需要 build.ps1 先生成内嵌头 embedded_files.h）
set_target_properties(gui PROPERTIES EXCLUDE_FROM_ALL TRUE)
