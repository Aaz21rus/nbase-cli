// Тест проверки UTF-8 (include/utf8-check.h).
//
// В сборку проекта не входит: отдельный файл, чтобы не менять vcxproj/CMake.
// Запуск (из корня репозитория, в окружении MSVC):
//   cl /nologo /std:c++20 /EHsc /W4 /I nbase-cli\include ^
//      nbase-cli\tests\utf8-check-test.cpp
//   utf8-check-test.exe
// Ожидается "N passed, 0 failed" и код возврата 0.
//
// Зачем: файл -i в CP1251 не доходит до сервера (JSON-сериализация запроса
// отвергает байты), и пользователь видит ошибку nlohmann вместо причины.
// Проверка должна находить первый плохой байт и объяснять, где он.
#include "utf8-check.h"

#include <cstdio>
#include <string>

using nbtext::CheckUtf8;
using nbtext::DescribeUtf8Error;

static int g_fail = 0;
static int g_pass = 0;

static void Check( const char *name, bool ok, const std::string &detail = std::string() )
{
    if( ok ) { ++g_pass; return; }
    ++g_fail;
    std::printf( "FAIL  %-52s %s\n", name, detail.c_str() );
}

static void ExpectOk( const char *name, const std::string &text )
{
    const auto r = CheckUtf8( text );
    Check( name, r.ok, "expected valid" );
}

static void ExpectBad( const char *name, const std::string &text, std::size_t wantOffset )
{
    const auto r = CheckUtf8( text );
    Check( name, !r.ok && r.offset == wantOffset,
           "ok=" + std::to_string( (int)r.ok ) + " offset=" + std::to_string( r.offset ) );
}

int main()
{
    // Валидный UTF-8.
    ExpectOk( "ascii", "SELECT 1 AS result;" );
    ExpectOk( "cyrillic utf8", "SELECT 'привет' AS result;" );
    ExpectOk( "empty", "" );
    ExpectOk( "bom is valid utf8", std::string( "\xEF\xBB\xBF" ) + "SELECT 1;" );
    ExpectOk( "four byte emoji", "SELECT '\xF0\x9F\x98\x80';" );
    ExpectOk( "two byte latin", "caf\xC3\xA9" );

    // CP1251/CP866 и прочий мусор — именно этот случай даёт
    // "invalid UTF-8 byte at index N" в ответе вместо внятной причины.
    ExpectBad( "cp1251 word", std::string( "SELECT\xD4\xFB\xE2 2 AS result;" ), 7 );
    ExpectBad( "single fb byte", std::string( "\xFB" ), 0 );
    ExpectBad( "ff byte", std::string( "\xFF" ), 0 );
    ExpectBad( "lone continuation", std::string( "a\x80" ), 1 );

    // Битые последовательности.
    ExpectBad( "overlong c0 80", std::string( "\xC0\x80" ), 0 );
    ExpectBad( "truncated 3 byte", std::string( "\xE2\x80" ), 0 );
    ExpectBad( "bad continuation", std::string( "\xE2\x28\xA1" ), 1 );
    ExpectBad( "surrogate d800", std::string( "\xED\xA0\x80" ), 0 );
    ExpectBad( "above u+10ffff", std::string( "\xF4\x90\x80\x80" ), 0 );

    // Описание места: строка/колонка/байт.
    {
        const std::string text = "ab\ncd";
        const std::string d = DescribeUtf8Error( text, 4 );
        Check( "describe line/column/byte",
               d == "line 2, column 2, byte 0x64", d );
    }
    {
        const std::string text = std::string( "SELECT 1;\nSELECT \xD4\xFB\xE2 2" );
        const auto r = CheckUtf8( text );
        const std::string d = DescribeUtf8Error( text, r.offset );
        Check( "describe cp1251 position",
               d == "line 2, column 9, byte 0xFB", d );
    }

    std::printf( "\n%d passed, %d failed\n", g_pass, g_fail );
    return g_fail == 0 ? 0 : 1;
}
