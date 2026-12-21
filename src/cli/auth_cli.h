#pragma once

#include <string>
#include <vector>

// Команды авторизации. Разбираются в main_cli.cpp: это не DB-команды из
// COMMANDS, у них нет ни порта, ни пути. Таблица - единственный источник: по ней работают IsAuthCommand
// и справка (--help).
struct AuthCommandInfo
{
    const char *name;
    const char *help;
};

inline constexpr AuthCommandInfo AUTH_COMMANDS[] = {
    { "login",  "sign in and save the session token (--user <name>, --password-stdin)" },
    { "logout", "revoke the session and delete the saved token" },
    { "whoami", "show the signed-in user and role" },
    { "setup",  "create the first administrator (only while no users exist; --user <name>, --password-stdin)" },
};

inline bool IsAuthCommand(const std::string& command)
{
    for( const AuthCommandInfo &c : AUTH_COMMANDS )
        if( command == c.name )
            return true;
    return false;
}

// Параметры уже разобраны общим парсером: --user <name> и --password-stdin.
int RunAuthCommand(const std::string& command, const std::string& user, bool password_stdin);

// Интерактивный вход из оболочки (":login"): спрашивает логин и пароль,
// отправляет POST /auth/login и сохраняет токен (сессия - на диск, поэтому
// следующие команды подхватывают её сами). Сервер должен быть уже запущен.
// 0 - успех, 1 - отказ/ошибка. Может бросить исключение при отмене ввода
// (Ctrl-C) или недоступном сервере - оболочка обязана поймать.
int RunLoginPrompt();
