// Точка входа CLI (nbase-cli.exe).
#include "nbase.h"
#include "cli/auth_cli.h"
#include "commands.h"

#include <string>
#include <vector>

namespace {

int RunCli( std::vector<std::string> args )
{
    // Запоминаем исходный stdout ДО возможного перенаправления -o:
    // сообщения (-R) пишутся в него, а не в файл результата.
    InitConsoleStream();

    try
    {
        // binpath нужен уже на старте: nbcliconfig.ini (адрес сервера)
        // читается рядом с exe. Пути БД сервер разрешает сам от своего datapath.
        InitCLIEnvironment();

        // --server - глобальная опция: вынимаем её ДО auth-команд и ParseArgs,
        // чтобы работали все формы: "nbase-cli --server URL login",
        // "nbase-cli login --server URL", "nbase-cli --server URL create ...".
        std::string serverOverride;
        std::string error;
        if( !ExtractServerOption( args, serverOverride, error ) )
        {
            ErrStream() << error << std::endl;
            return 1;
        }

        // Команды теперь тоже флаги (--open, --login, ...). Предварительный
        // разбор определяет команду, не путаясь с опциями и их значениями;
        // порядок опций и команды не важен, команда должна быть одна.
        std::vector<char *> argptrs;
        argptrs.reserve( args.size() );
        for( std::string &a : args )
            argptrs.push_back( a.data() );

        std::vector<std::string_view> detectOptions = CliOptionValueNames();
        detectOptions.push_back( "user" );   // --user у --login / --setup
        CommandLineParser detectParser( (int)argptrs.size(), argptrs.data(),
                                        detectOptions, CliFlagNames() );

        if( detectParser.hasFlag( "help" ) || detectParser.hasFlag( "h" ) )
        {
            printUsage();
            return 0;
        }

        std::string authCommand;
        std::string dbCommandFlag;
        NBASECOMMAND dbCommand = NBCOMMAND_NONE;
        int commandFlags = 0;
        for( const std::string &flag : detectParser.getFlags() )
        {
            for( const AuthCommandInfo &a : AUTH_COMMANDS )
                if( flag == a.name )
                {
                    ++commandFlags;
                    authCommand = a.name;
                    break;
                }

            const CommandInfo *ci = CommandInfoByCliFlag( "--" + flag );
            if( ci != nullptr && IsCliDbCommand( ci->cmd ) )
            {
                ++commandFlags;
                dbCommandFlag = flag;
                dbCommand = ci->cmd;
            }
        }

        if( commandFlags > 1 )
        {
            ErrStream() << "Ambiguous command: use exactly one command flag\n";
            return 1;
        }

        if( !authCommand.empty() )
        {
            if( detectParser.optionValueMissing( "user" ) )
            {
                ErrStream() << "Parameter --user error: expected a username\n";
                return 1;
            }
            if( !detectParser.getArguments().empty() )
            {
                ErrStream() << "Unexpected argument: "
                            << detectParser.getArguments().front() << std::endl;
                return 1;
            }
            if( !InitServerConfig( serverOverride, error ) )
            {
                ErrStream() << error << std::endl;
                return 1;
            }
            return RunAuthCommand( authCommand,
                                   std::string( detectParser.getOption( "user" ) ),
                                   detectParser.hasFlag( "password-stdin" ) );
        }

        if( !dbCommandFlag.empty() )
        {
            // Убираем токен команды: ParseArgs получает её отдельным
            // параметром, а путь/опции разбирает обычным парсером.
            bool literal = false;
            bool removed = false;
            for( size_t i = 1; i < args.size(); ++i )
            {
                if( !literal && args[i] == "--" )
                    literal = true;
                if( !literal && args[i] == "--" + dbCommandFlag )
                {
                    args.erase( args.begin() + (std::ptrdiff_t)i );
                    removed = true;
                    break;
                }
            }
            if( !removed )
            {
                ErrStream() << "Command flag not found: --" << dbCommandFlag << std::endl;
                return 1;
            }
        }

        // Указатели пересобираются: args мог потерять команду-флаг.
        argptrs.clear();
        argptrs.reserve( args.size() );
        for( std::string &a : args )
            argptrs.push_back( a.data() );

        // CommandLineParser/ParseArgs принимает char*[]; указатели смотрят в
        // строки args (они не меняются во время разбора).
        NBaseCLICommand cmd;
        cmd.ParseArgs( (int)argptrs.size(), argptrs.data(), dbCommand );

        // Сервер должен быть уже запущен; адрес - для всех HTTP-запросов.
        // --help/ошибки аргументов завершают процесс ещё в ParseArgs.
        if( !InitServerConfig( serverOverride, error ) )
        {
            ErrStream() << error << std::endl;
            return 1;
        }
        RunCLICommand( cmd );
    }
    catch( std::exception &ex )
    {
        ErrStream() << ex.what() << std::endl;
        return 1;
    }
    catch( ... )
    {
        ErrStream() << "undefined error" << std::endl;
        return 1;
    }
    return g_cliExitCode;
}

} // namespace

#ifdef _WIN32
// Windows: argv приходит в UTF-16; весь остальной код работает с UTF-8
// (fs::u8path, JSON, пути в командах).
int wmain( int argc, wchar_t **argv )
{
    std::vector<std::string> args;
    args.reserve( (size_t)argc );

    for( int i = 0; i < argc; i++ )
    {
        int len = WideCharToMultiByte( CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr );
        if( len <= 0 )
        {
            ErrStream() << "Can not convert command line argument to UTF-8 "
                           "(unsupported character in the argument)" << std::endl;
            return 1;
        }

        std::vector<char> buf( (size_t)len );
        if( WideCharToMultiByte( CP_UTF8, 0, argv[i], -1, buf.data(), len, nullptr, nullptr ) <= 0 )
        {
            ErrStream() << "Can not convert command line argument to UTF-8 "
                           "(unsupported character in the argument)" << std::endl;
            return 1;
        }
        args.emplace_back( buf.data(), (size_t)len - 1 );   // без завершающего нуля
    }

    return RunCli( std::move( args ) );
}

#else
int main( int argc, char **argv )
{
    std::vector<std::string> args;
    args.reserve( (size_t)argc );
    for( int i = 0; i < argc; i++ )
        args.emplace_back( argv[i] ? argv[i] : "" );
    return RunCli( std::move( args ) );
}
#endif
