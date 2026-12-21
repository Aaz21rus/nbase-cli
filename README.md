# nbase-cli

CLI-клиент для сервера **nbase3**. Работает с уже запущенным `nbase3.exe` только
по HTTP и не запускает сервер сам, не содержит серверных файлов и не линкует
`nbclient.dll`.

Сервер: [github.com/gitnitrosbase/nbsqlcmd](https://github.com/gitnitrosbase/nbsqlcmd).

## Состав

- `bin\nbase-cli.exe` — исполняемый файл (в git не входит);
- `bin\nbcliconfig.ini` — адрес сервера (локальный файл, в git не входит);
- `include/`, `src/` — исходники клиента;
- `third_party/` — `json.hpp` и `httplib.h`;
- `tests/` — unit-тесты и E2E-тест против внешнего сервера.

## Требования

- Windows 10/11 x64;
- Visual Studio 2026 с C++ workload (MSVC v145) или CMake + MSVC;
- vcpkg с установленными `drogon` и `openssl` для `x64-windows-static`;
- для запуска — собранный и запущенный сервер `nbase3.exe`.

Если пакетов vcpkg ещё нет:

```bat
vcpkg install drogon:x64-windows-static openssl:x64-windows-static
```

## Сборка

### Visual Studio

Открыть `nbase-cli.sln`, собрать `Release|x64`.
Результат: `bin\nbase-cli.exe`.

Перед сборкой закройте запущенный `bin\nbase-cli.exe` — иначе MSBuild получит
«Отказано в доступе».

### CMake

Установите `VCPKG_ROOT` на каталог vcpkg (в текущем окружении используется
`G:\vcpkg-new`), затем:

```bat
cmake --preset windows-default
cmake --build build\windows --config Release
```

Результат: `bin\nbase-cli.exe`. Для другой платформы есть `linux-default`.

## Тесты

```bat
ctest --test-dir build\windows -C Release --output-on-failure
```

Unit-тесты: `nbase_commands_tests`, `nbase_sqlsplit_tests`, `nbase_utf8_tests`.

E2E-тест `nbase_e2e_tests` поднимает отдельный временный `nbase3.exe` +
`nbserver.exe` на случайном порту и проверяет CLI, HTTP-API и backup/restore.
По умолчанию он ищет бинарники в соседнем каталоге `..\nbase3\bin`; если сервер
лежит в другом месте, задайте пути при конфигурации:

```bat
cmake --preset windows-default ^
  -DNB_E2E_SERVER_EXE=D:\Work\nbase3\bin\nbase3.exe ^
  -DNB_E2E_NBSERVER_EXE=D:\Work\nbase3\bin\nbserver.exe ^
  -DNB_E2E_NBCLIENT_DLL=D:\Work\nbase3\bin\nbclient.dll
```

Если серверных бинарников нет рядом, E2E-тест не регистрируется, а остальные
тесты продолжают работать. Сам E2E-тест не входит в поставку сервера и не
изменяет рабочие `users.json`, `dblist.json` и токен.

## Команды

Команды задаются флагами:

```text
nbase-cli --open <path> -p <port>
nbase-cli --create <path> -p <port>
nbase-cli --stop -p <port>
nbase-cli --close -p <port>          # алиас --stop
nbase-cli --backup -p <port> -b <backup-path>
nbase-cli --restore <path> -p <port> -b <backup-path>
nbase-cli --delete <path> -p <port>

nbase-cli --login --user admin --password-stdin
nbase-cli --setup --user admin --password-stdin
nbase-cli --whoami
nbase-cli --logout
nbase-cli --version [-p <port>]
```

SQL выполняется опциями `-Q/--query`, `-i/--input`, `-v/--variable`,
`-f/--format`, `-o/--output`, `-R/--redirect`, `-e/--echo`; без команды
запускается интерактивная оболочка (`:help` внутри). Опция `-c/--command` и
команды без `--` удалены.

Примеры:

```bat
bin\nbase-cli.exe --server http://127.0.0.1:8008 --whoami
bin\nbase-cli.exe -p 3025 -Q "select 1"
bin\nbase-cli.exe --dblist
```

## Адрес сервера и токен

Клиент читает `bin\nbcliconfig.ini` рядом с `nbase-cli.exe`:

```ini
server = http://127.0.0.1:8008
```

Приоритет: `--server` > ключ `server` из файла > `http://127.0.0.1:8008`.
Серверный `nbaseconfig.json` клиент не читает.

Токен хранится в `%LOCALAPPDATA%\nbase3\session.dat` (Windows DPAPI) или
`~/.config/nbase3/session` с правами 0600 (Linux). После `--logout` или 401
нужен повторный `--login`. При недоступном сервере команда завершается с
кодом 1; `--version`/`:version` печатают `server: not available`.

Пути БД и бэкапов клиент передаёт как введены — сервер разрешает их от своего
`datapath`. Локального `dblist.json` и `datapath` у CLI нет.

Авторизация и API сервера описаны в [AUTH.md сервера](https://github.com/gitnitrosbase/nbsqlcmd/blob/main/AUTH.md).
