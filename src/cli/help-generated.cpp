#include "nbase.h"
// Справка, собираемая из таблицы commands.h.
//
// Два потребителя:
//   printGeneratedHelp()  - разделы ":help" в интерактивной оболочке;
//   printUsage()          - "nbase --help" (заменяет ручную строку usage).
//
// Руками остаётся только то, чего нет и не будет в таблице: примеры
// вызовов и оговорки про -Q / -v / -R / -i.

#include "commands.h"
#include "auth_cli.h"
#include <cstring>
#include <sstream>
#include <vector>

namespace {

// Ширина колонки: максимум по всем строкам, но не меньше minWidth.
size_t columnWidth( const std::vector<std::string> &lines, size_t minWidth )
{
    size_t w = 0;
    for( const std::string &l : lines )
        if( l.size() > w ) w = l.size();
    return ( w + 3 < minWidth ) ? minWidth - 3 : w;
}

// Печать двух колонок: слева элемент, справа пояснение через " - ".
void printAligned( const std::vector<std::string> &lines,
                   const std::vector<std::string> &descr,
                   size_t width )
{
    for( size_t i = 0; i < lines.size(); ++i )
        std::cout << lines[i]
                  << std::string( width + 3 - lines[i].size(), ' ' )
                  << "- " << descr[i] << "\n";
}

// "-p, --port <port>". Опция только с длинным именем получает отступ
// на месте короткого, чтобы колонки сошлись.
std::string formatOptionLine( const CliOption &o )
{
    std::ostringstream os;
    os << "  ";
    if( o.shortName != nullptr )
    {
        os << "-" << o.shortName;
        if( o.longName != nullptr ) os << ", ";
    }
    else
    {
        os << "    ";
    }
    if( o.longName != nullptr ) os << "--" << o.longName;
    if( o.hasValue && o.argName != nullptr ) os << " " << o.argName;
    return os.str();
}

// Требования команды: "<path> -p <port> -b <file>".
// Строятся из флагов needs* таблицы, а не из текста: правка таблицы
// сразу меняет справку.
std::string formatRequirements( const CommandInfo &c )
{
    std::ostringstream os;
    if( c.needsPath )   os << "<path> ";
    if( c.needsPort )   os << "-p <port> ";
    if( c.needsBackup ) os << "-b <file> ";
    std::string s = os.str();
    if( !s.empty() && s.back() == ' ' ) s.pop_back();
    return s;
}

// Пояснение команды. Заглушек в таблице больше нет: нереализованное
// либо не объявляется, либо честно помечено в собственном тексте help.
std::string describe( const CommandInfo &c )
{
    return ( c.help != nullptr ) ? c.help : "";
}

} // namespace

// Список опций: используется и в ":help", и в "usage".
// shellOnly = true печатает только то, что работает в оболочке (inShell):
// иначе ":help" обещал бы --version и -b, которых в оболочке нет.
void printOptionTable( bool shellOnly )
{
    std::vector<std::string> lines, descr;
    for( const CliOption &o : CLI_OPTIONS )
    {
        if( shellOnly && !o.inShell )
            continue;
        lines.push_back( formatOptionLine( o ) );
        descr.push_back( o.help != nullptr ? o.help : "" );
    }
    printAligned( lines, descr, columnWidth( lines, 34 ) );
}

