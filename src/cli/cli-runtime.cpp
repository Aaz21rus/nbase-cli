// Локальное окружение CLI: путь к exe, поток сообщений, код выхода.
// Полностью клиентское; с серверным common не связано.
#include "nbase.h"

#include <iostream>
#include <string>

#ifdef _WIN32
#   include <windows.h>
#else
#   include <unistd.h>
#   include <limits.h>
#   include <cstring>
#   include <cstdlib>
#endif

fs::path binpath;

fs::path GetEXEPath()
{
#ifdef _WIN32
    wchar_t buffer[4096];
    DWORD n = GetModuleFileNameW( NULL, buffer, 4096 );
    if( n == 0 )
        return fs::path();
    return fs::absolute( fs::path( buffer ) );
#else
    char buffer[PATH_MAX];
    ssize_t n = readlink( "/proc/self/exe", buffer, sizeof( buffer ) - 1 );
    if( n <= 0 )
        return fs::path();
    buffer[n] = 0;
    return fs::absolute( fs::path( buffer ) );
#endif
}

bool g_errorsToStderr = false;
bool g_echoCommands = false;
int g_cliExitCode = 0;

static std::streambuf *g_consoleBuf = nullptr;

void InitConsoleStream()
{
    g_consoleBuf = std::cout.rdbuf();
}

std::ostream &ErrStream()
{
    if( g_errorsToStderr )
        return std::cerr;
    // Отдельный поток поверх исходного stdout: std::cout может быть уже
    // перенаправлен в файл -o, сообщения должны остаться на консоли.
    static std::ostream console( g_consoleBuf != nullptr ? g_consoleBuf : std::cout.rdbuf() );
    return console;
}
