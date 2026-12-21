#pragma once
#include <cstddef>      // std::size_t
#include <iterator>     // std::size
#include <string>
#include <string_view>
#include <vector>

#include "nbase_protocol.h"

// ============================================================================
// Единый источник сведений о командах (CLI / интерактив).
// ============================================================================
struct CommandInfo
{
    NBASECOMMAND cmd = NBCOMMAND_NONE;
   
    const char  *cliName         = nullptr;
    const char  *nbserverName    = nullptr;
    const char  *interactiveName = nullptr;
    // doneLabel: текст, если команда выполнена успешно, для интерактива (runDbMetaCommand).
    const char  *doneLabel       = nullptr;

    // ── Флаги ──────────────────────────────────────────────────────────────
    const char  *shortName       = nullptr;  // "t"

    // ── Требования (единственный источник: что обязан дать пользователь) ────
    // needsPath   - позиционный аргумент <path> (НЕ опция)
    // needsPort   - опция -p <port>
    // needsQuery  - запрос: -Q <sql> ИЛИ -i <file> (любое из двух)
    bool         needsPath       = false;
    bool         needsPort       = false;
    // needsBackup: CLI требует -b. Интерактив :backupdb при отсутствии -b
    // генерирует путь сам (осознанное удобство оболочки).
    bool         needsBackup     = false;
    bool         needsQuery      = false;

    const char  *extraOpts       = nullptr;

    // ── Поведение ──────────────────────────────────────────────────────────
    bool         passStopFlag    = false;   // добавить "-s" в команду nbserver
    bool         startsShell     = false;   // передаёт управление оболочке

    const char  *help            = nullptr; // для --help / :help
};

inline constexpr CommandInfo COMMANDS[] = {
    // ========================= Служебные и CLI =============================
    // 0: не команда, а "ничего не задано" (значение по умолчанию).
    { .cmd = NBCOMMAND_NONE },

    // 2: версия (-V / --version). Порт НЕ обязателен.
    // Версии приходят с сервера через GET /auth/health: server_version и
    // локальный nbserver; с -p добавляется версия БД на порту. Версия CLI
    // не печатается. Короткая форма -V, а не -v (строчная занята переменными).
    { .cmd             = NBCOMMAND_VERSION,
      .cliName         = "version",
      .interactiveName = ":version",
      .needsPort       = false,
      .help            = "show server/nbserver versions via /auth/health; -p adds the running database version" },

    // 4: оболочка. Не команда в обычном смысле: передаёт управление
    // оболочке (startsShell). Ввод пользователем НЕ имеет отдельного имени:
    // оболочка - это "ничего не задано" (ни команды, ни -Q, ни -i), поэтому
    // cliName не задан. Порт необязателен: без -p сессия начинается без БД.
    // Из самой оболочки недоступна - interactiveName не задан намеренно.
    { .cmd         = NBCOMMAND_INTERACTIVE,
      .extraOpts   = "v",   // -v задаёт НАЧАЛЬНЫЕ сессионные переменные
      .startsShell = true,
      .help        = "start the interactive shell (no command given)" },

    // ========================= DB-команды (32-38) ==========================
    { .cmd             = DBCOMMAND_OPEN,
      .cliName         = "open",
      .nbserverName    = "open",
      .interactiveName = ":opendb",
      .doneLabel       = "Switched to",
      .needsPath       = true,
      .needsPort       = true,
      .help            = "start server for database specified" },

    { .cmd             = DBCOMMAND_CREATE,
      .cliName         = "create",
      .nbserverName    = "create",
      .interactiveName = ":createdb",
      .doneLabel       = "Created and switched to",
      .needsPath       = true,
      .needsPort       = true,
      .help            = "create new database and start server" },

    { .cmd             = DBCOMMAND_STOP,
      .cliName         = "stop",
      .interactiveName = ":stopdb",
      .doneLabel       = "Stopped",
      .needsPort       = true,
      .help            = "stop server of database specified" },

    // backup: nbserver НЕ запускается - уходит SQL-запрос
    // "backup database to '<path>'" в уже работающий сервер (execsql).
    { .cmd             = DBCOMMAND_BACKUP,
      .cliName         = "backup",
      .interactiveName = ":backupdb",
      .doneLabel       = "Backed up",
      .needsPort       = true,
      .needsBackup     = true,
      .help            = "backup database specified" },

    // restore: nbserverName = "create" (см. комментарий у поля).
    { .cmd             = DBCOMMAND_RESTORE,
      .cliName         = "restore",
      .nbserverName    = "create",
      .interactiveName = ":restoredb",
      .doneLabel       = "Restored and switched to",
      .needsPath       = true,
      .needsPort       = true,
      .needsBackup     = true,
      .help            = "restore database specified" },

    // delete: единственная команда с -s. Без него nbserver отказывается удалять
    { .cmd             = DBCOMMAND_DELETE,
      .cliName         = "delete",
      .nbserverName    = "delete",
      .interactiveName = ":deletedb",
      .doneLabel       = "Deleted",
      .needsPath       = true,
      .needsPort       = true,
      .passStopFlag    = true,
      .help            = "stop server and delete database" },

    // ==================== Внутренний API (64-67, 96-98) ====================
    // Эти команды НЕ вводятся пользователем: CLI-имени у них нет, их зовут
    // числом через JSON ("cmd": 64). Живут в process-json-cmd.cpp / sql2.cpp.
   
    { .cmd        = DBCOMMAND_GETDBSCHEMA,
      .needsPort  = true,
      .help       = "(internal) get database schema by port" },

    { .cmd        = DBCOMMAND_GETDBLIST,
      .help       = "(internal) read the database list (dblist.json)" },

    // GetConnect/CloseConnection управляют пулом соединений на стороне
    // сервера и порт получают полем JSON.
    { .cmd        = DBCOMMAND_GETCONNECT,
      .help       = "(internal) allocate a connection in the pool" },

    { .cmd        = DBCOMMAND_CLOSECONNECTION,
      .help       = "(internal) free a pooled connection" },

    { .cmd        = DBCOMMAND_SQL,
      .needsPort  = true,
      // Запрос: -Q <sql> ИЛИ -i <file> (файлы склеиваются в один батч).
      .needsQuery = true,
      // Дополнительные опции: -f формат вывода, -v подстановка переменных.
      .extraOpts  = "f,v",
      .help       = "(internal) execute SQL (also the -Q/-i CLI path)" },

    { .cmd        = DBCOMMAND_SQL_RES,
      .needsPort  = true,
      .help       = "(internal) fetch SQL result part" },

    { .cmd        = DBCOMMAND_SQL_STOP_QUERY,
      .help       = "(internal) stop a running query" },
};

