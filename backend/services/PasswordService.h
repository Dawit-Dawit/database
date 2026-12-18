#pragma once

#include <optional>
#include <string>

namespace PasswordService
{
std::optional<std::string> hashPassword(const std::string &password);
bool verifyPassword(const std::string &password, const std::string &storedHash);
}  // namespace PasswordService