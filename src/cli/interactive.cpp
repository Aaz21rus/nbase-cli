#include "nbase.h"
// Таблица команд/опций (NBASECOMMAND приходит из nbase.h - порядок важен).
#include "commands.h"
// Вход из оболочки (:login) - та же реализация, что "nbase login".
#include "auth_cli.h"
#include <fstream>

// ──────────────────────────────────────────────
// Утилиты разбора строки (свой парсер интерактива)
// ──────────────────────────────────────────────

namespace {

std::string trim( const std::string &s )
{
    size_t b = s.find_first_not_of( " \t\r\n" );
    if( b == std::string::npos ) return std::string();
    size_t e = s.find_last_not_of( " \t\r\n" );
    return s.substr( b, e - b + 1 );
}

std::string to_lower( const std::string &s )
{
    std::string r = s;
    for( char &c : r ) c = (char)::tolower( (unsigned char)c );
    return r;
}

// fs::path -> UTF-8 строка.
// Важно: u8string() возвращает временный объект, поэтому нельзя писать
// std::string(p.u8string().begin(), p.u8string().end()) - begin и end
// окажутся из разных временных строк (UB / assert в MSVC).
// Здесь копия берётся один раз.
std::string pathToUtf8( const fs::path &p )
{
    std::u8string u8 = p.u8string();
    return std::string( u8.begin(), u8.end() );
}
// Токенизация строки в стиле командной строки (поддержка двойных кавычек)
std::vector<std::string> tokenize_line( const std::string &line )
{
    std::vector<std::string> tokens;
    std::string cur;
    bool inq = false;
    for( char c : line )
    {
        if( c == '"' ) { inq = !inq; continue; }
        if( !inq && ( c == ' ' || c == '\t' ) )
        {
            if( !cur.empty() ) { tokens.push_back( cur ); cur.clear(); }
            continue;
        }
        cur += c;
    }
    if( !cur.empty() ) tokens.push_back( cur );
    return tokens;
}

std::vector<std::string> tokenize_all( const std::vector<std::string> &lines )
{
    std::vector<std::string> all;
    for( const std::string &l : lines )
    {
        std::vector<std::string> t = tokenize_line( l );
        for( const std::string &x : t ) all.push_back( x );
    }
    return all;
}

struct TokenCmd
{
    std::vector<std::string> args;                        // не-опции
    std::map<std::string, std::string, std::less<>> opts; // опции (ключ без '-')
    std::vector<std::string> flags;
};

bool isValueOption( const std::string &name )
{
    // Источник - таблица CLI_OPTIONS (commands.h), поле hasValue.
    // Имя приходит УЖЕ в нижнем регистре: parse_tokens приводит его через
    // to_lower перед вызовом. Поэтому заглавная -Q здесь неотличима от -q -
    // регистр значим только для флага запроса, см. isKnownFlag.
    return CliOptionNeedsValue( name );
}

// Известные ФЛАГИ оболочки (без значения). Нужны, чтобы отличить опцию от
// значения: в "-f -r" токен "-r" - флаг, а не значение для "-f".
bool isKnownFlag( const std::string &name )
{
    // Флаги без значения берутся из таблицы (CLI_OPTIONS, hasValue == false).
    // Два исключения оболочки:
    //   -Q / -q  флаг запроса. В таблице он записан как "Q" (регистр значим),
    //            а parse_tokens приводит имя к нижнему регистру - поэтому
    //            обе формы приходится признавать здесь явно.
    if( name == "Q" || name == "q" )
        return true;
    return CliFlagExists( name );
}

// Похож ли токен на ОПЦИЮ/ФЛАГ, а не на значение. Длинная "--x" - всегда
// опция; короткая "-x" - только если это известная опция или флаг. Иначе
// "-1" (отрицательное число) или имя файла со знаком минус ошибочно сочли
// бы опцией. Нужен, чтобы ":out -f" и "-b -p 3040" не съедали следующую
// опцию как значение (раньше создавался файл с именем "-f").
bool isOptionToken( const std::string &tok )
{
    if( tok.size() < 2 || tok[0] != '-' )
        return false;
    if( tok[1] == '-' )
        return true;
    std::string name = tok.substr( 1 );
    // Регистр проверяем ДО to_lower: в таблице есть опции, различающиеся только
    // регистром (-R редирект и -r --run). Иначе "-R" не считался бы опцией,
    // и "-o -R 1" съело бы "-R" как имя файла.
    return isValueOption( name ) || isValueOption( to_lower( name ) ) || isKnownFlag( name );
}

TokenCmd parse_tokens( const std::vector<std::string> &toks )
{
    TokenCmd r;
    bool expectValue = false;
    std::string curOpt;
    for( const std::string &t : toks )
    {
        if( expectValue )
        {
            // Следующий токен сам похож на опцию ("-b -p 3040") - НЕ съедаем его
            // как значение: опция остаётся без значения, токен разбирается ниже
            // как обычная опция. Иначе "-b" поглотило бы "-p" и сломало разбор.
            // Предупреждение не печатаем: вызывающий код проверяет требования
            // (path/port/backup) и выдаёт понятную ошибку сам.
            if( isOptionToken( t ) )
            {
                expectValue = false;
                // проваливаемся к разбору t как опции
            }
            else
            {
                r.opts[curOpt] = t;
                expectValue = false;
                continue;
            }
        }

        if( t.size() >= 2 && t[0] == '-' )
        {
            size_t start = ( t[1] == '-' ) ? 2 : 1;
            std::string body = t.substr( start );
            auto eq = body.find( '=' );
            if( eq != std::string::npos )
            {
                r.opts[to_lower( body.substr( 0, eq ) )] = body.substr( eq + 1 );
            }
            else
            {
                std::string name = to_lower( body );
                // Проверка регистра ДО to_lower (см. isOptionToken): заглавная
                // -R - опция со значением, строчная -r - флаг.
                if( isValueOption( body ) || isValueOption( name ) )
                { expectValue = true; curOpt = name; }
                else r.flags.push_back( name );
            }
        }
        else
            r.args.push_back( t );
    }
    // Опция без значения, оставшаяся последней, специально не диагностируется:
    // требования (path/port/backup) проверяет вызывающий код и печатает
    // точную ошибку сам.
    return r;
}

std::string get_opt( const TokenCmd &tc, const std::string &a, const std::string &b, const std::string &def = "" )
{
    auto it = tc.opts.find( a );
    if( it != tc.opts.end() ) return it->second;
    it = tc.opts.find( b );
    if( it != tc.opts.end() ) return it->second;
    return def;
}

int get_opt_int( const TokenCmd &tc, const std::string &a, const std::string &b, int def = -1 )
{
    std::string v = get_opt( tc, a, b );
    if( v.empty() ) return def;
    try { return std::stoi( v ); } catch( ... ) { return def; }
}

// Имя -> DB-команда по таблице COMMANDS (алиасы учитываются: "close" -> stop).
// NBCOMMAND_NONE - если имя не является DB-командой.
// Раньше здесь был ручной std::set из 8 имён и лесенка if: третий список
// команд в проекте, который расходился с таблицей.
NBASECOMMAND dbCommandFromName( const std::string &name )
{
    const CommandInfo *ci = CommandInfoByName( name );
    if( ci == nullptr )
        return NBCOMMAND_NONE;
    // Диапазон DB-команд в таблице непрерывен (open..delete).
    if( ci->cmd < DBCOMMAND_OPEN || ci->cmd > DBCOMMAND_DELETE )
        return NBCOMMAND_NONE;
    return ci->cmd;
}

bool isDbCommandName( const std::string &name )
{
    return dbCommandFromName( name ) != NBCOMMAND_NONE;
}

void printInteractiveHelp()
{
    // Справка целиком собирается из таблиц (commands.h):
    // SHELL_DIRECTIVES, COMMANDS и CLI_OPTIONS. Ручного текста здесь нет
    // намеренно: он расходился с кодом - писал ":>" как приглашение,
    // перечислял команды, которых уже нет, и забывал новые.
    std::cout << "\n";
    printGeneratedHelp();
    std::cout << "\n";
}

// dbNotFoundResult/ensureDBOnPort перенесены на сервер (src/server/ensure-db.cpp).

// ──────────────────────────────────────────────
// Команды управления БД (парсинг как в main.cpp / NBaseCLICommand::ParseArgs)
// ──────────────────────────────────────────────

struct DBCommandResult
{
    bool ok = false;
    int port = -1;
    NBASECOMMAND cmd = NBCOMMAND_NONE;
    json res;                  // ответ бэкенда (для сообщений, напр. путь бэкапа)
};

DBCommandResult runDBCommand( const std::vector<std::string> &allToks )
{
    if( allToks.empty() ) return {};
    NBASECOMMAND c = dbCommandFromName( to_lower( allToks[0] ) );
    if( c == NBCOMMAND_NONE )
    {
        ErrStream() << "Unknown DB command: " << allToks[0] << "\n";
        return {};
    }

    std::vector<std::string> rest( allToks.begin() + 1, allToks.end() );
    TokenCmd p = parse_tokens( rest );

    NBaseCLICommand cmd;
    cmd.cmd = c;
    cmd.port = get_opt_int( p, "p", "port", -1 );
    std::string bkp = get_opt( p, "b", "backuppath" );
    if( !bkp.empty() ) cmd.backuppath = fs::u8path( bkp );

    // Требования команды берутся из таблицы (commands.h), а не из ручного
    // перечисления команд: needsPath / needsPort / needsBackup.
    const CommandInfo *ci = CommandInfoByEnum( c );
    if( ci == nullptr )
    {
        ErrStream() << "Unknown DB command: " << allToks[0] << "\n";
        return {};
    }
    const bool needPath   = ci->needsPath;
    const bool needPort   = ci->needsPort;
    const bool needBackup = ci->needsBackup;

    // Лишние позиционные аргументы - ошибка, как и в CLI: ":stopdb -p 3020
    // extra" раньше молча игнорировал extra, ":opendb path1 path2" - брал
    // первый. Директива выполняется только при точном вводе.
    if( needPath && p.args.size() > 1 )
    {
        ErrStream() << "Unexpected argument: " << p.args[1] << "\n";
        return {};
    }
    if( !needPath && !p.args.empty() )
    {
        ErrStream() << "Unexpected argument: " << p.args[0] << "\n";
        return {};
    }

    if( needPath && p.args.empty() )
    {
        ErrStream() << "Database path is required: " << allToks[0] << " <path> -p <port>\n";
        return {};
    }
    if( needPort && cmd.port < 1 )
    {
        ErrStream() << "Parameter port required (-p <port>)\n";
        return {};
    }
    // -b обязателен там, где его требует таблица (backup/restore). Раньше
    // проверки не было вовсе: :restoredb без -b уходил на бэкенд и падал там.
    if( needBackup && cmd.backuppath.empty() )
    {
        ErrStream() << "Parameter backuppath required: -b <path>\n";
        return {};
    }
    if( !p.args.empty() )
    {
        // Путь уходит на сервер как введён; относительный разрешает сервер
        // от своего datapath. Локального fs::absolute/PathCLI нет.
        cmd.fullpath = fs::u8path( p.args[0] );
    }

    json j;
    j["cmd"] = (int)cmd.cmd;
    // delete из оболочки, как и CLI "delete", гасит запущенную БД перед
    // удалением (сервер без stop отвечает "Database is running").
    if( cmd.cmd == DBCOMMAND_DELETE )
        j["stop"] = true;
    if( cmd.port >= 1 ) j["port"] = cmd.port;
    if( !cmd.fullpath.empty() )
    {
        auto fp8 = cmd.fullpath.u8string();
        j["dbpath"] = std::string( fp8.begin(), fp8.end() );
    }
    if( !cmd.backuppath.empty() )
    {
        auto bp8 = cmd.backuppath.u8string();
        j["backuppath"] = std::string( bp8.begin(), bp8.end() );
    }
    try
    {
        // Команды БД выполняет HTTP-сервер (drogon, /jsonapi) - как и CLI
        // --open/--create/.... Сервер должен быть уже запущен.
        std::string responce = sendJsonRequest( Json2String( j ) );
        json res;
        try { res = json::parse( responce ); }
        catch( const std::exception & )
        {
            ErrStream() << responce << std::endl;   // не-JSON ответ - печатаем как есть
            return {};
        }
        std::cout << res.dump( 2 ) << std::endl;
        if( HasJsonError( res ) )
            g_cliExitCode = 1;
        // Бэкенд может вернуть null/не-объект (например, stop по неизвестному порту):
        if( !res.is_object() )
            return { false, cmd.port, c, res };
        // err уважаем, если он есть; если поля нет - считаем операцию успешной
        // (например, BackupDB возвращает результат без поля err).
        bool ok = res.contains( "err" ) ? ( res.value( "err", 0 ) == 0 ) : true;
        int actualPort = res.value( "port", cmd.port );
        if( actualPort < 1 ) actualPort = cmd.port;
        return { ok, actualPort, c, res };
    }
    catch( const std::exception &e )
    {
        ErrStream() << "{ \"err\": -1, \"msg\": " << json( e.what() ? e.what() : "error" ).dump() << " }\n";
        return {};
    }
}

// ──────────────────────────────────────────────
// Выполнение SQL
// ──────────────────────────────────────────────

std::string readInputFile( const std::string &path )
{
    // path - UTF-8; открываем через fs::path (wide-API), иначе MSVC
    // трактует строку в ANSI-кодировке и кириллица не находится.
    std::ifstream f( fs::u8path( path ), std::ios::binary );
    if( !f )
        throw MyException( "Can not open input file: " + path );
    std::stringstream buffer;
    buffer << f.rdbuf();
    std::string q = buffer.str();
    // Пропускаем UTF-8 BOM (EF BB BF), если файл сохранён с ним
    if( q.size() >= 3 &&
        (unsigned char)q[0] == 0xEF && (unsigned char)q[1] == 0xBB && (unsigned char)q[2] == 0xBF )
        q.erase( 0, 3 );
    // Тот же контракт, что у -i в CLI: не-UTF-8 файл не дойдёт до сервера
    // (dump() отвергнет байты), поэтому говорим причину и место сразу.
    const nbtext::Utf8Check u8 = nbtext::CheckUtf8( q );
    if( !u8.ok )
        throw MyException( "Input file is not valid UTF-8: " + path + " (" +
                           nbtext::DescribeUtf8Error( q, u8.offset ) +
                           "); nbase3 accepts UTF-8 only - re-save the file as UTF-8" );
    return q;
}

// Выполнение SQL через HTTP-сервер (drogon, /sqlquery). БД по порту сервер
// поднимает сам (ensureDBOnPort внутри обработчика /sqlquery), поэтому
// локальный автозапуск здесь не нужен. Раньше SQL шёл напрямую в nbserver
// (execsql/execsql2json), в обход сервера.
//
// echoStatements - печатать операторы (-e). Включается ТОЛЬКО для скриптов
// (-i, файл из :r): интерактивный ввод по определению ключа не эхоится,
// там видны только результаты.
void runSQLOnPort( const std::string &query, int port, int outputFormat, bool readable,
                   bool echoStatements = false )
{
    // -e: разбор на операторы до запроса. На сервер уходит тот же текст,
    // что и без -e; разбор нужен только для печати.
    const bool echo = g_echoCommands && echoStatements;
    std::vector<nbsql::SqlChunk> echoChunks;
    bool echoSplit = false;
    if( echo )
    {
        echoSplit = nbsql::SplitSqlStatements( query, echoChunks );
        // JSON-документ один: вставить текст операторов внутрь нельзя,
        // поэтому печатаем их до запроса. В текстовом режиме пары
        // "оператор + результат" печатаются после ответа (ниже).
        if( outputFormat != 1 )
            EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
    }
    try
    {
        json j;
        j["port"] = port;
        j["sql"]  = query;
        std::string responce = sendJsonRequest( Json2String( j ), "/sqlquery" );

        json out;
        try { out = json::parse( responce ); }
        catch( ... )
        {
            if( echo && outputFormat == 1 )
                EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
            std::cout << responce << std::endl;
            return;
        }

        const bool jsonErr = HasJsonError( out );
        if( jsonErr )
            g_cliExitCode = 1;

        // Документ результата - ВСЕГДА в вывод (stdout); -R влияет только на
        // сообщения. В оболочке -o действует на батч (std::cout уже может быть
        // в файле), поэтому сообщение показываем только при явном -R 1.
        if( outputFormat == 1 )
        {
            // -e: "оператор" и сразу его результат; иначе весь документ.
            bool paired = echo && echoSplit &&
                          PrintTextResultsWithEcho( out, echoChunks );
            if( !paired )
            {
                if( echo )
                    EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
                // Текстовый вид: JSON от сервера -> старый формат queryprint.
                std::cout << JsonResult2Text( out );
            }
        }
        else
        {
            // -f readable/human/raw: применяем управляющие последовательности.
            std::cout << DumpJson( out, readable ) << std::endl;
        }

        if( jsonErr && g_errorsToStderr )
            PrintJsonErrorMessages( out );
    }
    catch( const std::exception &e )
    {
        // Ошибка клиента (нет связи и т.п.) - документ результата; сообщение
        // отдельно, по правилам -R.
        json err = { {"err", -1}, {"msg", e.what() ? e.what() : "error"} };
        g_cliExitCode = 1;
        if( echo && outputFormat == 1 )
            EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
        // Документ - в запрошенном формате: при -f text это текст.
        if( outputFormat == 1 )
            std::cout << JsonResult2Text( err );
        else
            std::cout << DumpJson( err, readable ) << std::endl;
        if( g_errorsToStderr )
            PrintJsonErrorMessages( err );
    }
}

// ──────────────────────────────────────────────
// Список БД от HTTP-сервера
// ──────────────────────────────────────────────

} // namespace

