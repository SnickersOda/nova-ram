x86_64-w64-mingw32-windres res.rc -O coff -o res.o
x86_64-w64-mingw32-g++ -std=c++17 -Os -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -static -static-libgcc -mwindows -s -Wl,--gc-sections -Wl,--dynamicbase -Wl,--nxcompat -o "NOVA RAM.exe" nova.cpp res.o -lgdi32 -luser32 -lshell32 -ladvapi32 -lpsapi -ldwmapi -lkernel32
