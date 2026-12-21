// Слой протокола: JSON запроса и ответа DeepSeek (формат OpenAI).
//
// Этот файл НЕ знает про сеть: на вход строка тела, на выход структура.
// Можно тестировать без интернета и сменить провайдера, не трогая транспорт.

#include "nbase.h"
#include "ai.h"

//#include <nlohmann/json.hpp>
#include "json.hpp"

using json = nlohmann::json;

namespace {

const char *roleName( AiRole r )
{
    switch( r )
    {
        case AiRole::System:    return "system";
        case AiRole::Assistant: return "assistant";
        default:                return "user";
    }
}

// Объяснение по HTTP-коду из документации DeepSeek.
// Применяется, когда в теле нет внятного message.
const char *httpHint( int status )
{
    switch( status )
    {
        case 400: return "invalid request format";
        case 401: return "authentication failed: check apikey in nbcliconfig.local.ini";
        case 402: return "insufficient balance on the DeepSeek account";
        case 422: return "invalid request parameters";
        case 429: return "rate limit reached, retry later";
        case 500: return "server error on the provider side";
        case 503: return "provider is overloaded, retry later";
        default:  break;
    }
    return nullptr;
}

} // namespace

std::string AiBuildRequestBody( const AiConfig &cfg,
                                const std::vector<AiMessage> &messages )
{
    json body;
    body["model"]  = cfg.model;
    body["stream"] = false;

    // Необязательные параметры отправляем только если их задали. Иначе
    // провайдер применит свои умолчания - и это лучше, чем наш "0".
    // temperature < 0 означает "не задано", потому что 0 - валидное
    // значение (детерминированный ответ).
    if( cfg.maxTokens > 0 )
        body["max_tokens"] = cfg.maxTokens;

    if( cfg.temperature >= 0.0 )
        body["temperature"] = cfg.temperature;

    json arr = json::array();
    for( const AiMessage &m : messages )
        arr.push_back( { { "role", roleName( m.role ) },
                         { "content", m.content } } );
    body["messages"] = std::move( arr );

    // thinking/reasoning_effort намеренно НЕ передаём: для генерации SQL
    // они добавляют токены и задержку, а ответ нужен короткий.
    return body.dump();
}

AiResult AiParseResponse( const std::string &rawBody, int httpStatus )
{
    AiResult r;
    r.httpStatus = httpStatus;
    r.ok         = false;

    // Тело может быть не-JSON: при 502 CDN иногда отдаёт HTML.
    json j;
    try
    {
        j = json::parse( rawBody );
    }
    catch( const std::exception & )
    {
        if( const char *hint = httpHint( httpStatus ) )
            r.error = std::string( hint ) + " (HTTP " + std::to_string( httpStatus ) + ")";
        else if( httpStatus != 200 )
            r.error = "HTTP " + std::to_string( httpStatus ) + ", response is not JSON";
        else
            r.error = "response is not valid JSON";
        return r;
    }

    // Ошибка провайдера: {"error":{"message":"...","type":"..."}}
    if( j.contains( "error" ) && j["error"].is_object() )
    {
        const json &e = j["error"];
        r.error = e.value( "message", std::string() );
        if( r.error.empty() ) r.error = e.value( "type", std::string() );
        if( r.error.empty() && httpStatus != 200 )
            if( const char *hint = httpHint( httpStatus ) ) r.error = hint;
        if( r.error.empty() ) r.error = "provider returned an error";
        return r;
    }

    if( httpStatus != 200 )
    {
        r.error = httpHint( httpStatus )
                    ? std::string( httpHint( httpStatus ) ) + " (HTTP " + std::to_string( httpStatus ) + ")"
                    : "HTTP " + std::to_string( httpStatus );
        return r;
    }

    // Успешный ответ: choices[0].message.content
    if( !j.contains( "choices" ) || !j["choices"].is_array() || j["choices"].empty() )
    {
        r.error = "response has no choices";
        return r;
    }

    const json &first = j["choices"][0];
    if( !first.contains( "message" ) )
    {
        r.error = "response has no message";
        return r;
    }

    std::string content = first["message"].value( "content", std::string() );
    if( content.empty() )
    {
        // Модель вернула только reasoning (бывает при thinking) - это не ответ.
        std::string reasoning = first["message"].value( "reasoning_content", std::string() );
        if( !reasoning.empty() )
            r.error = "model returned reasoning without a final answer";
        else
            r.error = "model returned an empty answer";
        return r;
    }

    r.ok      = true;
    r.content = std::move( content );
    return r;
}