// Список БД от HTTP-сервера: единственный источник правды. Локальной копии
// dblist.json у CLI нет; ошибка связи/авторизации возвращается как {err, msg}.
json GetDBListFromServer()
{
    try
    {
        std::string responce = sendJsonRequest( "{\"cmd\":65}" );
        return json::parse( responce );
    }
    catch( const std::exception &e )
    {
        return { {"err", -1}, {"msg", e.what() ? e.what() : "error"} };
    }
}

// Запись БД по порту из ответа cmd=65 (list - массив записей).
json findDBInList( const json &dbs, int port )
{
    if( dbs.is_object() )
    {
        json list = dbs.value( "list", json::array() );
        if( list.is_array() )
            for( const auto &db : list )
                if( db.is_object() && db.value( "port", 0 ) == port )
                    return db;
    }
    return json();
}

json dbNotFoundResult( int port )
{
    return { {"err", -1}, {"msg", "DB not found for port " + std::to_string( port ) +
        " (use 'open <path> -p " + std::to_string( port ) + "' first)" } };
}

// Вывод информации о текущей БД интерактивной сессии (команда :info).
// Источник - только список cmd=65 (dbpath, port, run/state); живую
// TCP-проверку через nbclient CLI больше не делает (7.1).
void printCurrentDB( int port )
{
    json out;
    out["port"] = port;

    json db;
    if( port >= 1 )
        db = findDBInList( GetDBListFromServer(), port );

    if( db.is_object() )
    {
        const std::string fullpath = db.value( "dbpath", "" );
        if( !fullpath.empty() )
        {
            out["dbpath"] = fullpath;
            fs::path p = fs::u8path( fullpath );
            auto name8 = p.filename().u8string();
            out["name"] = std::string( name8.begin(), name8.end() );
        }
        else
        {
            out["dbpath"] = nullptr;
            out["name"] = nullptr;
        }

        if( db.contains( "state" ) )
            out["state"] = db["state"];
        else
            out["state"] = db.value( "run", false ) ? "running" : "stopped";
    }
    else
    {
        out["dbpath"] = nullptr;
        out["name"] = nullptr;
        out["state"] = "not_found";
    }

    std::cout << out.dump( 2 ) << std::endl;
}

