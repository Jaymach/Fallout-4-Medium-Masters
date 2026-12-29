#!/bin/sh
# MinGW-w64 build. "sh build.sh test" also makes the test build and the harness, in build/
set -e
mkdir -p build
C="x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -static -static-libgcc -static-libstdc++"
$C -shared -s -o build/MediumMasters.dll src/MediumMasters.cpp -lshell32
if [ "$1" = test ]; then
  $C -shared -DMM_TEST -o build/MediumMasters_test.dll src/MediumMasters.cpp -lshell32
  $C -shared -o build/f4se_1_11_240_fake.dll test/fake_f4se.cpp
  $C -Wno-cast-function-type -Wl,--image-base,0x10000000 -o build/harness.exe test/harness.cpp
fi
