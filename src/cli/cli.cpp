// Выполнение команд CLI: диспетчер RunCLICommand и сами команды.
#include "nbase.h"

// ──────────────────────────────────────────────
// Диспетчер CLI-режимов
// ──────────────────────────────────────────────

// -o/--output: перенаправляет std::cout в файл на время жизни объекта.
// Пусто -> вывод остаётся в stdout. 
struct OutputRedirect
{
    std::ofstream file;
    std::streambuf* saved = nullptr;

    explicit OutputRedirect( const fs::path &path )
    {
        if( path.empty() )
            return;
        file.open( path, std::ios::binary | std::ios::trunc );
        if( !file )
        {
            auto u8 = path.u8string();
            throw MyException( "Can not open output file: " + std::string( u8.begin(), u8.end() ) );
        }
        saved = std::cout.rdbuf();
        std::cout.rdbuf( file.rdbuf() );
    }

    ~OutputRedirect()
    {
        if( saved )
        {
            std::cout.flush();
            std::cout.rdbuf( saved );
        }
    }
};

// Отправка команды на сервер. Сервер должен быть уже запущен (CLI его не
// поднимает с этапа 7.1).
void SendCMDToServer( const NBaseCLICommand &cmd )
{
    json j;
    cmd.ToJSON( j );

    std::string responce;
    try
    {
        responce = sendJsonRequest( Json2String( j ) );
    }
    catch( const std::exception &e )
    {
        // Ошибка клиента - документ результата в вывод (-o/stdout), сообщение
        // отдельно по правилам -R.
        json err = { {"err", -1}, {"msg", e.what() ? e.what() : "error"} };
        g_cliExitCode = 1;
        std::cout << err.dump( 2 ) << endl;
        PrintJsonErrorMessages( err );
        return;
    }
    std::cout << responce << endl;

    // Сервер вернул ошибку ("err" != 0): код выхода 1, чтобы скрипты видели
    // сбой, и сообщение (если оно не потеряется: -R 1 или -o).
    try
    {
        json r = json::parse( responce );
        if( r.is_object() && r.value( "err", 0 ) != 0 )
        {
            g_cliExitCode = 1;
            if( g_errorsToStderr || !cmd.outputPath.empty() )
                PrintJsonErrorMessages( r );
        }
    }
    catch( ... ) {}   // ответ не JSON - код 0, вывод уже напечатан
}

// Диспетчер всех CLI-режимов. main.cpp вызывает его для всего
void RunCLICommand( const NBaseCLICommand &cmd )
{
    // -o: перенаправление вывода. Только здесь - серверный режим не затрагивает.
    OutputRedirect outRedirect( cmd.outputPath );

    if( cmd.cmd == NBCOMMAND_VERSION )
        RunVersionCommand( cmd );
    else if( cmd.cmd == NBCOMMAND_INTERACTIVE )
        runInteractiveShell( cmd.port, cmd.variables );   // -v = начальные переменные
    else if( cmd.cmd == DBCOMMAND_SQL && !cmd.query.empty() )
        RunSQLCommand( cmd );
    // else if( cmd.cmd >= DBCOMMAND_OPEN && cmd.cmd <= DBCOMMAND_DELETE )
    //     RunDBControlCommand( cmd );
    else
        SendCMDToServer( cmd );
}

// ──────────────────────────────────────────────
// Выполнение команды в CLI-режиме
// ──────────────────────────────────────────────

// Инициализация окружения CLI: binpath нужен для nbcliconfig.ini рядом с exe.
// Пути БД и бэкапов разрешает сервер от своего datapath; локального datapath
// у CLI больше нет.
void InitCLIEnvironment()
{
    fs::path exepath = GetEXEPath();
    binpath = exepath.remove_filename();
}

