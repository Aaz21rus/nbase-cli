#include "nbase.h"
// Таблица команд/опций (NBASECOMMAND приходит из nbase.h - порядок важен).
#include "commands.h"


// getopt больше не нужен: единственный парсер - свой CommandLineParser,
// объявленный в nbase.h (см. надгробие на месте удалённого getopt-парсера).



NORETURN void NBaseCLICommand::CLIErrorExit( const char *error ) const
{
    if( error )
        ErrStream() << error << "\n--------------\n";   // -R: поток сообщений
    printUsage();
    exit( 1 );
}

// Ошибка параметров CLI: печатаем ТОЛЬКО текст ошибки (в поток сообщений), без usage.
// usage показываем лишь в CLIErrorExit() (нет аргументов / --help).
NORETURN void NBaseCLICommand::CLIError( const char *error ) const
{
    if( error )
        ErrStream() << error;
    else
        ErrStream() << "Error" << endl;
    exit( 1 );
}

void NBaseCLICommand::ToJSON(json&json ) const
{
    json["cmd"] = cmd;

    // Контракт сервера (process-json-cmd.cpp -> ProcessJsonDBNameAndDBPath):
    // "dbpath" = ПОЛНЫЙ путь к БД (включая имя), "dbname" = необязательное
    // имя для отображения (сервер его игнорирует). Раньше CLI слал в dbpath
    // родительскую папку + dbname отдельно (модель старого nbase) - сервер
    // трактовал родителя как полный путь, и БД создавалась не там.
    switch( cmd )
    {
        case DBCOMMAND_OPEN:
            fullpathToJSON( json );
            portToJSON( json );
            break;
        case DBCOMMAND_CREATE:
            fullpathToJSON( json );
            portToJSON( json );
            break;
        case DBCOMMAND_STOP:
            portToJSON( json );
            break;
        case DBCOMMAND_BACKUP:
            portToJSON( json );
            backuppathToJSON( json );
            break;
        case DBCOMMAND_RESTORE:
            fullpathToJSON( json );
            portToJSON( json );
            backuppathToJSON( json );
            break;
        case DBCOMMAND_DELETE:
            fullpathToJSON( json );
            portToJSON( json );
            json["stop"] = stop;   // -s: CLI гасит БД перед удалением (см. ParseArgs)
            break;
    }

    // dbname: необязательное поле для отображения (например, в ответе backup).
    // Не требуем его: stop/backup идут без пути, имени у них нет.
    if( !dbname.empty() )
        dbnameToJSON( json );
}

void NBaseCLICommand::fullpathToJSON( json &json ) const
{
    if( fullpath.empty() )
        CLIErrorExit( "dbpath required" );
    json["dbpath"] = (char *)fullpath.u8string().data();
}

void NBaseCLICommand::dbnameToJSON(json& json) const
{
    if( !dbname.empty() )
        json["dbname"] = (char*)dbname.data();
}

void NBaseCLICommand::backuppathToJSON( json &json ) const
{
    if( backuppath.empty() )
        CLIErrorExit( "backuppath required" );
    json["backuppath"] = (char *)backuppath.u8string().data();
}

void NBaseCLICommand::portToJSON( json &json ) const
{
    if( port < 1 )
        CLIErrorExit( "port required" );
    json["port"] = port;
}

// write*4nbserver и HasJsonError в клиент не входят: они живут в серверном
// проекте. У CLI свои ParseArgs/ToJSON и свои локальные JSON-помощники.

