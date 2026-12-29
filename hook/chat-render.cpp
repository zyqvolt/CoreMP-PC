#include "chat-render.h"
#include "chat-content.h"

ChatPainter::~ChatPainter()
{
    if (spriteAtlas_)
        spriteAtlas_->Release();
}

bool ChatPainter::prepare(HMODULE module)
{
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(4), RT_RCDATA);
    const auto data = resource ? LoadResource(module, resource) : nullptr;
    atlasData_ = data ? LockResource(data) : nullptr;
    atlasSize_ = resource ? SizeofResource(module, resource) : 0;
    return atlasData_ && atlasSize_;
}

bool ChatPainter::loadAtlas(IDirect3DDevice9* device)
{
    if (spriteAtlas_ && spriteOwner_ == device)
        return true;
    if (spriteAtlas_) {
        spriteAtlas_->Release();
        spriteAtlas_ = nullptr;
    }
    using LoadTexture = decltype(&D3DXCreateTextureFromFileInMemoryEx);
    const auto d3dx = GetModuleHandleW(L"d3dx9_25.dll");
    const auto load = d3dx ? reinterpret_cast<LoadTexture>(
        reinterpret_cast<void*>(GetProcAddress(d3dx, "D3DXCreateTextureFromFileInMemoryEx"))) : nullptr;
    if (!load || FAILED(load(device, atlasData_, atlasSize_, atlasWidth, atlasHeight, 1, 0, D3DFMT_A8R8G8B8,
                             D3DPOOL_MANAGED, D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, nullptr, nullptr, &spriteAtlas_)))
        return false;
    spriteOwner_ = device;
    return true;
}

void ChatPainter::spriteImage(ID3DXSprite* sprite, const RECT& source, const RECT& area, D3DCOLOR color) const
{
    if (IsRectEmpty(&area))
        return;
    D3DXMATRIX saved, transform;
    if (FAILED(sprite->GetTransform(&saved)))
        return;
    transform = saved;
    transform._11 *= static_cast<float>(area.right - area.left) / (source.right - source.left);
    transform._22 *= static_cast<float>(area.bottom - area.top) / (source.bottom - source.top);
    transform._41 += area.left;
    transform._42 += area.top;
    if (SUCCEEDED(sprite->SetTransform(&transform))) {
        sprite->Draw(spriteAtlas_, &source, nullptr, nullptr, color);
        sprite->SetTransform(&saved);
    }
}

void ChatPainter::emoji(ID3DXSprite* sprite, int index, LONG x, LONG y, LONG size) const
{
    const LONG left = index % emojiColumns * emojiCell;
    const LONG top = index / emojiColumns * emojiCell;
    spriteImage(sprite, {left, top, left + emojiCell, top + emojiCell}, {x, y, x + size, y + size}, 0xffffffff);
}

void ChatPainter::smiley(ID3DXSprite* sprite, const RECT& area, D3DCOLOR color) const
{
    spriteImage(sprite, {smileyLeft, smileyTop, smileyLeft + smileySize, smileyTop + smileySize}, area, color);
}

void ChatPainter::box(ID3DXSprite* sprite, const RECT& area, D3DCOLOR color) const
{
    spriteImage(sprite, {atlasWidth - 2, atlasHeight - 2, atlasWidth - 1, atlasHeight - 1}, area, color);
}

void ChatPainter::roundedBox(ID3DXSprite* sprite, const RECT& area, LONG radius, D3DCOLOR color) const
{
    if (IsRectEmpty(&area))
        return;
    radius = std::min({radius, (area.right - area.left) / 2, (area.bottom - area.top) / 2});
    constexpr LONG corner = 6;
    constexpr LONG left = atlasWidth - 20, top = atlasHeight - 20;
    const LONG x[]{area.left, area.left + radius, area.right - radius, area.right};
    const LONG y[]{area.top, area.top + radius, area.bottom - radius, area.bottom};
    const LONG u[]{left, left + corner, left + corner + 1, left + 2 * corner + 1};
    const LONG v[]{top, top + corner, top + corner + 1, top + 2 * corner + 1};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            spriteImage(sprite, {u[col], v[row], u[col + 1], v[row + 1]}, {x[col], y[row], x[col + 1], y[row + 1]}, color);
}
