#include "dl.h"
#include "rpc.h"
#include "../hook/patch.h"

#include <array>

namespace coremp {
namespace {

constexpr DWORD oldObjectArray = 0xfa4;
constexpr DWORD objectArray = sizeof(DWORD) * (1 + saol::dl::maxObjects);
constexpr DWORD createEntry = 0x12580;

constexpr DWORD allocations[]{0x81f3, 0x8e88, 0x9e2e5};
constexpr DWORD counts[]{0x1249a, 0x124ba, 0x124e6, 0x12e21};
constexpr DWORD slotBounds[]{
    0x2dc7, 0x4715, 0x12437, 0x12507, 0x142d6, 0x19968, 0x199aa, 0x1aef9, 0x1b024,
    0x1b3d0, 0x1b4db, 0x1b5a2, 0x1b942, 0x1ba2e, 0x1baee, 0x1c0a0, 0x6d315, 0x6d32f,
    0x6d505, 0x6d58f, 0x71d98, 0x721f2, 0x72b6a, 0x7312a, 0xa7c57
};
constexpr DWORD surfBounds[]{0x1421d, 0x14253, 0x14294};
constexpr DWORD pointers[]{
    0x2dd9, 0x4727, 0x124b5, 0x1251d, 0x1253c, 0x12557, 0x1258f, 0x12653, 0x126b6,
    0x12745, 0x1278f, 0x127cf, 0x1280f, 0x1284f, 0x128bd, 0x12aa1, 0x12bee, 0x142f0,
    0x199bc, 0x1af09, 0x1b036, 0x1b3eb, 0x1b4ed, 0x1b5be, 0x1b962, 0x1ba43, 0x1bb03,
    0x1c0bd, 0x6d349, 0x6d5ad, 0x71db3, 0x72210, 0x72b88, 0x7314d, 0xa7c69
};
constexpr DWORD secondPointer[]{0x12694, 0x126d3};
constexpr DWORD activeFromPointer[]{
    0x124c2, 0x12752, 0x12795, 0x127d5, 0x12815, 0x12855, 0x128c3, 0x12aa7, 0x12bf4
};
constexpr DWORD worldObjects[]{0x9cba9, 0x9cc8c, 0xa9de0, 0xb34e2};
constexpr DWORD worldDummies[]{0x9cb24, 0x9cc64, 0xa9d78};
constexpr DWORD signedModelLoads[]{0x9cab5, 0x9cb3a, 0x9cbc2, 0xb34d3};
constexpr DWORD pointerNodes[]{0xa9d92};
constexpr DWORD doublePointerNodes[]{0xa9dac};
constexpr DWORD entryNodes[]{0xa9dc6};
constexpr DWORD matrices[]{0xa9e56};

struct Vector {
    float x, y, z;
};

using Create = BOOL (__fastcall *)(void*, void*, WORD, int, Vector, Vector, float);
Create createOriginal;

BOOL __fastcall createObject(void* pool, void*, WORD id, int model, Vector position, Vector rotation, float distance)
{
    return id < saol::dl::maxObjects ? createOriginal(pool, nullptr, id, model, position, rotation, distance) : FALSE;
}

struct Change {
    Writable code;
    DWORD value;
};

}

bool installDLObjects(HMODULE samp)
{
    constexpr DWORD maxObjects = saol::dl::maxObjects;
    auto* image = reinterpret_cast<BYTE*>(samp);
    auto* create = image + createEntry;
    constexpr BYTE prologue[]{0x51, 0x8b, 0x44, 0x24, 0x08};
    if (!mapped(create, sizeof(prologue), samp, true) || std::memcmp(create, prologue, sizeof(prologue)))
        return false;

    std::array<Change, std::size(allocations) + std::size(counts) + std::size(slotBounds) +
                       std::size(surfBounds) + std::size(pointers) + std::size(secondPointer) +
                       std::size(activeFromPointer) + std::size(worldObjects) + std::size(worldDummies) +
                       std::size(signedModelLoads) + std::size(pointerNodes) + std::size(doublePointerNodes) +
                       std::size(entryNodes) + std::size(matrices)> changes{};
    size_t used = 0;
    const auto check = [&](const auto& addresses, auto original, decltype(original) replacement) {
        for (const auto rva : addresses) {
            auto* address = image + rva;
            if (!mapped(address, sizeof(original), samp, true) || std::memcmp(address, &original, sizeof(original)))
                return false;
            changes[used++] = {{address, sizeof(original)}, replacement};
        }
        return true;
    };
    if (!check(allocations, DWORD{0x1f44}, DWORD{sizeof(DWORD) * (1 + 2 * maxObjects)}) ||
        !check(counts, DWORD{1000}, maxObjects) ||
        !check(slotBounds, WORD{1000}, WORD{maxObjects - 1}) ||
        !check(surfBounds, WORD{3000}, WORD{2000 + maxObjects}) ||
        !check(pointers, oldObjectArray, objectArray) ||
        !check(secondPointer, oldObjectArray + sizeof(DWORD), objectArray + sizeof(DWORD)) ||
        !check(activeFromPointer, DWORD{4} - oldObjectArray, DWORD{4} - objectArray) ||
        !check(worldObjects, DWORD{3000}, DWORD{3100}) ||
        !check(worldDummies, DWORD{4000}, DWORD{16000}) ||
        !check(signedModelLoads, BYTE{0xb7}, BYTE{0xbf}) ||
        !check(pointerNodes, DWORD{100000}, DWORD{300000}) ||
        !check(doublePointerNodes, DWORD{8000}, DWORD{210000}) ||
        !check(entryNodes, DWORD{5000}, DWORD{50000}) ||
        !check(matrices, DWORD{6000}, DWORD{20000}))
        return false;

    for (auto& change : changes)
        if (!change.code.open())
            return false;
    Writable entry{create, sizeof(prologue)};
    if (!entry.open())
        return false;

    constexpr size_t relaySize = sizeof(prologue) + 5;
    auto* relay = static_cast<BYTE*>(VirtualAlloc(nullptr, relaySize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!relay)
        return false;
    std::memcpy(relay, prologue, sizeof(prologue));
    relay[sizeof(prologue)] = 0xe9;
    writeWord(relay + sizeof(prologue) + 1, reinterpret_cast<DWORD>(create + sizeof(prologue)) -
                                           reinterpret_cast<DWORD>(relay + relaySize));
    DWORD protection = 0;
    if (!VirtualProtect(relay, relaySize, PAGE_EXECUTE_READ, &protection) ||
        !FlushInstructionCache(GetCurrentProcess(), relay, relaySize)) {
        VirtualFree(relay, 0, MEM_RELEASE);
        return false;
    }

    createOriginal = reinterpret_cast<Create>(relay);
    for (auto& change : changes)
        std::memcpy(change.code.address, &change.value, change.code.size);
    create[0] = 0xe9;
    writeWord(create + 1, reinterpret_cast<DWORD>(&createObject) - reinterpret_cast<DWORD>(create + 5));
    return true;
}

}
