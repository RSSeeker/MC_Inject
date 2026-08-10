cmake_minimum_required(VERSION 3.15)
project(native_inject_linux LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ptrace 注入器
add_executable(injector injector.cpp)
target_link_libraries(injector PRIVATE dl)

# 被注入的共享库（构造函数里起线程做 JNI 注入）
add_library(libinject SHARED libinject.cpp ../shared/payload_loader.cpp)
set_target_properties(libinject PROPERTIES PREFIX "lib" OUTPUT_NAME native_inject)
target_include_directories(libinject PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../shared)
target_link_libraries(libinject PRIVATE dl pthread)
