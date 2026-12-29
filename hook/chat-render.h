#pragma once

#include <d3dx9.h>

class ChatPainter {
public:
    ChatPainter() = default;
    ~ChatPainter();
    ChatPainter(const ChatPainter&) = delete;
    ChatPainter& operator=(const ChatPainter&) = delete;
    bool prepare(HMODULE module);
    bool loadAtlas(IDirect3DDevice9* device);
    void emoji(ID3DXSprite* sprite, int index, LONG x, LONG y, LONG size) const;
    void smiley(ID3DXSprite* sprite, const RECT& area, D3DCOLOR color) const;
    void box(ID3DXSprite* sprite, const RECT& area, D3DCOLOR color) const;
    void roundedBox(ID3DXSprite* sprite, const RECT& area, LONG radius, D3DCOLOR color) const;

private:
    void spriteImage(ID3DXSprite* sprite, const RECT& source, const RECT& area, D3DCOLOR color) const;

    const void* atlasData_ = nullptr;
    DWORD atlasSize_ = 0;
    IDirect3DDevice9* spriteOwner_ = nullptr;
    IDirect3DTexture9* spriteAtlas_ = nullptr;
};
