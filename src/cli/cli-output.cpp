// Вывод и подстановка переменных CLI (бывшая часть cli.cpp).
#include "nbase.h"
#include "token_cache.h"
// HTTP-клиент живёт на event loop, который drogon.h не подтягивает.
#include <trantor/net/EventLoopThread.h>

// Отправка JSON на сервер (адрес - nbcliconfig.ini / --server) и получение
// ответа. Тот же POST, что и раньше (был curl), но на drogon: у HttpClient
// есть таймаут и ReqResult, поэтому ошибка больше не теряется молча.
std::string sendJsonRequest(const std::string& jsonData, const std::string& path,
                            bool with_auth, bool use_get) {
    
    static trantor::EventLoopThread loopThread("nbase-cli-http");
    loopThread.run();

    auto client = HttpClient::newHttpClient( ServerHost(), (uint16_t)ServerPort(),
                                             ServerUseSsl(), loopThread.getLoop() );

    auto req = HttpRequest::newHttpRequest();
    req->setMethod( use_get ? Get : Post );
    req->setPath( path );
    req->setContentTypeCode( CT_APPLICATION_JSON );
    req->addHeader( "Accept", "application/json" );
    if( !use_get || !jsonData.empty() )
        req->setBody( jsonData );

    if (with_auth) {
        const std::string token = nbase3::load_cli_token();
        if (!token.empty())
            req->addHeader( "Authorization", "Bearer " + token );
    }

    // 30 с: раньше таймаута не было вообще, и на молчащем сервере CLI висел вечно.
    auto [result, resp] = client->sendRequest( req, 30.0 );
    if( result != ReqResult::Ok || !resp )
        NBERROR( ( "nbase server is not available at "s + ServerUrl() +
                   " (request to "s + path + " failed: "s +
                   std::string( to_string_view( result ) ) +
                   "). Start nbase3 first." ).c_str() );

    if( with_auth && resp->getStatusCode() == k401Unauthorized ) {
        nbase3::clear_cli_token();
        NBERROR( "Not authenticated: run 'nbase-cli login' (or type :login in the shell)" );
    }

    return std::string( resp->getBody() );
}

// ──────────────────────────────────────────────
// Человекочитаемый вывод JSON (-f readable)
// ──────────────────────────────────────────────

// Одностороннее «расжатие» JSON-строк: превращает экранированные
// последовательности (\n, \r, \t, \b, \f, \", \\, \/, \uXXXX) в реальные символы.
// ВНИМАНИЕ: результат НЕ валиден как JSON - только для показа / файла.
std::string RelaxJsonEscapes( const std::string &s )
{
    std::string out;
    out.reserve( s.size() );
    bool inString = false;

    for( size_t i = 0; i < s.size(); ++i )
    {
        char c = s[i];

        if( !inString )
        {
            out += c;
            if( c == '"' )
                inString = true;
            continue;
        }
        if( c == '"' )
        {
            inString = false;
            out += c;
            continue;
        }
        if( c != '\\' || i + 1 >= s.size() )
        {
            out += c;
            continue;
        }

        char e = s[++i];
        switch( e )
        {
            case 'n':  out += '\n'; break;
            case 'r':  out += '\r'; break;
            case 't':  out += '\t'; break;
            case 'b':  out += '\b'; break;
            case 'f':  out += '\f'; break;
            case '"':  out += '"';  break;
            case '\\': out += '\\'; break;
            case '/':  out += '/';  break;
            case 'u':
            {
                // \uXXXX (BMP). Суррогатные пары не склеиваем - для наших строк
                // это не нужно; коды > 0x7FF кодируем как UTF-8.
                if( i + 4 < s.size() )
                {
                    unsigned code = 0;
                    bool ok = true;
                    for( int k = 1; k <= 4; ++k )
                    {
                        char h = s[i + k];
                        unsigned d;
                        if( h >= '0' && h <= '9' )      d = h - '0';
                        else if( h >= 'a' && h <= 'f' ) d = h - 'a' + 10;
                        else if( h >= 'A' && h <= 'F' ) d = h - 'A' + 10;
                        else { ok = false; break; }
                        code = ( code << 4 ) | d;
                    }
                    if( ok )
                    {
                        i += 4;
                        if( code < 0x80 )
                            out += (char)code;
                        else if( code < 0x800 )
                        {
                            out += (char)( 0xC0 | ( code >> 6 ) );
                            out += (char)( 0x80 | ( code & 0x3F ) );
                        }
                        else
                        {
                            out += (char)( 0xE0 | ( code >> 12 ) );
                            out += (char)( 0x80 | ( ( code >> 6 ) & 0x3F ) );
                            out += (char)( 0x80 | ( code & 0x3F ) );
                        }
                        break;
                    }
                }
                out += '\\'; out += e;   // не распознали - оставляем как есть
                break;
            }
            default:
                out += '\\'; out += e;
        }
    }
    return out;
}

