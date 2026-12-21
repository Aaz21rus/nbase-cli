#pragma once
// Клиентский слой CLI (nbase-cli.exe). Заголовок самостоятельный:
// серверные заголовки и nbase3_2 не подключаются. В 7.2 HTTP-транспорт
// переедет на cpp-httplib.

#include "nbase_protocol.h"
#include "sql-split.h"
#include "utf8-check.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// ── Справка, собираемая из таблицы commands.h ────────────────────────────
// printGeneratedHelp - разделы ":help" в интерактивной оболочке;
// printUsage         - текст "nbase-cli --help";
// printOptionTable   - только список опций.
void printGeneratedHelp();
void printUsage();
void printOptionTable( bool shellOnly = false );

// ── Оболочка и скрипты ──────────────────────────────────────────────────
void runInteractiveShell( int port,
                          std::map<std::string, std::string, std::less<>> vars = {} );
bool runScriptText( const std::string &text, int &currentPort,
                    std::map<std::string, std::string, std::less<>> &vars,
                    int outputFormat );
bool runScriptFile( const std::string &path, int &currentPort,
                    std::map<std::string, std::string, std::less<>> &vars,
                    int outputFormat );

// ── HTTP-клиент CLI ────────────────────────────────────────────────────
// path - /jsonapi, /sqlquery, /auth/*. use_get - GET /auth/health.
std::string sendJsonRequest( const std::string &jsonData,
                             const std::string &path = "/jsonapi",
                             bool with_auth = true,
                             bool use_get = false );
std::string Json2String( const nlohmann::json &root );

// ── Вывод JSON и сообщения ─────────────────────────────────────────────
std::string RelaxJsonEscapes( const std::string &s );
std::string DumpJson( const json &j, bool readable );
std::string JsonResult2Text( const json &j );
std::string JsonResult2TextPart( const json &part, int qnum );
extern bool g_errorsToStderr;
std::ostream &ErrStream();
void InitConsoleStream();
extern bool g_echoCommands;
void EchoSQL( const std::string &sql );
void EchoSqlChunks( const std::vector<nbsql::SqlChunk> &chunks );
void EchoSqlChunksOrWhole( const std::string &sql, bool splitOk,
                           const std::vector<nbsql::SqlChunk> &chunks );
bool PrintTextResultsWithEcho( const json &out, const std::vector<nbsql::SqlChunk> &chunks );
void PrintJsonErrorMessages( const json &j );
extern int g_cliExitCode;

// ── -v имя=значение: подстановка переменных ─────────────────────────────
std::string SubstituteVariables( const std::string &query,
                                 const std::map<std::string, std::string, std::less<>> &vars );

// ── Команды и диспетчер CLI ─────────────────────────────────────────────
void RunVersionCommand( const NBaseCLICommand &cmd );
void PrintVersions( int port );
void RunCLICommand( const NBaseCLICommand &cmd );
void InitCLIEnvironment();
void RunSQLCommand( const NBaseCLICommand &cmd );

// ── Адрес сервера (nbcliconfig.ini / --server) ───────────────────────────
// ExtractServerOption вынимает --server <url> / --server=<url> из args
// (включая argv[0] на месте 0) и возвращает значение; после "--" не смотрит.
bool ExtractServerOption( std::vector<std::string> &args,
                          std::string &serverValue, std::string &error );
// InitServerConfig: приоритет serverOverride > nbcliconfig.ini [server] > default.
bool InitServerConfig( const std::string &serverOverride, std::string &error );
const std::string &ServerUrl();
const std::string &ServerHost();
int ServerPort();
bool ServerUseSsl();
std::map<std::string, std::string, std::less<>> ReadCliConfig();

// ── Локальное окружение CLI ────────────────────────────────────────────
extern fs::path binpath;   // каталог nbase-cli.exe (nbcliconfig.ini рядом)
fs::path GetEXEPath();

