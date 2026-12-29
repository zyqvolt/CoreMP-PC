#pragma once

#include <windows.h>

#include <cstdint>
#include <cstring>

namespace coremp {

inline bool mapped(const void* address, size_t size, HMODULE owner, bool code = false)
{
    MEMORY_BASIC_INFORMATION range{};
    if (!VirtualQuery(address, &range, sizeof(range)) || range.AllocationBase != owner ||
        range.State != MEM_COMMIT || (range.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    const auto offset = reinterpret_cast<uintptr_t>(address) - reinterpret_cast<uintptr_t>(range.BaseAddress);
    return size <= range.RegionSize - offset &&
           (!code || (range.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)));
}

struct Writable {
    BYTE* address;
    size_t size;
    DWORD was = 0;

    bool open() { return VirtualProtect(address, size, PAGE_EXECUTE_READWRITE, &was); }

    ~Writable()
    {
        if (was) {
            DWORD unused = 0;
            FlushInstructionCache(GetCurrentProcess(), address, size);
            VirtualProtect(address, size, was, &unused);
        }
    }
};

inline DWORD readWord(const BYTE* bytes)
{
    DWORD result;
    std::memcpy(&result, bytes, sizeof(result));
    return result;
}

inline void writeWord(BYTE* bytes, DWORD word)
{
    std::memcpy(bytes, &word, sizeof(word));
}

inline DWORD callTarget(const BYTE* opcode)
{
    return reinterpret_cast<DWORD>(opcode + 5) + readWord(opcode + 1);
}

}