// Генерируемая часть справки оболочки: всё из таблиц, ничего ручного.
// Порядок разделов повторяет то, чем пользуются: сначала директивы самой
// оболочки (буфер, соединение, переменные), потом команды БД, потом опции.
void printGeneratedHelp()
{
    // 1. Директивы оболочки - из SHELL_DIRECTIVES.
    {
        std::vector<std::string> lines, descr;
        for( const ShellDirective &d : SHELL_DIRECTIVES )
        {
            std::ostringstream os;
            os << "  " << d.name;
            if( d.argName != nullptr )
                os << " " << d.argName;
            lines.push_back( os.str() );
            descr.push_back( d.help != nullptr ? d.help : "" );
        }
        std::cout << "Shell directives:\n";
        printAligned( lines, descr, columnWidth( lines, 30 ) );
    }

    // 2. Команды БД - из COMMANDS (только те, у которых есть interactiveName).
    {
        std::vector<std::string> lines, descr;
        for( const CommandInfo &c : COMMANDS )
        {
            if( c.interactiveName == nullptr )
                continue;
            std::ostringstream os;
            os << "  " << c.interactiveName;
            std::string req = formatRequirements( c );
            if( !req.empty() ) os << " " << req;
            lines.push_back( os.str() );
            descr.push_back( describe( c ) );
        }
        std::cout << "\nDatabase commands (run IMMEDIATELY, no GO needed):\n";
        printAligned( lines, descr, columnWidth( lines, 34 ) );
    }

    // 3. Опции - только те, что работают в оболочке (inShell в CLI_OPTIONS).
    std::cout << "\nOptions (usable in the shell):\n";
    printOptionTable( true );
}

// Замена ручной строки usage.
// Порядок вывода при ошибке сохраняется: сначала текст ошибки (в ErrStream),
// затем справка (в stdout) - см. CLIErrorExit().
void printUsage()
{
    // Команды - из таблицы (DbCommandNamesForHelp): ручной список разошёлся бы
    // с разбором. Строка "nbase <dbpath> [options]" убрана: путь без команды
    // парсер не принимал, и usage обещал несуществующее.
    std::cout <<
        "\n"
        "Usage:\n"
        "  nbase-cli <command-flag> [-p <port>] [<path>]   database control: "
        << DbCommandNamesForHelp() << "\n"
        "  nbase-cli -p <port> -Q \"<sql>\"             run SQL, print JSON\n"
        "  nbase-cli [-p <port>]                       interactive shell (:help inside)\n"
        "\n"
        "OPTIONS:\n";

    printOptionTable( false );   // командная строка: все опции

    std::cout <<
        "\n"
        "NOTES:\n"
        "  Commands are command flags: --open, --create, --login, ...; a command is required.\n"
        "  Alias: --close = --stop; --version is both a command and a version option (-V).\n"
        "  The short query flag is UPPERCASE -Q; lowercase -q is an error.\n"
        "  -v sets query variables, it is NOT --version.\n"
        "  -R 1 sends errors to stderr, so -o receives only successful results.\n"
        "  -e echoes SQL statements of -i/-Q to the message stream; interactive input is not echoed (see -R).\n"
        "  -i may be repeated: -i a.sql -i b.sql are joined into one batch.\n"
        "\n"
        "AUTH COMMANDS (run as: nbase-cli --<name>):\n";

    // Авторизация: имена и описания - из таблицы auth_cli.h (тот же список,
    // что разбирает main_cli.cpp до обычного CLI-разбора).
    {
        std::vector<std::string> authLines, authDescr;
        for( const AuthCommandInfo &a : AUTH_COMMANDS )
        {
            std::ostringstream os;
            os << "  --" << a.name;
            authLines.push_back( os.str() );
            authDescr.push_back( a.help != nullptr ? a.help : "" );
        }
        printAligned( authLines, authDescr, columnWidth( authLines, 12 ) );
    }

    std::cout <<
        "  Options for --login/--setup: --user <name>, --password-stdin\n"
        "\n"
        "COMMANDS (use the command flag, e.g. nbase-cli --open -p 3020 mydb):\n";

    // Только те команды, которые реально принимает разбор (IsCliDbCommand).
    std::vector<std::string> lines, descr;
    for( const CommandInfo &c : COMMANDS )
    {
        if( c.cliName == nullptr || !IsCliDbCommand( c.cmd ) )
            continue;
        std::ostringstream os;
        const std::string flagName = std::string( "--" ) + c.cliName;
        os << "  " << flagName;
        std::string req = formatRequirements( c );
        if( !req.empty() )
        {
            // Имя добиваем до 13 символов, чтобы требования шли в одной колонке.
            os << std::string( flagName.size() < 13 ? 13 - flagName.size() : 1, ' ' ) << req;
        }
        lines.push_back( os.str() );
        descr.push_back( describe( c ) );
    }
    printAligned( lines, descr, columnWidth( lines, 52 ) );

    std::cout << std::endl;
}