// ── Парсер командной строки CLI ────────────────────────────────────────
// (перенесён из nbase.h; используется только CLI)
#ifndef SIMPLE_CMDLINE_H
#define SIMPLE_CMDLINE_H
class CommandLineParser {
private:
    // Значение на ключ хранится СПИСКОМ: как в sqlcmd, 
    std::map<std::string, std::vector<std::string>, std::less<>> options;
    // Журнал (ключ, значение) в порядке появления в командной строке:
    std::vector<std::pair<std::string, std::string>> occurrences;
    std::vector<std::string> arguments;
    // Индексы аргументов, пришедших ПОСЛЕ "--": они literal, их нельзя
    // трактовать как имена команд (нужно для пути, совпавшего с именем: 
    // "nbase --open -- -db").
    std::vector<size_t> literalArgsIdx;
    std::vector<std::string> flags;
    bool expectOptionValue;
    std::string currentOption;
    // Опция была указана последней и осталась БЕЗ значения (например, "nbase3 -R").
    // Имя такой опции - missingValueOption. 
    std::string missingValueOption;

    // Регистр НЕ меняется: ключи регистрозависимы, как в sqlcmd
    static std::string toStr( std::string_view s ) {
        return std::string( s );
    }

    // Записать значение опции: в карту (getOption/hasOption) и в журнал
    // порядка ввода (getOptionsAll).
    void addOption( const std::string &key, const std::string &value ) {
        options[key].push_back( value );
        occurrences.emplace_back( key, value );
    }

public:
    CommandLineParser( int argc, char *argv[],
        const std::vector<std::string_view> &expectedOptions = {},
        const std::vector<std::string_view> &expectedFlags = {} ) {
        parse( argc, argv, expectedOptions, expectedFlags );
    }

    void parse( int argc, char *argv[],
        const std::vector<std::string_view> &expectedOptions = {},
        const std::vector<std::string_view> &expectedFlags = {} ) {

        expectOptionValue = false;
        currentOption.clear();
        missingValueOption.clear();
        literalArgsIdx.clear();
        // "--" - конец опций: всё, что дальше, - позиционные аргументы.
        // Нужен для значений, начинающихся с '-': "nbase open -p 3020 -- -mydb".
        bool literalArgs = false;

        for( int i = 1; i < argc; i++ ) {
            std::string_view arg = argv[i];

            if( expectOptionValue ) {
                // Значение опции. НО если следующий токен сам выглядит как опция
                // ("-o -f text"), НЕ съедаем его как значение: иначе для "-o"
                // создаётся файл с именем "-f", а "-f text" теряется.
                // Значение, начинающееся с '-' и НЕ являющееся известной опцией,
                // по-прежнему допустимо (например "-Q -1").
                if( isKnownOptionToken( arg, expectedOptions, expectedFlags ) ) {
                    missingValueOption = currentOption;   // опция осталась без значения
                    // Предупреждение НЕ печатаем: признак missingValueOption
                    // проверяет ParseArgs и выдаёт точную ошибку ("Parameter -Q
                    // error..."). А для "-Q -i file" опция без значения - это
                    // ЛЕГАЛЬНЫЙ режим (запрос даёт -i), шуметь про него нельзя.
                    expectOptionValue = false;
                    // не continue: токен разбирается ниже как обычная опция
                }
                else {
                    addOption( toStr( currentOption ), std::string( arg ) );
                    expectOptionValue = false;
                    continue;
                }
            }

            // Разделитель опций и аргументов: сам не опция и не аргумент.
            if( !literalArgs && arg == "--" ) {
                literalArgs = true;
                continue;
            }

            if( literalArgs ) {
                literalArgsIdx.push_back( arguments.size() );
                arguments.emplace_back( toStr( arg ) );
                continue;
            }

            // Process options with = (--option=value)
            if( arg.length() >= 3 && arg.substr( 0, 2 ) == "--" && arg.find( '=' ) != std::string_view::npos ) {
                size_t pos = arg.find( '=' );
                std::string_view option = arg.substr( 2, pos - 2 );
                std::string_view value = arg.substr( pos + 1 );
                addOption( toStr( option ), std::string( value ) );
            }
            // Process long options (--option value)
            else if( arg.length() >= 3 && arg.substr( 0, 2 ) == "--" ) {
                std::string_view option = arg.substr( 2 );

                // Check if this option expects a value
                if( !expectedOptions.size() || isExpectedOption( option, expectedOptions ) ) {
                    expectOptionValue = true;
                    currentOption = toStr( option );
                }
                else {
                    // If no value expected, treat as flag
                    flags.emplace_back( toStr( option ) );
                }
            }
            // Process short options (-o value)
            else if( arg.length() >= 2 && arg[0] == '-' ) {
                std::string_view option = arg.substr( 1 );

                // Check if this option expects a value
                if( !expectedOptions.size() || isExpectedOption( option, expectedOptions ) ) {
                    expectOptionValue = true;
                    currentOption = toStr( option );
                }
                else {
                    // If no value expected, treat as flag
                    flags.emplace_back( toStr( option ) );
                }
            }
            // Simple arguments (not starting with -)
            else {
                arguments.emplace_back( arg );
            }
        }

        // Последняя опция осталась без значения: только фиксируем признак,
        // предупреждение не печатаем (ошибку даст ParseArgs своим текстом).
        if( expectOptionValue ) {
            missingValueOption = currentOption;   // см. optionValueMissing()
        }
    }