// Синонимы имён CLI: { <алиас>, <канонический cliName> }.
// "close" - исторический синоним "stop" (--close = --stop).
inline constexpr const char *COMMAND_ALIASES[][2] = { { "close", "stop" } };

// ---------------------------------------------------------------------------
// Проверки целостности - компилируются, а не проверяются глазами.
// ---------------------------------------------------------------------------

// Полный список значений NBASECOMMAND. Дублирует enum НАМЕРЕННО: именно
// расхождение этого списка с таблицей ловит забытую команду.
// NB: при добавлении значения в enum список ОБЯЗАН пополниться, иначе
// static_assert сообщит о несовпадении размеров.
inline constexpr NBASECOMMAND ALL_COMMANDS[] = {
    NBCOMMAND_NONE,
    NBCOMMAND_VERSION,
    NBCOMMAND_INTERACTIVE,

    DBCOMMAND_OPEN,
    DBCOMMAND_CREATE,
    DBCOMMAND_STOP,
    DBCOMMAND_BACKUP,
    DBCOMMAND_RESTORE,
    DBCOMMAND_DELETE,

    DBCOMMAND_GETDBSCHEMA,
    DBCOMMAND_GETDBLIST,
    DBCOMMAND_GETCONNECT,
    DBCOMMAND_CLOSECONNECTION,

    DBCOMMAND_SQL,
    DBCOMMAND_SQL_RES,
    DBCOMMAND_SQL_STOP_QUERY,
};

// 1. ТОТАЛЬНОСТЬ: таблица описывает столько же команд, сколько значений в enum.
static_assert( std::size( COMMANDS ) == std::size( ALL_COMMANDS ),
               "COMMANDS: число записей не совпадает с числом значений NBASECOMMAND "
               "(добавили значение в enum - добавьте строку в таблицу и в ALL_COMMANDS)" );

