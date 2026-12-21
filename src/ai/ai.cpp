// Верхний уровень: собрать всё вместе.
//
// AskAi - единственная функция, которую вызывает остальной код (оболочка,
// будущие команды). Внутри: конфиг -> запрос -> транспорт -> разбор.

#include "nbase.h"
#include "ai.h"

#include <chrono>

namespace {

// Системная инструкция. Держим короткой: задача узкая - помочь с SQL
// для NitrosBase. Никаких «ты полезный ассистент» на пол-экрана.
const char *kSystemPrompt =
    "You help write SQL for NitrosBase (MSSQL-like dialect). "
    "Answer with SQL only, no explanations, no markdown fences. "
    "If the request is unclear, ask one short question instead.";

} // namespace

AiResult AskAi( const std::string &question, const std::string &context )
{
    AiResult out;
    const auto start = std::chrono::steady_clock::now();

    AiConfig cfg;
    std::string reason;
    if( !LoadAiConfig( cfg, reason ) )
    {
        out.error = reason;
        return out;
    }

    // Контекст (схема БД, содержимое буфера) идёт отдельным сообщением:
    // так модель отличает данные от вопроса.
    std::vector<AiMessage> messages;
    messages.push_back( { AiRole::System, kSystemPrompt } );

    if( !context.empty() )
        messages.push_back( { AiRole::System, "Context:\n" + context } );

    messages.push_back( { AiRole::User, question } );

    const std::string body = AiBuildRequestBody( cfg, messages );

    AiTransportResult tr = AiPostJson( cfg, body );
    if( !tr.ok )
    {
        out.error     = tr.error;
        out.elapsedMs = tr.elapsedMs;
        return out;
    }

    AiResult parsed = AiParseResponse( tr.body, tr.httpStatus );
    parsed.elapsedMs = tr.elapsedMs > 0 ? tr.elapsedMs
        : (long)std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - start ).count();
    return parsed;
}
