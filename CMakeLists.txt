cmake_minimum_required(VERSION 3.15)
project(mc_inject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 注入器：把 hook_dll.dll 远程加载进目标进程（Minecraft 的 javaw.exe）
add_executable(injector src/injector/main.cpp)
target_link_libraries(injector PRIVATE kernel32 shell32)
target_link_options(injector PRIVATE -static-libgcc -static-libstdc++)

# 被注入的 DLL：加载后附加到 JVM，通过 JNI 调用 Java 代码
add_library(hook_dll SHARED src/hook_dll/dllmain.cpp)
set_target_properties(hook_dll PROPERTIES PREFIX "" OUTPUT_NAME hook_dll)
target_link_libraries(hook_dll PRIVATE kernel32)
target_link_options(hook_dll PRIVATE -static-libgcc -static-libstdc++)