// 2. Все значения enum присутствуют в таблице ровно по одному разу.
//    Проверка нужна отдельно от (1): размеры могут совпасть, а содержимое - нет
static_assert( [] {
                   for ( NBASECOMMAND v : ALL_COMMANDS )
                   {
                       int n = 0;
                       for ( const CommandInfo &c : COMMANDS )
                           if ( c.cmd == v )
                               ++n;
                       if ( n != 1 )
                           return false;
                   }
                   return true;
               }(),
               "COMMANDS: каждое значение NBASECOMMAND должно быть в таблице ровно один раз" );

// 3. Порядок записей совпадает с порядком ALL_COMMANDS (для читаемости и
//    для безопасного доступа по индексу).
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( COMMANDS ); ++i )
                       if ( COMMANDS[i].cmd != ALL_COMMANDS[i] )
                           return false;
                   return true;
               }(),
               "COMMANDS: порядок записей должен совпадать с порядком ALL_COMMANDS" );

// 4. cliName уникален среди непустых. У внутренних API-команд имени нет
//    намеренно - их зовут числом.
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( COMMANDS ); ++i )
                   {
                       const CommandInfo &a = COMMANDS[i];
                       if ( a.cliName == nullptr )
                           continue;
                       for ( std::size_t j = i + 1; j < std::size( COMMANDS ); ++j )
                       {
                           const CommandInfo &b = COMMANDS[j];
                           if ( b.cliName != nullptr &&
                                std::string_view( a.cliName ) == std::string_view( b.cliName ) )
                               return false;
                       }
                   }
                   return true;
               }(),
               "COMMANDS: cliName должен быть уникален" );

// 5. nbserverName требует порт: nbserver не запускается без "-t".
static_assert( [] {
                   for ( const CommandInfo &c : COMMANDS )
                   {
                       const bool hasName     = ( c.nbserverName != nullptr &&
                                                  c.nbserverName[0] != '\0' );
                       if ( hasName && !c.needsPort )
                           return false;
                   }
                   return true;
               }(),
               "COMMANDS: nbserverName требует needsPort (нужен -t)" );

// 6. startsShell (передаёт управление оболочке) несовместим с запуском сервера.
//    NB: needsPort тут НЕ преграда - interactive требует -p, но в БД не ходит.
static_assert( [] {
                   for ( const CommandInfo &c : COMMANDS )
                       if ( c.startsShell && c.nbserverName != nullptr )
                           return false;
                   return true;
               }(),
               "COMMANDS: startsShell несовместим с nbserverName" );

// 8. Короткие флаги уникальны (nullptr допускается многократно).
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( COMMANDS ); ++i )
                   {
                       if ( COMMANDS[i].shortName == nullptr )
                           continue;
                       for ( std::size_t j = i + 1; j < std::size( COMMANDS ); ++j )
                           if ( COMMANDS[j].shortName != nullptr &&
                                std::string_view( COMMANDS[i].shortName ) ==
                                std::string_view( COMMANDS[j].shortName ) )
                               return false;
                   }
                   return true;
               }(),
               "COMMANDS: shortName должен быть уникален" );

// 9. Имена интерактивных команд уникальны (nullptr допускается многократно).
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( COMMANDS ); ++i )
                   {
                       if ( COMMANDS[i].interactiveName == nullptr )
                           continue;
                       for ( std::size_t j = i + 1; j < std::size( COMMANDS ); ++j )
                           if ( COMMANDS[j].interactiveName != nullptr &&
                                std::string_view( COMMANDS[i].interactiveName ) ==
                                std::string_view( COMMANDS[j].interactiveName ) )
                               return false;
                   }
                   return true;
               }(),
               "COMMANDS: interactiveName должен быть уникален" );

// 10. Пустая строка вместо nullptr - тоже ошибка: где проверяем на nullptr,
//     должно быть именно nullptr, иначе проверки выше пропустят пустышку.
static_assert( [] {
                   for ( const CommandInfo &c : COMMANDS ) {
                       auto bad = []( const char *p ) { return p != nullptr && p[0] == '\0'; };
                       if ( bad( c.cliName ) || bad( c.nbserverName ) ||
                            bad( c.interactiveName ) || bad( c.doneLabel ) ||
                            bad( c.shortName ) || bad( c.help ) || bad( c.extraOpts ) )
                           return false;
                   }
                   return true;
               }(),
               "COMMANDS: пустая строка недопустима - используйте nullptr" );