    // Check if flag exists
    bool hasFlag( std::string_view flag ) const {
        std::string lower = toStr( flag );
        return std::find( flags.begin(), flags.end(), lower ) != flags.end();
    }

    // Check if option exists
    bool hasOption( std::string_view option ) const {
        return options.find( toStr( option ) ) != options.end();
    }

    // Опция указана, но осталась без значения ("nbase3 -R"). hasFlag() и hasOption()
    // в этом случае оба возвращают false, поэтому нужен отдельный признак.
    bool optionValueMissing( std::string_view option ) const {
        return !missingValueOption.empty() && missingValueOption == toStr( option );
    }

    // Get option value: ПОСЛЕДНЕЕ значение ключа Все значения - getOptionsAll().
    std::string_view getOption( std::string_view option, std::string_view defaultValue = "" ) const {
        auto it = options.find( toStr( option ) );
        if( it != options.end() && !it->second.empty() ) {
            return it->second.back();
        }
        return defaultValue;
    }

    // Get option value as integer
    int getOptionInt( std::string_view option, int defaultValue = 0 ) const {
        auto it = options.find( toStr( option ) );
        if( it != options.end() ) {
            try {
                return std::stoi( it->second.back() );
            }
            catch( ... ) {
                return defaultValue;
            }
        }
        return defaultValue;
    }

    // Get option value as double
    double getOptionDouble( std::string_view option, double defaultValue = 0.0 ) const {
        auto it = options.find( toStr( option ) );
        if( it != options.end() ) {
            try {
                return std::stod( it->second.back() );
            }
            catch( ... ) {
                return defaultValue;
            }
        }
        return defaultValue;
    }

    // Get option value as bool
    bool getOptionBool( std::string_view option, bool defaultValue = false ) const {
        auto it = options.find( toStr( option ) );
        if( it != options.end() && !it->second.empty() ) {
            const std::string &value = it->second.back();
            return value == "true" || value == "1" || value == "yes" || value == "on";
        }
        return defaultValue;
    }

    // Get arguments (simple strings)
    const std::vector<std::string> &getArguments() const {
        return arguments;
    }

    // Аргумент пришёл после "--": это literal, не команда и не опция.
    // Нужно, чтобы путь, совпавший с именем команды, задавался однозначно:
    // "nbase --open -- -db".
    bool argumentIsLiteral( size_t index ) const {
        return std::find( literalArgsIdx.begin(), literalArgsIdx.end(), index ) !=
               literalArgsIdx.end();
    }

