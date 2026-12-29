#pragma once

#include <windows.h>

bool prepareSplash(HMODULE module);
void __cdecl renderSplash();
void __cdecl renderLoadingBar();

constexpr DWORD splashAddress = 0x58ff60;
constexpr DWORD loadingBarAddress = 0x590370;