// ---------------------------------------------------------------------------
// ОПЦИИ КОМАНДНОЙ СТРОКИ.
// ---------------------------------------------------------------------------
struct CliOption
{
    const char *longName  = nullptr;  // "port"   (nullptr = только короткое имя)
    const char *shortName = nullptr;  // "p"      (nullptr = только длинное имя)
    // true  = опцию сопровождает значение ("-p 3020", "--port=3020")
    // false = флаг без значения ("-r", "--interactive")
    bool        hasValue  = false;
    // Что подставляется в текст справки после имени: "<port>", "<path>"...
    // nullptr у флагов без значения.
    const char *argName   = nullptr;
    const char *help      = nullptr;
    // Показывать ли опцию в справке ОБОЛОЧКИ (":help"). По умолчанию false:
    // оболочка - не командная строка, и большая часть ключей в ней не работает.
    // Умолчание выбрано так, чтобы новая опция не появлялась в ":help" сама:
    // обещать несуществующее хуже, чем умолчать о существующем.
    bool        inShell   = false;
};

// Все опции, которые принимает командная строка (и оболочка).
// Регистр значим: "-Q" (запрос) и "-q" - разные вещи; см. комментарий выше.
// inShell = true только у того, что действительно работает в оболочке.
// Буфер разбирает -p / -f / -i / -o / -R / -Q и отвергает -v и -e с подсказкой
// (-v - про :setvar, -e - про то, что эхо есть только у скриптов); -v при этом
// засевает переменные при запуске оболочки, поэтому показывается.
// -b, -h, --version и -r в оболочке не работают вовсе:
// команды БД там задаются директивами :Xdb, бэкап - их же аргументом -b.
inline constexpr CliOption CLI_OPTIONS[] = {
    // ── Опции со значением ────────────────────────────────────────────────
    // --server - глобальная опция (не команда): адрес nbase3 HTTP-сервера для
    // ВСЕХ запросов CLI, включая auth-команды. Приоритет:
    // --server > [server] в nbcliconfig.ini > http://127.0.0.1:8008.
    { "server",     nullptr, true,  "<url>",    "nbase server address: http(s)://host[:port] (default: nbcliconfig.ini)", false },
    { "port",       "p", true,  "<port>",   "TCP port listened by server",                          true  },
    { "backuppath", "b", true,  "<path>",   "backup path (required by backup/restore)",            false },
    { "query",      "Q", true,  "<sql>",    "run SQL query (short is UPPERCASE -Q)",               true  },
    { "input",      "i", true,  "<file>",   "read SQL from file (may repeat; joined into one batch)", true },
    { "format",     "f", true,  "<fmt>",    "output format: json|readable|text",                   true  },
    { "output",     "o", true,  "<file>",   "write query output to file (default stdout)",         true  },
    { "redirect",   "R", true,  "<0|1>",    "0 = errors to stdout, 1 = to stderr",                 true  },
    { "variable",   "v", true,  "n=value",  "variable substitution in query (may repeat)",          true  },

    // ── Флаги без значения ────────────────────────────────────────────────
    { "help",        "h", false, nullptr, "show this help",                                        false },
    // Короткая форма - ЗАГЛАВНАЯ -V: строчная -v отдана переменным (строка выше).
    // Версии приходят с сервера через /auth/health.
    { "version",     "V", false, nullptr, "show server/nbserver versions; -p adds the running database version", false },
    // --dblist: список БД и их портов - то же, что :dblist в оболочке.
    // Отдельный флаг, а не команда: номер 65 - внутренний API.
    // Идёт обычным путём CLI (/jsonapi, cmd=65), поэтому работают авторизация,
    // -o и код выхода; сервер отдаёт JSON с отступом - вывод как у ":dblist".
    { "dblist",      nullptr, false, nullptr, "list databases with their ports (same as :dblist in the shell)", false },
    // -e/--echo: печатать операторы скрипта (-i/-Q) вместе с результатами.
    // В оболочке НЕ работает: по определению ключа интерактивный ввод не
    // эхоится, видны только результаты. Поэтому inShell = false.
    // Пишет в поток сообщений, поэтому не попадает в -o и подчиняется -R.
    { "echo",        "e", false, nullptr, "echo SQL statements of -i/-Q scripts (script debugging)", false },
};