// Единая точка вывода JSON клиентом: readable=false - валидный JSON 
std::string DumpJson( const json &j, bool readable )
{
    std::string s = j.dump( 2 );
    if( readable )
        s = RelaxJsonEscapes( s );
    return s;
}

// Один элемент results в текстовом виде. Одна реализация на два входа:
// JsonResult2Text (весь документ) и JsonResult2TextPart (элемент с явным
// номером, для -e: результат печатается сразу после своего оператора).
static void AppendResultPartText( std::ostringstream &s, const json &part, int qnum )
{
    const int type = part.value( "type", 0 );
    if( type == 0 )
    {
        // Ошибка БД на текущем запросе; qnum не сдвигается (как в queryprint)
        s << "ERROR (Query " << ( qnum > 0 ? qnum : 1 ) << "): "
          << part.value( "err", 0 ) << ": " << part.value( "msg", "" ) << std::endl;
        return;
    }
    s << "Query " << qnum << std::endl;

    if( part.contains( "data" ) )   // SELECT
    {
        s << "--------------------------------------------------------------------------------\n";
        int reccount = 0;
        for( const auto &row : part["data"] )
        {
            s << "Record # " << reccount++ << std::endl;
            for( auto it = row.begin(); it != row.end(); ++it )
            {
                s << "\t" << it.key() << ": ";
                const json &v = it.value();
                if( v.is_null() )          s << "NULL";
                else if( v.is_string() )   s << v.get<std::string>();
                else                       s << v.dump();
                s << std::endl;
            }
        }
    }
    else
    {
        s << "rows affected: " << part.value( "rowsaffected", 0 ) << std::endl;
    }
}

// Текстовый вид результата SQL (для -f text). Воспроизводит старый формат
// queryprint (sql.cpp, NBCONNECT2::queryprint), который печатал execsql:
//   Query 1
//   --------
//   Record # 0
//       поле: значение
//   rows affected: N
//   ERROR (Query N): код: текст
// SQL теперь выполняет сервер и отдаёт JSON, а -f text ожидает текст.
std::string JsonResult2Text( const json &j )
{
    std::ostringstream s;

    // Ошибка клиента/сервера верхнего уровня (напр., нет связи с БД)
    if( j.contains( "err" ) && j.value( "err", 0 ) != 0 )
        s << "ERROR: " << j.value( "err", 0 ) << ": " << j.value( "msg", "" ) << std::endl;

    const json *results = nullptr;
    if( j.contains( "results" ) && j["results"].is_array() )
        results = &j["results"];
    if( results == nullptr )
        return s.str();

    int qnum = 0;   // номер запроса в батче (как в queryprint)
    for( const auto &part : *results )
    {
        if( part.value( "type", 0 ) == 0 )
        {
            // Ошибка остаётся на месте сбоя: печатаем и прекращаем батч.
            AppendResultPartText( s, part, qnum );
            break;
        }
        ++qnum;
        AppendResultPartText( s, part, qnum );
    }
    return s.str();
}

