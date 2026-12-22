#include "core/Hash.hpp"

#include <Windows.h>
#include <bcrypt.h>

#include <cctype>
#include <vector>

namespace tolmach {

std::string Sha256Hex(const std::string& data) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return {};
    }
    DWORD objectSize = 0;
    DWORD hashSize = 0;
    DWORD written = 0;
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &written, 0) != 0 ||
        BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashSize), sizeof(hashSize), &written, 0) != 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    std::vector<UCHAR> object(objectSize);
    std::vector<UCHAR> digest(hashSize);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) == 0 &&
        BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()), 0) == 0 &&
        BCryptFinishHash(hash, digest.data(), hashSize, 0) == 0) {
        static const char* digits = "0123456789abcdef";
        hex.resize(digest.size() * 2);
        for (std::size_t i = 0; i < digest.size(); ++i) {
            hex[i * 2] = digits[digest[i] >> 4];
            hex[i * 2 + 1] = digits[digest[i] & 0x0F];
        }
    }
    if (hash) {
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return hex;
}

bool Sha256Equals(const std::string& data, const std::string& expectedHex) {
    if (expectedHex.size() != 64) {
        return false;
    }
    const auto actual = Sha256Hex(data);
    if (actual.size() != 64) {
        return false;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        const auto left = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(actual[i])));
        const auto right = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(expectedHex[i])));
        if (left != right) {
            return false;
        }
    }
    return true;
}

}  // namespace tolmach