// ---------------------------------------------------------------------------
// ДИРЕКТИВЫ ОБОЛОЧКИ (":list", ":setvar", ...).
// Живут только в интерактивном режиме: в командной строке их нет, серверу они
// не отправляются. Таблица нужна ровно для :help - чтобы список директив
// собирался из данных, а не из ручного текста (он расходился с кодом: писал
// ":>", когда приглашение уже стало "1>").
// ---------------------------------------------------------------------------
struct ShellDirective
{
    // Каноническое имя. ТОЛЬКО оно печатается в :help.
    const char *name    = nullptr;  // ":list"
    // Псевдонимы: работают при вводе, но в :help не показываются - иначе
    // справка превращается в список вариантов одного и того же.
    // Поле держим рядом с name, чтобы таблица оставалась полным описанием.
    const char *aliases = nullptr;  // ":l"
    const char *argName = nullptr;  // "<N>" - что идёт после имени
    const char *help    = nullptr;
};

inline constexpr ShellDirective SHELL_DIRECTIVES[] = {
    // ── Буфер и файлы ─────────────────────────────────────────────────────
    { ":list",   ":l",               nullptr,        "show the buffer with line numbers" },
    { ":reset",  nullptr,            nullptr,        "clear the buffer without executing" },
    { ":r",      ":read",            "<filename>",   "append a script file to the buffer" },
    { ":edit",   nullptr,            nullptr,        "edit the buffer in a text editor (editor in nbcliconfig.ini)" },

    // ── Соединение ────────────────────────────────────────────────────────
    { ":port",   nullptr,            "<N>",          "switch to the database on TCP port N; clears the buffer and the variables" },
    { ":dblist", nullptr,            nullptr,        "list available databases" },
    { ":info",   nullptr,            nullptr,        "show the database the session is connected to" },

    // ── Авторизация ───────────────────────────────────────────────────────
    // Спрашивает логин и пароль, сохраняет токен на диск: следующие команды
    // подхватывают сессию сами (sendJsonRequest читает токен на каждый запрос).
    { ":login",  nullptr,            nullptr,        "sign in: asks for login and password; the session is kept for the next commands" },

    // ── Переменные ────────────────────────────────────────────────────────
    { ":setvar", nullptr,            "<name> [<value>]", "set a variable; no value = delete it" },
    { ":listvar", ":lv",             nullptr,        "list the variables currently set" },

    // ── Прочее ────────────────────────────────────────────────────────────
    { ":help",   ":h | :?",          nullptr,        "show this help" },
    { "exit",    "quit | :exit | :quit", nullptr,    "leave the shell; the buffer is discarded" },
};

// 1. Имена заполнены и уникальны: дубль в таблице - это два разных описания
//    одной директивы, и пользователь увидит то, которое напечатается первым.
//    Заодно: в name недопустим '|' - name печатается один, псевдонимы идут
//    в aliases. Иначе ":list | :l" вернулось бы в справку через name.
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( SHELL_DIRECTIVES ); ++i )
                   {
                       const char *a = SHELL_DIRECTIVES[i].name;
                       if ( a == nullptr || a[0] == '\0' )
                           return false;
                       if ( std::string_view( a ).find( '|' ) != std::string_view::npos )
                           return false;
                       for ( std::size_t j = i + 1; j < std::size( SHELL_DIRECTIVES ); ++j )
                       {
                           const char *b = SHELL_DIRECTIVES[j].name;
                           if ( b != nullptr && std::string_view( a ) == std::string_view( b ) )
                               return false;
                       }
                   }
                   return true;
               }(),
               "SHELL_DIRECTIVES: имя обязательно и должно быть уникально" );

// 2. help есть у каждой директивы: пустая строка в справке бессмысленна.
static_assert( [] {
                   for ( const ShellDirective &d : SHELL_DIRECTIVES )
                       if ( d.help == nullptr || d.help[0] == '\0' )
                           return false;
                   return true;
               }(),
               "SHELL_DIRECTIVES: help обязателен" );

// 1. Имена заполнены (хотя бы одно на опцию).
static_assert( [] {
                   for ( const CliOption &o : CLI_OPTIONS )
                   {
                       // Должно быть хоть одно имя - иначе опцию нельзя задать.
                       if ( ( o.longName == nullptr || o.longName[0] == '\0' ) &&
                            ( o.shortName == nullptr || o.shortName[0] == '\0' ) )
                           return false;
                   }
                   return true;
               }(),
               "CLI_OPTIONS: у каждой опции должно быть хотя бы одно имя" );