    // Get all options (ключ -> список ВСЕХ значений, в порядке ввода)
    const std::map<std::string, std::vector<std::string>, std::less<>> &getOptions() const {
        return options;
    }

    // ВСЕ значения одного ключа, в порядке появления в командной строке.
    std::vector<std::string> getOptionsAll( std::string_view option, std::string_view alias = "" ) const {
        std::vector<std::string> result;
        const std::string key = toStr( option );
        std::string aliasKey;
        if( !alias.empty() )
            aliasKey = toStr( alias );
        for( const auto &occ : occurrences ) {
            if( occ.first == key || ( !aliasKey.empty() && occ.first == aliasKey ) )
                result.push_back( occ.second );
        }
        return result;
    }

    // Есть ли хотя бы одно значение у ключа (учитывая алиас).
    bool hasOptionAny( std::string_view option, std::string_view alias = "" ) const {
        return hasOption( option ) || ( !alias.empty() && hasOption( alias ) );
    }

    // Get all flags
    const std::vector<std::string> &getFlags() const {
        return flags;
    }

    // Print help
    static void printHelp( std::string_view programName,
        std::initializer_list<std::pair<std::string_view, std::string_view>> optionsHelp = {},
        std::initializer_list<std::pair<std::string_view, std::string_view>> flagsHelp = {} ) {
        std::cout << "Usage: " << programName << " [OPTIONS] [ARGUMENTS]\n\n";

        if( optionsHelp.size() > 0 ) {
            std::cout << "Options (require values):\n";
            for( const auto &help : optionsHelp ) {
                std::cout << "  " << help.first << " - " << help.second << "\n";
            }
        }

        if( flagsHelp.size() > 0 ) {
            std::cout << "\nFlags (no values required):\n";
            for( const auto &help : flagsHelp ) {
                std::cout << "  " << help.first << " - " << help.second << "\n";
            }
        }

        std::cout << "\nExamples:\n";
        std::cout << "  " << programName << " --output=file.txt input1.txt input2.txt\n";
        std::cout << "  " << programName << " -o file.txt -v --count=5 file1.txt\n";
        std::cout << "  " << programName << " file1.txt file2.txt --verbose\n";
    }

private:
    // Имя опции из токена: "--name=val"->"name", "--name"->"name", "-o"->"o".
    // Пустая строка - токен не похож на опцию.
    static std::string_view optionName( std::string_view arg ) {
        if( arg.size() < 2 || arg[0] != '-' )
            return std::string_view();
        std::string_view body = ( arg[1] == '-' ) ? arg.substr( 2 ) : arg.substr( 1 );
        size_t eq = body.find( '=' );
        return ( eq == std::string_view::npos ) ? body : body.substr( 0, eq );
    }

    // Похож ли токен на ОПЦИЮ/ФЛАГ, а не на значение. Нужен, чтобы не съесть
    // "-f" как значение "-o". Любой "--long" считаем опцией; короткий "-x" -
    // только если он среди ожидаемых (чтобы "-Q -1" продолжал работать).
    static bool isKnownOptionToken(
        std::string_view arg,
        const std::vector<std::string_view> &expectedOptions,
        const std::vector<std::string_view> &expectedFlags ) {
        if( arg.size() < 2 || arg[0] != '-' )
            return false;
        if( arg[1] == '-' )
            return true;                       // длинная форма - всегда опция
        std::string_view name = optionName( arg );
        return isExpectedOption( name, expectedOptions ) ||
               isExpectedOption( name, expectedFlags );
    }

    // Check if option is expected
    static bool isExpectedOption( std::string_view option,
        const std::vector<std::string_view> &expectedOptions ) {
        std::string lower = toStr( option );
        for( std::string_view exp : expectedOptions ) {
            if( toStr( exp ) == lower )
                return true;
        }
        return false;
    }
};
#endif
