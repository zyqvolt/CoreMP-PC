#include "splash.h"
#include "chat.h"
#include "patch.h"
#include "../dl/dl.h"
#include "../launcher/sha256.h"

#include <array>
#include <cstring>
#include <cwchar>

namespace {

using coremp::Writable;
using coremp::callTarget;
using coremp::mapped;
using coremp::readWord;
using coremp::writeWord;

HMODULE hookModule;

constexpr DWORD textRva = 0xe596c;
constexpr DWORD dlEnabled = 1u << 5;
constexpr char dlStartup[] = "{FFFFFF}SA-MP {B9C9BF}0.3.DL-R1 {FFFFFF}Started";
constexpr char dlBrandedStartup[] = "{FFFFFF}SA-MP {B9C9BF}0.3.DL-R1 {F28C18}CoreMP modification {FFFFFF}Started";
struct Client {
    const char* sha256;
    DWORD first, second, startup, drawCall, draw;
    DWORD window, integrityCount, editCall, editDraw;
    bool r5;
    const char* original;
    const char* branded;
};

constexpr Client clients[] = {
    {"9c9b2cc31a4ced6967420b1880c096b5c4e7630e227aa379be4019c21b6fddc1",
     0x83fa, 0xb7c5, 0x67970, 0x75372, 0x67680, 0x60ee0, 0x26e918, 0x90126, 0x8ecf0, false,
     "{FFFFFF}SA-MP {B9C9BF}0.3.7-R3 {FFFFFF}Started",
     "{FFFFFF}SA-MP {B9C9BF}0.3.7-R3 {F28C18}CoreMP modification {FFFFFF}Started"},
    {"b72b5dbe725f81864ca3f78bc7063bda56cc05fc7188af822fa7a754432553a2",
     0x876a, 0xbaff, 0x680f0, 0x75a81, 0x67e00, 0x61650, 0x26ebd0, 0x90836, 0x8f400, true,
     "{FFFFFF}SA-MP {B9C9BF}0.3.7-R5 {FFFFFF}Started",
     "{FFFFFF}SA-MP {B9C9BF}0.3.7-R5 {F28C18}CoreMP modification {FFFFFF}Started"}
};

enum RemoteEvent { onFoot, inCar, passenger, death, remoteEventCount };

struct CallSite {
    DWORD address, target;
};

constexpr CallSite remoteCalls[][remoteEventCount] = {
    {{0xa677, 0x16bb0}, {0xa950, 0x16c90}, {0x9a72, 0x16d80}, {0x10a8a, 0x16eb0}},
    {{0xa9db, 0x17260}, {0xacb4, 0x17340}, {0x9de6, 0x17440}, {0x10dce, 0x17570}}
};

std::array<const BYTE*, remoteEventCount> remoteHandlers{};
size_t remotePedOffset;

template<RemoteEvent event, class... Args>
void __fastcall handleRemoteEvent(const BYTE* remote, void*, Args... args)
{
    constexpr size_t playerState = 0x10a;
    constexpr BYTE dead = 32;
    if (remote[playerState] == dead || !readWord(remote + remotePedOffset))
        return;

    using Handler = void (__fastcall *)(const BYTE*, void*, Args...);
    reinterpret_cast<Handler>(remoteHandlers[event])(remote, nullptr, args...);
}

bool patchRemoteDeath(HMODULE module, bool r5)
{
    auto* base = reinterpret_cast<BYTE*>(module);
    const auto& sites = remoteCalls[r5];
    const DWORD hooks[]{
        reinterpret_cast<DWORD>(&handleRemoteEvent<onFoot, const void*, DWORD>),
        reinterpret_cast<DWORD>(&handleRemoteEvent<inCar, const void*, DWORD>),
        reinterpret_cast<DWORD>(&handleRemoteEvent<passenger, const void*>),
        reinterpret_cast<DWORD>(&handleRemoteEvent<death>)
    };
    std::array<Writable, remoteEventCount> calls{};
    for (size_t i = 0; i < calls.size(); ++i) {
        auto* site = base + sites[i].address;
        const auto* target = base + sites[i].target;
        if (!mapped(site, 5, module, true) || *site != 0xe8 || callTarget(site) != reinterpret_cast<DWORD>(target) ||
            !mapped(target, 1, module, true))
            return false;
        calls[i] = {site + 1, sizeof(DWORD)};
    }
    for (auto& call : calls)
        if (!call.open())
            return false;
    remotePedOffset = r5 ? 0x1dd : 0;
    for (size_t i = 0; i < calls.size(); ++i) {
        remoteHandlers[i] = base + sites[i].target;
        writeWord(calls[i].address, hooks[i] - reinterpret_cast<DWORD>(calls[i].address + sizeof(DWORD)));
    }
    return true;
}

constexpr DWORD localPedAddress = 0xb7cd98;
constexpr DWORD pedSayAddress = 0x5effe0;

SHORT __fastcall sayWhileFalling(const BYTE* ped, void*, WORD context, DWORD delay, float probability,
                                bool overrideSilence, bool forceAudible, bool frontEnd)
{
    constexpr size_t pedFlags = 0x46c, moveState = 0x534, healthOffset = 0x540;
    constexpr DWORD standing = 0x1, wasStanding = 0x2, inVehicle = 0x100, landing = 0x400;
    constexpr DWORD walking = 4, sprinting = 7;
    if (ped && reinterpret_cast<DWORD>(ped) == readWord(reinterpret_cast<const BYTE*>(localPedAddress))) {
        const auto flags = readWord(ped + pedFlags);
        const auto movement = readWord(ped + moveState);
        float health;
        std::memcpy(&health, ped + healthOffset, sizeof(health));
        if ((flags & (standing | wasStanding | inVehicle | landing)) == (standing | wasStanding) &&
            movement >= walking && movement <= sprinting && health > 0.0f)
            return -1;
    }
    using Say = SHORT (__fastcall *)(const BYTE*, void*, WORD, DWORD, float, bool, bool, bool);
    return reinterpret_cast<Say>(pedSayAddress)(ped, nullptr, context, delay, probability,
                                                overrideSilence, forceAudible, frontEnd);
}

bool patchLocalFallSpeech(HMODULE gta)
{
    constexpr DWORD inAirVtable = 0x8704d8, processPed = 0x680600;
    constexpr size_t processPedSlot = 7, searchSize = 0x120;
    constexpr BYTE sayStart[]{0x8b, 0x44, 0x24, 0x04, 0x66, 0x85, 0xc0};
    auto* start = reinterpret_cast<BYTE*>(processPed);
    const auto* method = reinterpret_cast<const BYTE*>(inAirVtable + processPedSlot * sizeof(DWORD));
    const auto* say = reinterpret_cast<const BYTE*>(pedSayAddress);
    if (reinterpret_cast<DWORD>(gta) != 0x400000 || !mapped(method, sizeof(DWORD), gta) ||
        readWord(method) != processPed || !mapped(start, searchSize, gta, true) ||
        !mapped(say, sizeof(sayStart), gta, true) || std::memcmp(say, sayStart, sizeof(sayStart)) ||
        !mapped(reinterpret_cast<const BYTE*>(localPedAddress), sizeof(DWORD), gta))
        return false;

    BYTE* call = nullptr;
    for (auto* candidate = start; candidate + 5 <= start + searchSize; ++candidate) {
        if (*candidate != 0xe8 || callTarget(candidate) != pedSayAddress)
            continue;
        if (call)
            return false;
        call = candidate;
    }
    if (!call)
        return false;
    Writable operand{call + 1, sizeof(DWORD)};
    if (!operand.open())
        return false;
    writeWord(operand.address, reinterpret_cast<DWORD>(&sayWhileFalling) - reinterpret_cast<DWORD>(call + 5));
    return true;
}

bool chatSite(BYTE* base, DWORD rva, DWORD chat)
{
    const auto* operand = base + rva;
    return mapped(operand - 1, 11, reinterpret_cast<HMODULE>(base), true) &&
           operand[-1] == 0x68 && readWord(operand) == reinterpret_cast<DWORD>(base + textRva) &&
           operand[4] == 0x50 && operand[5] == 0xe8 && callTarget(operand + 5) == reinterpret_cast<DWORD>(base + chat);
}

bool patchStartupText(HMODULE module, const Client& client, const char* replacement)
{
    auto* base = reinterpret_cast<BYTE*>(module);
    const auto length = std::strlen(client.original) + 1;
    if (!mapped(base + textRva, length, module) || std::memcmp(base + textRva, client.original, length) ||
        !chatSite(base, client.first, client.startup) || !chatSite(base, client.second, client.startup))
        return false;
    Writable first{base + client.first, sizeof(DWORD)}, second{base + client.second, sizeof(DWORD)};
    if (!first.open() || !second.open())
        return false;
    const auto text = reinterpret_cast<DWORD>(replacement);
    writeWord(first.address, text);
    writeWord(second.address, text);
    return true;
}

void patchChatInput(HMODULE module, const Client& client)
{
    auto* base = reinterpret_cast<BYTE*>(module);
    auto* window = base + client.window;
    constexpr BYTE following[]{0x83, 0xec, 0x10, 0x83, 0xf8, 0x0a};
    if (!mapped(window, 5 + sizeof(following), module, true) || window[0] != 0xa1 ||
        readWord(window + 1) != reinterpret_cast<DWORD>(base + client.integrityCount) ||
        std::memcmp(window + 5, following, sizeof(following)))
        return;
    auto* relay = static_cast<BYTE*>(VirtualAlloc(nullptr, 10, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!relay)
        return;
    std::memcpy(relay, window, 5);
    relay[5] = 0xe9;
    writeWord(relay + 6, reinterpret_cast<DWORD>(window + 5) - reinterpret_cast<DWORD>(relay + 10));
    DWORD protection = 0;
    Writable entry{window, 5};
    if (!VirtualProtect(relay, 10, PAGE_EXECUTE_READ, &protection) ||
        !FlushInstructionCache(GetCurrentProcess(), relay, 10) || !entry.open()) {
        VirtualFree(relay, 0, MEM_RELEASE);
        return;
    }
    setChatWindowProcedure(reinterpret_cast<WNDPROC>(relay));
    window[0] = 0xe9;
    writeWord(window + 1, reinterpret_cast<DWORD>(&chatWindow) - reinterpret_cast<DWORD>(window + 5));

    auto* site = base + client.editCall;
    auto* draw = base + client.editDraw;
    if (!mapped(site, 5, module, true) || *site != 0xe8 || callTarget(site) != reinterpret_cast<DWORD>(draw) ||
        !mapped(draw, sizeof(chatEditStart), module, true) || std::memcmp(draw, chatEditStart, sizeof(chatEditStart)))
        return;
    Writable call{site + 1, sizeof(DWORD)};
    if (call.open()) {
        setChatEditRenderer(draw);
        writeWord(call.address, reinterpret_cast<DWORD>(&drawChatEdit) - reinterpret_cast<DWORD>(site + 5));
    }
}

bool patchChat(HMODULE module, const Client& client, saol::ChatSettings options)
{
    auto* base = reinterpret_cast<BYTE*>(module);
    auto* site = base + client.drawCall;
    auto* draw = base + client.draw;
    if (!mapped(site, 5, module, true) || *site != 0xe8 || callTarget(site) != reinterpret_cast<DWORD>(draw) ||
        !mapped(draw, sizeof(chatDrawStart), module, true) || std::memcmp(draw, chatDrawStart, sizeof(chatDrawStart)))
        return false;
    Writable call{site + 1, sizeof(DWORD)};
    if (!call.open() || !prepareChat(module, hookModule, client.r5, client.draw, options))
        return false;
    patchChatInput(module, client);
    writeWord(call.address, reinterpret_cast<DWORD>(&drawChat) - reinterpret_cast<DWORD>(site + 5));
    return true;
}

DWORD preference(const wchar_t* key, DWORD fallback)
{
    DWORD value, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\CoreMP", key, RRF_RT_REG_DWORD,
                     nullptr, &value, &size) == ERROR_SUCCESS)
        return value;
    return fallback;
}