// Подсказка для сессии без соединения: что делать дальше, простыми словами.
// Список БД не печатаем - его всегда можно получить командой :dblist.
void printNotConnectedHint()
{
    std::cout << "Not connected to a database.\n"
                 "Type :dblist to see the available databases and their port numbers.\n"
                 "To connect, type :port and the port number of the database.\n";
}

// ──────────────────────────────────────────────
// REPL-цикл (всегда многострочный, выполнение по GO)
// ──────────────────────────────────────────────

// Клиентский конфиг (nbcliconfig.ini) читается в cli-config.cpp - он нужен
// уже на старте (адрес сервера), до входа в оболочку.

// Перевод консоли в UTF-8 (Windows).
// Без этого русский текст из интерактива читается в OEM-кодировке (cp866)
// и в temp-файл для :edit попадает в неверной кодировке.
void setupUtf8Console()
{
#ifdef _WIN32
    SetConsoleCP( CP_UTF8 );
    SetConsoleOutputCP( CP_UTF8 );
#endif
}

// Выбор текстового редактора для :edit.
// Источник - nbcliconfig.ini ("editor"); если файла/ключа нет - редактор ОС по умолчанию.
// Значение может быть "программа" + аргументы; если программа уже в кавычках - не трогаем,
// иначе кавычим путь, чтобы пробелы (например "Мои документы") не ломали запуск.
std::string quoteEditorProgram( const std::string &editor )
{
    std::string s = trim( editor );
    if( s.empty() ) return s;
    if( s[0] == '"' ) return s;              // пользователь уже закавычил

    // Пробуем найти конец пути к программе: сначала целиком до первого пробела,
    // но если файл с пробелом существует - берём полный путь.
    std::string full = s;
    std::string lower = to_lower( full );
    // Отрезаем ".exe" и всё после него (аргументы идут после)
    size_t exe = lower.find( ".exe" );
    if( exe != std::string::npos )
    {
        size_t end = exe + 4;
        std::string prog = s.substr( 0, end );
        std::string rest = trim( s.substr( end ) );
        std::string q = "\"" + prog + "\"";
        if( !rest.empty() ) q += " " + rest;
        return q;
    }

    // Путь без .exe (например .bat/.cmd) - кавычим всё, что похоже на путь с пробелом
    if( lower.size() >= 4 &&
        ( lower.find( ".bat" ) != std::string::npos || lower.find( ".cmd" ) != std::string::npos ) )
    {
        size_t end = std::string::npos;
        size_t b = lower.find( ".bat" );
        size_t c = lower.find( ".cmd" );
        if( b != std::string::npos ) end = b + 4;
        if( c != std::string::npos && ( end == std::string::npos || c + 4 < end ) ) end = c + 4;
        if( end != std::string::npos )
        {
            std::string prog = s.substr( 0, end );
            std::string rest = trim( s.substr( end ) );
            std::string q = "\"" + prog + "\"";
            if( !rest.empty() ) q += " " + rest;
            return q;
        }
    }
    return s;
}

std::string resolveEditor()
{
    auto cfg = ReadCliConfig();
    auto it = cfg.find( "editor" );
    std::string editor = ( it != cfg.end() ) ? it->second : "";
    if( !editor.empty() )
        return quoteEditorProgram( editor );
#ifdef _WIN32
    return "notepad";
#else
    return "vi";
#endif
}

// Общий обработчик для :opendb / :createdb / :stopdb / :backupdb.
// Подменяет имя команды на CLI-аналог и вызывает runDBCommand.
// requiresPath - нужен ли путь (open/create/restore: да; stop/backup: нет).
// clearsPort   - сбрасывать ли текущий порт (stop: да; прочие: нет).
// showPath     - печатать ли путь из ответа бэкенда (backup: да).
// newSession   - команда ПЕРЕКЛЮЧАЕТ сессию на другую БД (open/create/restore).
//                Тогда буфер и переменные сбрасываются, как в :port и как
//                требует мануал. backup не переключает - там false.
// Все ошибки выводит runDBCommand (ответ бэкенда как есть).
void runDbMetaCommand( const std::vector<std::string> &metaToks,
                       const char *cliName,
                       const char *metaName,
                       const char *label,
                       bool requiresPath,
                       bool clearsPort,
                       bool showPath,
                       bool newSession,
                       int &currentPort,
                       std::map<std::string, std::string, std::less<>> &vars,
                       std::vector<std::string> &lines )
{
    if( metaToks.size() < 2 )
    {
        if( requiresPath )
            std::cout << "usage: " << metaName << " <path> -p <port>\n";
        else
            std::cout << "usage: " << metaName << " -p <port>\n";
        return;
    }
    std::vector<std::string> toks = metaToks;
    toks[0] = cliName;                     // ":backupdb ..." -> "backup ..."
    DBCommandResult dr = runDBCommand( toks );
    if( !dr.ok || dr.port < 1 )
        return;                            // ошибка уже напечатана runDBCommand

    // Команда ушла на сервер; имя БД берём из его списка (cmd=65), а не из
    // локальной копии dblist.json.
    std::string fp, name;
    json db = findDBInList( GetDBListFromServer(), dr.port );
    if( db.is_object() )
        fp = db.value( "dbpath", "" );
    if( !fp.empty() )
    {
        fs::path pp = fs::u8path( fp );
        auto n8 = pp.filename().u8string();
        name = std::string( n8.begin(), n8.end() );
    }

    // Переключилась ли сессия на другую БД. Для stop это верно только если
    // остановили ИМЕННО ту БД, с которой работали: остановка соседней
    // переменных не касается. Для backup - никогда.
    bool switched = false;
    if( clearsPort )
    {
        if( dr.port == currentPort ) { currentPort = -1; switched = true; }
    }
    else
    {
        currentPort = dr.port;
        switched = newSession;
    }

    // Смена БД = новая сессия: буфер и переменные сбрасываются (как в :port).
    // Сообщаем о потерях - молчаливый сброс читается как пропажа данных.
    size_t droppedLines = 0, droppedVars = 0;
    if( switched )
    {
        droppedLines = lines.size();
        droppedVars  = vars.size();
        lines.clear();
        vars.clear();
    }

    // Путь из ответа бэкенда (для backup: куда записан бэкап)
    std::string path = dr.res.is_object() ? dr.res.value( "backuppath", "" ) : "";

    if( name.empty() )
        std::cout << label << " database on port " << dr.port << "\n";
    else
        std::cout << label << " database '" << name << "' on port " << dr.port << "\n";

    if( showPath && !path.empty() )
        std::cout << "Backup file: " << path << "\n";

    if( droppedLines > 0 )
        std::cout << "(buffer discarded: " << droppedLines << " line(s))\n";
    if( droppedVars > 0 )
        std::cout << "(variables reset: " << droppedVars << ")\n";
}
// Выполнение скрипта, поданного через -i, ПОСТРОЧНО.
//
// Зачем не "прочитать файл целиком и отправить одним пакетом": мануал
// (раздел ":port") требует, чтобы ":port 5432" ВНУТРИ script.sql подключал
// к другой БД, а не уходил на сервер текстом. Строка, начинающаяся с ':',
// это директива оболочки - исполняем сразу, как в REPL.
//
// Что поддерживается: :port, :setvar, :listvar, :dblist, :info и все :Xdb
// (open/create/stop/backup/restore/delete). :login в скрипте запрещён
// (он спрашивает пароль - см. обработку ниже). Остальное - предупреждение:
// молча отправить директиву серверу значит получить невнятную ошибку SQL.
//
// SQL накапливается в пакет и уходит на сервер по GO или в конце файла.
// Пакет уходит на ТОТ порт, который был текущим в момент накопления:
// ":port N" сначала отправляет накопленное старому порту, потом переключает.
// Общий исполнитель: работает над текстом скрипта. Вызывается и из CLI
// (-i, где файлы уже прочитаны), и из оболочки.
bool runScriptText( const std::string &text,
                    int &currentPort,
                    std::map<std::string, std::string, std::less<>> &vars,
                    int outputFormat );

