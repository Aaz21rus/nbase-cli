#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// Разбиение SQL-пакета на операторы — для -e/--echo (отладка скриптов).
//
// Зачем свой разбор, а не split по ';': точка с запятой встречается внутри
// строк ('a;b'), кавычечных идентификаторов ("col;name", [col;name]) и
// комментариев (-- ;, /* ; */), а внутри BEGIN...END она разделяет операторы
// ОДНОГО составного оператора. Поэтому разбор идёт посимвольно, с учётом
// кавычек, комментариев и вложенности блоков.
//
// Контракт:
//   * текст чанка — дословный срез входного текста: эхо показывает то, что
//     написано в скрипте, а не пересобранный текст;
//   * ведущие комментарии и пробелы приклеены к следующему оператору
//     (поэтому комментарий виден рядом с оператором, к которому относится);
//   * хвостовые комментарии после последнего оператора дают чанк
//     hasStatement = false — их печатают, только если пакет дошёл до конца;
//   * при любом сомнении (незакрытая строка/комментарий, несбалансированные
//     BEGIN/END) возвращается false, и вызывающий печатает пакет целиком,
//     как до появления -e.
//
// Разбор НИКОГДА не влияет на выполнение: на сервер уходит ровно тот же
// текст, что и без -e. Это только способ показать операторы.
//
// Диалект — MSSQL-подобный (как NitrosBase): экранирование кавычки удвоением
// ('' и ""), вложенные блочные комментарии, [идентификатор] с ]] внутри,
// GO пакетным разделителем НЕ считается (его обрабатывает вызывающий код).
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace nbsql {

struct SqlChunk
{
    std::string text;          // дословный фрагмент входного текста
    bool        hasStatement;  // true — чанк содержит оператор; false — только комментарии/пробелы
};

namespace detail {

inline bool IsWordStart( char c )
{
    return ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || c == '_';
}

inline bool IsWordChar( char c )
{
    return IsWordStart( c ) || ( c >= '0' && c <= '9' ) || c == '$' || c == '@' || c == '#';
}

// Сравнение слова с ключевым словом без учёта регистра (только ASCII:
// SQL-ключевые слова латинские, кириллица в именах сравнивается как есть).
inline bool IsKeyword( std::string_view word, const char *keyword )
{
    std::size_t i = 0;
    for( ; i < word.size(); ++i )
    {
        char c = keyword[i];
        if( c == 0 )
            return false;                      // слово длиннее ключевого
        char w = word[i];
        if( w >= 'a' && w <= 'z' ) w = char( w - 'a' + 'A' );
        if( w != c )
            return false;
    }
    return keyword[i] == 0;                    // слово не длиннее ключевого
}

// Пропустить пробелы и комментарии начиная с pos. Возвращает позицию первого
// значимого символа (или size, если дошли до конца). Нужен для BEGIN TRAN и
// CREATE PROC, где решение зависит от СЛЕДУЮЩЕГО слова.
inline std::size_t SkipSpaceAndComments( const std::string &sql, std::size_t pos )
{
    const std::size_t n = sql.size();
    while( pos < n )
    {
        const char c = sql[pos];
        if( c == ' ' || c == '\t' || c == '\r' || c == '\n' )
        {
            ++pos;
            continue;
        }
        if( c == '-' && pos + 1 < n && sql[pos + 1] == '-' )
        {
            while( pos < n && sql[pos] != '\n' )
                ++pos;
            continue;
        }
        if( c == '/' && pos + 1 < n && sql[pos + 1] == '*' )
        {
            // Вложенность здесь не нужна: важно лишь найти конец комментария.
            int depth = 0;
            while( pos < n )
            {
                if( sql[pos] == '/' && pos + 1 < n && sql[pos + 1] == '*' ) { depth++; pos += 2; continue; }
                if( sql[pos] == '*' && pos + 1 < n && sql[pos + 1] == '/' )
                {
                    depth--;
                    pos += 2;
                    if( depth == 0 ) break;
                    continue;
                }
                ++pos;
            }
            continue;
        }
        break;
    }
    return pos;
}

// Следующее слово после pos (пробелы и комментарии пропускаются).
// Пустая строка — если слова нет.
inline std::string PeekWord( const std::string &sql, std::size_t pos )
{
    pos = SkipSpaceAndComments( sql, pos );
    std::size_t b = pos;
    while( pos < sql.size() && IsWordChar( sql[pos] ) )
        ++pos;
    return sql.substr( b, pos - b );
}

// Пропустить строковый литерал или кавычечный идентификатор.
// open == close для строки/двойных кавычек; escape — удвоение символа.
// Возвращает позицию ЗА закрывающим символом через out; false — не закрыт.
inline bool SkipQuoted( const std::string &sql, std::size_t pos, char open, char close,
                        std::size_t &out )
{
    const std::size_t n = sql.size();
    ++pos;                                     // за открывающий
    while( pos < n )
    {
        const char c = sql[pos];
        if( c == close )
        {
            if( pos + 1 < n && sql[pos + 1] == close ) { pos += 2; continue; }  // '' или "" или ]]
            out = pos + 1;
            return true;
        }
        ++pos;
    }
    (void)open;
    return false;                              // незакрыто
}

// Пропустить блочный комментарий с учётом вложенности. false — не закрыт.
inline bool SkipBlockComment( const std::string &sql, std::size_t pos, std::size_t &out )
{
    const std::size_t n = sql.size();
    int depth = 0;
    while( pos < n )
    {
        if( sql[pos] == '/' && pos + 1 < n && sql[pos + 1] == '*' ) { depth++; pos += 2; continue; }
        if( sql[pos] == '*' && pos + 1 < n && sql[pos + 1] == '/' )
        {
            depth--;
            pos += 2;
            if( depth == 0 ) { out = pos; return true; }
            continue;
        }
        ++pos;
    }
    return false;
}

// Тело CREATE/ALTER, которое не делится по ';' (внутри тела свои операторы).
inline bool IsProcedureKind( std::string_view word )
{
    return IsKeyword( word, "PROC" ) || IsKeyword( word, "PROCEDURE" ) ||
           IsKeyword( word, "FUNCTION" ) || IsKeyword( word, "TRIGGER" );
}

inline bool IsBlank( const std::string &s )
{
    for( char c : s )
        if( c != ' ' && c != '\t' && c != '\r' && c != '\n' )
            return false;
    return true;
}

} // namespace detail

// Разбирает пакет на чанки. true — разбор надёжен, chunks заполнены;
// false — разбор ненадёжен, chunks не нужно использовать (вызывающий печатает
// пакет целиком). При false содержимое chunks не определено.
inline bool SplitSqlStatements( const std::string &sql, std::vector<SqlChunk> &chunks )
{
    using namespace detail;

    chunks.clear();

    const std::size_t n = sql.size();
    std::size_t i = 0;
    std::size_t chunkStart = 0;
    bool chunkHasStatement = false;   // в текущем чанке есть что-то, кроме комментариев
    bool atStatementStart = true;     // следующий значимый токен — начало оператора
    bool keepRestAsOne    = false;    // CREATE PROC/FUNCTION/TRIGGER: остаток не делим
    int  blockDepth       = 0;        // BEGIN/CASE ... END

    while( i < n )
    {
        const char c = sql[i];

        if( c == ' ' || c == '\t' || c == '\r' || c == '\n' )
        {
            ++i;
            continue;
        }

        // Комментарии: на границы операторов и на atStatementStart не влияют.
        if( c == '-' && i + 1 < n && sql[i + 1] == '-' )
        {
            while( i < n && sql[i] != '\n' )
                ++i;
            continue;
        }
        if( c == '/' && i + 1 < n && sql[i + 1] == '*' )
        {
            std::size_t end = 0;
            if( !SkipBlockComment( sql, i, end ) )
                return false;                  // незакрытый комментарий
            i = end;
            continue;
        }

        // Конец оператора. Внутри BEGIN...END и в теле CREATE PROC не режем.
        if( c == ';' && blockDepth == 0 && !keepRestAsOne )
        {
            if( chunkHasStatement )
            {
                chunks.push_back( { sql.substr( chunkStart, i + 1 - chunkStart ), true } );
                chunkStart = i + 1;
                chunkHasStatement = false;
                atStatementStart = true;
            }
            // Пустой оператор (';;'): не создаёт чанк и не рвёт комментарии —
            // остаётся в начале следующего чанка.
            ++i;
            continue;
        }

        // Строки и кавычечные идентификаторы — целиком, ';' внутри не считается.
        if( c == '\'' || c == '"' || c == '[' )
        {
            const char close = ( c == '[' ) ? ']' : c;
            std::size_t end = 0;
            if( !SkipQuoted( sql, i, c, close, end ) )
                return false;                  // незакрытая строка/идентификатор
            i = end;
            chunkHasStatement = true;
            atStatementStart = false;
            continue;
        }

        // Слово: ключевые слова меняют вложенность и режим "не делить".
        if( IsWordStart( c ) )
        {
            std::size_t j = i;
            while( j < n && IsWordChar( sql[j] ) )
                ++j;
            const std::string_view word( sql.data() + i, j - i );
            chunkHasStatement = true;

            if( IsKeyword( word, "CREATE" ) || IsKeyword( word, "ALTER" ) )
            {
                if( atStatementStart )
                {
                    // Тело процедуры/функции/триггера до конца пакета — один
                    // чанк: внутри него ';' разделяет операторы, а не пакет.
                    const std::string next = PeekWord( sql, j );
                    if( IsProcedureKind( next ) )
                        keepRestAsOne = true;
                }
                atStatementStart = false;
            }
            else if( IsKeyword( word, "BEGIN" ) )
            {
                // BEGIN TRAN / BEGIN TRANSACTION / BEGIN DISTRIBUTED — это
                // оператор старта транзакции, а не блок: END ему не парный.
                const std::string next = PeekWord( sql, j );
                if( !IsKeyword( next, "TRAN" ) && !IsKeyword( next, "TRANSACTION" ) &&
                    !IsKeyword( next, "DISTRIBUTED" ) )
                    ++blockDepth;
                atStatementStart = false;
            }
            else if( IsKeyword( word, "CASE" ) )
            {
                ++blockDepth;                  // у CASE тоже есть END
                atStatementStart = false;
            }
            else if( IsKeyword( word, "END" ) )
            {
                if( blockDepth > 0 )
                    --blockDepth;
                atStatementStart = false;
            }
            else
            {
                atStatementStart = false;
            }

            i = j;
            continue;
        }

        // Любой другой значимый символ (цифра, оператор, '(', ...).
        chunkHasStatement = true;
        atStatementStart = false;
        ++i;
    }

    // Незакрытый BEGIN...END: границы операторов определены неверно, лучше
    // отдать пакет целиком, чем показать не те операторы.
    if( !keepRestAsOne && blockDepth != 0 )
        return false;

    // Хвост: либо последний оператор без ';', либо комментарии после него.
    if( chunkStart < n )
    {
        std::string tail = sql.substr( chunkStart );
        if( chunkHasStatement || !IsBlank( tail ) )
            chunks.push_back( { std::move( tail ), chunkHasStatement } );
    }

    return true;
}

// Число операторов в результате разбора (для сверки с числом результатов).
inline std::size_t StatementCount( const std::vector<SqlChunk> &chunks )
{
    std::size_t count = 0;
    for( const SqlChunk &c : chunks )
        if( c.hasStatement )
            ++count;
    return count;
}

} // namespace nbsql
