#include "dl.h"
#include "rpc.h"
#include "../hook/patch.h"

namespace coremp {
namespace {

constexpr DWORD originalFrameName = 0x72fa50, originalEffects = 0x6f9fd0;
using StreamRead = void* (*)(void*, DWORD, void*, int, int);
BYTE* client;

void* readFrameName(void* stream, DWORD length, void* object, int offset, int size)
{
    if (length > 23)
        return nullptr;
    return reinterpret_cast<StreamRead>(originalFrameName)(stream, length, object, offset, size);
}

void* readEffects(void* stream, DWORD length, void* object, int offset, int size)
{
    if (!client[0x15156c])
        return reinterpret_cast<StreamRead>(originalEffects)(stream, length, object, offset, size);

    if (length < sizeof(DWORD) || length > 1024 * 1024)
        return nullptr;
    try {
        saol::dl::Bytes bytes(length);
        using Read = DWORD (*)(void*, void*, DWORD);
        if (reinterpret_cast<Read>(client + 0xb15b0)(stream, bytes.data(), length) != length)
            return nullptr;
        const auto effects = saol::dl::supportedEffects(saol::dl::Reader(bytes.data(), length * 8));
        if (!effects)
            return nullptr;
        if (*effects) {
            using Parse = void (*)(const void*, DWORD, void*);
            reinterpret_cast<Parse>(client + 0xb6240)(bytes.data(), length, object);
        }
        return stream;
    } catch (...) {
        return nullptr;
    }
}

bool patchRenderWare()
{
    const auto game = GetModuleHandleW(nullptr);
    auto* frameName = reinterpret_cast<BYTE*>(0x72fad6);
    auto* effects = reinterpret_cast<BYTE*>(0x6fa996);
    if (reinterpret_cast<DWORD>(game) != 0x400000 ||
        !mapped(frameName, sizeof(DWORD), game, true) || !mapped(effects, sizeof(DWORD), game, true))
        return false;
    const auto frameReader = reinterpret_cast<DWORD>(&readFrameName);
    const auto effectReader = reinterpret_cast<DWORD>(&readEffects);
    if (readWord(frameName) == frameReader && readWord(effects) == effectReader)
        return true;
    if (readWord(frameName) != originalFrameName || readWord(effects) != originalEffects)
        return false;

    Writable frame{frameName, sizeof(DWORD)}, effect{effects, sizeof(DWORD)};
    if (!frame.open() || !effect.open())
        return false;
    writeWord(frameName, frameReader);
    writeWord(effects, effectReader);
    return true;
}

BOOL installRenderWare()
{
    if (!patchRenderWare())
        OutputDebugStringA("CoreMP could not install the 0.3.DL RenderWare callbacks.\r\n");
    return TRUE;
}

}

bool installDLModels(HMODULE samp)
{
    auto* image = reinterpret_cast<BYTE*>(samp);
    auto* patch = image + 0xaa117;
    constexpr BYTE success[]{0xb8, 1, 0, 0, 0, 0x5b, 0x83, 0xc4, 0x44, 0xc3};
    if (!mapped(patch, sizeof(success), samp, true) || std::memcmp(patch, success, sizeof(success)))
        return false;
    Writable installation{patch, 5};
    if (!installation.open())
        return false;
    client = image;
    patch[0] = 0xe8;
    writeWord(patch + 1, reinterpret_cast<DWORD>(&installRenderWare) - reinterpret_cast<DWORD>(patch + 5));
    patchRenderWare();
    return true;
}

}