std::string JsonResult2TextPart( const json &part, int qnum )
{
    std::ostringstream s;
    AppendResultPartText( s, part, qnum );
    return s.str();
}
// -R/--redirect и поток сообщений теперь в nbase-runtime.cpp (общие с сервером).

// -e/--echo: SQL-пакет в поток сообщений перед выполнением.
// Не std::cout: при -o он перенаправлен в файл результата, и эхо испортило
// бы JSON-документ. Завершающий перевод строки - чтобы результат не
// приклеивался к последней строке запроса.
void EchoSQL( const std::string &sql )
{
    if( !g_echoCommands || sql.empty() )
        return;
    std::ostream &os = ErrStream();
    os << sql;
    if( sql.back() != '\n' )
        os << '\n';
    os.flush();
}

// Печать одного чанка. Ведущие пустые строки/пробелы обрезаем: чанк начинается
// там, где закончился предыдущий оператор, и без обрезки эхо уезжает вправо.
// Внутри чанка текст дословный (как в скрипте), включая комментарии.
static void EchoSqlChunkText( const std::string &text )
{
    const size_t b = text.find_first_not_of( " \t\r\n" );
    if( b == std::string::npos )
        return;
    std::ostream &os = ErrStream();
    os.write( text.data() + b, (std::streamsize)( text.size() - b ) );
    if( text.back() != '\n' )
        os << '\n';
    os.flush();
}

// Номер строки из сообщения сервера: "... at (row: 12 col: 3)". 0 - нет.
// Нужен, чтобы привязать ошибку разбора пакета к оператору: сервер отвергает
// пакет целиком и сообщает только позицию.
static int ParseErrorRow( const std::string &msg )
{
    const std::string key = "row:";
    size_t p = msg.find( key );
    if( p == std::string::npos )
        return 0;
    p += key.size();
    while( p < msg.size() && ( msg[p] == ' ' || msg[p] == '\t' ) )
        ++p;
    int  value = 0;
    bool digits = false;
    while( p < msg.size() && msg[p] >= '0' && msg[p] <= '9' )
    {
        value = value * 10 + ( msg[p] - '0' );
        ++p;
        digits = true;
    }
    return digits ? value : 0;
}

static std::size_t CountNewlines( const std::string &s )
{
    std::size_t n = 0;
    for( char c : s )
        if( c == '\n' )
            ++n;
    return n;
}

// -e: каждый оператор отдельным блоком (комментарии - вместе со своим
// оператором, хвостовые - отдельным чанком без оператора).
void EchoSqlChunks( const std::vector<nbsql::SqlChunk> &chunks )
{
    if( !g_echoCommands )
        return;
    for( const nbsql::SqlChunk &c : chunks )
        EchoSqlChunkText( c.text );
}

// Разбор ненадёжен (unterminated string/comment, unbalanced BEGIN/END) -
// печатаем пакет целиком, как до появления -e. Эхо не должно мешать работе:
// лучше показать лишнее, чем не показать ничего.
void EchoSqlChunksOrWhole( const std::string &sql, bool splitOk,
                           const std::vector<nbsql::SqlChunk> &chunks )
{
    if( !g_echoCommands )
        return;
    if( splitOk )
        EchoSqlChunks( chunks );
    else
        EchoSQL( sql );
}

