// Unit-тесты таблицы команд (include/commands.h).
//
// Команды CLI задаются флагами --open/--create/...; опция -c/--command и
// голые имена удалены. Проверяем, что таблица и разбор не разошлись:
//   - имена DB-команд находятся по флагу (--open, --close, ...);
//   - регистр значим, как у остальных длинных опций;
//   - внутренние API-команды флагом не принимаются;
//   - каждое имя из справки реально разрешается;
//   - legacy-опции -c/--command больше нет.
//
// Сборка/запуск: CMake, цель nbase_commands_tests (см. ctest).

#include "nbase.h"
#include "commands.h"
#include "../src/cli/auth_cli.h"

#include <iostream>
#include <string>

namespace {

int g_fail = 0;
int g_pass = 0;

#define CHECK(condition)                                                        \
    do                                                                          \
    {                                                                           \
        if (condition)                                                          \
        {                                                                       \
            ++g_pass;                                                           \
        }                                                                       \
        else                                                                    \
        {                                                                       \
            ++g_fail;                                                           \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  "         \
                      << #condition << "\n";                                    \
        }                                                                       \
    } while (0)

void test_db_command_flags()
{
    const CommandInfo *ci = nullptr;

    ci = CommandInfoByCliFlag( "--open" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_OPEN );
    ci = CommandInfoByCliFlag( "--create" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_CREATE );
    ci = CommandInfoByCliFlag( "--stop" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_STOP );
    ci = CommandInfoByCliFlag( "--backup" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_BACKUP );
    ci = CommandInfoByCliFlag( "--restore" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_RESTORE );
    ci = CommandInfoByCliFlag( "--delete" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_DELETE );

    // "close" - исторический синоним stop.
    ci = CommandInfoByCliFlag( "--close" );
    CHECK( ci != nullptr && ci->cmd == DBCOMMAND_STOP );

    // version уже есть как -V/--version; флаг команды тоже разрешается.
    ci = CommandInfoByCliFlag( "--version" );
    CHECK( ci != nullptr && ci->cmd == NBCOMMAND_VERSION );
}

void test_command_flags_case_sensitive()
{
    // Регистр значим, как у длинных опций (--server, --query).
    CHECK( CommandInfoByCliFlag( "--OPEN" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--Create" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--Close" ) == nullptr );

    // Без "--" это не команда.
    CHECK( CommandInfoByCliFlag( "open" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--" ) == nullptr );
}

void test_internal_api_rejected()
{
    // Внутренние API-команды (64+) не имеют CLI-флага.
    CHECK( CommandInfoByCliFlag( "--sql" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--getdblist" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--getdbschema" ) == nullptr );
    CHECK( CommandInfoByCliFlag( "--foo" ) == nullptr );
}

void test_table_coverage()
{
    // Каждое CLI-имя из таблицы обязано разрешаться флагом.
    int checked = 0;
    for ( const CommandInfo &c : COMMANDS )
    {
        if ( c.cliName == nullptr || !IsCliDbCommand( c.cmd ) )
            continue;
        const std::string flag = std::string( "--" ) + c.cliName;
        const CommandInfo *ci = CommandInfoByCliFlag( flag );
        CHECK( ci != nullptr && ci->cmd == c.cmd );
        ++checked;
    }
    CHECK( checked > 0 );
}

void test_command_flags_are_not_value_options()
{
    // Флаг команды должен попадать в flags, а не в опции со значением.
    // Исключение - version: он остаётся и обычной опцией -V/--version.
    for ( const CommandInfo &c : COMMANDS )
    {
        if ( c.cliName == nullptr || c.cmd == NBCOMMAND_VERSION )
            continue;
        CHECK( CliOptionByName( c.cliName ) == nullptr );
    }
    for ( const auto &alias : COMMAND_ALIASES )
        CHECK( CliOptionByName( alias[0] ) == nullptr );
}

void test_help_names()
{
    // Справка (DbCommandNamesForHelp) и разбор должны совпадать.
    const std::string names = DbCommandNamesForHelp();
    CHECK( !names.empty() );

    int expected = 0;
    for ( const CommandInfo &c : COMMANDS )
        if ( c.cliName != nullptr && IsCliDbCommand( c.cmd ) )
            ++expected;

    int found = 0;
    size_t pos = 0;
    while ( pos < names.size() )
    {
        const size_t bar = names.find( '|', pos );
        const std::string flag =
            names.substr( pos, bar == std::string::npos ? std::string::npos : bar - pos );
        CHECK( flag.rfind( "--", 0 ) == 0 );
        CHECK( CommandInfoByCliFlag( flag ) != nullptr );
        ++found;
        if ( bar == std::string::npos )
            break;
        pos = bar + 1;
    }
    CHECK( found == expected );
}

void test_legacy_command_option_removed()
{
    // -c/--command и голые имена больше не поддерживаются.
    bool foundCommand = false;
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( o.longName != nullptr && std::string_view( o.longName ) == "command" )
            foundCommand = true;
        if ( o.shortName != nullptr && std::string_view( o.shortName ) == "c" )
            foundCommand = true;
    }
    CHECK( !foundCommand );

    // В таблице команд не должно остаться голых имён с префиксом "-":
    // CLI-имя хранится без "--", его печатает справка.
    for ( const CommandInfo &c : COMMANDS )
        if ( c.cliName != nullptr )
            CHECK( c.cliName[0] != '-' );
}

void test_dblist_flag()
{
    // --dblist - флаг без значения (едет в /jsonapi как cmd=65, как :dblist
    // в оболочке). Проверяем и то, что такое имя в таблице опций одно:
    // дубль сделал бы неоднозначным и разбор, и справку.
    int found = 0;
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( o.longName == nullptr || std::string_view( o.longName ) != "dblist" )
            continue;
        ++found;
        CHECK( !o.hasValue );
        CHECK( o.shortName == nullptr );
    }
    CHECK( found == 1 );
}

void test_shell_login_directive()
{
    // :login объявлена ровно один раз: её печатает :help и её ищет REPL
    // (дубль дал бы два описания одной директивы).
    int found = 0;
    for ( const ShellDirective &d : SHELL_DIRECTIVES )
        if ( d.name != nullptr && std::string_view( d.name ) == ":login" )
            ++found;
    CHECK( found == 1 );
}

void test_auth_commands_table()
{
    // Команды авторизации: один список для разбора и для раздела AUTH COMMANDS.
    CHECK( std::size( AUTH_COMMANDS ) == 4 );
    for ( const AuthCommandInfo &a : AUTH_COMMANDS )
    {
        CHECK( a.name != nullptr && a.name[0] != '\0' );
        CHECK( a.help != nullptr && a.help[0] != '\0' );
        CHECK( IsAuthCommand( a.name ) );
    }
    CHECK( !IsAuthCommand( "open" ) );
    CHECK( !IsAuthCommand( "create" ) );
    CHECK( !IsAuthCommand( "--login" ) );
    CHECK( !IsAuthCommand( "" ) );

    // Опция имени пользователя теперь называется --user.
    bool loginMentionsUser = false;
    for ( const AuthCommandInfo &a : AUTH_COMMANDS )
        if ( std::string_view( a.name ) == "login" )
            loginMentionsUser =
                std::string_view( a.help ).find( "--user" ) != std::string_view::npos;
    CHECK( loginMentionsUser );
}

void test_server_option()
{
    // --server - глобальная опция CLI: длинная, со значением, без короткого
    // алиаса, в оболочке не используется. Флага --run в CLI больше нет.
    bool foundServer = false;
    bool foundRun = false;
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( o.longName && std::string( o.longName ) == "server" )
        {
            foundServer = true;
            CHECK( o.hasValue );
            CHECK( o.shortName == nullptr );
            CHECK( o.argName != nullptr && o.argName[0] != '\0' );
            CHECK( !o.inShell );
        }
        if ( o.longName && std::string( o.longName ) == "run" )
            foundRun = true;
    }
    CHECK( foundServer );
    CHECK( !foundRun );
}

} // namespace

int main()
{
    test_db_command_flags();
    test_command_flags_case_sensitive();
    test_internal_api_rejected();
    test_table_coverage();
    test_command_flags_are_not_value_options();
    test_help_names();
    test_legacy_command_option_removed();
    test_dblist_flag();
    test_shell_login_directive();
    test_auth_commands_table();
    test_server_option();

    std::cout << "commands: " << g_pass << " passed, " << g_fail << " failed\n";
    return g_fail == 0 ? 0 : 1;
}
