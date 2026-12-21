#include "auth_cli.h"

#include "nbase.h"
#include "token_cache.h"

#include <iostream>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <conio.h>
#include <io.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {

std::string ReadLine(const char* prompt)
{
    std::cout << prompt;
    std::cout.flush();
    std::string value;
    std::getline(std::cin, value);
    return value;
}

// stdin - терминал? От этого зависит ввод пароля: _getch()/termios работают
// только с консолью, а при перенаправленном вводе (pipe, файл, автотест)
// цикл _getch() на Windows повис бы на EOF. В этом случае читаем getline.
bool StdinIsTerminal()
{
#ifdef _WIN32
    return _isatty( _fileno( stdin ) ) != 0;
#else
    return isatty( STDIN_FILENO ) != 0;
#endif
}

std::string ReadPassword(const char* prompt)
{
    std::cout << prompt;
    std::cout.flush();

    std::string value;
    if (!StdinIsTerminal())
    {
        // Перенаправленный ввод: маскировать нечего, читаем строку как есть.
        std::getline(std::cin, value);
        return value;
    }
#ifdef _WIN32
    int ch = 0;
    while ((ch = _getch()) != '\r' && ch != '\n')
    {
        if (ch == '\b')
        {
            if (!value.empty())
            {
                value.pop_back();
                std::cout << "\b \b";
            }
        }
        else if (ch == 3)
        {
            std::cout << "\n";
            throw std::runtime_error("cancelled");
        }
        else if (ch >= 32 && ch <= 126)
        {
            value.push_back(static_cast<char>(ch));
            std::cout << '*';
        }
    }
#else
    termios old_settings{};
    bool echo_disabled = false;
    if (tcgetattr(STDIN_FILENO, &old_settings) == 0)
    {
        termios new_settings = old_settings;
        new_settings.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        if (tcsetattr(STDIN_FILENO, TCSANOW, &new_settings) == 0)
            echo_disabled = true;
    }
    std::getline(std::cin, value);
    if (echo_disabled)
        tcsetattr(STDIN_FILENO, TCSANOW, &old_settings);
#endif
    std::cout << "\n";
    return value;
}

bool HasError(const json& response)
{
    return response.value("err", 1) != 0;
}

std::string ErrorText(const json& response)
{
    return response.value("msg", std::string("request failed"));
}

std::string ReadLineFromStdin()
{
    std::string value;
    std::getline(std::cin, value);
    return value;
}

// Общий путь входа: и для "nbase login", и для ":login" в оболочке.
// Промпты и запуск сервера - у вызывающего: CLI берёт пароль из stdin
// (--password-stdin) или с консоли, оболочка всегда спрашивает.
int LoginWithCredentials(const std::string& login, const std::string& password)
{
    const json request = {{"login", login}, {"password", password}};
    const std::string body = sendJsonRequest(request.dump(), "/auth/login", false);

    json response;
    try
    {
        response = json::parse(body);
    }
    catch (const std::exception&)
    {
        std::cout << body << std::endl;
        return 1;
    }

    if (HasError(response))
    {
        std::cout << "Login failed: " << ErrorText(response) << std::endl;
        return 1;
    }

    const std::string token = response.value("token", "");
    if (!nbase3::save_cli_token(token))
    {
        std::cout << "Logged in, but failed to save the session token" << std::endl;
        return 1;
    }

    std::cout << "Logged in as "
              << response["user"].value("login", login) << std::endl;
    return 0;
}

int RunLogin(const std::string& login_arg, bool password_stdin)
{
    const std::string login = login_arg.empty() ? ReadLine("Login: ") : login_arg;
    const std::string password = password_stdin ? ReadLineFromStdin() : ReadPassword("Password: ");
    return LoginWithCredentials(login, password);
}

int RunSetup(const std::string& login_arg, bool password_stdin)
{
    const std::string login = login_arg.empty() ? ReadLine("Administrator login: ") : login_arg;
    const std::string password = password_stdin ? ReadLineFromStdin() : ReadPassword("Password: ");
    if (!password_stdin)
    {
        const std::string confirmation = ReadPassword("Confirm password: ");
        if (password != confirmation)
        {
            std::cout << "Passwords do not match" << std::endl;
            return 1;
        }
    }

    const json request = {{"login", login}, {"password", password}};
    const std::string body = sendJsonRequest(request.dump(), "/auth/setup", false);

    json response;
    try
    {
        response = json::parse(body);
    }
    catch (const std::exception&)
    {
        std::cout << body << std::endl;
        return 1;
    }

    if (HasError(response))
    {
        std::cout << "Setup failed: " << ErrorText(response) << std::endl;
        return 1;
    }

    if (!nbase3::save_cli_token(response.value("token", "")))
    {
        std::cout << "Administrator created, but failed to save the session token" << std::endl;
        return 1;
    }

    std::cout << "Administrator created; logged in as "
              << response["user"].value("login", login) << std::endl;
    return 0;
}

int RunLogout()
{
    if (nbase3::load_cli_token().empty())
    {
        std::cout << "Not logged in" << std::endl;
        return 0;
    }

    try
    {
        sendJsonRequest("{}", "/auth/logout");
    }
    catch (const std::exception& e)
    {
        std::cout << "Server logout failed: " << e.what() << std::endl;
    }

    nbase3::clear_cli_token();
    std::cout << "Logged out" << std::endl;
    return 0;
}

int RunWhoAmI()
{
    if (nbase3::load_cli_token().empty())
    {
        std::cout << "Not logged in" << std::endl;
        return 1;
    }

    const std::string body = sendJsonRequest("{}", "/auth/me");
    json response;
    try
    {
        response = json::parse(body);
    }
    catch (const std::exception&)
    {
        std::cout << body << std::endl;
        return 1;
    }

    if (HasError(response))
    {
        std::cout << "Not authenticated: " << ErrorText(response) << std::endl;
        return 1;
    }

    const auto& user = response["user"];
    std::cout << user.value("login", "") << " ("
              << user.value("role", "") << ")" << std::endl;
    return 0;
}

}  // namespace

int RunLoginPrompt()
{
    // Сервер должен быть уже запущен (CLI его не автозапускает с этапа 7.1).
    // Ошибка соединения придёт из sendJsonRequest и будет обработана оболочкой.
    const std::string login = ReadLine("Login: ");
    const std::string password = ReadPassword("Password: ");
    return LoginWithCredentials(login, password);
}

int RunAuthCommand(const std::string& command, const std::string& user, bool password_stdin)
{
    try
    {
        if (command == "login")
            return RunLogin(user, password_stdin);
        if (command == "setup")
            return RunSetup(user, password_stdin);
        if (command == "logout")
            return RunLogout();
        if (command == "whoami")
            return RunWhoAmI();
    }
    catch (const std::exception& e)
    {
        ErrStream() << "Authentication error: " << e.what() << std::endl;
        return 1;
    }

    std::cout << "Unknown auth command: " << command << std::endl;
    return 1;
}