// 2. Длинные имена уникальны.
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( CLI_OPTIONS ); ++i )
                       for ( std::size_t j = i + 1; j < std::size( CLI_OPTIONS ); ++j )
                       {
                           const char *a = CLI_OPTIONS[i].longName;
                           const char *b = CLI_OPTIONS[j].longName;
                           if ( a != nullptr && b != nullptr &&
                                std::string_view( a ) == std::string_view( b ) )
                               return false;
                       }
                   return true;
               }(),
               "CLI_OPTIONS: longName должен быть уникален" );

// 3. Короткие имена уникальны.
static_assert( [] {
                   for ( std::size_t i = 0; i < std::size( CLI_OPTIONS ); ++i )
                       for ( std::size_t j = i + 1; j < std::size( CLI_OPTIONS ); ++j )
                       {
                           const char *a = CLI_OPTIONS[i].shortName;
                           const char *b = CLI_OPTIONS[j].shortName;
                           if ( a != nullptr && b != nullptr &&
                                std::string_view( a ) == std::string_view( b ) )
                               return false;
                       }
                   return true;
               }(),
               "CLI_OPTIONS: shortName должен быть уникален (регистр значим)" );

// 4. argName ровно там, где есть значение: он описывает ЗНАЧЕНИЕ, а не флаг.
static_assert( [] {
                   for ( const CliOption &o : CLI_OPTIONS )
                   {
                       const bool hasArgName = ( o.argName != nullptr && o.argName[0] != '\0' );
                       if ( o.hasValue != hasArgName )
                           return false;
                   }
                   return true;
               }(),
               "CLI_OPTIONS: argName обязателен при hasValue и недопустим без него" );

// 5. extraOpts: каждое имя - реальная опция из CLI_OPTIONS (ловит опечатки).
static_assert( [] {
                   for ( const CommandInfo &c : COMMANDS )
                   {
                       if ( c.extraOpts == nullptr )
                           continue;
                       std::string_view s( c.extraOpts );
                       while ( !s.empty() )
                       {
                           size_t comma = s.find( ',' );
                           std::string_view item = ( comma == std::string_view::npos )
                                                   ? s : s.substr( 0, comma );
                           bool found = false;
                           for ( const CliOption &o : CLI_OPTIONS )
                               if ( o.shortName != nullptr && item == o.shortName )
                               { found = true; break; }
                           if ( !found )
                               return false;
                           if ( comma == std::string_view::npos )
                               break;
                           s.remove_prefix( comma + 1 );
                       }
                   }
                   return true;
               }(),
               "COMMANDS: extraOpts содержит имя, которого нет в CLI_OPTIONS" );

// 6. Требования ссылаются на РЕАЛЬНЫЕ опции: needsPort -> -p, needsBackup -> -b,
//    needsQuery -> -Q и -i (запрос задаётся любым из них). Уберут опцию без
//    правки таблицы - всплывёт здесь, а не в рантайме.
static_assert( [] {
                   auto has = []( std::string_view n ) {
                       for ( const CliOption &o : CLI_OPTIONS )
                           if ( o.shortName != nullptr && n == o.shortName )
                               return true;
                       return false;
                   };
                   for ( const CommandInfo &c : COMMANDS )
                   {
                       if ( c.needsPort   && !has( "p" ) )                    return false;
                       if ( c.needsBackup && !has( "b" ) )                    return false;
                       if ( c.needsQuery  && !( has( "Q" ) && has( "i" ) ) )  return false;
                   }
                   return true;
               }(),
               "COMMANDS: needs* ссылается на отсутствующую в CLI_OPTIONS опцию" );

// Проверка - переписана ли таблица. Тогда заменит нынешние хардкодные проверки.
inline const CliOption *CliOptionByName( std::string_view name )
{
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( o.longName != nullptr && name == o.longName )
            return &o;
        if ( o.shortName != nullptr && name == o.shortName )
            return &o;
    }
    return nullptr;
}

// Требует ли опция значение. 
inline bool CliOptionNeedsValue( std::string_view name )
{
    const CliOption *o = CliOptionByName( name );
    return o != nullptr && o->hasValue;
}

// ── Имена для CommandLineParser (строятся из таблицы, без ручных списков) ──
// Опции СО ЗНАЧЕНИЕМ (-p, --port, ...): длинные и короткие имена.
inline std::vector<std::string_view> CliOptionValueNames()
{
    std::vector<std::string_view> v;
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( !o.hasValue )
            continue;
        if ( o.longName  != nullptr ) v.push_back( o.longName );
        if ( o.shortName != nullptr ) v.push_back( o.shortName );
    }
    return v;
}