bool PrintTextResultsWithEcho( const json &out, const std::vector<nbsql::SqlChunk> &chunks )
{
    // ВСЕ проверки - до первой печати: при false вызывающий откатывается на
    // "пакет целиком + JsonResult2Text", и допечатывать половину нельзя.
    if( !out.is_object() || !out.contains( "results" ) || !out["results"].is_array() )
        return false;

    const json &results = out["results"];
    const std::size_t stmts = nbsql::StatementCount( chunks );

    // Результатов больше, чем операторов: один оператор дал несколько наборов
    // (например, хранимая процедура) - попарное соответствие неверно.
    if( results.size() > stmts )
        return false;
    // ОДИН результат на НЕСКОЛЬКО операторов: сервер разбирает пакет целиком,
    // поэтому синтаксическая ошибка в любом месте отвергает весь пакет и
    // приходит ОДНИМ результатом. Привязать его к оператору можно только по
    // позиции из сообщения ("(row: N col: M)"): строку N относим к чанку,
    // который её содержит, и печатаем ошибку сразу после него - иначе эхо
    // выглядело бы так, будто упал первый оператор. Если позиции в сообщении
    // нет (например, пакет упал на первом операторе), откат: пакет целиком,
    // затем документ.
    if( stmts > 1 && results.size() == 1 )
    {
        const json &only = results[0];
        if( only.is_object() && only.value( "type", 0 ) == 0 &&
            only.contains( "msg" ) && only["msg"].is_string() )
        {
            const std::string msg = only["msg"].get<std::string>();
            const int row = ParseErrorRow( msg );
            if( row > 0 )
            {
                ErrStream() << "(the batch failed as a whole: a syntax error rejects the whole "
                               "batch; the error is shown after the offending statement)\n";
                std::size_t line = 1;      // строка, с которой начинается текущий чанк
                bool printed = false;
                for( const nbsql::SqlChunk &c : chunks )
                {
                    EchoSqlChunkText( c.text );
                    const std::size_t lastLine = line + CountNewlines( c.text );
                    if( !printed && (std::size_t)row >= line && (std::size_t)row <= lastLine )
                    {
                        std::cout << "ERROR: " << only.value( "err", 0 ) << ": " << msg << std::endl;
                        printed = true;
                    }
                    line = lastLine;   // следующий чанк начинается на этой же строке
                }
                if( !printed )
                    std::cout << "ERROR: " << only.value( "err", 0 ) << ": " << msg << std::endl;
                return true;
            }
        }
        return false;
    }
    // Нечего показывать попарно (пакет не выполнился вовсе) - пусть вызывающий
    // напечатает эхо и документ обычным путём.
    if( results.empty() && stmts > 0 )
        return false;
    for( const auto &part : results )
        if( !part.is_object() )
            return false;

    std::size_t r = 0;
    std::size_t next = 0;   // чанк, на котором остановились (для пометки ниже)
    for( ; next < chunks.size(); ++next )
    {
        const nbsql::SqlChunk &c = chunks[next];
        if( !c.hasStatement )
            continue;
        if( r >= results.size() )
            break;              // дальше пакет не выполнялся (ошибка выше)
        EchoSqlChunkText( c.text );
        std::cout << JsonResult2TextPart( results[r], (int)r + 1 );
        ++r;
    }

    if( r < stmts )
    {
        // Пакет прерван: сервер остаток не выполнял, но в скрипте операторы
        // ещё есть. Показываем их с пометкой - по определению -e видно ВСЕ
        // команды скрипта, и без пометки непонятно, почему их нет в эхе.
        // Выполнить остаток нельзя: батч прерван, а повторная отправка пошла
        // бы в новое соединение и потеряла транзакцию/временные таблицы.
        const bool stoppedByError = !results.empty() &&
                                    results.back().value( "type", 0 ) == 0;
        ErrStream() << ( stoppedByError
                             ? "(not executed: the batch was stopped by the error above)\n"
                             : "(not executed: no result was returned for the statements below)\n" );
        for( std::size_t k = next; k < chunks.size(); ++k )
            if( chunks[k].hasStatement )
                EchoSqlChunkText( chunks[k].text );
    }
    else
    {
        // Хвостовые комментарии печатаем, только если пакет выполнен до
        // конца: иначе они относились бы к невыполненным операторам.
        for( const nbsql::SqlChunk &c : chunks )
            if( !c.hasStatement )
                EchoSqlChunkText( c.text );
    }

    return true;
}

