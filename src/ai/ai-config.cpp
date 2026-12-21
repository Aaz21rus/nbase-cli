// Настройки ИИ: всё читается из одного файла - nbcliconfig.local.ini.
//
// Почему отдельный файл, а не общий nbcliconfig.ini: там настройки клиента
// (editor и прочее), которые не имеют отношения к подключению. Ключ API
// и адрес провайдера живут вместе и только здесь - тогда их нельзя
// растащить по разным файлам и перенаправить запрос, не тронув ключ.
// Переменные окружения не используются: одно место, один способ.
//
// Формат INI плоский: секции [name] превращаются в префикс ключа, то есть
// "ai.model" ищется как "ai.model" в карте. Секция необязательна: getAi()
// принимает и "ai.model", и просто "model".

#include "nbase.h"
#include "ai.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

// Каталог с exe: рядом лежат nbcliconfig.local.ini (ИИ) и
// nbcliconfig.ini (настройки клиента, вроде editor).
// Объявлен в nbase.h, но включать его сюда нельзя: nbase.h тянет drogon
// и winsock v1, что конфликтует с httplib (winsock v2) в этом же модуле.
extern fs::path binpath;

namespace {

using ConfigMap = std::map<std::string, std::string, std::less<>>;

// trim/to_lower в проекте живут в анонимном namespace interactive.cpp,
// то есть снаружи недоступны. Держим здесь свои: файл маленький, дубль
// в 8 строк дешевле, чем выносить общие утилиты строк в отдельный модуль.
std::string trimCopy( const std::string &s )
{
    size_t b = s.find_first_not_of( " \t\r\n" );
    if( b == std::string::npos ) return std::string();
    size_t e = s.find_last_not_of( " \t\r\n" );
    return s.substr( b, e - b + 1 );
}

std::string lowerCopy( const std::string &s )
{
    std::string r = s;
    for( char &c : r ) c = (char)::tolower( (unsigned char)c );
    return r;
}

// Разбор одного INI-файла. Поддерживаются секции [name]:
// ключ внутри секции получает префикс "name.". Строки без '=' вне секций
// игнорируются, комментарии - ';' и '#'.
void readIniFile( const fs::path &path, ConfigMap &cfg )
{
    if( !fs::exists( path ) )
        return;

    std::ifstream f( path, std::ios::binary );
    if( !f )
        return;

    std::stringstream sbuf;
    sbuf << f.rdbuf();
    std::string data = sbuf.str();

    // UTF-8 BOM
    if( data.size() >= 3 &&
        (unsigned char)data[0] == 0xEF &&
        (unsigned char)data[1] == 0xBB &&
        (unsigned char)data[2] == 0xBF )
        data.erase( 0, 3 );

    std::string section;
    std::string line;
    std::istringstream is( data );
    while( std::getline( is, line ) )
    {
        if( !line.empty() && line.back() == '\r' )
            line.pop_back();

        std::string s = trimCopy( line );
        if( s.empty() ) continue;
        if( s[0] == ';' || s[0] == '#' ) continue;

        // [section]
        if( s.front() == '[' && s.back() == ']' )
        {
            section = lowerCopy( trimCopy( s.substr( 1, s.size() - 2 ) ) );
            continue;
        }

        size_t eq = s.find( '=' );
        if( eq == std::string::npos ) continue;

        std::string key = lowerCopy( trimCopy( s.substr( 0, eq ) ) );
        std::string val = trimCopy( s.substr( eq + 1 ) );
        if( key.empty() ) continue;

        if( !section.empty() )
            key = section + "." + key;

        cfg[key] = val;
    }
}

// Значение с двумя именами: сначала "ai.<name>" из секции [ai], затем просто
// "<name>" в корне. Второе нужно потому, что рабочий файл часто пишут без
// секции одним ключом apikey - это уже настроенная машина, ломать её незачем.
std::string getAi( const ConfigMap &cfg, const std::string &name,
                   const std::string &def = std::string() )
{
    auto it = cfg.find( "ai." + name );
    if( it != cfg.end() && !it->second.empty() ) return it->second;

    auto root = cfg.find( name );
    if( root != cfg.end() && !root->second.empty() ) return root->second;

    return def;
}

bool parseBool( const std::string &s )
{
    return s == "true" || s == "1" || s == "yes" || s == "on";
}

// Целое с зажимом в [lo, hi]. Мусор в значении - не ошибка загрузки:
// берём умолчание (файл правят руками, одна опечатка не должна
// блокировать работу всей оболочки).
int parseInt( const std::string &s, int def, int lo, int hi )
{
    if( s.empty() ) return def;

    int v = def;
    try { v = std::stoi( s ); }
    catch( ... ) { return def; }

    if( v < lo ) v = lo;
    if( v > hi ) v = hi;
    return v;
}

// Дробное. Пустая строка и мусор -> def (для temperature это -1 = "не задано").
double parseDouble( const std::string &s, double def )
{
    if( s.empty() ) return def;

    try { return std::stod( s ); }
    catch( ... ) { return def; }
}

} // namespace

