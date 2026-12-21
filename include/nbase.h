#pragma once
// Umbrella-заголовок CLI (nbase-cli.exe). Самостоятельный: не подключает
// заголовки сервера и nbase3_2; знает только протокол HTTP-клиента.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _SILENCE_ALL_CXX20_DEPRECATION_WARNINGS
#define _SILENCE_ALL_CXX20_DEPRECATION_WARNINGS
#endif
#ifndef _HAS_STD_BYTE
#define _HAS_STD_BYTE 0
#endif
#ifndef _CRT_NONSTDC_NO_DEPRECATE
#define _CRT_NONSTDC_NO_DEPRECATE
#endif

#include "json.hpp"
#include "sql-split.h"   // разбор пакета на операторы для -e/--echo
#include "utf8-check.h"  // проверка входного SQL на UTF-8 (файлы -i, :r)
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <drogon/drogon.h>

using namespace drogon;
using namespace std;
using namespace nlohmann;

#ifdef _WIN32
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   ifndef __wtypes_h__
#       include <wtypes.h>
#   endif
#   include <windows.h>
#endif

#include "nbase_protocol.h"
#include "nbase_cli.h"
