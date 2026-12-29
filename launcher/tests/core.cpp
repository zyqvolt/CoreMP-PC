#include "client-manifest.h"
#include "launch.h"
#include "support-files.h"
#include "serverlist.h"

#include <cassert>
#include <iostream>
#include <stdexcept>

using namespace saol;

namespace {

void appendNumber(std::string& packet, uint32_t value, unsigned length)
{
    for (unsigned byte = 0; byte < length; ++byte)
        packet += static_cast<char>((value >> (8 * byte)) & 0xff);
}

void appendString(std::string& packet, std::string_view value, unsigned lengthSize)
{
    appendNumber(packet, static_cast<uint32_t>(value.size()), lengthSize);
    packet += value;
}

template<typename Function>
void rejects(Function function)
{
    bool rejected = false;
    try {
        function();
    } catch (const std::exception&) {
        rejected = true;
    }
    assert(rejected);
}

void queryTest()
{
    const auto address = *parseAddress("127.4.6.200:7777");
    assert(address.host() == "127.4.6.200");
    assert(address.str() == "127.4.6.200:7777");
    assert(parseAddress("127.004.6.200:07777") == address);
    for (const auto* invalid : {"localhost:7777", "127.0.0.1", "1.2.3.4:0", "1.2.3.4:65536",
                                "1.2.3.4:-1", "1.2.3.4:2x", "1.2.3.256:7", "[::1]:7777"})
        assert(!parseAddress(invalid));

    assert(queryPacket(address, 'i') == std::string("SAMP\x7f\x04\x06\xc8\x61\x1e" "i", 11));
    auto info = queryPacket(address, 'i');
    appendNumber(info, 1, 1);
    appendNumber(info, 260, 2);
    appendNumber(info, 500, 2);
    appendString(info, "Los Santos", 4);
    appendString(info, "Freeroam", 4);
    appendString(info, "Español", 4);
    const auto parsed = readInfo(info, address);
    assert(parsed && parsed->password && parsed->players == 260 && parsed->capacity == 500);
    assert(parsed->name == "Los Santos" && parsed->mode == "Freeroam" && parsed->language == "Español");
    assert(!readInfo(info, *parseAddress("127.4.6.200:7778")));
    for (size_t length = 0; length < info.size(); ++length)
        assert(!readInfo(std::string_view(info).substr(0, length), address));
    info[19] = '\xff';
    assert(!readInfo(info, address));

    auto players = queryPacket(address, 'c');
    appendNumber(players, 1, 2);
    appendString(players, "CJ", 1);
    appendNumber(players, static_cast<uint32_t>(-17), 4);
    const auto listed = readPlayers(players, address);
    assert(listed && listed->size() == 1 && listed->front().name == "CJ" && listed->front().score == -17);
    assert(!readPlayers(players.substr(0, players.size() - 1), address));
    players[12] = '\xff';
    assert(!readPlayers(players, address));

    auto rules = queryPacket(address, 'r');
    appendNumber(rules, 2, 2);
    appendString(rules, "version", 1);
    appendString(rules, "0.3.7-R5", 1);
    appendString(rules, "weather", 1);
    appendString(rules, "10", 1);
    const auto parsedRules = readRules(rules, address);
    assert(parsedRules && parsedRules->size() == 2 && parsedRules->front() == Rule("version", "0.3.7-R5"));
    assert(parsedRules->back() == Rule("weather", "10"));
    assert(!readRules(rules + '\0', address));

    const auto ping = queryPacket(address, 'p', 0xa1b2c3d4);
    assert(ping.substr(10) == "p\xd4\xc3\xb2\xa1");
    assert(readPing(ping, address, 0xa1b2c3d4));
    assert(!readPing(ping, address, 0xa1b2c3d5));
    assert(!readPing(ping.substr(0, 14), address, 0xa1b2c3d4));

    auto extras = queryPacket(address, 'o');
    appendString(extras, "https://discord.gg/server", 4);
    appendString(extras, "https://example.org/light.png", 4);
    appendString(extras, "https://example.org/dark.jpg", 4);
    const auto oldExtras = readExtras(extras, address);
    assert(oldExtras && oldExtras->logo.empty() && oldExtras->darkBanner == "https://example.org/dark.jpg");
    const size_t logoOffset = extras.size();
    appendString(extras, "https://example.org/logo.gif", 4);
    const auto parsedExtras = readExtras(extras, address);
    assert(parsedExtras && parsedExtras->logo == "https://example.org/logo.gif");
    assert(parsedExtras->discord == "https://discord.gg/server");
    assert(parsedExtras->lightBanner == "https://example.org/light.png");
    for (size_t length = 0; length < extras.size(); ++length) {
        if (length != logoOffset)
            assert(!readExtras(std::string_view(extras).substr(0, length), address));
    }
    assert(!readExtras(extras + '\0', address));
    assert(!readExtras(extras, *parseAddress("127.4.6.200:7778")));
    assert(!readExtras(queryPacket(address, 'p', 13), address));
}

void jsonTest()
{
    const auto rows = parseServerList(R"(
        [
          {"ip":"203.0.113.7:7777","hn":"M\u00e9xico \ud83c\udf34",
           "gm":"Roleplay \"Night\"","pc":250,"pm":500,"la":"Español","pa":true,
           "vn":"omp 1.5.0","omp":true,"pr":true,"verified":true,
           "unknown":{"nested":[null,true,false,-1.25e+2]}},
          {"ip":"203.0.113.007:07777","hn":"duplicate"},
          {"ip":"invalid:7777"},
          {"ip":"198.51.100.4:7777","hn":"Open","pc":65536,"pm":75,"pa":false},
          null
        ]
    )");
    assert(rows.size() == 2);
    assert(rows[0].info->name == "México 🌴" && rows[0].info->mode == "Roleplay \"Night\"");
    assert(rows[0].info->language == "Español" && rows[0].info->players == 250 && rows[0].info->password);
    assert(rows[0].version == "omp 1.5.0" && rows[0].openMp && rows[0].partner && rows[0].verified);
    assert(rows[1].info->players == 0 && rows[1].info->capacity == 75 && !rows[1].info->password);
    assert(rows[1].version.empty() && !rows[1].openMp && !rows[1].partner && !rows[1].verified);
    assert(parseServerList("[]").empty());
    for (const auto* invalid : {"{}", "[", "[1,]", "[01]", "[1.]", "[1e]", "[1]false",
                                R"(["\uD800"])", R"(["\uDF34"])", R"(["\uG000"])", "[\"\xc0\xaf\"]"})
        rejects([&] { parseServerList(invalid); });
    rejects([] { parseServerList(std::string(34, '[') + std::string(34, ']')); });
}

void dlVersionTest()
{
    assert(isDLVersion("0.3.DL-R1"));
    assert(isDLVersion("SA-MP 0.3.dl-r1"));
    assert(!isDLVersion("0.3.7-R3"));
    assert(!isDLVersion("omp 1.6.7"));
    assert(!isDLVersion("0.3.DLC"));
    assert(!isDLVersion("10.3.DL"));
    Server server{};
    server.version = "0.3.7-R5";
    Details details;
    assert(reportedVersion(server, &details) == server.version);
    details.rules = std::vector<Rule>{{"version", "0.3.DL-R1"}};
    assert(isDLVersion(reportedVersion(server, &details)));
    assert(serverVersion(true, Version::R5, Version::R3) == Version::DL);
    assert(serverVersion(false, Version::R5, Version::R3) == Version::R5);
    assert(serverVersion(false, std::nullopt, Version::R3) == Version::R3);
    assert(serverVersion(false, Version::DL, Version::R5) == Version::DL);
    assert(versionFiles(Version::DL) == Version::R3);
    assert(std::wstring_view(versionFolder(Version::DL)) == L"R3");
    assert(versionId(Version::DL) == "DL");
}

void launchTest()
{
    const auto address = *parseAddress("203.0.113.7:7777");
    assert(gameArguments(address, "CJ", "") == "gta_sa.exe -c -n CJ -h 203.0.113.7 -p 7777");
    assert(gameArguments(address, "CJ", "a_b+") == "gta_sa.exe -c -n CJ -h 203.0.113.7 -p 7777 -z a_b+");
    assert(legacyToken("René", 24));
    assert(legacyToken(std::string(24, 'x'), 24));
    for (const auto* bad : {"two words", "x-d", "x/-h", "\"x\"", "x\ty"})
        rejects([&] { gameArguments(address, "CJ", bad); });
    rejects([&] { gameArguments(address, "", ""); });
    rejects([&] { gameArguments(address, std::string(25, 'x'), ""); });
    rejects([&] { gameArguments(address, "CJ", std::string(256, 'x')); });
    rejects([&] { gameArguments(address, std::string("x\0y", 3), ""); });
}

void manifestTest()
{
    const auto entry = [](std::string_view path, std::string_view size = "1024") {
        return "{\"path\":\"" + std::string(path) + "\",\"url\":\"https://cdn.example.org/R5/" + std::string(path) +
               "\",\"sha256\":\"" + std::string(64, 'A') + "\",\"size\":" + std::string(size) + "}";
    };
    const auto manifest = [&](std::string_view version, std::string_view extra = "", bool skipLast = false) {
        std::string files = entry("samp.dll");
        const auto count = std::size(supportFiles) - (skipLast ? 1 : 0);
        for (size_t index = 0; index < count; ++index) {
            std::wstring_view file = supportFiles[index];
            files += "," + entry(std::string(file.begin(), file.end()));
        }
        files += extra;
        return "{\"version\":\"" + std::string(version) + "\",\"files\":[" + files + "]}";
    };

    const auto files = parseClientManifest(manifest("0.3.7-R5"), Version::R5);
    assert(files.size() == std::size(supportFiles) + 1);
    assert(files[0].path == L"samp.dll" && files[0].size == 1024 && files[0].sha256 == std::string(64, 'a'));
    assert(files[0].url == "https://cdn.example.org/R5/samp.dll");
    assert(parseClientManifest(manifest("R5"), Version::R5).size() == files.size());
    rejects([&] { parseClientManifest(manifest("0.3.7-R5"), Version::R3); });
    rejects([&] { parseClientManifest(manifest("0.3.7-R5", "", true), Version::R5); });
    rejects([&] { parseClientManifest(manifest("0.3.7-R5", "," + entry("samp.dll")), Version::R5); });

    auto replaced = manifest("0.3.7-R5");
    const auto swap = [&](std::string_view from, std::string_view to) {
        auto copy = replaced;
        copy.replace(copy.find(from), from.size(), to);
        return copy;
    };
    rejects([&] { parseClientManifest(swap("https://cdn", "http://cdn"), Version::R5); });
    rejects([&] { parseClientManifest(swap("\"samp.dll\",\"url", "\"../samp.dll\",\"url"), Version::R5); });
    rejects([&] { parseClientManifest(swap(std::string(64, 'A'), std::string(63, 'A') + "g"), Version::R5); });
    assert(parseClientManifest(swap("\"size\":1024", "\"size\":0"), Version::R5)[0].size == 0);
    rejects([&] { parseClientManifest(swap("\"size\":1024", "\"size\":-1"), Version::R5); });
    rejects([&] { parseClientManifest(swap("\"size\":1024", "\"size\":1.5"), Version::R5); });
    rejects([&] { parseClientManifest(swap("\"size\":1024", "\"size\":\"1024\""), Version::R5); });
    rejects([&] { parseClientManifest("[]", Version::R5); });

    assert(officialClient("9c9b2cc31a4ced6967420b1880c096b5c4e7630e227aa379be4019c21b6fddc1") == Version::R3);
    assert(officialClient("b72b5dbe725f81864ca3f78bc7063bda56cc05fc7188af822fa7a754432553a2") == Version::R5);
    assert(!officialClient("de07a850590a43d83a40f9251741c07d3d0d74a217d5a09cb498a32982e8315b"));
    assert(unsupportedClient("de07a850590a43d83a40f9251741c07d3d0d74a217d5a09cb498a32982e8315b") == "0.3.7-R2");
    assert(unsupportedClient(std::string(64, '0')).empty());
}

}

int main()
{
    queryTest();
    jsonTest();
    dlVersionTest();
    launchTest();
    manifestTest();
    std::cout << "Query packet, server-list JSON, DL detection, launch argument, and client manifest tests passed.\n";
}
