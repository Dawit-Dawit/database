#include "PasswordService.h"

#include <sodium.h>

#include <array>

namespace PasswordService
{
std::optional<std::string> hashPassword(const std::string &password)
{
    std::array<char, crypto_pwhash_STRBYTES> hash{};
    const auto result = crypto_pwhash_str(
        hash.data(),
        password.c_str(),
        static_cast<unsigned long long>(password.size()),
        crypto_pwhash_OPSLIMIT_INTERACTIVE,
        crypto_pwhash_MEMLIMIT_INTERACTIVE);

    if (result != 0)
    {
        return std::nullopt;
    }
    return std::string(hash.data());
}

bool verifyPassword(const std::string &password, const std::string &storedHash)
{
    return crypto_pwhash_str_verify(
               storedHash.c_str(),
               password.c_str(),
               static_cast<unsigned long long>(password.size())) == 0;
}
}  // namespace PasswordService