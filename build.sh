#!/bin/sh
# MinGW-w64 build; add -DMM_TEST for the test-harness build
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -shared -static -static-libgcc -static-libstdc++ -s -o MediumMasters.dll src/MediumMasters.cpp -lshell32
