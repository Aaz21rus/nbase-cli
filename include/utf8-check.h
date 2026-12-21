#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// Проверка входного текста на корректный UTF-8.
//
// Зачем: проект работает только с UTF-8 (argv, пути, JSON, SQL). Файл,
// сохранённый в CP1251/CP866, до сервера НЕ доходит: клиент сериализует
// запрос через nlohmann::json::dump(), тот отвергает невалидные байты и
// бросает type_error.316. Пользователь видит "invalid UTF-8 byte at index 26"
// и не понимает, что не выполнилось НИ ОДНОГО оператора (запрос не ушёл).
// Поэтому проверяем текст ДО отправки и говорим, где именно проблема.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdio>
#include <string>

namespace nbtext {

struct Utf8Check
{
    bool        ok     = true;   // текст — корректный UTF-8
    std::size_t offset = 0;      // первый невалидный байт (имеет смысл при !ok)
};

// Полная проверка: отклоняет overlong-последовательности (C0 80), суррогаты
// (ED A0 80), коды > U+10FFFF и обрезанные последовательности. BOM (EF BB BF)
// является корректным UTF-8 (U+FEFF), его отсекает вызывающий код.
inline Utf8Check CheckUtf8( const std::string &text )
{
    Utf8Check r;
    const std::size_t n = text.size();
    std::size_t i = 0;
    while( i < n )
    {
        const unsigned char c = (unsigned char)text[i];
        if( c < 0x80 )
        {
            ++i;
            continue;
        }

        std::size_t  len = 0;
        unsigned int cp = 0;
        if( ( c & 0xE0 ) == 0xC0 )      { len = 2; cp = c & 0x1Fu; }
        else if( ( c & 0xF0 ) == 0xE0 ) { len = 3; cp = c & 0x0Fu; }
        else if( ( c & 0xF8 ) == 0xF0 ) { len = 4; cp = c & 0x07u; }
        else
        {
            r.ok = false;
            r.offset = i;
            return r;
        }

        if( i + len > n )
        {
            r.ok = false;
            r.offset = i;
            return r;
        }
        for( std::size_t k = 1; k < len; ++k )
        {
            const unsigned char cc = (unsigned char)text[i + k];
            if( ( cc & 0xC0 ) != 0x80 )
            {
                r.ok = false;
                r.offset = i + k;
                return r;
            }
            cp = ( cp << 6 ) | ( cc & 0x3Fu );
        }

        const bool overlong = ( len == 2 && cp < 0x80 ) ||
                              ( len == 3 && cp < 0x800 ) ||
                              ( len == 4 && cp < 0x10000 );
        const bool surrogate = ( cp >= 0xD800 && cp <= 0xDFFF );
        if( overlong || surrogate || cp > 0x10FFFF )
        {
            r.ok = false;
            r.offset = i;
            return r;
        }
        i += len;
    }
    return r;
}

// "line 2, column 9, byte 0xFB" — для сообщения пользователю.
// Строка и колонка 1-based; колонка в байтах от начала строки.
inline std::string DescribeUtf8Error( const std::string &text, std::size_t offset )
{
    std::size_t line = 1;
    std::size_t col = 1;
    for( std::size_t i = 0; i < offset && i < text.size(); ++i )
    {
        if( text[i] == '\n' ) { ++line; col = 1; }
        else ++col;
    }
    char hex[8] = { 0 };
    std::snprintf( hex, sizeof( hex ), "0x%02X",
                   offset < text.size() ? (unsigned)(unsigned char)text[offset] : 0u );
    return "line " + std::to_string( line ) + ", column " + std::to_string( col ) +
           ", byte " + hex;
}

} // namespace nbtext
