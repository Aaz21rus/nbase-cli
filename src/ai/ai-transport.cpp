// Транспорт ИИ: отправка JSON на внешний HTTPS-хост.
//
// Почему cpp-httplib, а не Drogon HttpClient:
//   Drogon ходит через trantor, а тот использует c-ares. На этой машине
//   c-ares берёт DNS-сервер 127.0.0.1 (локального резолвера нет) и вернуть
//   IP не может - запрос падает с "Bad server address". Системный
//   getaddrinfo при этом работает, и cpp-httplib использует именно его.
//   Проверено: Drogon на IP даёт "Handshake error" (CDN требует SNI),
//   cpp-httplib на тот же адрес - HTTP 200.
//
// Drogon при этом остаётся в проекте для локального HTTP-сервера, где
// DNS не нужен вообще.

#include "nbase.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
// httplib объявляет в своей detail-области функции is_hex/is_numeric,
// которые в MSVC конфликтуют с одноимёнными stdlib-функциями (C4002/C2059).
// Простое решение - спрятать их на время разбора заголовка.
#pragma push_macro( "is_hex" )
#pragma push_macro( "is_numeric" )
#undef is_hex
#undef is_numeric
#include "../third_party/httplib.h"
#pragma pop_macro( "is_numeric" )
#pragma pop_macro( "is_hex" )

#include "ai.h"

#include <chrono>

namespace {

// Догоняем baseurl до формы, которую понимает httplib::Client:
// схема обязательна, завершающий слэш не нужен.
std::string normalizeBaseUrl( const std::string &url )
{
    std::string s = url;
    while( !s.empty() && ( s.back() == '/' || s.back() == ' ' ) )
        s.pop_back();
    if( s.find( "://" ) == std::string::npos )
        s = "https://" + s;
    return s;
}

// Текст ошибки httplib -> человекочитаемая причина.
// Список сверен с enum class Error в third_party/httplib.h (0.62.0):
// значений вроде SSLServerInitialization в этой версии НЕТ.
const char *errorText( httplib::Error e )
{
    switch( e )
    {
        case httplib::Error::Connection:
            return "connection failed (DNS or network)";
        case httplib::Error::ConnectionTimeout:
            return "connection timeout";
        case httplib::Error::Timeout:
            return "read timeout, provider did not answer in time";
        case httplib::Error::ConnectionClosed:
            return "connection closed by the server";
        case httplib::Error::BindIPAddress:   return "cannot bind ip address";
        case httplib::Error::Read:            return "read failed";
        case httplib::Error::Write:           return "write failed";
        case httplib::Error::ExceedRedirectCount: return "too many redirects";
        case httplib::Error::Canceled:        return "request canceled";
        case httplib::Error::SSLServerVerification:
            return "TLS: server certificate verification failed";
        case httplib::Error::SSLServerHostnameVerification:
            return "TLS: certificate does not match the host name";
        case httplib::Error::SSLConnection:   return "TLS: connection failed";
        case httplib::Error::SSLLoadingCerts: return "TLS: cannot load root certificates";
        case httplib::Error::UnsupportedMultipartBoundaryChars:
            return "invalid multipart boundary";
        case httplib::Error::Compression:     return "decompression failed";
        case httplib::Error::ProxyConnection: return "proxy connection failed";
        default: break;
    }
    return "unknown network error";
}

} // namespace

AiTransportResult AiPostJson( const AiConfig &cfg, const std::string &jsonBody )
{
    AiTransportResult out;
    const auto start = std::chrono::steady_clock::now();

    httplib::Client cli( normalizeBaseUrl( cfg.baseurl ).c_str() );

    // Зажимы повторяются здесь, хотя LoadAiConfig уже ограничил значения:
    // AiConfig можно собрать и в обход конфига (тесты, будущие вызовы),
    // а зависание на недоступном провайдере - та самая болезнь, из-за
    // которой потолки вообще появились.
    int secs = cfg.timeout;
    if( secs < 1 )   secs = 30;
    if( secs > 300 ) secs = 300;

    int connSecs = cfg.connectTimeout;
    if( connSecs < 1 )  connSecs = 10;
    if( connSecs > 60 ) connSecs = 60;

    cli.set_connection_timeout( connSecs, 0 );  // TCP + TLS handshake
    cli.set_read_timeout( secs, 0 );            // чтение ответа - по конфигу
    cli.set_write_timeout( secs, 0 );
    cli.set_follow_location( cfg.followRedirects );
    cli.set_keep_alive( cfg.keepalive );

    // Заголовок авторизации зависит от провайдера: DeepSeek/OpenAI ждут
    // Bearer, Azure - api-key. Пустой apikey здесь не проверяем: LoadAiConfig
    // уже отказал бы, а гадать про чужой auth-заголовок хуже, чем отправить
    // запрос без него и получить внятный 401.
    httplib::Headers headers = { { "Accept", "application/json" } };
    if( cfg.authtype == "bearer" )
        headers.emplace( "Authorization", "Bearer " + cfg.apikey );
    else if( cfg.authtype == "api-key" )
        headers.emplace( "api-key", cfg.apikey );
    // "none" - намеренно без заголовка: локальный шлюз без авторизации.

    cli.set_default_headers( headers );

    // chatpath нормализован в LoadAiConfig (ведущий '/'), но подстрахуемся:
    // пустой путь превратил бы POST в запрос к корню.
    const std::string path = cfg.chatpath.empty() ? "/chat/completions"
                                                  : cfg.chatpath;

    auto res = cli.Post( path, jsonBody, "application/json" );

    out.elapsedMs = (long)std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start ).count();

    if( !res )
    {
        out.ok    = false;
        out.error = errorText( res.error() );
        return out;
    }

    out.ok         = true;
    out.httpStatus = res->status;
    out.body       = res->body;
    return out;
}
