#include "../rpc.h"

#include <cstdio>
#include <cstdlib>

using namespace saol::dl;

namespace {

int failures = 0;

void check(bool condition, const char* what)
{
    if (!condition) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

template <class T>
T get(const uint8_t* bytes)
{
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    return value;
}

Reader reader(const Bytes& bytes)
{
    return Reader(bytes.data(), static_cast<unsigned>(bytes.size() * 8));
}

void worldPlayerTest()
{
    Bytes input;
    put(input, uint16_t{17});
    put(input, uint8_t{3});
    put(input, int32_t{280});
    put(input, int32_t{20123});
    for (int i = 0; i < 43; ++i)
        put(input, static_cast<uint8_t>(i));
    const auto player = worldPlayer(reader(input));
    check(player.has_value(), "world player parses");
    if (!player)
        return;
    check(player->id == 17 && player->skin == 20123, "world player id and skin");
    check(player->data.size() == 50, "world player R3 size");
    check(get<int32_t>(player->data.data() + 3) == 280, "world player keeps base model");
    check(player->data[7] == 0 && player->data[49] == 42, "world player tail copied");
    input.pop_back();
    check(!worldPlayer(reader(input)), "short world player dropped");
}

void spawnTest()
{
    Bytes input;
    put(input, uint8_t{5});
    put(input, int32_t{100});
    put(input, int32_t{25000});
    for (int i = 0; i < 41; ++i)
        put(input, static_cast<uint8_t>(0x80 + i));
    auto in = reader(input);
    auto info = spawnInfo(in);
    check(info.has_value(), "spawn info parses");
    if (!info)
        return;
    check(info->skin == 25000, "spawn custom skin");
    check(info->data[0] == 5 && get<int32_t>(info->data.data() + 1) == 100, "spawn team and model");
    check(info->data[5] == 0x80 && info->data[45] == 0x80 + 40, "spawn tail moved");
}

void skinTest()
{
    Bytes input;
    put(input, uint16_t{9});
    put(input, int32_t{7});
    put(input, int32_t{20001});
    const auto skin = playerSkin(reader(input));
    check(skin.has_value(), "skin parses");
    if (!skin)
        return;
    const auto plain = skin->data(false);
    const auto custom = skin->data(true);
    check(plain.size() == 8 && get<uint32_t>(plain.data()) == 9 && get<int32_t>(plain.data() + 4) == 7,
          "skin R3 layout");
    check(get<int32_t>(custom.data() + 4) == 20001, "skin custom model");
}

void actorTest()
{
    Bytes input;
    put(input, uint16_t{999});
    put(input, int32_t{50});
    put(input, int32_t{20500});
    for (int i = 0; i < 21; ++i)
        put(input, static_cast<uint8_t>(i + 1));
    auto info = actor(reader(input));
    check(info.has_value(), "actor parses");
    if (!info)
        return;
    check(info->id == 999 && info->skin == 20500, "actor id and skin");
    check(get<int32_t>(info->data.data() + 2) == 50 && info->data[6] == 1 && info->data[26] == 21, "actor R3 layout");
    input[0] = 0xe8;
    input[1] = 0x03;
    check(!actor(reader(input)), "actor id 1000 dropped");
}

Bytes record(uint32_t index, uint8_t type, int32_t base, int32_t model)
{
    Bytes bytes;
    put(bytes, index);
    put(bytes, uint32_t{10});
    put(bytes, type);
    put(bytes, uint32_t{0xffffffff});
    put(bytes, base);
    put(bytes, model);
    for (int i = 0; i < 4; ++i)
        put(bytes, uint32_t{0x1234});
    put(bytes, uint8_t{0});
    put(bytes, uint8_t{24});
    return bytes;
}

void recordTest()
{
    check(modelRecordAllowed(reader(record(0, 1, 7, 20001)), 0), "first skin record");
    check(modelRecordAllowed(reader(record(3, 2, 1337, -1000)), 3), "appended object record");
    check(modelRecordAllowed(reader(record(1, 2, 1337, -30000)), 3), "replaced object record");
    check(!modelRecordAllowed(reader(record(5, 1, 7, 20001)), 3), "hole rejected");
    check(!modelRecordAllowed(reader(record(0x40000000, 1, 7, 20001)), 0x40000000), "huge index rejected");
    check(!modelRecordAllowed(reader(record(0, 1, 7, 20000)), 0), "skin id 20000 rejected");
    check(!modelRecordAllowed(reader(record(0, 1, 7, 40000)), 0), "skin id past table rejected");
    check(!modelRecordAllowed(reader(record(0, 2, 1337, -999)), 0), "object id -999 rejected");
    check(!modelRecordAllowed(reader(record(0, 2, 1337, -40000)), 0), "object id past table rejected");
    check(!modelRecordAllowed(reader(record(0, 2, 20000, -1000)), 0), "base 20000 rejected");
    check(!modelRecordAllowed(reader(record(0, 3, 7, 20001)), 0), "unknown type rejected");
    check(!modelRecordAllowed(reader(record(10, 1, 7, 20001)), 10), "record beyond advertised count rejected");
    auto excessiveCount = record(0, 1, 7, 20001);
    const uint32_t count = maxModels + 1;
    std::memcpy(excessiveCount.data() + 4, &count, sizeof(count));
    check(!modelRecordAllowed(reader(excessiveCount), 0), "advertised count above the model limit rejected");
    auto shortRecord = record(0, 1, 7, 20001);
    shortRecord.pop_back();
    check(!modelRecordAllowed(reader(shortRecord), 0), "short record rejected");
}

void objectTest()
{
    Bytes bytes;
    put(bytes, uint16_t{2099});
    check(objectIdAllowed(reader(bytes)), "last DL object slot");
    bytes.resize(35);
    put(bytes, uint16_t{0xffff});
    put(bytes, uint16_t{0xffff});
    put(bytes, uint8_t{0});
    check(objectCreationAllowed(reader(bytes)), "standalone DL object in extended pool");
    bytes[37] = 0x33;
    bytes[38] = 0x08;
    check(!objectCreationAllowed(reader(bytes)), "short attachment dropped");
    bytes.resize(65);
    check(objectCreationAllowed(reader(bytes)), "DL object with an attachment in range");
    bytes[37] = 0x34;
    check(!objectCreationAllowed(reader(bytes)), "attachment outside the DL pool");
    bytes[0] = 0x34;
    check(!objectIdAllowed(reader(bytes)), "first object slot past the DL pool dropped");
}

void downloadTest()
{
    uint8_t status = 0;
    const Bytes finish{2};
    auto packet = reader(finish);
    check(downloadAllowed(packet, status) && status == 2, "finish command parsed");
    const auto reply = [&](const Bytes& bytes) -> std::optional<DownloadReply> {
        auto input = reader(bytes);
        if (!downloadAllowed(input, status))
            return std::nullopt;
        return downloadReply(input, status);
    };
    auto direct = reply(Bytes{5, 1, 1, 2, 3, 4});
    check(direct && direct->type == 1 && direct->hash == 0x04030201 && !direct->url[0], "direct transfer header parsed");
    check(!reply(Bytes{5, 1}), "truncated direct transfer");
    check(!reply(Bytes{5, 3, 1, 2, 3, 4}), "unknown asset type dropped");

    constexpr std::string_view url = "http://example.test:7780/maps/city.txd?key=2";
    Bytes redirect{6, 2};
    put(redirect, uint32_t{0x2bef8b85});
    put(redirect, static_cast<uint8_t>(url.size()));
    redirect.insert(redirect.end(), url.begin(), url.end());
    auto http = reply(redirect);
    check(http && http->type == 2 && http->hash == 0x2bef8b85 && http->url.data() == url,
          "redirect preserves asset CRC, port, path and query");
    for (size_t length = 1; length < redirect.size(); ++length)
        check(!reply(Bytes(redirect.begin(), redirect.begin() + length)), "truncated redirect dropped");
    redirect.back() = 0;
    check(!reply(redirect), "embedded NUL rejected");
    redirect.resize(7);
    redirect.back() = 255;
    redirect.resize(262, 'x');
    http = reply(redirect);
    check(http && http->url[254] == 'x' && http->url[255] == 0, "longest redirect is terminated");

    Bytes chunk{1, 2};
    put(chunk, uint32_t{200});
    put(chunk, uint32_t{2});
    put(chunk, uint8_t{3});
    packet = reader(chunk);
    check(!downloadAllowed(packet, status), "short compressed chunk dropped");
    put(chunk, uint8_t{4});
    packet = reader(chunk);
    check(downloadAllowed(packet, status), "complete compressed chunk accepted");
    packet = Reader(chunk.data(), chunk.size() * 8 - 1);
    check(!downloadAllowed(packet, status), "partial final byte rejected");

    check(modelCrc(0, "123456789") == 0xcbf43926, "asset CRC matches CRC-32");
    check(modelCrc(modelCrc(0, "1234"), "56789") == 0xcbf43926, "incremental asset CRC");
    check(modelCrc(0xcbf43926, {}) == 0xcbf43926, "empty CRC chunk leaves checksum unchanged");
}

void effectsTest()
{
    Bytes bytes;
    put(bytes, uint32_t{3});
    const auto add = [&](uint32_t type, uint32_t size) {
        bytes.resize(bytes.size() + 12);
        put(bytes, type);
        put(bytes, size);
        bytes.resize(bytes.size() + size);
    };
    add(0, 76);
    add(10, 40);
    add(3, 56);
    check(supportedEffects(reader(bytes)) == 2, "DL lights and slots retained and other effects skipped");
    bytes.pop_back();
    check(!supportedEffects(reader(bytes)), "truncated effect body rejected");
    check(!supportedEffects(reader(Bytes{129, 0, 0, 0})), "effect count past the loader limit rejected");
    check(supportedEffects(reader(Bytes{0, 0, 0, 0})) == 0, "empty effect records accepted");
}

}

int main()
{
    worldPlayerTest();
    spawnTest();
    skinTest();
    actorTest();
    recordTest();
    objectTest();
    downloadTest();
    effectsTest();
    if (failures) {
        std::printf("%d failed\n", failures);
        return EXIT_FAILURE;
    }
    std::printf("all passed\n");
    return EXIT_SUCCESS;
}
