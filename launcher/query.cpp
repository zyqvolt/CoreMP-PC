#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#endif

#include "query.h"

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace saol {

std::string Address::host() const
{
    return std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." +
           std::to_string(ip[2]) + "." + std::to_string(ip[3]);
}

std::string Address::str() const
{
    return host() + ":" + std::to_string(port);
}

std::optional<Address> parseAddress(std::string_view text)
{
    Address address;
    for (size_t i = 0; i <= address.ip.size(); ++i) {
        const bool port = i == address.ip.size();
        const auto end = port ? text.size() : text.find(i == 3 ? ':' : '.');
        if (end == std::string_view::npos || end == 0 || end > (port ? 5u : 3u))
            return std::nullopt;
        unsigned value = 0;
        const auto result = std::from_chars(text.data(), text.data() + end, value);
        if (result.ec != std::errc{} || result.ptr != text.data() + end ||
            value > (port ? 65535u : 255u))
            return std::nullopt;
        if (port) {
            address.port = static_cast<uint16_t>(value);
        } else {
            address.ip[i] = static_cast<uint8_t>(value);
            text.remove_prefix(end + 1);
        }
    }
    return address.port ? std::optional<Address>(address) : std::nullopt;
}

std::string queryPacket(Address address, char opcode, uint32_t pingToken)
{
    std::string packet = "SAMP";
    for (uint8_t octet : address.ip)
        packet += static_cast<char>(octet);
    packet += static_cast<char>(address.port & 0xff);
    packet += static_cast<char>(address.port >> 8);
    packet += opcode;
    if (opcode == 'p') {
        for (unsigned shift = 0; shift < 32; shift += 8)
            packet += static_cast<char>((pingToken >> shift) & 0xff);
    }
    return packet;
}

namespace {

class Reader {
public:
    Reader(std::string_view packet, Address address, char opcode)
    {
        const std::string header = queryPacket(address, opcode);
        if (packet.substr(0, header.size()) == header)
            bytes_ = packet.substr(header.size());
        else
            valid_ = false;
    }

    uint32_t number(size_t size)
    {
        if (!take(size))
            return 0;
        uint32_t value = 0;
        for (size_t i = 0; i < size; ++i)
            value |= static_cast<uint32_t>(static_cast<uint8_t>(bytes_[i])) << (8 * i);
        bytes_.remove_prefix(size);
        return value;
    }

    std::string string(size_t lengthSize)
    {
        const size_t length = number(lengthSize);
        if (!take(length))
            return {};
        std::string value(bytes_.substr(0, length));
        bytes_.remove_prefix(length);
        return value;
    }

    size_t remaining() const { return bytes_.size(); }
    bool complete() const { return valid_ && bytes_.empty(); }

private:
    bool take(size_t size)
    {
        valid_ = valid_ && size <= bytes_.size();
        return valid_;
    }

    std::string_view bytes_;
    bool valid_ = true;
};

}

std::optional<ServerInfo> readInfo(std::string_view packet, Address address)
{
    Reader data(packet, address, 'i');
    const auto password = data.number(1);
    ServerInfo info;
    info.password = password != 0;
    info.players = static_cast<uint16_t>(data.number(2));
    info.capacity = static_cast<uint16_t>(data.number(2));
    info.name = data.string(4);
    info.mode = data.string(4);
    info.language = data.string(4);
    if (!data.complete() || password > 1)
        return std::nullopt;
    return info;
}

std::optional<std::vector<Player>> readPlayers(std::string_view packet, Address address)
{
    Reader data(packet, address, 'c');
    const auto count = data.number(2);
    if (count > data.remaining() / 5)
        return std::nullopt;
    std::vector<Player> players;
    players.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        std::string name = data.string(1);
        const auto score = data.number(4);
        const int64_t signedScore = score < 0x80000000u ? score : static_cast<int64_t>(score) - 0x100000000ll;
        players.push_back({std::move(name), static_cast<int32_t>(signedScore)});
    }
    if (!data.complete())
        return std::nullopt;
    return players;
}

std::optional<std::vector<Rule>> readRules(std::string_view packet, Address address)
{
    Reader data(packet, address, 'r');
    const auto count = data.number(2);
    if (count > data.remaining() / 2)
        return std::nullopt;
    std::vector<Rule> rules;
    rules.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        std::string name = data.string(1);
        rules.emplace_back(std::move(name), data.string(1));
    }
    if (!data.complete())
        return std::nullopt;
    return rules;
}

std::string_view reportedVersion(const Server& server, const Details* details)
{
    if (details && details->rules) {
        for (const auto& [key, value] : *details->rules)
            if (key == "version" && !value.empty())
                return value;
    }
    return server.version;
}

bool isDLVersion(std::string_view version)
{
    const auto start = version.find("0.3.");
    if (start == std::string_view::npos || (start && version[start - 1] != ' '))
        return false;
    version.remove_prefix(start + 4);
    return version.size() >= 2 && (version[0] == 'D' || version[0] == 'd') &&
           (version[1] == 'L' || version[1] == 'l') &&
           (version.size() == 2 || version[2] == '-' || version[2] == ' ');
}

bool readPing(std::string_view packet, Address address, uint32_t token)
{
    return packet == queryPacket(address, 'p', token);
}

std::optional<ExtraInfo> readExtras(std::string_view packet, Address address)
{
    Reader data(packet, address, 'o');
    ExtraInfo extras;
    extras.discord = data.string(4);
    extras.lightBanner = data.string(4);
    extras.darkBanner = data.string(4);
    if (!data.complete())
        extras.logo = data.string(4);
    if (!data.complete())
        return std::nullopt;
    return extras;
}

