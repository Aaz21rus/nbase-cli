#pragma once
// Клиентская копия протокольных определений CLI.
// Сервер имеет свою такую же копию (nbase3_2/include/nbase_protocol.h):
// проекты независимы и не подключают файлы друг друга. Номера cmd и имена
// JSON-полей должны совпадать — это контракт HTTP, а не общий заголовок.

#include <cstddef>
#include <filesystem>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "json.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

#ifndef NORETURN
#  ifdef __linux__
#    define NORETURN
#  else
#    define NORETURN __declspec( noreturn )
#  endif
#endif

#define NBERROR( err ) throw std::runtime_error( (const char *)err )

struct MyException : public std::exception
{
    std::string s;
    MyException( std::string ss ) : s( ss ) {}
    ~MyException() throw () {}
    const char *what() const throw() { return s.c_str(); }
};

enum NBASECOMMAND
{
    NBCOMMAND_NONE         = 0,
    NBCOMMAND_VERSION      = 2,
    NBCOMMAND_INTERACTIVE  = 4,

    DBCOMMAND_OPEN = 32,
    DBCOMMAND_CREATE = 34,
    DBCOMMAND_STOP,
    DBCOMMAND_BACKUP,
    DBCOMMAND_RESTORE,
    DBCOMMAND_DELETE,

    DBCOMMAND_GETDBSCHEMA = 64,
    DBCOMMAND_GETDBLIST,
    DBCOMMAND_GETCONNECT,
    DBCOMMAND_CLOSECONNECTION,

    DBCOMMAND_SQL = 96,
    DBCOMMAND_SQL_RES,
    DBCOMMAND_SQL_STOP_QUERY,
};

struct NBaseCLICommand
{
    NBASECOMMAND cmd = NBCOMMAND_NONE;
    std::u8string dbname;

    fs::path dbpath, fullpath, backuppath;
    int port = 0;
    bool stop = false;
    std::string query;
    int outputFormat = 2;
    bool readableOutput = false;
    fs::path outputPath;
    std::map<std::string, std::string, std::less<>> variables;

    void ParseArgs( int argc, char **argv, NBASECOMMAND preselected = NBCOMMAND_NONE );
    NORETURN void CLIErrorExit( const char *error = nullptr ) const;
    NORETURN void CLIError( const char *error ) const;
    void FromJSON( const json &json );
    void ToJSON( json &json ) const;
    void fullpathToJSON( json &json ) const;
    void dbnameToJSON( json &json ) const;
    void backuppathToJSON( json &json ) const;
    void portToJSON( json &json ) const;
};

bool HasJsonError( const json &j );