// HasJsonError() теперь в nbase-command.cpp (общая с сервером).

// Сообщения об ошибках из документа результата - для потока сообщений.
// Сам документ при этом всё равно уходит в вывод целиком (в -o файл или
// stdout, см. nbase.h). Печатается ОДНА первая ошибка: верхний "err" (сбой
// клиента) либо элемент results с type=0 (место сбоя в батче).
// Вызывается только когда сообщение не потеряется: -R 1 или задан -o;
// при -R 0 без -o ошибка уже видна в документе, дублировать не нужно.
void PrintJsonErrorMessages( const json &j )
{
    if( !j.is_object() )
        return;
    std::ostream &os = ErrStream();

    if( j.contains( "err" ) && j.value( "err", 0 ) != 0 )
    {
        os << "ERROR: " << j.value( "err", 0 ) << ": " << j.value( "msg", "" ) << std::endl;
        return;
    }
    if( j.contains( "results" ) && j["results"].is_array() )
    {
        int qnum = 0;
        for( const auto &part : j["results"] )
        {
            if( !part.is_object() )
                continue;
            if( part.value( "type", 0 ) == 0 )
            {
                os << "ERROR (Query " << ( qnum > 0 ? qnum : 1 ) << "): "
                   << part.value( "err", 0 ) << ": " << part.value( "msg", "" ) << std::endl;
                return;
            }
            ++qnum;
        }
    }
}

// ── -v: подстановка переменных в текст запроса ──
std::string SubstituteVariables( const std::string &query,
                                 const std::map<std::string, std::string, std::less<>> &vars )
{
    std::string out;
    out.reserve( query.size() );

    for( size_t i = 0; i < query.size(); i++ )
    {
        char c = query[i];
        if( c != '$' )
        {
            out += c;
            continue;
        }

        // "$$" -> литеральный '$'
        if( i + 1 < query.size() && query[i + 1] == '$' )
        {
            out += '$';
            i++;
            continue;
        }

        // "$(имя)" - имя до закрывающей скобки (может содержать пробелы)
        if( i + 1 < query.size() && query[i + 1] == '(' )
        {
            size_t close = query.find( ')', i + 2 );
            if( close == std::string::npos )
                NBERROR( "unterminated variable reference: missing ')' after '$('" );
            std::string name = query.substr( i + 2, close - i - 2 );
            auto it = vars.find( name );
            if( it == vars.end() )
                NBERROR( ( "unknown variable: " + name ).c_str() );
            out += it->second;
            i = close;
            continue;
        }

        // "$имя" - имя начинается с буквы или '_' (цифра НЕ начинает имя:
        // "$1" и "$100" остаются как есть - они не переменные)
        if( i + 1 < query.size() &&
            ( std::isalpha( (unsigned char)query[i + 1] ) || query[i + 1] == '_' ) )
        {
            size_t j = i + 1;
            while( j < query.size() &&
                   ( std::isalnum( (unsigned char)query[j] ) || query[j] == '_' ) )
                j++;
            std::string name = query.substr( i + 1, j - i - 1 );
            auto it = vars.find( name );
            if( it == vars.end() )
                NBERROR( ( "unknown variable: " + name ).c_str() );
            out += it->second;
            i = j - 1;
            continue;
        }

        // '$' не начинает переменную - оставляем как есть
        out += c;
    }
    return out;
}
// ── Клиентские помощники JSON (свои, без общего слоя с сервером) ─────────
bool HasJsonError( const json &j )
{
    if( !j.is_object() )
        return false;
    if( j.contains( "err" ) && j.value( "err", 0 ) != 0 )
        return true;
    if( j.contains( "results" ) && j["results"].is_array() )
        for( const auto &r : j["results"] )
            if( r.is_object() && r.contains( "err" ) && r.value( "err", 0 ) != 0 )
                return true;
    return false;
}

std::string Json2String( const nlohmann::json &root )
{
    return root.dump( 2 );
}