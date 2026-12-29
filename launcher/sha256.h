#pragma once

#include <windows.h>
#include <wincrypt.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <optional>

namespace saol {

using Digest = std::array<BYTE, 32>;

class Sha256 {
public:
    Sha256()
    {
        if (CryptAcquireContextW(&provider_, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT | CRYPT_SILENT))
            CryptCreateHash(provider_, CALG_SHA_256, 0, 0, &hash_);
    }

    ~Sha256()
    {
        if (hash_)
            CryptDestroyHash(hash_);
        if (provider_)
            CryptReleaseContext(provider_, 0);
    }

    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    bool add(const void* data, DWORD size)
    {
        return hash_ && CryptHashData(hash_, static_cast<const BYTE*>(data), size, 0);
    }

    std::optional<Digest> finish()
    {
        Digest digest{};
        DWORD size = digest.size();
        if (!hash_ || !CryptGetHashParam(hash_, HP_HASHVAL, digest.data(), &size, 0) || size != digest.size())
            return std::nullopt;
        return digest;
    }

private:
    HCRYPTPROV provider_ = 0;
    HCRYPTHASH hash_ = 0;
};

inline std::optional<Digest> fileHash(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    Sha256 hash;
    std::array<char, 65536> buffer;
    while (stream) {
        stream.read(buffer.data(), buffer.size());
        if (stream.gcount() && !hash.add(buffer.data(), static_cast<DWORD>(stream.gcount())))
            return std::nullopt;
    }
    return stream.eof() && !stream.bad() ? hash.finish() : std::nullopt;
}

inline std::string hexDigest(const Digest& digest)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string value;
    value.reserve(digest.size() * 2);
    for (const auto byte : digest) {
        value += hex[byte >> 4];
        value += hex[byte & 15];
    }
    return value;
}

}