bool patchSplash(HMODULE gta)
{
    auto* start = reinterpret_cast<BYTE*>(0x5904d0);
    auto* end = reinterpret_cast<BYTE*>(0x590f50);
    if (reinterpret_cast<DWORD>(gta) != 0x400000 || !mapped(start, end - start, gta, true) ||
        !mapped(reinterpret_cast<void*>(splashAddress), 16, gta, true) ||
        !mapped(reinterpret_cast<void*>(loadingBarAddress), 16, gta, true))
        return false;

    struct Call {
        BYTE* site;
        DWORD replacement;
    };
    std::array<Call, 24> calls{};
    size_t count = 0;
    bool hasNext = false, hasDisplay = false, hasBar = false;
    for (auto* site = start; site + 5 <= end; ++site) {
        if (*site != 0xe8)
            continue;
        const auto target = callTarget(site);
        if (target != splashAddress && target != loadingBarAddress)
            continue;
        if (count == calls.size())
            return false;
        if (target == splashAddress) {
            hasNext |= site < reinterpret_cast<BYTE*>(0x590530);
            hasDisplay |= site >= reinterpret_cast<BYTE*>(0x590570);
            calls[count++] = {site, reinterpret_cast<DWORD>(&renderSplash)};
        } else {
            hasBar = true;
            calls[count++] = {site, reinterpret_cast<DWORD>(&renderLoadingBar)};
        }
        site += 4;
    }
    if (!hasNext || !hasDisplay || !hasBar || !prepareSplash(hookModule))
        return false;

    Writable code{start, static_cast<size_t>(end - start)};
    if (!code.open())
        return false;
    for (size_t i = 0; i < count; ++i)
        writeWord(calls[i].site + 1, calls[i].replacement - reinterpret_cast<DWORD>(calls[i].site + 5));
    return true;
}

