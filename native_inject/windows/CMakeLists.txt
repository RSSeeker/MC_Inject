cmake_minimum_required(VERSION 3.15)
project(native_inject_windows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# 注入器
add_executable(injector injector.cpp)
target_link_libraries(injector PRIVATE kernel32 shell32)
target_link_options(injector PRIVATE -static-libgcc -static-libstdc++)

# 被注入的 DLL
add_library(hook_dll SHARED hook_dll.cpp ../shared/payload_loader.cpp)
set_target_properties(hook_dll PROPERTIES PREFIX "" OUTPUT_NAME hook_dll)
target_include_directories(hook_dll PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../shared)
target_link_libraries(hook_dll PRIVATE kernel32)
target_link_options(hook_dll PRIVATE -static-libgcc -static-libstdc++)
