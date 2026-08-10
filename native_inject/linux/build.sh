#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build

# 编译 Java 载荷，并把 .class 放到 .so 同目录
rm -rf /tmp/native_inject_payload
mkdir -p /tmp/native_inject_payload
# --release 17: 载荷 class 文件版本兼容 JDK 17+
javac --release 17 -encoding UTF-8 -d /tmp/native_inject_payload ../shared/InjectedPayload.java
cp /tmp/native_inject_payload/com/example/InjectedPayload.class build/

echo ""
echo "Build OK:"
echo "  injector  $PWD/build/injector"
echo "  libinject $PWD/build/libnative_inject.so"
echo "  payload   $PWD/build/InjectedPayload.class"