bool LoadAiConfig( AiConfig &cfg, std::string &reason )
{
    reason.clear();

    // Единственный источник настроек ИИ. Общий nbcliconfig.ini здесь
    // намеренно не читается: там настройки клиента (editor и прочее),
    // и смешивать их с параметрами подключения - значит дать ключу
    // уехать вместе с чужим файлом.
    ConfigMap map;
    readIniFile( binpath / "nbcliconfig.local.ini", map );

    // Адрес и модель обязательны и умолчаний НЕ имеют. Причина: с умолчанием
    // getAi() вернул бы непустую строку даже при опечатке в имени ключа,
    // и проверки ниже стали бы мёртвым кодом - оболочка молча уехала бы
    // на api.deepseek.com вместо указанного шлюза. Пусть лучше откажет.
    cfg.model   = getAi( map, "model" );
    cfg.baseurl = getAi( map, "baseurl" );
    cfg.apikey  = getAi( map, "apikey" );

    // provider читается без умолчания и пока ни на что не влияет:
    // путь, заголовки и разбор ответа жёстко OpenAI-совместимые.
    // Заполняем, чтобы поле не оставалось пустым мусором при отладке.
    cfg.provider = getAi( map, "provider" );

    cfg.senddata = parseBool( getAi( map, "senddata", "false" ) );

    // Таймауты. Потолки не косметика: с timeout = 3600 оболочка повиснет
    // на недоступном провайдере на час.
    cfg.timeout        = parseInt( getAi( map, "timeout" ), 30, 1, 300 );
    cfg.connectTimeout = parseInt( getAi( map, "connecttimeout" ), 10, 1, 60 );

    // ── Параметры подключения ───────────────────────────────────────────
    cfg.chatpath = getAi( map, "chatpath", "/chat/completions" );
    if( cfg.chatpath.empty() || cfg.chatpath[0] != '/' )
        cfg.chatpath = "/" + cfg.chatpath;

    cfg.followRedirects = parseBool( getAi( map, "followredirects", "true" ) );
    cfg.keepalive       = parseBool( getAi( map, "keepalive", "false" ) );

    // authtype проверяем строго: неизвестное значение - это скорее опечатка,
    // чем осознанный выбор, а угадывать способ авторизации небезопасно.
    cfg.authtype = getAi( map, "authtype", "bearer" );
    if( cfg.authtype != "bearer" && cfg.authtype != "api-key" &&
        cfg.authtype != "none" )
    {
        reason = "AI authtype is unknown: '" + cfg.authtype +
                 "' (expected bearer, api-key or none) in nbcliconfig.local.ini";
        return false;
    }

    // ── Параметры запроса ───────────────────────────────────────────────
    // 0 и отрицательное - это "не задано", а не "ноль токенов" и "ноль градусов":
    // temperature = 0 валиден и означает детерминированный ответ.
    cfg.maxTokens   = parseInt( getAi( map, "maxtokens" ), 0, 0, 1000000 );
    cfg.temperature = parseDouble( getAi( map, "temperature" ), -1.0 );
    if( cfg.temperature < 0.0 || cfg.temperature > 2.0 )
        cfg.temperature = -1.0;

    if( cfg.apikey.empty() )
    {
        reason = "AI key not found: add apikey = ... to " +
                 ( binpath / "nbcliconfig.local.ini" ).string();
        return false;
    }
    if( cfg.model.empty() )
    {
        reason = "AI model is not set (model = ... in nbcliconfig.local.ini)";
        return false;
    }
    if( cfg.baseurl.empty() )
    {
        reason = "AI base url is not set (baseurl = ... in nbcliconfig.local.ini)";
        return false;
    }
    return true;
}