// Флаги БЕЗ значения (-r, --interactive, ...).
inline std::vector<std::string_view> CliFlagNames()
{
    std::vector<std::string_view> v;
    for ( const CliOption &o : CLI_OPTIONS )
    {
        if ( o.hasValue )
            continue;
        if ( o.longName  != nullptr ) v.push_back( o.longName );
        if ( o.shortName != nullptr ) v.push_back( o.shortName );
    }
    return v;
}

// Есть ли флаг (по имени) в таблице. Для проверки "неизвестных флагов".
inline bool CliFlagExists( std::string_view name )
{
    for ( const CliOption &o : CLI_OPTIONS )
        if ( !o.hasValue )
        {
            if ( o.longName  != nullptr && name == o.longName )  return true;
            if ( o.shortName != nullptr && name == o.shortName ) return true;
        }
    return false;
}

// ---------------------------------------------------------------------------
// Доступ к таблице команд.
// ---------------------------------------------------------------------------

// По значению команды (любой). nullptr - если не найдено.
// Нужен после того, как имя уже распознано: перейти от числа к полному
// описанию (требования, имена для nbserver, help).
inline const CommandInfo *CommandInfoByEnum( NBASECOMMAND c )
{
    for ( const CommandInfo &info : COMMANDS )
        if ( info.cmd == c )
            return &info;
    return nullptr;
}

// Поиск имени команды CLI ("--open", "--close", "--version", ...).
inline const CommandInfo *CommandInfoByName( std::string_view name )
{
    for ( const CommandInfo &info : COMMANDS )
        if ( info.cliName != nullptr && name == info.cliName )
            return &info;
    for ( const auto &alias : COMMAND_ALIASES )
        if ( name == alias[0] )
            return CommandInfoByName( alias[1] );
    return nullptr;
}

// Является ли команда DB-командой (открыть/создать/остановить/...).
inline bool IsCliDbCommand( NBASECOMMAND c )
{
    return c >= DBCOMMAND_OPEN && c <= DBCOMMAND_DELETE;
}

// Поиск команды по флагу "--<name>" (регистр значим, как у остальных
// длинных опций). Возвращает и version; вызывающий сам решает, DB это или нет.
inline const CommandInfo *CommandInfoByCliFlag( std::string_view flag )
{
    if( flag.size() < 3 || flag[0] != '-' || flag[1] != '-' )
        return nullptr;
    const CommandInfo *info = CommandInfoByName( flag.substr( 2 ) );
    if( info == nullptr )
        return nullptr;
    return ( info->cmd == NBCOMMAND_VERSION || IsCliDbCommand( info->cmd ) ) ? info : nullptr;
}

// ---------------------------------------------------------------------------
// СПРАВКА ПО КОМАНДАМ
// ---------------------------------------------------------------------------

// Поиск по имени интерактивной команды (":restoredb"). nullptr - не найдено.
inline const CommandInfo *CommandInfoByInteractiveName( std::string_view name )
{
    for ( const CommandInfo &info : COMMANDS )
        if ( info.interactiveName != nullptr && name == info.interactiveName )
            return &info;
    return nullptr;
}

// Склейка имен команд, доступных в CLI, через "|" - для текста --help.
// Пропускает внутренние API-команды (без cliName: их зовут числом).
inline std::string CommandNamesForHelp()
{
    std::string names;
    for ( const CommandInfo &info : COMMANDS )
    {
        if ( info.cliName == nullptr )
            continue;
        if ( !names.empty() )
            names += "|";
        names += "--";
        names += info.cliName;
    }
    return names;
}

// Поиск имен DB-команд через "|" - для :help и сообщений об ошибках разбора.
inline std::string DbCommandNamesForHelp()
{
    std::string names;
    for ( const CommandInfo &info : COMMANDS )
    {
        // DB-команда: либо запускает сервер (nbserverName), либо идёт в живой (needsPort).
        if ( info.cliName == nullptr )
            continue;
        if ( info.nbserverName == nullptr && !info.needsPort )
            continue;
        if ( !names.empty() )
            names += "|";
        names += "--";
        names += info.cliName;
    }
    return names;
}
