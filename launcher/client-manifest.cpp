#include "client-manifest.h"

#include "json.h"
#include "support-files.h"

#include <algorithm>
#include <charconv>
#include <map>

namespace saol {
namespace {

[[noreturn]] void invalid()
{
    throw std::runtime_error("The client manifest has an invalid version, file list, or checksum.");
}

const json::Value& field(const json::Value& value, std::string_view key)
{
    if (const auto object = std::get_if<json::Object>(&value)) {
        if (const auto match = object->find(key); match != object->end())
            return match->second;
    }
    invalid();
}

const std::string& text(const json::Value& value, std::string_view key)
{
    if (const auto string = std::get_if<std::string>(&field(value, key)))
        return *string;
    invalid();
}

std::string lowercase(std::string value)
{
    for (auto& c : value) {
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
    }
    return value;
}

std::string fileKey(std::wstring_view path)
{
    return lowercase(std::string(path.begin(), path.end()));
}

uint64_t fileSize(const json::Value& entry)
{
    const auto number = std::get_if<json::Number>(&field(entry, "size"));
    if (!number)
        invalid();
    const auto end = number->text.data() + number->text.size();
    uint64_t size = 0;
    const auto result = std::from_chars(number->text.data(), end, size);
    if (result.ec != std::errc{} || result.ptr != end || size > 400 * 1024 * 1024)
        invalid();
    return size;
}

}

std::vector<ClientFile> parseClientManifest(std::string_view input, Version version)
{
    const auto root = json::Parser(input).parse();
    const auto& release = text(root, "version");
    const auto folder = std::wstring_view(versionFolder(version));
    const auto label = std::wstring_view(versionLabel(version));
    if (release != std::string(folder.begin(), folder.end()) && release != std::string(label.begin(), label.end()))
        throw std::runtime_error("This manifest is for a different client version.");
    const auto files = std::get_if<json::Array>(&field(root, "files"));
    if (!files || files->size() != std::size(supportFiles) + 1)
        invalid();
    std::map<std::string, std::wstring_view, std::less<>> names{{"samp.dll", L"samp.dll"}};
    for (std::wstring_view file : supportFiles)
        names.emplace(fileKey(file), file);

    std::vector<ClientFile> result;
    uint64_t total = 0;
    for (const auto& entry : *files) {
        const auto match = names.find(lowercase(text(entry, "path")));
        auto url = text(entry, "url");
        auto sha = lowercase(text(entry, "sha256"));
        const auto size = fileSize(entry);
        total += size;
        if (match == names.end() || url.size() > 2048 || lowercase(url.substr(0, 8)) != "https://" ||
            sha.size() != 64 || sha.find_first_not_of("0123456789abcdef") != std::string::npos ||
            total > 1024ull * 1024 * 1024)
            invalid();
        result.push_back({std::wstring(match->second), std::move(url), std::move(sha), size});
        names.erase(match);
    }
    return result;
}

std::optional<Version> officialClient(std::string_view sha256)
{
    if (sha256 == "9c9b2cc31a4ced6967420b1880c096b5c4e7630e227aa379be4019c21b6fddc1")
        return Version::R3;
    if (sha256 == "b72b5dbe725f81864ca3f78bc7063bda56cc05fc7188af822fa7a754432553a2")
        return Version::R5;
    return std::nullopt;
}

std::string_view unsupportedClient(std::string_view sha256)
{
    if (sha256 == "de07a850590a43d83a40f9251741c07d3d0d74a217d5a09cb498a32982e8315b")
        return "0.3.7-R2";
    if (sha256 == "bccdb297464bd382625635be25585df07a8fa6668bc0015650708e3eb4ffcd4b")
        return "0.3.DL-R1";
    return {};
}

}