// Разбор командной строки (единственный парсер CLI).
void NBaseCLICommand::ParseArgs(int argc, char** argv, NBASECOMMAND preselected)
{
    // Без аргументов - это НЕ ошибка: пустая командная строка означает
    // "ничего не задано", а это оболочка (см. конец ParseArgs).
   
    //Создает переменцю parser. Опции и флаги - из таблицы CLI_OPTIONS (commands.h), без ручных списков.
    CommandLineParser parser(argc, argv, CliOptionValueNames(), CliFlagNames());
    
    if (parser.hasFlag("help") || parser.hasFlag("h")) {
        printUsage();
        exit(0);
    }

    // Версия: --version и короткая -V. Регистр значим и проверяется точно
    // (CommandLineParser не меняет регистр), поэтому -V не путается с -v:
    // строчная -v остаётся опцией переменных ("-v uid=1").
    // Разбор ниже, после чтения порта: порт не обязателен, но если задан -
    // добавляет версию запущенного сервера.
    bool wantVersion = parser.hasFlag("version") || parser.hasFlag("V");

    // -R/--redirect: 0 = сообщения (диагностика) в stdout - по умолчанию,
    // 1 = в stderr. Голый "-R" (без значения) эквивалентен "-R 0".
    // На документ результата не влияет: он всегда идёт в вывод (-o/stdout).
    // Разбирается ДО остальных проверок: -R 1 должен действовать и на ошибки
    // разбора (неизвестный флаг и т.п.) независимо от порядка аргументов.
    std::string_view redirectStr = parser.getOption("redirect", parser.getOption("R", ""));
    if (!redirectStr.empty())
    {
        if (redirectStr != "0" && redirectStr != "1")
            CLIError("Parameter -R error: expected 0 or 1\n");
        g_errorsToStderr = (redirectStr == "1");
    }

    // -e/--echo: печатать SQL-пакет перед выполнением (отладка скриптов).
    // Эхо идёт в ErrStream - поток сообщений, как и диагностика -R.
    g_echoCommands = parser.hasFlag("echo") || parser.hasFlag("e");

    // Неизвестные флаги - ошибка. Известность определяется таблицей CLI_OPTIONS.
    // Исключение: "q" (строчная) пропускаем сюда, чтобы ниже дать понятную
    // подсказку "use -Q" вместо общего "Unknown option".
    for (const std::string &flag : parser.getFlags())
        if (!CliFlagExists(flag) && flag != "q")
            CLIError(("Unknown option: -" + flag + "\n").c_str());

    // Короткий флаг запроса - заглавная -Q 
    if (parser.hasFlag("q"))
        CLIError("Unknown option -q: use -Q <query> (or --query)\n");

    // -v/--variable имя=значение: переменные для подстановки в запрос. 
    {
        // Голый -v (без значения) парсер считает опцией с пропущенным значением      
        if (parser.hasFlag("v") || parser.hasFlag("variable") ||
            parser.optionValueMissing("v") || parser.optionValueMissing("variable"))
            CLIError("Parameter -v error: expected name=value (e.g. -v uid=1)\n");

        std::vector<std::string> defs = parser.getOptionsAll("variable", "v");
        for (const std::string &def : defs)
        {
            size_t eq = def.find('=');
            if (eq == std::string::npos || eq == 0)
                CLIError(("Parameter -v error: expected name=value, got \"" + def + "\"\n").c_str());
            std::string name = def.substr(0, eq);
            std::string value = def.substr(eq + 1);
            variables[name] = value;   // повторное -v с тем же именем перезаписывает
        }
    }

    // -o/--output: имя файла обязательно. Голый "-o" (в конце или перед другой
    // опцией, напр. "-o -f text") - ошибка, а не молчаливый вывод в stdout.
    if (parser.optionValueMissing("output") || parser.optionValueMissing("o"))
        CLIError("Parameter -o error: expected a filename (e.g. -o out.txt)\n");

    // ── Команда ────────────────────────────────────────────────────────────
    // Команда-флаг (--open, --create, ...) уже выделена в main_cli и
    // передана параметром. Позиционные аргументы здесь - только <path>.
    std::string commandName;
    if (preselected != NBCOMMAND_NONE)
    {
        const CommandInfo *selected = CommandInfoByEnum(preselected);
        if (selected != nullptr && selected->cliName != nullptr)
            commandName = selected->cliName;
    }
    std::vector<std::string> args = parser.getArguments();

    // Версия: порт НЕ обязателен. Без -p печатаются версия клиента и версия
    // локального nbserver (отдельный процесс "nbserver -v", без БД и без
    // соединения). С -p дополнительно опрашивается запущенный сервер.
    // Всё остальное (--version, -Q, -i) при версии игнорируется.
    if (wantVersion) {
        cmd = NBCOMMAND_VERSION;
        // "-V -p" без значения: голый -p парсер считает опцией с пропущенным
        // значением, порт при этом не задан - это ошибка, а не "нет порта".
        if (parser.optionValueMissing("port") || parser.optionValueMissing("p"))
            CLIError("Parameter -p error: expected a port number (e.g. -p 3020)\n");
        int verPort = parser.getOptionInt("port", parser.getOptionInt("p", -1));
        if (verPort != -1 && verPort < 1)
            CLIError("Parameter -p error: port out of range\n");
        this->port = verPort;   // -1 = сервер не опрашиваем
        // Лишний позиционный аргумент при версии - ошибка, а не молчание:
        // раньше "nbase -V foo" тихо игнорировал foo.
        if( !args.empty() )
            CLIError( ( "Unexpected argument: " + args[0] + "\n" ).c_str() );
        return;
    }

    // Неизвестные опции со значением (--foo=bar): CommandLineParser кладёт их
    // в options, не замечая, поэтому проверяем отдельно. Здесь же ловится
    // попытка задать команду формой --open=path (команда не принимает значение).
    for( const auto &opt : parser.getOptions() )
    {
        if( CliOptionByName( opt.first ) == nullptr )
            CLIError( ( "Unknown option: --" + opt.first + "\n" ).c_str() );
    }

    // ── --dblist: список БД (аналог :dblist в оболочке) ───────────────────
    // Конфликты проверяем сразу: иначе "nbase open --dblist" упадёт на
    // "Parameter port error" вместо понятной причины. Сам возврат - ниже,
    // после общих проверок опций: так "--dblist -Q" без значения всё равно
    // получит точную ошибку "Parameter -Q error", а не молчание.
    const bool wantDBList = parser.hasFlag( "dblist" );
    if( wantDBList )
    {
        if( !commandName.empty() )
            CLIError( "Parameter dblist error: cannot use with a command\n" );
        if( parser.hasOption( "query" ) || parser.hasOption( "Q" ) ||
            parser.hasOption( "input" ) || parser.hasOption( "i" ) )
            CLIError( "Parameter dblist error: cannot use with -Q/-i\n" );
        if( !args.empty() )
            CLIError( ( "Unexpected argument: " + args[0] + "\n" ).c_str() );
    }

    // Позиционный аргумент без команды: путь сам по себе ничего не значит.
    // Подсказываем новую форму с командой-флагом.
    if( commandName.empty() && !args.empty() )
    {
        std::string msg = "Unknown command: " + args[0] +
                          "\n  commands: " + DbCommandNamesForHelp() +
                          "\n  usage: nbase-cli <command-flag> [-p <port>] [<path>]\n";
        try
        {
            std::error_code ec;
            if( fs::exists( fs::u8path( args[0] ), ec ) && !ec )
                msg += "  \"" + args[0] + "\" is an existing path - put the command flag first, "
                       "e.g. nbase-cli --open \"" + args[0] + "\"\n";
        }
        catch( ... ) {}   // путь не UTF-8/недоступен - подсказка не нужна
        CLIError( msg.c_str() );
    }

    int port = parser.getOptionInt("port", parser.getOptionInt("p", -1));

    // ── Опции без значения - ошибка разбора ───────────────────────────────
    // Раньше "-i" без файла, "-Q" без текста и "-f" без формата молча
    // приводили к другому поведению (запускалась оболочка или подставлялся
    // json). Ошибка ввода не должна «срабатывать».
    // Исключение (осознанное, для удобства): "-Q -i file" - -Q без значения
    // допустим, если запрос даёт -i.
    if ((parser.optionValueMissing("query") || parser.optionValueMissing("Q")) &&
        !(parser.hasOption("input") || parser.hasOption("i")))
        CLIError("Parameter -Q error: expected SQL text (e.g. -Q \"select 1\")\n");
    if (parser.optionValueMissing("input") || parser.optionValueMissing("i"))
        CLIError("Parameter -i error: expected a filename (e.g. -i script.sql)\n");
    if (parser.optionValueMissing("format") || parser.optionValueMissing("f"))
        CLIError("Parameter -f error: expected a format: json|readable|text\n");
    if (parser.optionValueMissing("port") || parser.optionValueMissing("p"))
        CLIError("Parameter -p error: expected a port number (e.g. -p 3020)\n");
    if (port != -1 && (port < 1 || port > 65535))
        CLIError("Parameter -p error: port out of range (1..65535)\n");
    // -o/--output: файл для вывода результата (необязательный)
    std::string_view outputStr = parser.getOption("output", parser.getOption("o", ""));
    if (!outputStr.empty())
        outputPath = fs::u8path(std::string(outputStr));

    std::string_view backupPathStr = parser.getOption("backuppath", parser.getOption("b", ""));
    // Короткий флаг запроса - заглавная -Q (и в CLI, и в интерактивной оболочке)
    std::string_view queryStr = parser.getOption("query", parser.getOption("Q", ""));
    if (!queryStr.empty())
        query = std::string(queryStr);

    // Формат вывода: --format=json|readable|text (или -f). По умолчанию json (2).
    std::string_view fmt = parser.getOption("format", parser.getOption("f", "json"));
    if (fmt == "text")
        outputFormat = 1;
    else
    {
        outputFormat = 2;  // json
        readableOutput = ( fmt == "readable" || fmt == "human" || fmt == "raw" );
    }
    // Чтение SQL из файлов (-i / --input). Ключ можно указывать несколько раз
    std::vector<std::string> inputFiles = parser.getOptionsAll("input", "i");
    if (!inputFiles.empty())
    {
        std::string merged;
        for (const std::string &file : inputFiles)
        {
            // Путь из argv - UTF-8; std::ifstream с std::string открывает файл
            // через ANSI-кодировку (MSVC) и ломается на кириллице. fs::path
            // открывается wide-API Windows - Unicode без ограничений.
            std::ifstream f(fs::u8path(file), std::ios::binary);
            if (!f)
                CLIError(("Can not open input file: " + file + "\n").c_str());
            std::stringstream buffer;
            buffer << f.rdbuf();
            std::string text = buffer.str();
            // Пропускаем UTF-8 BOM (EF BB BF), если файл сохранён с ним (Windows-редакторы)
            if (text.size() >= 3 &&
                (unsigned char)text[0] == 0xEF &&
                (unsigned char)text[1] == 0xBB &&
                (unsigned char)text[2] == 0xBF)
            {
                text.erase(0, 3);
            }
            // Проект работает только с UTF-8. Файл в CP1251/CP866 до сервера
            // не доходит: запрос сериализуется в JSON, и dump() отвергает
            // невалидные байты ("invalid UTF-8 byte at index N"), причём
            // НИ ОДИН оператор не выполняется. Говорим причину здесь, до
            // запроса, и указываем место - иначе ошибка выглядит как сбой БД.
            const nbtext::Utf8Check u8 = nbtext::CheckUtf8(text);
            if (!u8.ok)
                CLIError(("Input file is not valid UTF-8: " + file + "\n  " +
                          nbtext::DescribeUtf8Error(text, u8.offset) + "\n" +
                          "  nbase3 accepts UTF-8 only - re-save the file as UTF-8 "
                          "(Notepad: Save as -> UTF-8). Nothing was executed.\n").c_str());
            if (!merged.empty())
                merged += "\n";   // граница между файлами
            merged += text;
        }
        query = merged;
    }
    // Режим сервера - отдельный бинарник nbase3.exe; в CLI его нет.
    // (Флаги -r/--run удалены из CLI_OPTIONS.)

    if (preselected != NBCOMMAND_NONE) {
        // Команда уже выбрана по флагу (--open, --close, ...).
        if (!IsCliDbCommand(preselected))
            CLIError("Parameter command error\n");
        cmd = preselected;
        // delete: usage обещает "stop server of database and delete it" - CLI
        // гасит БД сам (delete -> nbserver -c delete ... -s). Веб-интерфейс
        // поступает наоборот: требует предварительного Stop.
        if (cmd == DBCOMMAND_DELETE)
            stop = true;
    }

    // "--open ... -Q ..." - конфликт: команда БД и SQL одновременно.
    // Раньше молча выполнялся только SQL, а команда терялась.
    if (!commandName.empty() && !query.empty())
        CLIError("Parameter command error: use either <command> or -Q/-i\n");

    if (port != -1) {
        this->port = port;
    }
    else {
        // Требуется ли порт - из таблицы (needsPort), а не из списка команд.
        const CommandInfo *ci = CommandInfoByEnum(cmd);
        if (ci != nullptr && ci->needsPort)
            CLIError("Parameter port error\n");
    }

    if (!backupPathStr.empty()) {
        try {
            backuppath = fs::path(std::string(backupPathStr), std::locale(""));
        }
        catch (exception& e) {
            CLIError("Parameter backuppath error\n");
        }
    }
    else {
        // Требуется ли -b - из таблицы (needsBackup).
        const CommandInfo *ci = CommandInfoByEnum(cmd);
        if (ci != nullptr && ci->needsBackup)
            CLIError("Parameter backuppath required: -b <path>\n");
    }

    // Позиционные аргументы уже извлечены выше (args): здесь осталась только
    // проверка, что команде не дали лишнего.
    // Лишние позиционные аргументы - ошибка разбора, а не «молча проигнорировать».
    // Реальный случай: в аргументах VS написали "nbase3 --create -p 3021
    // G:\test\db02" (имя программы попало в аргументы). Тогда args[0]="nbase3"
    // становился путём БД (и разрешался от CWD), а настоящий путь args[1]
    // терялся - команда «успешно» создавала БД не там.
    if (args.size() > 1)
        CLIError(("Unexpected argument: " + args[1] +
                  " (a command takes at most one <path>)\n").c_str());

    const CommandInfo *ci = CommandInfoByEnum(cmd);
    if (!args.empty()) {
        // Позиционный аргумент допустим ТОЛЬКО у команд, которым нужен путь:
        // у stop/backup/-Q/оболочки его быть не должно (иначе "nbase3 stop
        // -p 3020 extra" молча съедал extra).
        if (ci == nullptr || !ci->needsPath)
            CLIError(("Unexpected argument: " + args[0] + "\n").c_str());
        try {
            // Путь отправляем ровно как ввёл пользователь. Относительный путь
            // разрешает сервер от своего datapath (ProcessJsonDBNameAndDBPath);
            // локального PathCLI/datapath у CLI нет.
            fullpath = fs::u8path(args[0]);
        }
        catch (exception& e) {
            CLIError(e.what());
        }
    }
    else {
        // Требуется ли путь - из таблицы (needsPath).
        if (ci != nullptr && ci->needsPath)
            CLIError("Database path is required\n");
    }

    // Если задан SQL-запрос (-Q/--query) — выполняем через /sqlquery на сервере
    if (!query.empty())
    {
        // Порт обязателен, КРОМЕ скрипта с директивами: мануал требует, чтобы
        // ":port N" внутри файла, поданного через -i, подключал к БД сам.
        // Для такого скрипта порт может быть не задан в командной строке.
        bool scriptWithDirectives = false;
        for (size_t pos = 0; pos < query.size(); )
        {
            size_t eol = query.find('\n', pos);
            std::string line = query.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            size_t k = line.find_first_not_of(" \t\r");
            if (k != std::string::npos && line[k] == ':') { scriptWithDirectives = true; break; }
            if (eol == std::string::npos) break;
            pos = eol + 1;
        }
        if (this->port < 1 && !scriptWithDirectives) {
            CLIError("tcp port required (argument -p), or put ':port <N>' in the -i script\n");
        }
        // Ставим спец-команду, чтобы main.cpp выполнил SQL напрямую
        cmd = DBCOMMAND_SQL;
        return;
    }

    // --dblist: список БД. Идёт обычным путём CLI (RunCLICommand ->
    // SendCMDToServer): сервер отвечает JSON с отступом (dump(2)), поэтому
    // вывод совпадает с ":dblist" в оболочке; -o/-R и код выхода - штатные.
    if( wantDBList )
    {
        cmd = DBCOMMAND_GETDBLIST;
        return;
    }

    // Команда задана (флагом --open/--create/...): диспетчеризация уже
    // состоялась выше, в RunCLICommand(). Сюда доходит только путь/порт/бэкап,
    // и оболочку включать НЕЛЬЗЯ: иначе "open <path> -p N" терял команду и
    // открывал шелл - путь был разобран, порт проверен, а cmd затирался ниже.
    // Именно поэтому "open без пути" ругался ("Database path is required"),
    // а "open с путём" молча входил в интерактив.
    if( !commandName.empty() )
        return;

    // Ничего не задано: ни команды, ни -Q, ни -i. Это НЕ ошибка разбора - это
    // вход в оболочку. Порт, если он указан, становится стартовым
    // соединением; без -p сессия начинается без БД (порт -1).
    // Отдельного флага у оболочки нет: "nbase", "nbase -p 3020" и
    // "nbase -p 3020 -f text" ведут сюда же.
    cmd = NBCOMMAND_INTERACTIVE;
}