#ifdef _WIN32
namespace {

class QuerySocket {
public:
    QuerySocket()
    {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
            throw std::runtime_error("Winsock could not start.");
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == INVALID_SOCKET) {
            WSACleanup();
            throw std::runtime_error("Could not open the UDP query socket.");
        }
        BOOL reset = FALSE;
        DWORD returned = 0;
        constexpr DWORD suppressUdpReset = _WSAIOW(IOC_VENDOR, 12);
        WSAIoctl(socket_, suppressUdpReset, &reset, sizeof(reset), nullptr, 0, &returned, nullptr, nullptr);
    }

    ~QuerySocket()
    {
        closesocket(socket_);
        WSACleanup();
    }

    QuerySocket(const QuerySocket&) = delete;
    QuerySocket& operator=(const QuerySocket&) = delete;

    void send(Address address, char opcode, uint32_t token = 0) const
    {
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(address.port);
        std::copy(address.ip.begin(), address.ip.end(), reinterpret_cast<uint8_t*>(&target.sin_addr));
        const auto packet = queryPacket(address, opcode, token);
        sendto(socket_, packet.data(), static_cast<int>(packet.size()), 0,
               reinterpret_cast<const sockaddr*>(&target), sizeof(target));
    }

    template<typename Consume>
    void receive(ULONGLONG deadline, const std::atomic_bool& cancel, Consume consume) const
    {
        std::array<char, 65507> bytes{};
        while (!cancel.load()) {
            const auto now = GetTickCount64();
            if (now >= deadline)
                break;
            fd_set readable;
            FD_ZERO(&readable);
            FD_SET(socket_, &readable);
            timeval timeout{0, static_cast<long>(std::min<ULONGLONG>(deadline - now, 50) * 1000)};
            const int ready = select(0, &readable, nullptr, nullptr, &timeout);
            if (ready == SOCKET_ERROR)
                throw std::runtime_error("Could not receive UDP query replies.");
            if (!ready)
                continue;
            sockaddr_in source{};
            int sourceSize = sizeof(source);
            const int length = recvfrom(socket_, bytes.data(), static_cast<int>(bytes.size()), 0,
                                        reinterpret_cast<sockaddr*>(&source), &sourceSize);
            if (length < 11 || source.sin_family != AF_INET)
                continue;
            Address address;
            const auto* ip = reinterpret_cast<const uint8_t*>(&source.sin_addr);
            std::copy_n(ip, address.ip.size(), address.ip.begin());
            address.port = ntohs(source.sin_port);
            if (consume(address, std::string_view(bytes.data(), length), GetTickCount64()))
                break;
        }
    }

private:
    SOCKET socket_;
};

}

void queryServers(std::vector<Server>& servers, const std::atomic_bool& cancel,
                  const std::function<void(size_t, size_t)>& publish)
{
    if (servers.empty())
        return;
    QuerySocket socket;
    constexpr size_t batchSize = 64;
    for (size_t first = 0; first < servers.size() && !cancel.load(); first += batchSize) {
        const auto end = std::min(first + batchSize, servers.size());
        const auto deadline = GetTickCount64() + 850;
        std::array<ULONGLONG, batchSize> sent{};
        std::array<bool, batchSize> infoReceived{};
        std::array<bool, batchSize> rulesReceived{};
        size_t pending = 4 * (end - first);
        for (size_t i = first; i < end; ++i) {
            sent[i - first] = GetTickCount64();
            socket.send(servers[i].address, 'i');
            socket.send(servers[i].address, 'p', static_cast<uint32_t>(sent[i - first] + i));
            socket.send(servers[i].address, 'o');
            socket.send(servers[i].address, 'r');
        }
        socket.receive(deadline, cancel, [&](Address address, std::string_view packet, ULONGLONG now) {
            for (size_t i = first; i < end; ++i) {
                auto& server = servers[i];
                if (!(server.address == address))
                    continue;
                const auto elapsed = now - sent[i - first];
                if (packet[10] == 'p' && !server.ping &&
                    readPing(packet, address, static_cast<uint32_t>(sent[i - first] + i))) {
                    server.ping = static_cast<unsigned>(elapsed);
                    --pending;
                }
                if (packet[10] == 'i' && !infoReceived[i - first]) {
                    if (auto info = readInfo(packet, address)) {
                        server.info = std::move(info);
                        infoReceived[i - first] = true;
                        --pending;
                    }
                }
                if (packet[10] == 'o' && !server.extras) {
                    if (auto extras = readExtras(packet, address)) {
                        server.extras = std::move(extras);
                        server.openMp = true;
                        --pending;
                    }
                }
                if (packet[10] == 'r' && !rulesReceived[i - first]) {
                    if (auto rules = readRules(packet, address)) {
                        const auto version = std::find_if(rules->begin(), rules->end(), [](const Rule& rule) {
                            return rule.first == "version";
                        });
                        if (version != rules->end() && !version->second.empty())
                            server.version = std::move(version->second);
                        rulesReceived[i - first] = true;
                        --pending;
                    }
                }
                break;
            }
            return pending == 0;
        });
        if (!cancel.load())
            publish(first, end);
    }
}

Details queryDetails(Address address, const std::atomic_bool& cancel)
{
    QuerySocket socket;
    socket.send(address, 'c');
    socket.send(address, 'r');
    socket.send(address, 'o');
    Details details;
    socket.receive(GetTickCount64() + 1250, cancel,
                   [&](Address from, std::string_view packet, ULONGLONG) {
        if (!(from == address))
            return false;
        if (packet[10] == 'c' && !details.players)
            details.players = readPlayers(packet, address);
        if (packet[10] == 'r' && !details.rules)
            details.rules = readRules(packet, address);
        if (packet[10] == 'o' && !details.extras)
            details.extras = readExtras(packet, address);
        return details.players && details.rules && details.extras;
    });
    return details;
}
#endif

}