std::optional<saol::Digest> clientHash(HMODULE module)
{
    wchar_t file[32768];
    const auto length = GetModuleFileNameW(module, file, static_cast<DWORD>(std::size(file)));
    if (!length || length >= std::size(file))
        return std::nullopt;
    const auto* name = std::wcsrchr(file, L'\\');
    if (!name || CompareStringOrdinal(name + 1, -1, L"samp.dll", -1, TRUE) != CSTR_EQUAL)
        return std::nullopt;
    const auto handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::nullopt;
    struct Close {
        HANDLE handle;
        ~Close() { CloseHandle(handle); }
    } close{handle};
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(handle, &fileSize) || fileSize.QuadPart != 1204224)
        return std::nullopt;
    saol::Sha256 hash;
    BYTE buffer[16384];
    DWORD size = 0;
    while (ReadFile(handle, buffer, sizeof(buffer), &size, nullptr)) {
        if (!size)
            return hash.finish();
        if (!hash.add(buffer, size))
            break;
    }
    return std::nullopt;
}

DWORD initialize(void* samp, bool dl)
{
    static LONG initialized = 0;
    if (!samp || InterlockedExchange(&initialized, 1))
        return 0;
    try {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(samp), &module) || module != samp)
            return 0;
        const auto hash = clientHash(module);
        if (!hash)
            return 0;
        const auto hex = saol::hexDigest(*hash);
        for (const auto& client : clients) {
            if (hex != client.sha256)
                continue;
            HMODULE pinned = nullptr;
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                    reinterpret_cast<LPCWSTR>(hookModule), &pinned))
                return 0;
            if (dl && (client.r5 || !coremp::installDL(module)))
                return 0;
            const bool branding = preference(L"SplashBranding", 1) != 0;
            const auto options = saol::ChatSettings::unpack(preference(L"ChatSettings", saol::ChatSettings{}.packed()));
            const char* startup = client.branded;
            if (dl)
                startup = branding ? dlBrandedStartup : dlStartup;
            const bool text = (branding || dl) && patchStartupText(module, client, startup);
            if (dl && !text)
                return 0;
            const auto gta = GetModuleHandleW(nullptr);
            const bool splash = branding && patchSplash(gta);
            const bool chat = options.enabled && patchChat(module, client, options);
            const bool remoteDeath = patchRemoteDeath(module, client.r5);
            const bool localFall = patchLocalFallSpeech(gta);
            return (dl ? dlEnabled : 0) | (text ? 1 : 0) | (splash ? 2 : 0) | (chat ? 4 : 0) | (remoteDeath ? 8 : 0) | (localFall ? 16 : 0);
        }
    } catch (...) {
        return 0;
    }
    return 0;
}

}

extern "C" __declspec(dllexport) DWORD WINAPI CoreMPInitialize(void* samp)
{
    return initialize(samp, false);
}

extern "C" __declspec(dllexport) DWORD WINAPI CoreMPInitializeDL(void* samp)
{
    return (initialize(samp, true) & dlEnabled) != 0;
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        hookModule = module;
    return TRUE;
}
