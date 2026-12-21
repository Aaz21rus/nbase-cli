#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "token_cache.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nbase3 {
namespace {

std::filesystem::path base_dir()
{
#ifdef _WIN32
    const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
    if (local == nullptr || local[0] == L'\0')
        return {};
    return std::filesystem::path(local) / "nbase3";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg != nullptr && xdg[0] != '\0')
        return std::filesystem::path(xdg) / "nbase3";
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0')
        return {};
    return std::filesystem::path(home) / ".config" / "nbase3";
#endif
}

#ifdef _WIN32
bool write_blob(const std::filesystem::path& path, const std::vector<unsigned char>& data)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

bool read_blob(const std::filesystem::path& path, std::vector<unsigned char>& data)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}
#endif

}  // namespace

std::filesystem::path cli_token_path()
{
    const auto dir = base_dir();
    if (dir.empty())
        return {};
#ifdef _WIN32
    return dir / "session.dat";
#else
    return dir / "session";
#endif
}

std::string load_cli_token()
{
    const auto path = cli_token_path();
    if (path.empty())
        return {};

#ifdef _WIN32
    std::vector<unsigned char> encrypted;
    if (!read_blob(path, encrypted) || encrypted.empty())
        return {};

    DATA_BLOB input{};
    input.pbData = encrypted.data();
    input.cbData = static_cast<DWORD>(encrypted.size());

    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};

    std::string token(reinterpret_cast<const char*>(output.pbData), output.cbData);
    LocalFree(output.pbData);
    return token;
#else
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    std::string token((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    return token;
#endif
}

bool save_cli_token(const std::string& token)
{
    const auto path = cli_token_path();
    if (path.empty() || token.empty())
        return false;

    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return false;

#ifdef _WIN32
    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(token.data()));
    input.cbData = static_cast<DWORD>(token.size());

    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"nbase3 session", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output))
        return false;

    const std::vector<unsigned char> encrypted(output.pbData,
                                               output.pbData + output.cbData);
    LocalFree(output.pbData);
    return write_blob(path, encrypted);
#else
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out.write(token.data(), static_cast<std::streamsize>(token.size()));
        if (!out)
            return false;
    }
    chmod(path.c_str(), 0600);
    return true;
#endif
}

void clear_cli_token()
{
    const auto path = cli_token_path();
    if (path.empty())
        return;
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

}  // namespace nbase3
