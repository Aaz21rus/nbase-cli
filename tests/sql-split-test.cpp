// Регрессионный тест разборщика include/sql-split.h (основа -e/--echo).
//
// В сборку проекта не входит: отдельный файл, чтобы не менять vcxproj/CMake.
// Запуск (из корня репозитория, в окружении MSVC):
//   cl /nologo /std:c++20 /EHsc /W4 /I nbase-cli\include ^
//      nbase-cli\tests\sql-split-test.cpp
//   sql-split-test.exe
// Ожидается "N passed, 0 failed" и код возврата 0.
//
// Зачем: -e показывает операторы рядом с их результатами, поэтому ошибка
// разбора видна пользователю как "эхо не тому оператору приписало результат".
// Разбор обязан быть консервативным: при сомнении - false и откат на печать
// пакета целиком (см. SplitSqlStatements).
#include "sql-split.h"

#include <cstdio>
#include <string>
#include <vector>

using nbsql::SqlChunk;
using nbsql::SplitSqlStatements;
using nbsql::StatementCount;

static int g_fail = 0;
static int g_pass = 0;

static void Check( const char *name, bool ok, const std::string &detail = std::string() )
{
    if( ok ) { ++g_pass; return; }
    ++g_fail;
    std::printf( "FAIL  %-52s %s\n", name, detail.c_str() );
}

// Ожидание: разбор успешен, число операторов == stmts, число чанков == chunks.
static void Expect( const char *name, const std::string &sql, std::size_t stmts,
                    std::size_t chunks )
{
    std::vector<SqlChunk> out;
    const bool ok = SplitSqlStatements( sql, out );
    if( !ok )
    {
        Check( name, false, "split returned false" );
        return;
    }
    std::string d = "stmts=" + std::to_string( StatementCount( out ) ) +
                    " chunks=" + std::to_string( out.size() ) +
                    " (want " + std::to_string( stmts ) + "/" + std::to_string( chunks ) + ")";
    Check( name, StatementCount( out ) == stmts && out.size() == chunks, d );
}

static void ExpectUnsafe( const char *name, const std::string &sql )
{
    std::vector<SqlChunk> out;
    Check( name, !SplitSqlStatements( sql, out ), "expected false" );
}

static void ExpectFirstChunk( const char *name, const std::string &sql,
                              const std::string &want )
{
    std::vector<SqlChunk> out;
    if( !SplitSqlStatements( sql, out ) || out.empty() )
    {
        Check( name, false, "no chunks" );
        return;
    }
    Check( name, out[0].text == want, "got [" + out[0].text + "]" );
}

int main()
{
    // Базовые случаи.
    Expect( "two statements", "SELECT 1; SELECT 2;", 2, 2 );
    Expect( "one statement without semicolon", "SELECT 1", 1, 1 );
    Expect( "semicolon in string", "SELECT 'a;b';", 1, 1 );
    Expect( "doubled quote in string", "SELECT 'It''s; ok';", 1, 1 );
    Expect( "semicolon in double-quoted ident", "SELECT \"col;name\" FROM t;", 1, 1 );
    Expect( "semicolon in bracket ident", "SELECT [col;name] FROM t;", 1, 1 );
    Expect( "empty statements", ";;;", 0, 1 );
    Expect( "empty input", "", 0, 0 );
    Expect( "spaces only", "   \n\t ", 0, 0 );
    Expect( "double semicolon between", "SELECT 1;; SELECT 2;", 2, 2 );

    // Комментарии: ведущий приклеен к оператору, хвостовой отдельным чанком.
    Expect( "line comments", "-- c1\nSELECT 1; -- c2\nSELECT 2;", 2, 2 );
    ExpectFirstChunk( "leading comment kept", "-- c1\nSELECT 1; SELECT 2;",
                      "-- c1\nSELECT 1;" );
    Expect( "block comment", "/* a; b */ SELECT 1;", 1, 1 );
    Expect( "trailing comment chunk", "SELECT 1; -- tail", 1, 2 );
    {
        std::vector<SqlChunk> out;
        SplitSqlStatements( "SELECT 1; -- tail", out );
        Check( "trailing chunk has no statement", out.size() == 2 && !out[1].hasStatement );
    }
    Expect( "cyrillic comment and string",
            "-- комментарий; с точкой с запятой\nSELECT 'привет; мир';", 1, 1 );

    // Блоки BEGIN...END и CASE...END.
    Expect( "begin tran is not a block", "BEGIN TRAN; UPDATE t SET a=1; COMMIT;", 3, 3 );
    Expect( "begin tran transaction", "BEGIN TRANSACTION; SELECT 1; COMMIT;", 3, 3 );
    Expect( "begin end block", "BEGIN UPDATE t SET a=1; UPDATE t SET b=2; END;", 1, 1 );
    Expect( "begin end then statement",
            "BEGIN UPDATE t SET a=1; UPDATE t SET b=2; END; SELECT 3;", 2, 2 );
    Expect( "if begin end", "IF 1=1 BEGIN SELECT 1; END; SELECT 2;", 2, 2 );
    Expect( "case end", "SELECT CASE WHEN 1=1 THEN 'a;b' ELSE 'c' END; SELECT 2;", 2, 2 );
    Expect( "begin try catch",
            "BEGIN TRY SELECT 1; END TRY BEGIN CATCH SELECT 2; END CATCH;", 1, 1 );
    Expect( "stray end", "END;", 1, 1 );

    // Тело процедуры/функции/триггера не делим.
    Expect( "create proc with begin end",
            "CREATE PROC p AS BEGIN SELECT 1; SELECT 2; END;", 1, 1 );
    Expect( "create procedure without begin end",
            "CREATE PROCEDURE p AS SELECT 1; SELECT 2;", 1, 1 );
    Expect( "alter trigger",
            "ALTER TRIGGER tr ON t AFTER INSERT AS BEGIN UPDATE x; END;", 1, 1 );
    Expect( "create table still splits",
            "CREATE TABLE t (a INT); SELECT 1;", 2, 2 );

    // Ненадёжный разбор: вызывающий печатает пакет целиком.
    ExpectUnsafe( "unterminated string", "SELECT 'oops;" );
    ExpectUnsafe( "unterminated block comment", "SELECT 1; /* oops" );
    ExpectUnsafe( "unclosed begin", "BEGIN SELECT 1;" );
    ExpectUnsafe( "unterminated bracket ident", "SELECT [oops;" );

    // GO не считается разделителем (его обрабатывает вызывающий код).
    Expect( "go is not a separator", "SELECT 1;\nGO\nSELECT 2;", 2, 2 );

    std::printf( "\n%d passed, %d failed\n", g_pass, g_fail );
    return g_fail == 0 ? 0 : 1;
}
