#pragma once

#include <windows.h>

#include <bcrypt.h>
#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "Bcrypt.lib")

namespace TestCommon
{
    inline std::string Hex(const std::vector<BYTE> &bytes)
    {
        std::ostringstream output;
        output << std::hex << std::setfill('0');
        for (BYTE value : bytes)
            output << std::setw(2) << static_cast<unsigned int>(value);
        return output.str();
    }

    inline std::string Sha256(const BYTE *data, size_t size)
    {
        BCRYPT_ALG_HANDLE algorithm = NULL;
        BCRYPT_HASH_HANDLE hash = NULL;
        DWORD object_size = 0;
        DWORD digest_size = 0;
        DWORD result_size = 0;

        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                        NULL, 0) < 0)
            return std::string();
        if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                              reinterpret_cast<PUCHAR>(&object_size),
                              sizeof(object_size), &result_size, 0) < 0 ||
            BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                              reinterpret_cast<PUCHAR>(&digest_size),
                              sizeof(digest_size), &result_size, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return std::string();
        }

        std::vector<BYTE> object(object_size);
        std::vector<BYTE> digest(digest_size);
        if (BCryptCreateHash(algorithm, &hash, object.data(), object_size,
                             NULL, 0, 0) < 0 ||
            BCryptHashData(hash, const_cast<PUCHAR>(data),
                           static_cast<ULONG>(size), 0) < 0 ||
            BCryptFinishHash(hash, digest.data(), digest_size, 0) < 0) {
            if (hash)
                BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            return std::string();
        }

        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return Hex(digest);
    }

    inline std::string Sha256(const std::vector<BYTE> &bytes)
    {
        return Sha256(bytes.empty() ? NULL : bytes.data(), bytes.size());
    }

    inline std::string Sha256(const std::string &value)
    {
        return Sha256(reinterpret_cast<const BYTE *>(value.data()), value.size());
    }
}
