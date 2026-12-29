#pragma once

#include <windows.h>
#include <d3d9.h>
#include "../launcher/chat-settings.h"

bool prepareChat(HMODULE module, HMODULE assets, bool r5, DWORD original, saol::ChatSettings options);
void setChatWindowProcedure(WNDPROC original);
void setChatEditRenderer(const BYTE* original);
LRESULT CALLBACK chatWindow(HWND window, UINT message, WPARAM key, LPARAM position);
void __fastcall drawChat(void* chat, void*);
void __fastcall drawChatEdit(BYTE* edit, void*, IDirect3DDevice9* device, float elapsed);

inline constexpr BYTE chatDrawStart[]{0x56, 0x8b, 0xf1, 0x8b, 0x86, 0x1e, 0x01, 0x00, 0x00, 0x85, 0xc0};
inline constexpr BYTE chatEditStart[]{0x83, 0xec, 0x2c, 0x56, 0x8b, 0xf1, 0x8a, 0x46, 0x04, 0x84, 0xc0};
