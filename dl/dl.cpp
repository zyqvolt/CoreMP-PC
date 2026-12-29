#include "dl.h"
#include "download.h"
#include "rpc.h"
#include "../hook/patch.h"

namespace coremp {
namespace {

using namespace saol::dl;

#pragma pack(push, 1)
struct Rpc {
    uint8_t* input;
    unsigned bits;
    BYTE sender[6];
    void* recipient;
    void* reply;
};

struct Packet {
    BYTE sender[8];
    DWORD length, bits;
    BYTE* data;
    bool deleteData;
};

struct NativeDownload {
    void* file;
    BYTE type;
    DWORD received, total, crc, hash, index;
    char path[261];
};
#pragma pack(pop)

static_assert(sizeof(Rpc) == 22);
static_assert(offsetof(Packet, data) == 0x10);
static_assert(sizeof(NativeDownload) == 0x11e);

using Handler = void (*)(Rpc*);
constexpr DWORD netGame = 0x26e8dc, customModels = 0x26e8e0;
constexpr DWORD downloadWindow = 0x26e8a0, updateDownload = 0x6a570;
constexpr DWORD getModelInfo = 0xa71b0, customModelInfo = 0x1a22fc, modelTable = 0x114af0;
constexpr DWORD originalConnected = 0xaa20, originalRegister = 0x12100;
constexpr DWORD originalUnregister = 0xe980;
constexpr DWORD originalWorldPlayer = 0x107d0, originalClass = 0xfc80, originalSpawn = 0xfd50;
constexpr DWORD originalSetSpawn = 0x17870, originalSkin = 0x18aa0, originalActor = 0xe770;
constexpr DWORD originalPedModel = 0xaf6c0;
constexpr DWORD originalAddModel = 0x11b60, originalReset = 0xe860, originalStop = 0xe8f0, originalDownload = 0x11d60;
constexpr DWORD originalCreateObject = 0x1ac50;
constexpr DWORD originalUpdateNetwork = 0xaf20, originalRequest = 0xd4c0;
constexpr DWORD nativeAbort = 0xc8b0, nativeFinish = 0xde20;
constexpr size_t directOffset = 0x222;
constexpr ULONGLONG replyTimeout = 20000;

struct PendingDownload {
    BYTE* game;
    BYTE* state;
    NativeDownload asset;
    ULONGLONG deadline;
    bool direct = false;
    std::shared_ptr<ModelDownload> http;
};

BYTE* base;
int32_t localSkin;
std::optional<PendingDownload> pendingDownload;

template<class T>
T at(DWORD rva)
{
    return reinterpret_cast<T>(base + rva);
}

template<class T>
T member(const BYTE* object, size_t offset)
{
    T value;
    std::memcpy(&value, object + offset, sizeof(value));
    return value;
}

BYTE* pool(size_t offset)
{
    const auto* game = *at<BYTE**>(netGame);
    const auto* pools = game ? member<BYTE*>(game, 0x3de) : nullptr;
    return pools ? member<BYTE*>(pools, offset) : nullptr;
}

BYTE* localPlayer(const BYTE* players)
{
    return players ? member<BYTE*>(players, 0x2f3a) : nullptr;
}

BYTE* playerPed(const BYTE* players, uint16_t id)
{
    if (!players || id >= maxPlayers)
        return nullptr;
    if (id == member<WORD>(players, 0x2f1c)) {
        const auto* local = localPlayer(players);
        return local ? member<BYTE*>(local, 0) : nullptr;
    }
    if (!member<DWORD>(players, 0xfb4 + id * sizeof(DWORD)))
        return nullptr;
    const auto* info = member<BYTE*>(players, 4 + id * sizeof(void*));
    const auto* remote = info ? member<BYTE*>(info, 0) : nullptr;
    return remote ? member<BYTE*>(remote, 0) : nullptr;
}

BYTE* models()
{
    return *at<BYTE**>(customModels);
}

DWORD modelCount()
{
    const auto* state = models();
    return state ? readWord(state + 4) : 0;
}

BYTE* modelRecord(const BYTE* state, DWORD index)
{
    const auto records = member<BYTE**>(state, 0);
    return records && index < readWord(state + 4) ? records[index] : nullptr;
}

bool matchesAsset(const BYTE* record, const NativeDownload& asset)
{
    const size_t offset = (asset.type - 1) * sizeof(DWORD);
    return record && readWord(record + 0x46 + offset) == asset.hash &&
           readWord(record + 0x4e + offset) == asset.total;
}

BYTE* requestedRecord(const PendingDownload& pending)
{
    const auto& asset = pending.asset;
    auto* record = modelRecord(pending.state, asset.index);
    return matchesAsset(record, asset) ? record : nullptr;
}

void reportProgress(const NativeDownload& asset, BYTE status)
{
    if (auto* window = *at<void**>(downloadWindow)) {
        using Update = void (__fastcall *)(void*, void*, BYTE, DWORD, BYTE, DWORD, DWORD, int, const char*);
        at<Update>(updateDownload)(window, nullptr, asset.type, asset.hash, status, asset.received, asset.total, -1, nullptr);
    }
}

void cancelDownload()
{
    if (pendingDownload && pendingDownload->http)
        pendingDownload->http->cancelled.store(true);
    pendingDownload.reset();
}

void failDownload(int code, DWORD detail = 0)
{
    auto& pending = *pendingDownload;
    const auto& asset = pending.asset;
    auto* record = requestedRecord(pending);
    auto aborted = pending.direct ? member<NativeDownload>(pending.state, directOffset) : asset;
    const bool cancelled = code == downloadCancelled;
    aborted.index = record && !cancelled ? asset.index : DWORD(-1);
    if (pending.direct)
        writeWord(pending.state + directOffset, 0);
    using Abort = void (__fastcall *)(void*, void*, NativeDownload*, int, const char*);
    at<Abort>(nativeAbort)(pending.state, nullptr, &aborted, code, nullptr);
    if (!cancelled) {
        logModelError(asset.type, asset.hash, code, detail);
        for (DWORD index = 0, count = modelCount(); index < count; ++index) {
            auto* entry = modelRecord(pending.state, index);
            if (matchesAsset(entry, asset))
                entry[6] = 1;
        }
    }
    if (record)
        record[asset.type + 3] = 0;
    cancelDownload();
}

BOOL __fastcall requestModel(BYTE* state, void*, DWORD index, BYTE type, DWORD hash, DWORD size)
{
    using Request = BOOL (__fastcall *)(void*, void*, DWORD, BYTE, DWORD, DWORD);
    const BOOL sent = at<Request>(originalRequest)(state, nullptr, index, type, hash, size);
    if (sent) {
        cancelDownload();
        pendingDownload.emplace(PendingDownload{*at<BYTE**>(netGame), state, {nullptr, type, 0, size, 0, hash, index, {}},
                                                GetTickCount64() + replyTimeout, false, {}});
    }
    return sent;
}

void finishModel(PendingDownload& pending, BYTE* record)
{
    auto& asset = pending.asset;
    const auto& http = *pending.http;
    asset.crc = http.crc;
    if (http.error || asset.crc != asset.hash) {
        failDownload(http.error ? http.error : wrongChecksum, http.error ? http.detail : asset.crc);
        return;
    }
    std::memcpy(asset.path, http.path, sizeof(http.path));
    using Finish = void (__fastcall *)(void*, void*, NativeDownload*);
    at<Finish>(nativeFinish)(pending.state, nullptr, &asset);
    if (record[6]) {
        failDownload(asset.type == 1 ? invalidModel : invalidTexture);
        return;
    }
    if (GetFileAttributesA(asset.path) != INVALID_FILE_ATTRIBUTES) {
        record[asset.type - 1] = 0;
        failDownload(cacheFailed, ERROR_WRITE_FAULT);
        return;
    }
    cancelDownload();
}

void __fastcall updateNetwork(BYTE* game, void*)
{
    using Update = void (__fastcall *)(void*, void*);
    at<Update>(originalUpdateNetwork)(game, nullptr);
    if (!pendingDownload)
        return;
    auto& pending = *pendingDownload;
    if (pending.game != game || game != *at<BYTE**>(netGame) || pending.state != models() ||
        readWord(game + 0x3cd) != 5 || pending.state[0x221]) {
        cancelDownload();
        return;
    }
    auto* record = requestedRecord(pending);
    if (!record) {
        failDownload(modelChanged);
        return;
    }
    if (!pending.http) {
        if (GetTickCount64() >= pending.deadline)
            failDownload(replyTimedOut);
        return;
    }
    const auto& http = *pending.http;
    const bool done = http.done.load();
    const DWORD received = http.received.load();
    if (received != pending.asset.received) {
        pending.asset.received = received;
        reportProgress(pending.asset, 1);
    }
    if (done)
        finishModel(pending, record);
}

bool loadSkin(int32_t skin)
{
    auto* state = models();
    if (!customSkin(skin) || !state)
        return false;
    using IsPed = BOOL (__stdcall *)(int);
    using Load = BOOL (__fastcall *)(void*, void*, int);
    return at<IsPed>(0xb3540)(skin) || at<Load>(0xcf80)(state, nullptr, skin);
}

void forward(Rpc* rpc, const uint8_t* data, size_t size, DWORD target, const uint8_t* prefix = nullptr)
{
    std::array<uint8_t, 52> bytes{};
    const size_t offset = prefix ? 1 : 0;
    if (prefix)
        bytes[0] = *prefix;
    std::memcpy(bytes.data() + offset, data, size);
    Rpc copy = *rpc;
    copy.bits = static_cast<unsigned>((size + offset) * 8);
    copy.input = bytes.data();
    at<Handler>(target)(&copy);
}

Reader input(const Rpc* rpc)
{
    return Reader(rpc->input, rpc->bits);
}

void worldPlayerAdd(Rpc* rpc)
{
    const auto player = worldPlayer(input(rpc));
    const auto* players = pool(8);
    if (!player || !players || player->id == member<WORD>(players, 0x2f1c))
        return;
    forward(rpc, player->data.data(), player->data.size(), originalWorldPlayer);
    if (auto* ped = playerPed(players, player->id); ped && loadSkin(player->skin)) {
        using SetModel = void (__fastcall *)(void*, void*, int);
        at<SetModel>(originalPedModel)(ped, nullptr, player->skin);
    }
}

void takeSpawn(Rpc* rpc, Reader data, DWORD target, const uint8_t* prefix = nullptr)
{
    const auto info = spawnInfo(data);
    if (!info)
        return;
    localSkin = info->skin;
    forward(rpc, info->data.data(), info->data.size(), target, prefix);
}

void __fastcall setSpawnSkin(void* ped, void*, int model)
{
    if (customSkin(localSkin) && models())
        model = loadSkin(localSkin) ? localSkin : 0;
    using SetModel = void (__fastcall *)(void*, void*, int);
    at<SetModel>(originalPedModel)(ped, nullptr, model);
}

void requestClass(Rpc* rpc)
{
    auto data = input(rpc);
    uint8_t outcome;
    if (!localPlayer(pool(8)) || !data.read(outcome))
        return;
    if (outcome) {
        takeSpawn(rpc, data, originalClass, &outcome);
    } else {
        std::array<uint8_t, spawnSize> empty{};
        forward(rpc, empty.data(), empty.size(), originalClass, &outcome);
    }
}

void setSpawnInfo(Rpc* rpc)
{
    if (localPlayer(pool(8)))
        takeSpawn(rpc, input(rpc), originalSetSpawn);
}

void requestSpawn(Rpc* rpc)
{
    auto data = input(rpc);
    uint8_t outcome;
    if (!localPlayer(pool(8)) || !data.read(outcome))
        return;
    forward(rpc, &outcome, sizeof(outcome), originalSpawn);
}

void setPlayerSkin(Rpc* rpc)
{
    if (const auto skin = playerSkin(input(rpc)); skin && playerPed(pool(8), skin->id)) {
        const auto data = skin->data(loadSkin(skin->skin));
        forward(rpc, data.data(), data.size(), originalSkin);
    }
}

void createActor(Rpc* rpc)
{
    const auto info = actor(input(rpc));
    if (!info)
        return;
    const auto actors = pool(4);
    if (!actors)
        return;
    forward(rpc, info->data.data(), info->data.size(), originalActor);
    using GetActor = void* (__fastcall *)(void*, void*, WORD);
    using SetModel = BOOL (__fastcall *)(void*, void*, int);
    if (auto* created = at<GetActor>(0x1600)(actors, nullptr, info->id); created && loadSkin(info->skin))
        at<SetModel>(0x9e840)(created, nullptr, info->skin);
}

void addModel(Rpc* rpc)
{
    if (modelRecordAllowed(input(rpc), modelCount()))
        at<Handler>(originalAddModel)(rpc);
}

void resetModels(Rpc* rpc)
{
    if (modelCount() <= 1) {
        if (pendingDownload && pendingDownload->state == models())
            failDownload(downloadCancelled);
        at<Handler>(originalReset)(rpc);
    }
}

void stopModels(Rpc* rpc)
{
    if (pendingDownload && pendingDownload->state == models())
        failDownload(downloadCancelled);
    at<Handler>(originalStop)(rpc);
}

void modelDownload(Rpc* rpc)
{
    auto* state = models();
    auto data = input(rpc);
    uint8_t status;
    if (!state || !pendingDownload || pendingDownload->state != state ||
        !downloadAllowed(data, status))
        return;
    auto& pending = *pendingDownload;
    if (status == 0) {
        failDownload(refused);
        return;
    }
    if (pending.http)
        return;
    if (pending.direct) {
        if (status != 1 && status != 2)
            return;
        const auto direct = member<NativeDownload>(state, directOffset);
        if (!direct.file || !modelRecord(state, direct.index))
            return;
        at<Handler>(originalDownload)(rpc);
        if (status == 2 || !member<void*>(state, directOffset))
            cancelDownload();
        else
            pending.deadline = GetTickCount64() + replyTimeout;
        return;
    }
    if (status != 5 && status != 6)
        return;
    const auto reply = downloadReply(data, status);
    if (!reply || reply->type != pending.asset.type || reply->hash != pending.asset.hash)
        return;
    if (status == 5) {
        at<Handler>(originalDownload)(rpc);
        pending.direct = member<void*>(state, directOffset) != nullptr;
        if (!pending.direct)
            failDownload(cacheFailed);
        return;
    }
    const auto* cache = reinterpret_cast<const char*>(state + 9);
    const auto* end = static_cast<const char*>(std::memchr(cache, 0, 261));
    if (!end || end == cache || end - cache > MAX_PATH - 16) {
        failDownload(cacheFailed, ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    try {
        pending.http = startModelDownload(reply->url.data(), cache, pending.asset.total);
        reportProgress(pending.asset, 0);
    } catch (...) {
        failDownload(httpFailed, ERROR_NOT_ENOUGH_MEMORY);
    }
}

void createObject(Rpc* rpc)
{
    if (objectCreationAllowed(input(rpc)))
        at<Handler>(originalCreateObject)(rpc);
}

template<DWORD target>
void withinObjectPool(Rpc* rpc)
{
    if (objectIdAllowed(input(rpc)))
        at<Handler>(target)(rpc);
}

void* __stdcall modelInfo(int model)
{
    if (*at<DWORD*>(customModelInfo)) {
        auto** table = *at<void***>(modelTable);
        return table && model >= -32767 && model <= 32767 ? table[model] : nullptr;
    }
    return model >= 0 && model <= 20000 ? reinterpret_cast<void**>(0xa9b0c8)[model] : nullptr;
}

void __fastcall connected(void* game, void*, const Packet* packet)
{
    if (!packet || !packet->data || packet->length < 13 || packet->bits < 104)
        return;
    localSkin = 0;
    cancelDownload();
    using Connected = void (__fastcall *)(void*, void*, const Packet*);
    at<Connected>(originalConnected)(game, nullptr, packet);
}

int modelRpcs[]{179, 180, 183, 185};

void registerModels(void* rak)
{
    at<void (*)(void*)>(originalRegister)(rak);
    using Register = void (__fastcall *)(void*, void*, int*, Handler);
    const auto add = (*static_cast<Register**>(rak))[0x58 / sizeof(Register)];
    const Handler handlers[]{addModel, resetModels, modelDownload, stopModels};
    for (size_t i = 0; i < std::size(modelRpcs); ++i)
        add(rak, nullptr, &modelRpcs[i], handlers[i]);
}

void unregisterModels(void* rak)
{
    cancelDownload();
    using Unregister = void (__fastcall *)(void*, void*, int*);
    const auto remove = (*static_cast<Unregister**>(rak))[0x60 / sizeof(Unregister)];
    for (auto& id : modelRpcs)
        remove(rak, nullptr, &id);
    at<void (*)(void*)>(originalUnregister)(rak);
}

struct Registration {
    DWORD push, original;
    Handler handler;
};

constexpr Registration registrations[]{
    {0x1228e, originalWorldPlayer, worldPlayerAdd},
    {0x1236b, originalClass, requestClass},
    {0x1237c, originalSpawn, requestSpawn},
    {0x123f3, originalActor, createActor},
    {0x1dd06, originalSetSpawn, setSpawnInfo},
    {0x1dd28, originalSkin, setPlayerSkin},
    {0x1da6f, originalCreateObject, createObject},
    {0x1da80, 0x1b320, withinObjectPool<0x1b320>},
    {0x1da91, 0x1b430, withinObjectPool<0x1b430>},
    {0x1daa2, 0x1b530, withinObjectPool<0x1b530>},
    {0x1dad5, 0x1b810, withinObjectPool<0x1b810>},
    {0x1dae6, 0x1b9c0, withinObjectPool<0x1b9c0>},
    {0x1db6e, 0x1bfb0, withinObjectPool<0x1bfb0>},
    {0x1df7b, 0x19900, withinObjectPool<0x19900>},
    {0x1dfae, 0x1afb0, withinObjectPool<0x1afb0>},
    {0x1dfbf, 0x1ba80, withinObjectPool<0x1ba80>}
};

bool handshakeIntact(BYTE* image, HMODULE samp)
{
    const auto text = reinterpret_cast<DWORD>(image + 0xe5b8c);
    return mapped(image + 0xab02, 0x173, samp, true) &&
           image[0xab02] == 0x81 && image[0xab03] == 0xf2 && readWord(image + 0xab04) == 4057 &&
           image[0xab79] == 0xc7 && readWord(image + 0xab7d) == 4057 &&
           image[0xac63] == 0xc6 && image[0xac67] == 8 &&
           image[0xac6d] == 0x6a && image[0xac6e] == 8 &&
           image[0xac6f] == 0x68 && readWord(image + 0xac70) == text;
}

bool modelInfoIntact(BYTE* image, HMODULE samp)
{
    const auto* entry = image + getModelInfo;
    constexpr BYTE middle[]{0x85, 0xc0, 0x8b, 0x44, 0x24, 0x04, 0x74, 0x0c, 0x8b, 0x0d};
    return mapped(entry, 19, samp, true) && entry[0] == 0xa1 &&
           readWord(entry + 1) == reinterpret_cast<DWORD>(image + customModelInfo) &&
           !std::memcmp(entry + 5, middle, sizeof(middle)) &&
           readWord(entry + 15) == reinterpret_cast<DWORD>(image + modelTable);
}

}

bool installDL(HMODULE samp)
{
    auto* image = reinterpret_cast<BYTE*>(samp);
    constexpr DWORD connect = 0xb063, registration = 0xb699;
    const struct {
        DWORD call, original, replacement;
    } calls[]{
        {connect, originalConnected, reinterpret_cast<DWORD>(&connected)},
        {registration, originalRegister, reinterpret_cast<DWORD>(&registerModels)},
        {0x9525, originalUnregister, reinterpret_cast<DWORD>(&unregisterModels)},
        {0x3bca, originalPedModel, reinterpret_cast<DWORD>(&setSpawnSkin)},
        {0xb289, originalUpdateNetwork, reinterpret_cast<DWORD>(&updateNetwork)},
        {0xd77c, originalRequest, reinterpret_cast<DWORD>(&requestModel)},
        {0xd793, originalRequest, reinterpret_cast<DWORD>(&requestModel)}
    };
    if (!handshakeIntact(image, samp) || !modelInfoIntact(image, samp))
        return false;
    constexpr BYTE timeMarker[]{0x25, 0xff, 0xff, 0xff, 0x0f, 0x0d, 0, 0, 0, 0x30};
    auto* clientTime = image + 0x11a9e;
    if (!mapped(clientTime, sizeof(timeMarker), samp, true) || std::memcmp(clientTime, timeMarker, sizeof(timeMarker)))
        return false;

    std::array<Writable, std::size(calls)> callOperands{};
    for (size_t i = 0; i < callOperands.size(); ++i) {
        auto* site = image + calls[i].call;
        if (!mapped(site, 5, samp, true) || *site != 0xe8 ||
            callTarget(site) != reinterpret_cast<DWORD>(image + calls[i].original))
            return false;
        callOperands[i] = {site + 1, 4};
    }

    std::array<Writable, std::size(registrations)> operands{};
    for (size_t i = 0; i < operands.size(); ++i) {
        const auto& registration = registrations[i];
        auto* site = image + registration.push;
        if (!mapped(site, 5, samp, true) || *site != 0x68 ||
            readWord(site + 1) != reinterpret_cast<DWORD>(image + registration.original))
            return false;
        operands[i] = {site + 1, 4};
    }
    constexpr char spawnText[] = "SA-MP 0.3.7-R3";
    static constexpr char dlSpawnText[] = "SA-MP 0.3.DL-R1";
    if (!mapped(image + 0xea6cc, sizeof(spawnText), samp) ||
        std::memcmp(image + 0xea6cc, spawnText, sizeof(spawnText)))
        return false;
    const struct {
        DWORD operand, original;
        const char* replacement;
    } text[]{
        {0x70acf, 0xea6cc, dlSpawnText},
        {0x70b17, 0xea6cc, dlSpawnText},
        {0x5fecd, 0xe5b8c, versionText}
    };
    std::array<Writable, std::size(text)> textOperands{};
    for (size_t i = 0; i < textOperands.size(); ++i) {
        auto* site = image + text[i].operand - 1;
        if (!mapped(site, 5, samp, true) || *site != 0x68 ||
            readWord(site + 1) != reinterpret_cast<DWORD>(image + text[i].original))
            return false;
        textOperands[i] = {site + 1, 4};
    }
    Writable code[]{
        {image + 0xab04, 0xac74 - 0xab04}, {image + getModelInfo, 5}, {clientTime, sizeof(timeMarker)}
    };
    for (auto& operand : callOperands)
        if (!operand.open())
            return false;
    for (auto& operand : operands)
        if (!operand.open())
            return false;
    for (auto& operand : textOperands)
        if (!operand.open())
            return false;
    for (auto& range : code)
        if (!range.open())
            return false;

    if (!installDLObjects(samp) || !installDLModels(samp))
        return false;
    base = image;
    constexpr BYTE versionLength = sizeof(versionText) - 1;
    writeWord(image + 0xab04, netVersion);
    writeWord(image + 0xab7d, netVersion);
    image[0xac67] = versionLength;
    image[0xac6e] = versionLength;
    writeWord(image + 0xac70, reinterpret_cast<DWORD>(versionText));
    for (size_t i = 0; i < operands.size(); ++i)
        writeWord(operands[i].address, reinterpret_cast<DWORD>(registrations[i].handler));
    for (size_t i = 0; i < callOperands.size(); ++i)
        writeWord(callOperands[i].address, calls[i].replacement - reinterpret_cast<DWORD>(callOperands[i].address + 4));
    for (size_t i = 0; i < textOperands.size(); ++i)
        writeWord(textOperands[i].address, reinterpret_cast<DWORD>(text[i].replacement));
    std::memset(clientTime, 0x90, sizeof(timeMarker));
    image[getModelInfo] = 0xe9;
    writeWord(image + getModelInfo + 1, reinterpret_cast<DWORD>(&modelInfo) - reinterpret_cast<DWORD>(image + getModelInfo + 5));
    return true;
}

}
