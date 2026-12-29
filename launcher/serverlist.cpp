#include "serverlist.h"
#include "json.h"

#include <algorithm>
#include <charconv>
#include <set>

#ifdef _WIN32
#include "http.h"
#endif

namespace saol {
namespace {

template<typename T>
const T* field(const json::Object& row, std::string_view key)
{
    const auto it = row.find(key);
    return it != row.end() ? std::get_if<T>(&it->second) : nullptr;
}

std::string text(const json::Object& row, std::string_view key)
{
    const auto* value = field<std::string>(row, key);
    return value ? *value : std::string();
}

uint16_t count(const json::Object& row, std::string_view key)
{
    const auto* value = field<json::Number>(row, key);
    if (!value)
        return 0;
    uint16_t result = 0;
    const auto end = value->text.data() + value->text.size();
    const auto parsed = std::from_chars(value->text.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end ? result : 0;
}

bool flag(const json::Object& row, std::string_view key)
{
    const auto* value = field<bool>(row, key);
    return value && *value;
}

}

std::vector<Server> parseServerList(std::string_view body)
{
    const auto parsed = json::Parser(body).parse();
    const auto* rows = std::get_if<json::Array>(&parsed);
    if (!rows)
        throw std::runtime_error("The open.mp response did not contain a server list.");

    std::vector<Server> servers;
    std::set<Address> seen;
    for (const auto& entry : *rows) {
        const auto* row = std::get_if<json::Object>(&entry);
        if (!row)
            continue;
        const auto address = parseAddress(text(*row, "ip"));
        if (!address || !seen.insert(*address).second)
            continue;
        ServerInfo info{text(*row, "hn"), text(*row, "gm"), text(*row, "la"),
                        count(*row, "pc"), count(*row, "pm"), flag(*row, "pa")};
        servers.push_back({*address, std::move(info), std::nullopt, text(*row, "vn"),
                           flag(*row, "omp"), flag(*row, "pr") || flag(*row, "partner"),
                           flag(*row, "ve") || flag(*row, "verified")});
    }
    return servers;
}

#ifdef _WIN32
namespace {

bool internetAddress(Address address)
{
    const auto [a, b, c, d] = address.ip;
    return a != 0 && a != 10 && a != 127 && a < 224 &&
           !(a == 100 && b >= 64 && b <= 127) && !(a == 169 && b == 254) &&
           !(a == 172 && b >= 16 && b <= 31) && !(a == 192 && b == 168) &&
           !(a == 192 && b == 0 && c == 0) && !(a == 198 && (b == 18 || b == 19));
}

}

std::vector<Server> downloadServerList(const std::atomic_bool& cancel)
{
    const auto body = getHttps(L"api.open.mp", INTERNET_DEFAULT_HTTPS_PORT, L"/servers", 8 * 1024 * 1024, cancel);
    if (cancel.load())
        return {};
    auto servers = parseServerList(body);
    servers.erase(std::remove_if(servers.begin(), servers.end(), [](const Server& server) {
        return !internetAddress(server.address);
    }), servers.end());
    return servers;
}
#endif

}
