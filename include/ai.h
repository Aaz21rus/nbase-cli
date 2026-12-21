#pragma once
// Работа с ИИ из интерактивной оболочки (и не только).
//
// Разделение по ответственности:
//   ai-config.cpp    - откуда взять настройки (nbcliconfig.ini + secret.ini)
//   ai-protocol.cpp  - как выглядит JSON запроса и ответа (DeepSeek/OpenAI)
//   ai-transport.cpp - как доставить байты (HTTPS через cpp-httplib)
//
// protocol НЕ знает про сеть, transport НЕ знает про формат сообщений.
// Это позволяет менять провайдера, не трогая транспорт, и наоборот.

#include <string>
#include <vector>

// ── Конфигурация ────────────────────────────────────────────────────────
// Все параметры подключения к провайдеру живут в <binpath>/nbcliconfig.local.ini
// (личный файл, в git не едет). Переменные окружения не используются:
// одно место, один способ. Общий nbcliconfig.ini к ИИ отношения не имеет.
struct AiConfig
{
    std::string provider;   // "deepseek" (пока единственный)
    std::string model;      // "deepseek-flash" | "deepseek-v4-pro"
    std::string baseurl;    // "https://api.deepseek.com"
    std::string apikey;     // из nbcliconfig.local.ini
    bool        senddata = false;   // отправлять ли наружу имена таблиц/полей
    int         timeout  = 30;      // секунды на запрос, не больше 300

    // ── Параметры подключения ───────────────────────────────────────────
    // Всё, что раньше было литералами в ai-transport.cpp.
    std::string chatpath        = "/chat/completions";  // путь POST
    std::string authtype        = "bearer";             // bearer | api-key | none
    int         connectTimeout  = 10;   // секунды на TCP+TLS, не больше 60
    bool        followRedirects = true;
    bool        keepalive       = false;  // переиспользовать соединение

    // ── Параметры запроса ───────────────────────────────────────────────
    // "не передавать" нужен отдельным значением: иначе пришлось бы гадать,
    // 0 означает "ноль токенов" или "ключ не задан".
    int    maxTokens   = 0;     // 0 = ключ в тело не попадает
    double temperature = -1.0;  // < 0 = ключ в тело не попадает

    // Готово ли к использованию: есть ключ, модель и адрес.
    bool isValid() const
    {
        return !apikey.empty() && !model.empty() && !baseurl.empty();
    }
};

// Загрузить настройки. Отсутствующий файл - не ошибка (вернутся умолчания).
// Возвращает false, если конфиг невалиден; reason получает пояснение.
bool LoadAiConfig( AiConfig &cfg, std::string &reason );

// ── Сообщения ───────────────────────────────────────────────────────────
enum class AiRole { System, User, Assistant };

struct AiMessage
{
    // Поле объявлено первым: так порядок в агрегатном инициализаторе
    // { AiRole::System, "..." } совпадает с чтением в ai.cpp/ai-protocol.cpp.
    // Умолчание User, а не System: пропущенный в инициализаторе член агрегата
    // иначе получил бы значение 0, то есть молча стал бы системной инструкцией.
    AiRole      role = AiRole::User;
    std::string content;
};

// ── Результат запроса ───────────────────────────────────────────────────
struct AiResult
{
    bool        ok = false;
    std::string content;    // текст ответа модели (при ok == true)
    std::string error;      // человекочитаемая причина (при ok == false)
    int         httpStatus = 0;   // HTTP-код, 0 если запрос не дошёл
    long        elapsedMs  = 0;   // сколько заняло
};

// ── Слой протокола (без сети) ───────────────────────────────────────────
// Собрать тело POST /chat/completions. stream всегда false.
std::string AiBuildRequestBody( const AiConfig &cfg,
                                const std::vector<AiMessage> &messages );

// Разобрать ответ. HTTP-код передаётся отдельно: тело может быть пустым
// или не-JSON (например, HTML от CDN при 502).
AiResult AiParseResponse( const std::string &rawBody, int httpStatus );

// ── Слой транспорта ─────────────────────────────────────────────────────
// Отправить тело на POST <baseurl>/chat/completions.
// Возвращает сырое тело ответа и HTTP-код; сетевые сбои - через ok == false.
struct AiTransportResult
{
    bool        ok = false;
    int         httpStatus = 0;
    std::string body;
    std::string error;      // заполняется при ok == false
    long        elapsedMs = 0;
};

AiTransportResult AiPostJson( const AiConfig &cfg, const std::string &jsonBody );

// ── Верхний уровень ─────────────────────────────────────────────────────
// Загрузить конфиг, собрать запрос, отправить, разобрать ответ.
// Единственная функция, которую должен вызывать остальной код.
AiResult AskAi( const std::string &question,
                const std::string &context = std::string() );
