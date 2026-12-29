#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace saol {

struct Address {
    std::array<uint8_t, 4> ip{};
    uint16_t port = 0;

    bool operator==(const Address& other) const { return ip == other.ip && port == other.port; }
    bool operator!=(const Address& other) const { return !(*this == other); }
    bool operator<(const Address& other) const { return std::tie(ip, port) < std::tie(other.ip, other.port); }
    std::string host() const;
    std::string str() const;
};

std::optional<Address> parseAddress(std::string_view text);

struct ServerInfo {
    std::string name, mode, language;
    uint16_t players = 0, capacity = 0;
    bool password = false;
};

struct Player {
    std::string name;
    int32_t score;
};

using Rule = std::pair<std::string, std::string>;

struct ExtraInfo {
    std::string discord, lightBanner, darkBanner, logo;
};

struct Details {
    std::optional<std::vector<Player>> players;
    std::optional<std::vector<Rule>> rules;
    std::optional<ExtraInfo> extras;
};

struct Server {
    Address address;
    std::optional<ServerInfo> info;
    std::optional<unsigned> ping;
    std::string version{};
    bool openMp = false;
    bool partner = false;
    bool verified = false;
    std::optional<ExtraInfo> extras{};
};

std::string queryPacket(Address address, char opcode, uint32_t pingToken = 0);
std::optional<ServerInfo> readInfo(std::string_view packet, Address address);
std::optional<std::vector<Player>> readPlayers(std::string_view packet, Address address);
std::optional<std::vector<Rule>> readRules(std::string_view packet, Address address);
std::optional<ExtraInfo> readExtras(std::string_view packet, Address address);
std::string_view reportedVersion(const Server& server, const Details* details = nullptr);
bool isDLVersion(std::string_view version);
bool readPing(std::string_view packet, Address address, uint32_t token);

#ifdef _WIN32
void queryServers(std::vector<Server>& servers, const std::atomic_bool& cancel,
                  const std::function<void(size_t, size_t)>& publish);
Details queryDetails(Address address, const std::atomic_bool& cancel);
#endif

}