// Выполнение SQL-запроса (-Q / -i) через HTTP-сервер (drogon, /sqlquery):
// SQL выполняет СЕРВЕР, CLI только печатает результат. Раньше запрос шёл
// напрямую в nbserver (execsql/execsql2json), в обход сервера.
void RunSQLCommand( const NBaseCLICommand &cmd )
{
    // Скрипт с директивами: ":port N" внутри файла, поданного через -i,
    // ДОЛЖЕН подключать к другой БД (мануал, раздел ":port"), а не уходить
    // на сервер текстом. Если в тексте есть строка, начинающаяся с ':',
    // выполняем построчно; иначе - прежний путь одним пакетом.
    {
        std::istringstream probe( cmd.query );
        std::string line;
        bool hasDirective = false;
        while( std::getline( probe, line ) )
        {
            // trim здесь недоступен (он локальный в interactive.cpp), а нужен
            // только поиск первого непробельного символа.
            size_t k = line.find_first_not_of( " \t\r" );
            if( k != std::string::npos && line[k] == ':' ) { hasDirective = true; break; }
        }
        if( hasDirective )
        {
            // Директивы исполняет runScriptText; SQL внутри неё уходит на
            // сервер через HTTP. Локального dblist у CLI нет.
            InitCLIEnvironment();
            int port = cmd.port;
            std::map<std::string, std::string, std::less<>> vars = cmd.variables;
            runScriptText( cmd.query, port, vars, cmd.outputFormat );
            return;
        }
    }

    // -v: подстановка переменных в текст запроса. Неизвестная переменная -
    // ошибка (как в sqlcmd)
    std::string query = SubstituteVariables( cmd.query, cmd.variables );

    // -e: разбор на операторы ДО запроса. На сервер уходит ровно этот же
    // текст (без -e ничего не меняется) - разбор нужен только для эха.
    // Текстовый режим печатает операторы попарно с результатами (ниже), JSON -
    // сразу, до запроса: документ там один, вставить текст внутрь нельзя.
    std::vector<nbsql::SqlChunk> echoChunks;
    bool echoSplit = false;
    if( g_echoCommands )
    {
        echoSplit = nbsql::SplitSqlStatements( query, echoChunks );
        if( cmd.outputFormat != 1 )
            EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
    }

    // БД по порту сервер поднимет сам (ensureDBOnPort внутри /sqlquery) -
    // локальный dblist здесь не нужен; HTTP-сервер должен быть уже запущен.
    json j;
    j["port"] = cmd.port;
    j["sql"]  = query;

    std::string responce;
    try
    {
        responce = sendJsonRequest( Json2String( j ), "/sqlquery" );
    }
    catch( const std::exception &e )
    {
        // Ошибка клиента (нет связи, таймаут HTTP) - тоже ДОКУМЕНТ результата:
        // уходит в -o файл/stdout, чтобы файл был самодостаточным. Сообщение -
        // отдельно, по правилам -R.
        json err = { {"err", -1}, {"msg", e.what() ? e.what() : "error"} };
        g_cliExitCode = 1;
        // Текстовый режим: пары ещё не печатались - показываем, что должно
        // было выполниться (для отладки это и есть ценная часть эха).
        if( cmd.outputFormat == 1 )
            EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
        // Документ - в ЗАПРОШЕННОМ формате: при -f text это текст, а не JSON
        // (раньше в -f text печатался JSON-документ ошибки).
        if( cmd.outputFormat == 1 )
            std::cout << JsonResult2Text( err );
        else
            std::cout << DumpJson( err, cmd.readableOutput ) << std::endl;
        // Правило то же, что для ответа сервера: сообщение отдельно только
        // когда не дублирует документ в выводе (-R 1 или заданный -o).
        if( g_errorsToStderr || !cmd.outputPath.empty() )
            PrintJsonErrorMessages( err );
        return;
    }

    json out;
    try { out = json::parse( responce ); }
    catch( ... )
    {
        if( cmd.outputFormat == 1 )
            EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
        std::cout << responce << endl;
        return;   // не-JSON - печатаем как есть
    }

    const bool jsonErr = HasJsonError( out );
    if( jsonErr )
        g_cliExitCode = 1;

    // Документ результата ВСЕГДА идёт в вывод: -o файл или stdout.
    // -R влияет только на СООБЩЕНИЯ (ErrStream), не на документ.
    if (cmd.outputFormat == 1)
    {
        // -e: "оператор" и сразу его результат. Если сопоставить не удалось
        // (результатов больше, чем операторов), - обычный путь: пакет целиком,
        // затем весь документ.
        bool paired = g_echoCommands && echoSplit &&
                      PrintTextResultsWithEcho( out, echoChunks );
        if( !paired )
        {
            if( g_echoCommands )
                EchoSqlChunksOrWhole( query, echoSplit, echoChunks );
            // Текстовый вид (-f text): JSON от сервера -> старый формат queryprint.
            std::cout << JsonResult2Text( out );
        }
    }
    else
    {
        // JSON-вывод - по умолчанию. -f readable: применяем управляющие
        // последовательности (человекочитаемо).
        std::cout << DumpJson( out, cmd.readableOutput ) << std::endl;
    }

    // Сообщение об ошибке - отдельно от документа. При -R 0 БЕЗ -o не
    // дублируем: ошибка уже видна в самом документе на stdout.
    if( jsonErr && ( g_errorsToStderr || !cmd.outputPath.empty() ) )
        PrintJsonErrorMessages( out );
}

