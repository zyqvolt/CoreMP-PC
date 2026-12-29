#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <vector>

namespace saol::dl {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t netVersion = 4062;
constexpr char versionText[] = "0.3.DL-R1";
constexpr size_t spawnSize = 46;
constexpr size_t dlSpawnSize = 50;
constexpr size_t actorSize = 27;
constexpr size_t dlActorSize = 31;
constexpr uint32_t maxModels = 30000;
constexpr uint16_t maxObjects = 2100;
constexpr uint16_t maxPlayers = 1004;

class Reader {
public:
    Reader(const uint8_t* data, unsigned bits) : data_(data), size_(data ? bits / 8 : 0) {}

    template <class T>
    bool read(T& value)
    {
        return take(&value, sizeof(T));
    }

    bool take(void* output, size_t size)
    {
        if (size > left())
            return false;
        std::memcpy(output, data_ + offset_, size);
        offset_ += size;
        return true;
    }

    bool skip(size_t size)
    {
        if (size > left())
            return false;
        offset_ += size;
        return true;
    }

    size_t left() const { return size_ - offset_; }

private:
    const uint8_t* data_;
    size_t size_;
    size_t offset_ = 0;
};

template <class T>
void put(Bytes& output, T value)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
    output.insert(output.end(), bytes, bytes + sizeof(T));
}

inline void put(Bytes& output, const uint8_t* bytes, size_t size)
{
    output.insert(output.end(), bytes, bytes + size);
}

inline bool customSkin(int32_t model)
{
    return model > 20000 && model <= 30000;
}

struct WorldPlayer {
    Bytes data;
    uint16_t id;
    int32_t skin;
};

inline std::optional<WorldPlayer> worldPlayer(Reader input)
{
    WorldPlayer result{};
    uint8_t team;
    int32_t model;
    uint8_t rest[43];
    if (!input.read(result.id) || !input.read(team) || !input.read(model) || !input.read(result.skin) ||
        !input.take(rest, sizeof(rest)))
        return std::nullopt;
    if (result.id >= maxPlayers)
        return std::nullopt;
    put(result.data, result.id);
    put(result.data, team);
    put(result.data, model);
    put(result.data, rest, sizeof(rest));
    return result;
}

struct SpawnInfo {
    std::array<uint8_t, spawnSize> data;
    int32_t skin;
};

inline std::optional<SpawnInfo> spawnInfo(Reader& input)
{
    uint8_t info[dlSpawnSize];
    if (!input.take(info, sizeof(info)))
        return std::nullopt;
    SpawnInfo result{};
    std::memcpy(&result.skin, info + 5, sizeof(result.skin));
    std::memcpy(result.data.data(), info, 5);
    std::memcpy(result.data.data() + 5, info + 9, dlSpawnSize - 9);
    return result;
}

struct PlayerSkin {
    uint16_t id;
    int32_t model, skin;

    Bytes data(bool custom) const
    {
        Bytes result;
        put(result, static_cast<uint32_t>(id));
        put(result, custom ? skin : model);
        return result;
    }
};

inline std::optional<PlayerSkin> playerSkin(Reader input)
{
    PlayerSkin result{};
    if (!input.read(result.id) || !input.read(result.model) || !input.read(result.skin) || result.id >= maxPlayers)
        return std::nullopt;
    return result;
}

struct Actor {
    std::array<uint8_t, actorSize> data;
    uint16_t id;
    int32_t skin;
};

inline std::optional<Actor> actor(Reader input)
{
    uint8_t info[dlActorSize];
    if (!input.take(info, sizeof(info)))
        return std::nullopt;
    Actor result{};
    std::memcpy(&result.id, info, sizeof(result.id));
    std::memcpy(&result.skin, info + 6, sizeof(result.skin));
    std::memcpy(result.data.data(), info, 6);
    std::memcpy(result.data.data() + 6, info + 10, dlActorSize - 10);
    if (result.id >= 1000)
        return std::nullopt;
    return result;
}

inline bool modelRecordAllowed(Reader input, uint32_t records)
{
    uint32_t index, expected, world;
    uint8_t type;
    int32_t base, model;
    if (!input.read(index) || !input.read(expected) || !input.read(type) || !input.read(world) ||
        !input.read(base) || !input.read(model) || input.left() < 4 * 4 + 2)
        return false;
    if (index > records || index >= expected || expected > maxModels || base < 0 || base >= 20000)
        return false;
    if (type == 1)
        return customSkin(model);
    return type == 2 && model >= -30000 && model <= -1000;
}

inline bool objectIdAllowed(Reader input)
{
    uint16_t id;
    return input.read(id) && id < maxObjects;
}

inline bool objectCreationAllowed(Reader input)
{
    uint16_t id, vehicle, attachment;
    uint8_t materials;
    if (!input.read(id) || id >= maxObjects || !input.skip(33) ||
        !input.read(vehicle) || !input.read(attachment))
        return false;
    if ((vehicle != 0xffff && vehicle >= 2000) || (attachment != 0xffff && attachment >= maxObjects))
        return false;
    if ((vehicle != 0xffff || attachment != 0xffff) && !input.skip(25))
        return false;
    return input.read(materials);
}

struct DownloadReply {
    uint8_t type;
    uint32_t hash;
    std::array<char, 256> url{};
};

inline std::optional<DownloadReply> downloadReply(Reader input, uint8_t status)
{
    DownloadReply reply{};
    uint8_t length;
    if (!input.read(reply.type) || !input.read(reply.hash) ||
        (reply.type != 1 && reply.type != 2))
        return std::nullopt;
    if (status == 6 && (!input.read(length) || !length || !input.take(reply.url.data(), length) ||
                        std::memchr(reply.url.data(), '\0', length)))
        return std::nullopt;
    return reply;
}

inline bool downloadAllowed(Reader& input, uint8_t& status)
{
    if (!input.read(status))
        return false;
    switch (status) {
    case 0:
    case 2:
    case 5:
    case 6:
        return true;
    case 1: {
        uint8_t stage;
        uint32_t unpacked, size;
        return input.read(stage) && input.read(unpacked) && input.read(size) &&
               unpacked <= 4096 && size <= 4096 && input.left() >= size;
    }
    default:
        return false;
    }
}

inline uint32_t modelCrc(uint32_t seed, std::string_view bytes)
{
    static constexpr auto table = [] {
        std::array<uint32_t, 256> values{};
        for (uint32_t i = 0; i < values.size(); ++i) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit)
                value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0);
            values[i] = value;
        }
        return values;
    }();
    uint32_t crc = ~seed;
    for (unsigned char byte : bytes)
        crc = (crc >> 8) ^ table[(crc ^ byte) & 0xff];
    return ~crc;
}

inline std::optional<unsigned> supportedEffects(Reader input)
{
    uint32_t count;
    if (!input.read(count) || count > 128)
        return std::nullopt;
    unsigned selected = 0;
    while (count--) {
        uint32_t type, size;
        if (!input.skip(12) || !input.read(type) || !input.read(size) || !input.skip(size))
            return std::nullopt;
        if ((type == 0 && (size == 76 || size == 80)) || (type == 10 && size == 40))
            ++selected;
    }
    return selected;
}

}