// Обёртка для файла: читает и передаёт в runScriptText.
bool runScriptFile( const std::string &path,
                    int &currentPort,
                    std::map<std::string, std::string, std::less<>> &vars,
                    int outputFormat )
{
    std::string text;
    try { text = readInputFile( path ); }
    catch( const std::exception &e )
    {
        std::cout << "{ \"err\": -1, \"msg\": " << json( e.what() ? e.what() : "error" ).dump() << " }\n";
        return false;
    }
    return runScriptText( text, currentPort, vars, outputFormat );
}

bool runScriptText( const std::string &text,
                    int &currentPort,
                    std::map<std::string, std::string, std::less<>> &vars,
                    int outputFormat )
{
    std::vector<std::string> batch;      // накопленный SQL текущего пакета

    // Отправить накопленное. Порт берём текущий на момент отправки.
    auto sendBatch = [&]()
    {
        if( batch.empty() )
            return;
        std::string sql;
        for( size_t i = 0; i < batch.size(); i++ )
        {
            if( i ) sql += "\n";
            sql += batch[i];
        }
        batch.clear();

        if( currentPort < 1 )
        {
            ErrStream() << "No database selected. Put ':port <N>' at the top of the script,\n"
                           "or run it from a session already connected.\n";
            return;
        }
        std::string finalQuery;
        try { finalQuery = SubstituteVariables( sql, vars ); }
        catch( const std::exception &e )
        {
            ErrStream() << "{ \"err\": -1, \"msg\": "
                        << json( e.what() ? e.what() : "error" ).dump() << " }\n";
            return;
        }
        // -e: эхо делает runSQLOnPort (операторы + их результаты парами).
        // Скрипт - не интерактивный ввод, поэтому эхо здесь разрешено.
        runSQLOnPort( finalQuery, currentPort, outputFormat, false, /*echoStatements=*/true );
    };

    std::istringstream in( text );
    std::string line;
    while( std::getline( in, line ) )
    {
        std::string t = trim( line );
        if( !t.empty() && t.back() == '\r' ) t.pop_back();

        // GO - граница пакета (повтор "GO N" в скрипте не поддерживаем:
        // это интерактивная конструкция, в файле её заменяет повтор строк).
        if( !t.empty() && t[0] != ':' )
        {
            std::vector<std::string> goToks = tokenize_line( t );
            if( !goToks.empty() && to_lower( goToks[0] ) == "go" )
            {
                sendBatch();
                continue;
            }
        }

        if( t.empty() || t[0] != ':' )
        {
            batch.push_back( line );
            continue;
        }

        // ── Директива ────────────────────────────────────────────────────
        std::vector<std::string> toks = tokenize_line( t );
        std::string cmd = to_lower( toks[0] );

        if( cmd == ":port" )
        {
            // Сначала отправляем накопленное СТАРОМУ порту, потом переключаемся.
            sendBatch();
            if( toks.size() != 2 )
            {
                ErrStream() << "script: :port needs exactly one number\n";
                continue;
            }
            int newPort = -1;
            try { newPort = std::stoi( toks[1] ); } catch( ... ) { newPort = -1; }
            if( newPort < 1 )
            {
                ErrStream() << "script: :port needs a number\n";
                continue;
            }
            // Порт должен быть в списке сервера (cmd=65). Старт БД ленивый:
            // сервер поднимет её на первом SQL (ensureDBOnPort в /sqlquery).
            json dbs = GetDBListFromServer();
            if( dbs.value( "err", 0 ) != 0 )
            {
                ErrStream() << dbs.dump( 2 ) << std::endl;
                continue;
            }
            json db = findDBInList( dbs, newPort );
            if( !db.is_object() )
            {
                // Порт не меняем: дальше пойдёт ошибка "no database", но
                // скрипт продолжается - как в REPL после неудачного :port.
                ErrStream() << dbNotFoundResult( newPort ).dump( 2 ) << std::endl;
                continue;
            }
            currentPort = newPort;
            vars.clear();       // смена БД = новая сессия (как в REPL)
            std::cout << "Switched to database on port " << newPort << "\n";
            continue;
        }

        if( cmd == ":setvar" )
        {
            if( toks.size() < 2 ) { ErrStream() << "script: :setvar needs a name\n"; continue; }
            if( toks.size() == 2 ) { vars.erase( toks[1] ); continue; }
            std::string value = toks[2];
            for( size_t k = 3; k < toks.size(); k++ ) value += " " + toks[k];
            vars[toks[1]] = value;
            continue;
        }

        if( cmd == ":listvar" || cmd == ":lv" )
        {
            if( vars.empty() ) std::cout << "(no variables set)\n";
            else for( const auto &v : vars ) std::cout << v.first << " = " << v.second << "\n";
            continue;
        }

        if( cmd == ":dblist" )
        {
            std::cout << GetDBListFromServer().dump( 2 ) << std::endl;
            continue;
        }

        if( cmd == ":info" )
        {
            printCurrentDB( currentPort );
            continue;
        }

        // :login в скрипте запрещён: он спрашивает пароль, а stdin скрипта -
        // это файл/pipe. Иначе скрипт молча «съел» бы следующую строку как пароль.
        if( cmd == ":login" )
        {
            ErrStream() << "script: :login is interactive only - sign in before "
                           "running the script (nbase-cli login), then rerun it\n";
            continue;
        }

        // :Xdb - через тот же обработчик, что и в REPL. Пакет играет роль
        // буфера: переключение БД его отбрасывает, как и в интерактиве.
        {
            NBASECOMMAND c = dbCommandFromName( t.substr( 1 ) );
            if( c >= DBCOMMAND_OPEN && c <= DBCOMMAND_DELETE )
            {
                const CommandInfo *ci = CommandInfoByEnum( c );
                bool needsPath   = ci != nullptr && ci->needsPath;
                bool clearsPort  = ( c == DBCOMMAND_STOP );
                bool showPath    = ( c == DBCOMMAND_BACKUP );
                bool newSession  = ( c == DBCOMMAND_OPEN || c == DBCOMMAND_CREATE ||
                                     c == DBCOMMAND_RESTORE );
                const char *metaName = ( ci != nullptr && ci->interactiveName != nullptr )
                                       ? ci->interactiveName : ":db";
                std::vector<std::string> metaToks;
                metaToks.push_back( metaName );
                for( size_t k = 1; k < toks.size(); k++ ) metaToks.push_back( toks[k] );
                runDbMetaCommand( metaToks, ci != nullptr && ci->cliName != nullptr ? ci->cliName : "",
                                  metaName, "Done", needsPath, clearsPort, showPath,
                                  newSession, currentPort, vars, batch );
                continue;
            }
        }

        ErrStream() << "script: directive " << toks[0]
                    << " is not supported in an -i script; ignored\n";
    }

    sendBatch();     // хвост файла без GO - тоже пакет
    return true;
}

