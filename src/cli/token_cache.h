#pragma once

#include <filesystem>
#include <string>

namespace nbase3 {

// Токен CLI хранится в профиле пользователя: Windows - DPAPI, Linux - файл 0600.
std::filesystem::path cli_token_path();
std::string load_cli_token();
bool save_cli_token(const std::string& token);
void clear_cli_token();

}  // namespace nbase3
