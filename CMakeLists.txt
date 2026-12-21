cmake_minimum_required(VERSION 3.16)
project(nbase-cli VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

option(USE_PRECOMPILED_HEADERS "Use precompiled headers (MSVC only)" ON)
option(NB_BUILD_TESTS "Build nbase-cli tests" ON)

enable_testing()

if(WIN32)
    set(PLATFORM_WINDOWS TRUE)
elseif(UNIX AND NOT APPLE)
    set(PLATFORM_LINUX TRUE)
else()
    message(FATAL_ERROR "Unsupported platform")
endif()

set(NBASE_CLI_SOURCES
    src/main_cli.cpp
    src/cli/cli.cpp
    src/cli/cli-parse.cpp
    src/cli/cli-output.cpp
    src/cli/cli-config.cpp
    src/cli/cli-runtime.cpp
    src/cli/auth_cli.cpp
    src/cli/token_cache.cpp
    src/cli/help-generated.cpp
    src/cli/interactive.cpp
    src/ai/ai.cpp
    src/ai/ai-config.cpp
    src/ai/ai-protocol.cpp
    src/ai/ai-transport.cpp
)

add_executable(nbase-cli ${NBASE_CLI_SOURCES})

target_include_directories(nbase-cli PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)

if(PLATFORM_WINDOWS)
    target_compile_definitions(nbase-cli PRIVATE
        _CRT_NONSTDC_NO_DEPRECATE
        _CRT_SECURE_NO_WARNINGS
        _CRT_SECURE_NO_DEPRECATE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _HAS_STD_BYTE=0
        POORCLIENT
        CLIENT
        _CONSOLE
        $<$<CONFIG:Debug>:_DEBUG>
        UNICODE
        _UNICODE
    )
    target_compile_options(nbase-cli PRIVATE /utf-8)
    if(MSVC)
        target_compile_options(nbase-cli PRIVATE /W3)
    endif()
    if(MSVC AND USE_PRECOMPILED_HEADERS)
        target_precompile_headers(nbase-cli PRIVATE include/nbase.h)
    endif()
else()
    target_compile_definitions(nbase-cli PRIVATE
        __linux__
        LINUX_BUILD
        POORCLIENT
        CLIENT
        $<$<CONFIG:Debug>:_DEBUG>
        _POSIX_C_SOURCE=200809L
        _stricmp=strcasecmp
        _strnicmp=strncasecmp
    )
    target_compile_options(nbase-cli PRIVATE
        -fpermissive
        -fconcepts
        -Wno-write-strings
        -Wno-format
        -pthread
        -Wall
        -Wextra
        -Wno-unused-parameter
        -Wno-unused-variable
    )
endif()

find_package(drogon CONFIG REQUIRED)
target_link_libraries(nbase-cli PRIVATE Drogon::Drogon)

if(PLATFORM_WINDOWS)
    find_package(OpenSSL REQUIRED)
    target_link_libraries(nbase-cli PRIVATE OpenSSL::SSL OpenSSL::Crypto)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(OPENSSL REQUIRED openssl)
    target_link_libraries(nbase-cli PRIVATE ${OPENSSL_LIBRARIES})
    target_include_directories(nbase-cli PRIVATE ${OPENSSL_INCLUDE_DIRS})
endif()

if(PLATFORM_WINDOWS)
    target_link_libraries(nbase-cli PRIVATE
        Rpcrt4.lib
        crypt32.lib
        Secur32.lib
    )
else()
    target_link_libraries(nbase-cli PRIVATE
        ${CMAKE_DL_LIBS}
        pthread
        stdc++fs
        dl
    )
endif()

function(nb_cli_set_output_dir target dir)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${dir}"
        LIBRARY_OUTPUT_DIRECTORY "${dir}"
    )
    foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${cfg} "${dir}"
            LIBRARY_OUTPUT_DIRECTORY_${cfg} "${dir}"
        )
    endforeach()
endfunction()

if(PLATFORM_WINDOWS)
    nb_cli_set_output_dir(nbase-cli "${CMAKE_CURRENT_SOURCE_DIR}/bin")
else()
    nb_cli_set_output_dir(nbase-cli "${CMAKE_CURRENT_SOURCE_DIR}/bin/linux")
endif()

if(NB_BUILD_TESTS)
    add_executable(nbase_commands_tests tests/commands-test.cpp)
    target_compile_features(nbase_commands_tests PRIVATE cxx_std_20)
    target_include_directories(nbase_commands_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
    )
    target_link_libraries(nbase_commands_tests PRIVATE Drogon::Drogon)
    if(MSVC)
        target_compile_options(nbase_commands_tests PRIVATE /utf-8)
    endif()
    add_test(NAME nbase_commands_tests COMMAND nbase_commands_tests)

    add_executable(nbase_sqlsplit_tests tests/sql-split-test.cpp)
    target_include_directories(nbase_sqlsplit_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    add_test(NAME nbase_sqlsplit_tests COMMAND nbase_sqlsplit_tests)

    add_executable(nbase_utf8_tests tests/utf8-check-test.cpp)
    target_include_directories(nbase_utf8_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    add_test(NAME nbase_utf8_tests COMMAND nbase_utf8_tests)

    # E2E запускается против отдельно собранного сервера nbase3. Пути можно
    # задать через -DNB_E2E_*; по умолчанию ищутся соседние бинарники сервера.
    set(NB_E2E_SERVER_EXE
        "${CMAKE_CURRENT_SOURCE_DIR}/../nbase3/bin/nbase3.exe"
        CACHE FILEPATH "nbase3.exe used by the E2E test")
    set(NB_E2E_NBSERVER_EXE
        "${CMAKE_CURRENT_SOURCE_DIR}/../nbase3/bin/nbserver.exe"
        CACHE FILEPATH "nbserver.exe used by the E2E test")
    set(NB_E2E_NBCLIENT_DLL
        "${CMAKE_CURRENT_SOURCE_DIR}/../nbase3/bin/nbclient.dll"
        CACHE FILEPATH "nbclient.dll used by the E2E test")

    if(PLATFORM_WINDOWS)
        if(EXISTS "${NB_E2E_SERVER_EXE}" AND
           EXISTS "${NB_E2E_NBSERVER_EXE}" AND
           EXISTS "${NB_E2E_NBCLIENT_DLL}")
            add_test(
                NAME nbase_e2e_tests
                COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e-tests.ps1"
                    -ServerExe "${NB_E2E_SERVER_EXE}"
                    -CliExe "$<TARGET_FILE:nbase-cli>"
                    -NbserverExe "${NB_E2E_NBSERVER_EXE}"
                    -NbclientDll "${NB_E2E_NBCLIENT_DLL}"
            )
            set_tests_properties(nbase_e2e_tests PROPERTIES
                LABELS "integration"
                RUN_SERIAL TRUE
                TIMEOUT 300
            )
        else()
            message(STATUS "nbase_e2e_tests not registered: server binaries not found. Set NB_E2E_SERVER_EXE, NB_E2E_NBSERVER_EXE and NB_E2E_NBCLIENT_DLL.")
        endif()
    endif()
endif()

install(TARGETS nbase-cli RUNTIME DESTINATION bin)
