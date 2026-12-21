// Клиентский конфиг CLI: nbcliconfig.ini и адрес nbase3-сервера.
#include "nbase.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string trimCopy( const std::string &s )
{
    size_t b = s.find_first_not_of( " \t\r\n" );
    if( b == std::string::npos ) return std::string();
    size_t e = s.find_last_not_of( " \t\r\n" );
    return s.substr( b, e - b + 1 );
}

std::string lowerCopy( std::string s )
{
    for( char &c : s )
        c = (char)std::tolower( (unsigned char)c );
    return s;
}

struct ServerAddress
{
    std::string scheme = "http";
    std::string host = "127.0.0.1";
    int port = 8008;
    bool useSsl = false;
    std::string url = "http://127.0.0.1:8008";
};

ServerAddress g_server;

bool parsePort( const std::string &text, int &port, std::string &error )
{
    if( text.empty() )
    {
        error = "port is empty";
        return false;
    }
    int value = 0;
    for( char c : text )
    {
        if( c < '0' || c > '9' )
        {
            error = "port must be a number: '" + text + "'";
            return false;
        }
        value = value * 10 + ( c - '0' );
        if( value > 65535 )
        {
            error = "port out of range: '" + text + "'";
            return false;
        }
    }
    if( value < 1 )
    {
        error = "port out of range: '" + text + "'";
        return false;
    }
    port = value;
    return true;
}

bool parseServerAddress( const std::string &raw, ServerAddress &out, std::string &error )
{
    std::string s = trimCopy( raw );
    if( s.empty() )
    {
        error = "address is empty";
        return false;
    }

    std::string scheme = "http";
    size_t schemePos = s.find( "://" );
    if( schemePos != std::string::npos )
    {
        std::string sc = lowerCopy( s.substr( 0, schemePos ) );
        if( sc != "http" && sc != "https" )
        {
            error = "unsupported scheme '" + sc + "' (expected http or https)";
            return false;
        }
        scheme = sc;
        s = s.substr( schemePos + 3 );
    }

    while( !s.empty() && s.back() == '/' )
        s.pop_back();
    if( s.empty() )
    {
        error = "host is empty";
        return false;
    }
    if( s.find( '/' ) != std::string::npos )
    {
        error = "address must be host[:port] (no path)";
        return false;
    }

    std::string host;
    int port = 8008;
    if( s[0] == '[' )
    {
        size_t close = s.find( ']' );
        if( close == std::string::npos )
        {
            error = "unclosed '[' in IPv6 address";
            return false;
        }
        host = s.substr( 1, close - 1 );
        std::string rest = s.substr( close + 1 );
        if( !rest.empty() )
        {
            if( rest[0] != ':' )
            {
                error = "unexpected text after ']' in address";
                return false;
            }
            if( !parsePort( rest.substr( 1 ), port, error ) )
                return false;
        }
    }
    else
    {
        size_t colon = s.rfind( ':' );
        if( colon != std::string::npos )
        {
            host = s.substr( 0, colon );
            if( !parsePort( s.substr( colon + 1 ), port, error ) )
                return false;
        }
        else
        {
            host = s;
        }
    }

    host = trimCopy( host );
    if( host.empty() )
    {
        error = "host is empty";
        return false;
    }
    for( char c : host )
    {
        if( std::isspace( (unsigned char)c ) )
        {
            error = "host contains whitespace";
            return false;
        }
    }

    out.scheme = scheme;
    out.host = host;
    out.port = port;
    out.useSsl = ( scheme == "https" );
    std::string urlHost = host;
    if( host.find( ':' ) != std::string::npos )
        urlHost = "[" + host + "]";
    out.url = scheme + "://" + urlHost + ":" + std::to_string( port );
    return true;
}

} // namespace

std::map<std::string, std::string, std::less<>> ReadCliConfig()
{
    std::map<std::string, std::string, std::less<>> cfg;
    fs::path cfgpath = binpath / "nbcliconfig.ini";
    if( !fs::exists( cfgpath ) )
        return cfg;

    // Читаем как бинарный поток и разбираем как UTF-8 (кириллица в путях).
    std::ifstream f( cfgpath, std::ios::binary );
    if( !f )
        return cfg;

    std::stringstream sbuf;
    sbuf << f.rdbuf();
    std::string data = sbuf.str();
    // Отсекаем UTF-8 BOM
    if( data.size() >= 3 &&
        (unsigned char)data[0] == 0xEF && (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF )
        data.erase( 0, 3 );

    std::string line;
    std::istringstream is( data );
    while( std::getline( is, line ) )
    {
        if( !line.empty() && line.back() == '\r' ) line.pop_back();
        std::string s = trimCopy( line );
        if( s.empty() ) continue;
        if( s[0] == ';' || s[0] == '#' ) continue;   // комментарий

        size_t eq = s.find( '=' );
        if( eq == std::string::npos ) continue;      // не key=value -> игнорируем

        std::string key = lowerCopy( trimCopy( s.substr( 0, eq ) ) );
        std::string val = trimCopy( s.substr( eq + 1 ) );
        if( !key.empty() )
            cfg[key] = val;
    }
    return cfg;
}

bool ExtractServerOption( std::vector<std::string> &args,
                          std::string &serverValue, std::string &error )
{
    for( size_t i = 1; i < args.size(); )
    {
        if( args[i] == "--" )
            break;   // дальше - литеральные аргументы
        if( args[i] == "--server" )
        {
            if( i + 1 >= args.size() || args[i + 1].empty() ||
                ( args[i + 1].size() >= 1 && args[i + 1][0] == '-' ) )
            {
                error = "Parameter --server error: expected a server address "
                        "(e.g. http://127.0.0.1:8008)";
                return false;
            }
            serverValue = args[i + 1];
            args.erase( args.begin() + (std::ptrdiff_t)i,
                        args.begin() + (std::ptrdiff_t)i + 2 );
            continue;
        }
        if( args[i].rfind( "--server=", 0 ) == 0 )
        {
            std::string val = args[i].substr( 9 );
            if( val.empty() )
            {
                error = "Parameter --server error: expected a server address "
                        "(e.g. http://127.0.0.1:8008)";
                return false;
            }
            serverValue = val;
            args.erase( args.begin() + (std::ptrdiff_t)i );
            continue;
        }
        ++i;
    }
    return true;
}

bool InitServerConfig( const std::string &serverOverride, std::string &error )
{
    std::string raw;
    std::string source;
    if( !serverOverride.empty() )
    {
        raw = serverOverride;
        source = "--server";
    }
    else
    {
        auto cfg = ReadCliConfig();
        auto it = cfg.find( "server" );
        if( it != cfg.end() && !it->second.empty() )
        {
            raw = it->second;
            source = "nbcliconfig.ini (server)";
        }
        else
        {
            raw = "http://127.0.0.1:8008";
            source = "default";
        }
    }

    ServerAddress parsed;
    std::string parseError;
    if( !parseServerAddress( raw, parsed, parseError ) )
    {
        error = "Invalid server address from " + source + ": " + parseError;
        return false;
    }
    g_server = parsed;
    return true;
}

const std::string &ServerUrl()
{
    return g_server.url;
}

const std::string &ServerHost()
{
    return g_server.host;
}

int ServerPort()
{
    return g_server.port;
}

bool ServerUseSsl()
{
    return g_server.useSsl;
}