// Версии приходят с сервера через /auth/health (GET, публичный):
//   server_version - версия nbase3-сервера;
//   nbserver       - локальный nbserver рядом с сервером (build/db);
//   database       - только при ?port=N (версия запущенной БД на порту).
// Версия CLI намеренно не печатается.
void PrintVersions( int port )
{
    json r;
    try
    {
        std::string path = "/auth/health";
        if( port >= 1 )
            path += "?port=" + std::to_string( port );
        r = json::parse( sendJsonRequest( "", path, false, true ) );
    }
    catch( const std::exception & )
    {
        if( port >= 1 )
            std::cout << "server on port " << port << ": not available" << std::endl;
        else
            std::cout << "server: not available" << std::endl;
        return;
    }

    if( !r.is_object() || r.value( "err", 1 ) != 0 )
    {
        if( port >= 1 )
            std::cout << "server on port " << port << ": not available" << std::endl;
        else
            std::cout << "server: not available" << std::endl;
        return;
    }

    const std::string ver = r.value( "server_version", "" );
    if( !ver.empty() )
        std::cout << "nbase server: " << ver << std::endl;

    json nb = r.value( "nbserver", json::object() );
    bool nbOk = nb.is_object() && nb.value( "ok", false );
    if( !nbOk )
    {
        std::cout << "nbserver: "
                  << ( nb.is_object() ? nb.value( "error", "unknown error" ) : "unknown error" )
                  << std::endl;
    }
    else
    {
        const std::string build = nb.value( "build", "" );
        const std::string db = nb.value( "db", "" );
        std::cout << "nbserver: BUILDVERSION "
                  << ( build.empty() ? "unknown" : build );
        if( !db.empty() )
            std::cout << ", DBVERSION " << db;
        std::cout << std::endl;
    }

    if( port < 1 )
        return;

    if( !r.contains( "database" ) || !r["database"].is_object() )
    {
        std::cout << "server on port " << port << ": not available" << std::endl;
        return;
    }
    const json &d = r["database"];
    if( !d.value( "available", false ) )
    {
        std::cout << "server on port " << port << ": "
                  << d.value( "error", "not available" ) << std::endl;
        return;
    }

    const std::string build = d.value( "version", "" );
    if( build.empty() )
    {
        std::cout << "server on port " << port << ": version unknown" << std::endl;
        return;
    }

    std::cout << "server on port " << port << ": " << build;
    const std::string localBuild = nbOk ? nb.value( "build", "" ) : "";
    const bool compatible = d.value( "compatible", true );
    const bool mismatch = !compatible ||
        ( !localBuild.empty() && localBuild != build );
    if( mismatch )
        std::cout << "  <-- VERSION MISMATCH (local nbserver: "
                  << ( localBuild.empty() ? "unknown" : localBuild ) << ")";
    std::cout << std::endl;
}

// CLI: версия по флагу -V/--version. Порт не обязателен (см. PrintVersions).
void RunVersionCommand( const NBaseCLICommand &cmd )
{
    PrintVersions( cmd.port );
}

// Выполнение команды управления БД (open/create/stop/backup/restore/delete)
// идёт через HTTP (ProcessJson4DBCommand на сервере). Локального пути больше
// нет: иначе команда обходила бы авторизацию.