void runInteractiveShell( int startPort,
                          std::map<std::string, std::string, std::less<>> vars )
{
    // vars принимается ПО ЗНАЧЕНИЮ: это копия начальных переменных из -v,
    // дальше сессия живёт своей копией и меняет её через :setvar.
    // UTF-8 для консоли, чтобы русский текст корректно читался и попадал в :edit
    setupUtf8Console();
    // binpath нужен для nbcliconfig.ini рядом с exe.
    {
        fs::path exepath = GetEXEPath();
        binpath = exepath.remove_filename();
    }

    // Стартовое соединение НЕОБЯЗАТЕЛЬНО. Оболочка - это рабочее место, а не
    // одна операция: без БД в ней есть что делать (:dblist, :port, :opendb,
    // :setvar, :help). Поэтому ни отсутствие -p, ни неудача подключения не
    // прерывают сессию - печатаем причину и работаем дальше без соединения.
    int currentPort = -1;   // -1 = не подключены; SQL до :port не выполнится
    bool connectFailed = false;   // задан -p, но подключиться не удалось
    if( startPort > 0 )
    {
        // Порт проверяем по списку сервера (cmd=65). БД не поднимаем здесь:
        // старт ленивый - на первом SQL (ensureDBOnPort в /sqlquery).
        json dbs = GetDBListFromServer();
        json db = findDBInList( dbs, startPort );
        if( !db.is_object() )
        {
            connectFailed = true;
            if( dbs.value( "err", 0 ) != 0 )
                std::cout << "Not connected: " << dbs.value( "msg", "server error" ) << "\n";
            else
                std::cout << "Not connected: no database on port " << startPort << ".\n";
        }
        else
        {
            currentPort = startPort;
        }
    }

    // con всегда пишет в консоль (приглашение и служебные сообщения).
    // -o <file> в строке запроса перенаправляет ТОЛЬКО вывод запроса в файл
    // (как CLI -o); действует на один батч, после GO файл закрывается.
    std::streambuf* consoleBuf = std::cout.rdbuf();
    std::ostream con( consoleBuf );

    con << "nbase-cli interactive shell\n";
    // Подсказка - только для сессии, где порт не задавали. Если -p был и
    // подключиться не удалось, причина уже напечатана выше; общий совет
    // ":dblist/:port" здесь только путал бы.
    if( currentPort < 1 && !connectFailed )
        printNotConnectedHint();
    else if( currentPort >= 1 )
        con << "Connected to database on port " << currentPort << ".\n";

    // Один раз при входе: доступность сервера и версия (GET /auth/health).
    // Одиночные CLI-команды предварительной проверки не делают.
    {
        try
        {
            json health = json::parse( sendJsonRequest( "", "/auth/health", false, true ) );
            const std::string sv = health.value( "server_version", "" );
            if( !sv.empty() )
                con << "Server: " << sv << "\n";
        }
        catch( const std::exception &e )
        {
            con << ( e.what() ? e.what() : "server unavailable" ) << "\n";
        }
    }

    std::vector<std::string> lines;   // накопленные строки текущего батча
    while( true )
    {
        // Приглашение = номер следующей строки буфера, как в мануале: "1>",
        // "2>", ... после GO счёт снова с единицы. con, а не cout: при -o
        // вывод запроса уходит в файл, приглашение остаётся на консоли.
        con << ( lines.size() + 1 ) << "> " << std::flush;
        std::string line;
        if( !std::getline( std::cin, line ) ) break;   // EOF / Ctrl-Z / Ctrl-D
        try
        {
            std::string t = trim( line );

            // exit / quit — мгновенный выход. Работает в ЛЮБОЙ момент, в том числе
            // при непустом буфере (как EXIT в sqlcmd): буфер отбрасывается.
            // Раньше проверка была внутри if( lines.empty() ), поэтому при
            // накопленных строках "exit" просто уходил в буфер как SQL.
            {
                std::string exitWord = t;
                size_t sp = exitWord.find_first_of( " \t" );
                if( sp != std::string::npos ) exitWord.erase( sp );
                exitWord = to_lower( exitWord );
                if( exitWord == "exit" || exitWord == "quit" ||
                    exitWord == ":exit" || exitWord == ":quit" )
                {
                    if( !lines.empty() )
                        con << "(buffer discarded: " << lines.size() << " line(s))\n";
                    con << "\n";
                    std::cout.flush();
                    return;
                }
            }

            // Пустая строка в начале батча — просто пропускаем
            if( lines.empty() && t.empty() )
                continue;

            // Команды буфера (префикс ':'): служебные, на сервер не уходят
            if( !t.empty() && t[0] == ':' )
            {
                std::vector<std::string> metaToks = tokenize_line( t );
                std::string mcmd = to_lower( metaToks[0] );
                if( mcmd == ":help" || mcmd == ":h" || mcmd == ":?" )
                {
                    // Справка: работает в любой момент, даже когда буфер не пуст
                    printInteractiveHelp();
                    continue;
                }
                if( mcmd == ":list" || mcmd == ":l" )
                {
                    if( lines.empty() )
                        std::cout << "(buffer is empty)\n";
                    else
                        for( size_t i = 0; i < lines.size(); i++ )
                            std::cout << ( i + 1 ) << "> " << lines[i] << "\n";
                    continue;
                }
                if( mcmd == ":info" )
                {
                    printCurrentDB( currentPort );
                    continue;
                }
                // :login - войти, не выходя из оболочки. Токен сохраняется на
                // диск, а sendJsonRequest читает его на каждый запрос, поэтому
                // следующие команды сразу работают; буфер и соединение не трогаем.
                if( mcmd == ":login" )
                {
                    try
                    {
                        RunLoginPrompt();
                    }
                    catch( const std::exception &e )
                    {
                        // Ctrl-C/EOF при вводе пароля не должны ронять сессию.
                        const std::string msg = e.what();
                        if( msg == "cancelled" )
                            std::cout << "Login cancelled\n";
                        else
                            std::cout << "Login error: " << msg << "\n";
                    }
                    continue;
                }
                // :version - та же реализация, что "-V" в командной строке.
                // До этого директива была ОБЪЯВЛЕНА в таблице (interactiveName),
                // поэтому :help её печатал, а оболочка отвечала "Unknown command".
                // Порт берём текущий: если сессия не подключена, покажем подсказку
                // про :port, а не про несуществующий здесь флаг -p.
                if( mcmd == ":version" )
                {
                    PrintVersions( currentPort );
                    continue;
                }
                if( mcmd == ":opendb" )
                {
                    // :opendb <path> -p <port> - аналог CLI "open", сразу (без GO)
                    runDbMetaCommand( metaToks, "open", ":opendb", "Switched to", true, false, false, true, currentPort, vars, lines );
                    continue;
                }
                if( mcmd == ":createdb" )
                {
                    // :createdb <path> -p <port> - аналог CLI "create", сразу (без GO)
                    runDbMetaCommand( metaToks, "create", ":createdb", "Created and switched to", true, false, false, true, currentPort, vars, lines );
                    continue;
                }
                if( mcmd == ":stopdb" )
                {
                    // :stopdb -p <port> - аналог CLI "stop" (путь не нужен), сразу (без GO)
                    runDbMetaCommand( metaToks, "stop", ":stopdb", "Stopped", false, true, false, false, currentPort, vars, lines );
                    continue;
                }
                if( mcmd == ":backupdb" )
                {
                    // :backupdb -p <port> -b <path> - аналог CLI "backup".
                    // Путь бэкапа задаёт пользователь: локального datapath у CLI
                    // больше нет; сервер сам разрешает относительный путь от своего
                    // datapath.
                    runDbMetaCommand( metaToks, "backup", ":backupdb", "Backed up", false, false, true, false, currentPort, vars, lines );
                    continue;
                }
                if( mcmd == ":restoredb" )
                {
                    // :restoredb <path> -p <port> -b <backup> - аналог CLI "restore", сразу (без GO).
                    // Требует все три параметра: путь БД, порт и путь бэкапа.
                    // Бэкенд сам останавливает БД перед восстановлением.
                    runDbMetaCommand( metaToks, "restore", ":restoredb", "Restored and switched to", true, false, false, true, currentPort, vars, lines );
                    continue;
                }
                if( mcmd == ":deletedb" )
                {
                    // :deletedb <path> -p <port> - аналог CLI "delete", сразу (без GO).
                    // Отдельная реализация: запись удаляется из dblist, поэтому имя
                    // для сообщения берём из введённого пути, а не из dblist.
                    if( metaToks.size() < 2 )
                    {
                        std::cout << "usage: :deletedb <path> -p <port>\n";
                        continue;
                    }
                    // Имя из аргумента (до удаления)
                    std::string argPath = metaToks[1], delName;
                    if( to_lower( metaToks[0] ) == ":deletedb" && metaToks.size() >= 2 )
                    {
                        fs::path ap = fs::u8path( argPath );
                        auto n8 = ap.filename().u8string();
                        delName = std::string( n8.begin(), n8.end() );
                    }

                    std::vector<std::string> toks = metaToks;
                    toks[0] = "delete";
                    DBCommandResult dr = runDBCommand( toks );
                    if( !dr.ok || dr.port < 1 )
                        continue;                  // ошибка уже напечатана

                    // Удалили текущую БД -> сессия кончилась: порт, буфер и
                    // переменные сбрасываются (как в :port). Удаление соседней
                    // БД сессию не трогает.
                    size_t droppedLines = 0, droppedVars = 0;
                    if( dr.port == currentPort )
                    {
                        currentPort = -1;
                        droppedLines = lines.size();
                        droppedVars  = vars.size();
                        lines.clear();
                        vars.clear();
                    }

                    if( delName.empty() )
                        std::cout << "Deleted database on port " << dr.port << "\n";
                    else
                        std::cout << "Deleted database '" << delName << "' (port " << dr.port << ")\n";
                    if( droppedLines > 0 )
                        std::cout << "(buffer discarded: " << droppedLines << " line(s))\n";
                    if( droppedVars > 0 )
                        std::cout << "(variables reset: " << droppedVars << ")\n";
                    continue;
                }
                if( mcmd == ":port" )
                {
                    // :port <N> - переключиться на БД по TCP-порту
                    if( metaToks.size() != 2 )
                    {
                        std::cout << "usage: :port <number>\n";
                        continue;
                    }
                    int newPort = -1;
                    try { newPort = std::stoi( metaToks[1] ); }
                    catch( ... ) { newPort = -1; }
                    if( newPort < 1 )
                    {
                        std::cout << "usage: :port <number>\n";
                        continue;
                    }
                    if( newPort == currentPort )
                    {
                        std::cout << "Already on port " << newPort << "\n";
                        continue;
                    }

                    // Порт должен быть в списке сервера (cmd=65). БД не
                    // поднимаем здесь: старт ленивый, на первом SQL.
                    json dbs = GetDBListFromServer();
                    if( dbs.value( "err", 0 ) != 0 )
                    {
                        std::cout << dbs.dump( 2 ) << std::endl;
                        continue;   // текущий порт не меняем
                    }
                    json db = findDBInList( dbs, newPort );
                    if( !db.is_object() )
                    {
                        std::cout << dbNotFoundResult( newPort ).dump( 2 ) << std::endl;
                        continue;   // текущий порт не меняем
                    }
                    currentPort = newPort;

                    // Смена БД = новая сессия (как в мануале, ":port"):
                    // текущая сессия разрывается, переменные сбрасываются,
                    // буфер обнуляется, невыполненные команды теряются.
                    // Сбрасываем ТОЛЬКО после успешного переключения: при ошибке
                    // (строки выше) ни буфер, ни переменные не трогаем - терять
                    // набранное из-за опечатки в порте незачем.
                    // Параметры форматирования (-f, цель вывода) НЕ сбрасываются:
                    // мануал прямо говорит, что новая сессия их наследует.
                    size_t droppedLines = lines.size();
                    size_t droppedVars  = vars.size();
                    lines.clear();
                    vars.clear();

                    // Имя БД из списка сервера (если есть)
                    std::string fp, name;
                    if( db.is_object() )
                        fp = db.value( "dbpath", "" );
                    if( !fp.empty() )
                    {
                        fs::path pp = fs::u8path( fp );
                        auto n8 = pp.filename().u8string();
                        name = std::string( n8.begin(), n8.end() );
                    }
                    if( name.empty() )
                        std::cout << "Switched to database on port " << newPort << "\n";
                    else
                        std::cout << "Switched to database '" << name << "' on port " << newPort << "\n";
                    if( droppedLines > 0 )
                        std::cout << "(buffer discarded: " << droppedLines << " line(s))\n";
                    if( droppedVars > 0 )
                        std::cout << "(variables reset: " << droppedVars << ")\n";
                    continue;
                }
                // :setvar - задать/удалить сессионную переменную.
                //   :setvar имя значение   - задать (значение может содержать
                //                            пробелы: :setvar city New York)
                //   :setvar имя=значение   - то же, но граница имени видна явно
                //                            (одна команда = одна переменная)
                //   :setvar имя            - УДАЛИТЬ (как в sqlcmd)
                if( mcmd == ":setvar" )
                {
                    if( metaToks.size() < 2 )
                    {
                        std::cout << "usage: :setvar <name> [<value>]     (no value = delete)\n"
                                     "       :setvar <name>=<value>       (one command = one variable)\n"
                                     "       a value may contain spaces: :setvar city New York\n";
                        continue;
                    }

                    // Форма name=value: имя и значение разделены первым '='.
                    // Проверяем только первый токен - так "a=1 b=2" распознаётся
                    // как ошибка (см. ниже), а "city=New York" - как значение
                    // "New York" для имени "city".
                    std::string first = metaToks[1];
                    size_t eq = first.find( '=' );

                    if( eq != std::string::npos )
                    {
                        if( eq == 0 )
                        {
                            std::cout << "usage: :setvar <name>=<value>   (empty name)\n";
                            continue;
                        }
                        std::string name = first.substr( 0, eq );
                        std::string value = first.substr( eq + 1 );
                        // Хвостовые токены дописываем к значению ("a=1 x" -> "1 x")
                        for( size_t k = 2; k < metaToks.size(); k++ )
                            value += " " + metaToks[k];
                        vars[name] = value;
                        std::cout << "variable set: " << name << " = " << value << "\n";
                        continue;
                    }

                    const std::string &name = metaToks[1];
                    if( metaToks.size() == 2 )
                    {
                        // Без значения - удаляем. Отсутствие переменной не ошибка.
                        if( vars.erase( name ) )
                            std::cout << "variable deleted: " << name << "\n";
                        else
                            std::cout << "variable not set: " << name << "\n";
                        continue;
                    }

                    // Всё после имени - значение. Несколько токенов склеиваются
                    // пробелами (tokenize_line уже снял кавычки), поэтому значение
                    // МОЖЕТ содержать пробелы: ":setvar city New York".
                    std::string value = metaToks[2];
                    for( size_t k = 3; k < metaToks.size(); k++ )
                        value += " " + metaToks[k];
                    vars[name] = value;
                    std::cout << "variable set: " << name << " = " << value << "\n";

                    // Похоже на попытку задать несколько переменных одной командой
                    // (":setvar a 1 b 2" или ":setvar id 1 id2=2"). Значение получит
                    // лишние токены - предупреждаем, иначе ошибку не заметить.
                    // Признак: в хвостовых токенах (k>=2) есть '=' или токен стоит
                    // на "парной" позиции, где ожидалось бы имя переменной.
                    bool looksLikePairs = false;
                    for( size_t k = 2; k < metaToks.size(); k++ )
                        if( metaToks[k].find( '=' ) != std::string::npos )
                        { looksLikePairs = true; break; }
                    // ":setvar a 1 b 2" - 4 токена после ':', то есть 3+ значения
                    if( metaToks.size() >= 5 && !looksLikePairs )
                        looksLikePairs = true;

                    if( looksLikePairs )
                        std::cout << "note: one :setvar sets ONE variable. For two, use two commands\n"
                                     "      (:setvar a 1  then  :setvar b 2) or :setvar a=1\n";
                    continue;
                }
                // :listvar - показать заданные сессионные переменные
                if( mcmd == ":listvar" || mcmd == ":lv" )
                {
                    if( vars.empty() )
                        std::cout << "(no variables set)\n";
                    else
                        for( const auto &v : vars )
                            std::cout << v.first << " = " << v.second << "\n";
                    continue;
                }
                if( mcmd == ":reset" )
                {
                    lines.clear();
                    std::cout << "buffer cleared\n";
                    continue;
                }
                if( mcmd == ":dblist" )
                {
                    json res = GetDBListFromServer();
                    std::cout << res.dump( 2 ) << std::endl;
                    continue;
                }
                if( mcmd == ":edit" )
                {
                    // Открыть текущий буфер в текстовом редакторе.
                    // Редактор берётся из nbcliconfig.ini ("editor"), иначе системный по умолчанию.
                    std::string editor = resolveEditor();
                    fs::path tmp = fs::temp_directory_path() / "nbase3_buffer.sql";

                    // Буфер -> temp-файл
                    {
                        std::ofstream tf( tmp, std::ios::binary | std::ios::trunc );
                        if( !tf )
                        {
                            con << "Can not create temp file: " << tmp.string() << "\n";
                            continue;
                        }
                        for( const std::string &l : lines )
                            tf << l << "\n";
                    }

                    // Блокирующий вызов редактора.
                    // Windows: std::system() конвертирует строку в ANSI и ломает кириллицу
                    // в путях -> используем _wsystem (UTF-16).
                    std::string cmdline = editor + " \"" + tmp.string() + "\"";
                    int rc = 0;
#ifdef _WIN32
                    {
                        // UTF-8 -> UTF-16 для _wsystem
                        int wlen = MultiByteToWideChar( CP_UTF8, 0, cmdline.c_str(),
                                                        (int)cmdline.size(), NULL, 0 );
                        std::wstring wcmd;
                        if( wlen > 0 )
                        {
                            wcmd.resize( wlen );
                            MultiByteToWideChar( CP_UTF8, 0, cmdline.c_str(),
                                                 (int)cmdline.size(), &wcmd[0], wlen );
                        }
                        // Запускаем через "call", чтобы cmd.exe разобрал команду
                        // корректно (пути с пробелами и кириллицей).
                        std::wstring wfull = L"call " + wcmd;
                        rc = _wsystem( wfull.c_str() );
                    }
#else
                    rc = std::system( cmdline.c_str() );
#endif
                    if( rc != 0 )
                    {
                        con << "Editor failed (command: " << cmdline << ")\n";
                        con << "Set \"editor\" in nbcliconfig.ini to choose an editor.\n";
                        std::error_code ec;
                        fs::remove( tmp, ec );
                        continue;   // буфер не трогаем
                    }

                    // temp-файл -> буфер
                    {
                        std::ifstream tf( tmp, std::ios::binary );
                        if( !tf )
                        {
                            con << "Can not read back temp file: " << tmp.string() << "\n";
                            continue;
                        }
                        std::stringstream sbuf2;
                        sbuf2 << tf.rdbuf();
                        std::string data = sbuf2.str();
                        if( data.size() >= 3 &&
                            (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF )
                            data.erase( 0, 3 );

                        lines.clear();
                        std::string cur;
                        for( char c : data )
                        {
                            if( c == '\n' )
                            {
                                if( !cur.empty() && cur.back() == '\r' ) cur.pop_back();
                                lines.push_back( cur );
                                cur.clear();
                            }
                            else
                                cur += c;
                        }
                        if( !cur.empty() ) lines.push_back( cur );
                    }

                    std::error_code ec;
                    fs::remove( tmp, ec );

                    // Редактор закрыт - показываем, что осталось в буфере
                    if( lines.empty() )
                        con << "(buffer is empty)\n";
                    else
                        for( size_t i = 0; i < lines.size(); i++ )
                            con << ( i + 1 ) << "> " << lines[i] << "\n";
                    continue;
                }
                if( mcmd == ":r" || mcmd == ":read" )
                {
                    if( metaToks.size() != 2 )
                    {
                        std::cout << "Usage: :r <filename>\n";
                        continue;
                    }
                    std::string fname = metaToks[1];
                    std::ifstream f( fs::u8path( fname ), std::ios::binary );
                    if( !f )
                    {
                        ErrStream() << "Can not open file: " << fname << "\n";
                        continue;
                    }
                    std::stringstream sbuf;
                    sbuf << f.rdbuf();
                    std::string data = sbuf.str();
                    // Пропускаем UTF-8 BOM
                    if( data.size() >= 3 &&
                        (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF )
                        data.erase( 0, 3 );
                    // Разбиваем на строки и добавляем в конец буфера
                    int added = 0;
                    std::string cur;
                    for( char c : data )
                    {
                        if( c == '\n' )
                        {
                            if( !cur.empty() && cur.back() == '\r' ) cur.pop_back();
                            lines.push_back( cur );
                            cur.clear();
                            added++;
                        }
                        else
                            cur += c;
                    }
                    if( !cur.empty() ) { lines.push_back( cur ); added++; }
                    std::cout << added << " lines loaded from " << fname << "\n";
                    continue;
                }
                ErrStream() << "Unknown command: " << metaToks[0] << "\n";
                continue;
            }

            // GO [N] — выполнить накопленный буфер N раз (N по умолчанию 1), затем очистить
            {
                std::vector<std::string> goToks = tokenize_line( t );
                if( !goToks.empty() && to_lower( goToks[0] ) == "go" )
                {
                    int repeatCount = 1;
                    if( goToks.size() > 1 )
                    {
                        try { repeatCount = std::stoi( goToks[1] ); }
                        catch( ... ) { repeatCount = 0; }
                        if( repeatCount < 1 )
                        {
                            ErrStream() << "Invalid GO count: " << goToks[1]
                                      << " (expected a positive integer)\n";
                            continue;
                        }
                    }

                    // Собираем все строки буфера в один "argv"
                    std::vector<std::string> allToks = tokenize_all( lines );

                    // Батч НЕ выполнился (нечего отправлять, нет соединения,
                    // не прочитался файл): буфер сохраняем, чтобы не терять
                    // набранное. Очистка после GO - только для реального запуска.
                    bool keepBuffer = false;

                    for( int rep = 0; rep < repeatCount; rep++ )
                    {
                        if( rep > 0 )
                            std::cout << "----------------\n";

                        if( !allToks.empty() )
                        {
                            std::string firstWord = to_lower( allToks[0] );

                            if( isDbCommandName( firstWord ) )
                            {
                                // CLI-команды БД в интерактиве не выполняются (только ':'-формы).
                                // Подсказка берётся из таблицы: interactiveName
                                // (":opendb", ":stopdb", ...). Раньше - лесенка if,
                                // которая дублировала эти имена руками.
                                const CommandInfo *hintCi =
                                    CommandInfoByEnum( dbCommandFromName( firstWord ) );
                                if( hintCi != nullptr && hintCi->interactiveName != nullptr )
                                    std::cout << "DB commands are not used inside the buffer; use "
                                              << hintCi->interactiveName
                                              << " instead (runs immediately, without GO).\n";
                                else
                                    std::cout << "DB commands are not used inside the buffer.\n";
                            }
                            else
                            {
                                // SQL-путь: вытаскиваем -p / -f / -i / -o / -R / -e / -Q
                                // из буфера, остальной текст = SQL.
                                int port = -1;
                                std::string fmt = "json";
                                std::string inputFile;
                                std::string outFile;   // -o <file>: вывод этого батча
                                std::string query;
                                std::string redirectStr;   // -R <0|1>
                                // Переменные теперь СЕССИОННЫЕ (параметр vars):
                                // ими управляют :setvar / :listvar, см. разбор ':'-команд.

                                for( const std::string &l : lines )
                                {
                                    std::vector<std::string> toks = tokenize_line( l );
                                    std::vector<std::string> kept;
                                    for( size_t i = 0; i < toks.size(); i++ )
                                    {
                                        std::string low = to_lower( toks[i] );
                                        bool consumed = false;
                                        if( low == "-p" || low == "--port" )
                                        {
                                            if( i + 1 < toks.size() && !isOptionToken( toks[i + 1] ) )
                                            {
                                                try { port = std::stoi( toks[i + 1] ); }
                                                catch( ... ) {}
                                                i++;
                                            }
                                            else
                                                ErrStream() << "Note: -p requires a port number; ignored.\n";
                                            consumed = true;
                                        }
                                        else if( low == "-f" || low == "--format" )
                                        {
                                            if( i + 1 < toks.size() && !isOptionToken( toks[i + 1] ) )
                                            { fmt = toks[i + 1]; i++; }
                                            else
                                                ErrStream() << "Note: -f requires a value (json|text|readable); ignored.\n";
                                            consumed = true;
                                        }
                                        else if( low == "-i" || low == "--input" )
                                        {
                                            if( i + 1 < toks.size() && !isOptionToken( toks[i + 1] ) )
                                            { inputFile = toks[i + 1]; i++; }
                                            else
                                                ErrStream() << "Note: -i requires a filename; ignored.\n";
                                            consumed = true;
                                        }
                                        // -o/--output: вывод ЭТОГО батча в файл (как CLI -o).
                                        // Действует на один GO, после чего вывод возвращается
                                        // в консоль. Имя файла не должно выглядеть как опция.
                                        else if( low == "-o" || low == "--output" )
                                        {
                                            if( i + 1 < toks.size() && !isOptionToken( toks[i + 1] ) )
                                            { outFile = toks[i + 1]; i++; }
                                            else
                                                ErrStream() << "Note: -o requires a filename; ignored.\n";
                                            consumed = true;
                                        }
                                        // -R/--redirect: 0 = ошибки в stdout, 1 = в stderr.
                                        // Регистр значим: -R (заглавная) - редирект, а строчная
                                        // -r в командной строке означает --run (запуск сервера).
                                        // Сравниваем ИСХОДНЫЙ токен (toks[i]), а не low: to_lower
                                        // уравнял бы -R и -r, и "-r 1" молча включал бы редирект -
                                        // ровно тот же баг, что был раньше с -q / -Q.
                                        else if( toks[i] == "-R" || low == "--redirect" )
                                        {
                                            if( i + 1 < toks.size() && !isOptionToken( toks[i + 1] ) )
                                            { redirectStr = toks[i + 1]; i++; }
                                            else
                                                ErrStream() << "Note: -R requires a value (0 or 1); ignored.\n";
                                            consumed = true;   // не отдаём токен в текст SQL
                                        }
                                        // -e/--echo: по определению ключа интерактивный
                                        // ввод не эхоится - видны только результаты.
                                        // Флаг действует на скрипты (-i/-Q), поэтому
                                        // здесь его не включаем: подсказываем и не
                                        // отдаём токен в текст SQL.
                                        else if( low == "-e" || low == "--echo" )
                                        {
                                            ErrStream() << "Note: -e echoes -i/-Q scripts only;"
                                                           " interactive input is not echoed.\n";
                                            consumed = true;
                                        }
                                        // Строчная -r - это --run в CLI, а не редирект.
                                        // В буфере она бессмысленна (сервер - не запускаем),
                                        // поэтому подсказываем и не отдаём токен в текст SQL:
                                        // иначе сервер вернёт ошибку синтаксиса около "-r".
                                        else if( toks[i] == "-r" )
                                        {
                                            std::cout << "Note: -r is --run in the CLI, not a redirect;"
                                                         " use -R <0|1> or --redirect <0|1>.\n";
                                            // Следующий токен 0/1 - очевидно значение редиректа,
                                            // которое пользователь хотел передать. Съедаем его,
                                            // иначе оно попадёт в текст SQL и сервер вернёт
                                            // "unexpected token" вместо понятной подсказки.
                                            if( i + 1 < toks.size() &&
                                                ( toks[i + 1] == "0" || toks[i + 1] == "1" ) )
                                                i++;
                                            consumed = true;
                                        }
                                        // -v в буфере больше НЕ поддерживается: переменные
                                        // задаются командой :setvar (как в sqlcmd), а -v -
                                        // это ключ командной строки для режима CLI.
                                        else if( low == "-v" || low == "--variable" )
                                        {
                                            ErrStream() << "Note: -v is not used inside the buffer;"
                                                        << " use :setvar name value instead.\n";
                                            consumed = true;   // не отдаём токен в текст SQL
                                        }
                                        // Запрос: заглавная -Q. Сравниваем ИСХОДНЫЙ токен
                                        // (toks[i]), а не low: флаг должен быть
                                        // регистрозависимым, иначе -q не отличить от -Q.
                                        else if( toks[i] == "-Q" || low == "--query" )
                                        {
                                            // -Q - маркер "запрос задан": сам текст SQL
                                            // берётся из -i или из остального буфера.
                                            consumed = true;
                                        }
                                        else if( toks[i] == "-q" )
                                        {
                                            // Устаревший строчный флаг: подсказываем и не
                                            // пропускаем его в текст SQL (иначе сервер вернёт
                                            // ошибку синтаксиса около "-q").
                                            std::cout << "Note: use uppercase -Q for the query flag"
                                                         " (lowercase -q is ignored).\n";
                                            consumed = true;
                                        }
                                        if( !consumed ) kept.push_back( toks[i] );
                                    }
                                    if( !kept.empty() )
                                    {
                                        std::string s;
                                        for( size_t i = 0; i < kept.size(); i++ )
                                        {
                                            if( i ) s += " ";
                                            s += kept[i];
                                        }
                                        if( !query.empty() ) query += "\n";
                                        query += s;
                                    }
                                }

                                // -i: скрипт выполняется ПОСТРОЧНО, а не одним пакетом.
                                // Причина - директивы: ":port N" внутри файла должен
                                // подключать к другой БД (мануал, раздел :port).
                                // Один пакет такое выразить не может, поэтому строка
                                // с ':' исполняется сразу, а SQL уходит по GO.
                                if( query.empty() && !inputFile.empty() )
                                {
                                    std::string scriptPath = inputFile;
                                    inputFile.clear();      // чтобы не прочитать его снова
                                    int ofmt = ( fmt == "text" ) ? 1 : 2;
                                    runScriptFile( scriptPath, currentPort, vars, ofmt );
                                    // Скрипт выполнен целиком: пакет отправлять
                                    // нечего. continue, а не break - оболочка
                                    // остаётся живой, следующий промпт как обычно.
                                    continue;
                                }

                                if( query.empty() )
                                {
                                    ErrStream() << "SQL query required (nothing to send). Use -Q or -i, or type SQL text.\n";
                                    keepBuffer = true;
                                    break;
                                }
                                else
                                {
                                    if( port < 1 && currentPort > 0 ) port = currentPort;
                                    if( port < 1 )
                                    {
                                        // В оболочке -p не единственный путь к БД:
                                        // подсказываем директивы, а не флаг CLI.
                                        ErrStream() << "No database selected. Use :port <N> or :opendb <path> -p <port>.\n";
                                        keepBuffer = true;
                                        break;
                                    }
                                    else
                                    {
                                        currentPort = port;
                                        int outputFormat = ( fmt == "text" ) ? 1 : 2;
                                        // -f readable/human/raw: человекочитаемый JSON
                                        bool readable = ( outputFormat == 2 ) &&
                                            ( fmt == "readable" || fmt == "human" || fmt == "raw" );
                                        // -R <0|1> из буфера: выбираем поток для ошибок.
                                        // Неверное значение - предупреждаем и оставляем как было.
                                        if( !redirectStr.empty() )
                                        {
                                            if( redirectStr == "0" || redirectStr == "1" )
                                                g_errorsToStderr = ( redirectStr == "1" );
                                            else
                                                std::cout << "Invalid -R value: " << redirectStr
                                                          << " (expected 0 or 1); keeping current setting\n";
                                        }
                                        // -v: подстановка переменных. Неизвестная
                                        // переменная - ошибка (как в sqlcmd), но в
                                        // оболочке не выходим: печатаем и работаем дальше.
                                        std::string finalQuery;
                                        try
                                        {
                                            finalQuery = SubstituteVariables( query, vars );
                                        }
                                        catch( const std::exception &e )
                                        {
                                            ErrStream() << "{ \"err\": -1, \"msg\": "
                                                        << json( e.what() ? e.what() : "error" ).dump() << " }\n";
                                            break;
                                        }
                                        // -o: на время запроса перенаправляем std::cout в файл.
                                        // con (приглашение, служебные) остаётся на консоли.
                                        std::ofstream batchOut;
                                        std::streambuf* savedCout = nullptr;
                                        if( !outFile.empty() )
                                        {
                                            fs::path op = fs::u8path( outFile );
                                            std::error_code oec;
                                            fs::path abs = fs::absolute( op, oec );
                                            if( oec ) abs = op;
                                            batchOut.open( abs, std::ios::binary | std::ios::trunc );
                                            if( !batchOut )
                                            {
                                                ErrStream() << "Can not open output file: "
                                                            << pathToUtf8( abs ) << "\n";
                                            }
                                            else
                                            {
                                                savedCout = std::cout.rdbuf();
                                                std::cout.rdbuf( batchOut.rdbuf() );
                                            }
                                        }
                                        // -e: интерактивный ввод НЕ эхоится - только
                                        // результаты (эхо есть только у -i/-Q скриптов).
                                        runSQLOnPort( finalQuery, port, outputFormat, readable,
                                                      /*echoStatements=*/false );
                                        if( savedCout )
                                        {
                                            std::cout.flush();
                                            std::cout.rdbuf( savedCout );
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // после GO буфер очищается (как в sqlcmd), но только если
                    // батч действительно ушёл на сервер
                    if( !keepBuffer )
                        lines.clear();
                    continue;
                }
            }

            // Обычная строка батча — просто накапливаем
            lines.push_back( line );
        }
        catch( const std::exception &e )
        {
            ErrStream() << "Error: " << ( e.what() ? e.what() : "unknown" ) << std::endl;
            lines.clear();
        }
        catch( ... )
        {
            ErrStream() << "Error: undefined error" << std::endl;
            lines.clear();
        }
    }
    con << "\n";
    std::cout.flush();
}
