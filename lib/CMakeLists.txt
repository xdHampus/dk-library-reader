cmake_minimum_required(VERSION 3.17)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Build out of source: cmake -S lib -B build")
endif()

# The one place the version is set: lib/VERSION (read by the Nix packages too).
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" BIBLO_VERSION_FILE LIMIT_COUNT 1)
project(biblo VERSION ${BIBLO_VERSION_FILE} LANGUAGES CXX)

# Biblo's reader-service (WDB) API key: a standard app-level key the official
# Biblo app ships to every install, like a Firebase/Google web API key. It is
# not a user secret, so it is checked into lib/WDB_API_KEY and compiled in as
# the default, which makes protected reading work out of the box in every
# build. BIBLO_WDB_API_KEY in the environment, or a wdb-api-key file in the
# state directory, still overrides it. An empty file leaves no built-in key.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/WDB_API_KEY" BIBLO_WDB_API_KEY_FILE LIMIT_COUNT 1)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
# Release flags are set here, not left to CMake's defaults, so the Kobo cross
# build (cross/kobo) and a native build compile with the same -O level.
set(CMAKE_CXX_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_DEBUG "-g -O0")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)

option(BIBLO_LUA "Also build the Lua C module libbiblo_lua.so" OFF)
# A Lua C module gets its lua_* symbols from the host interpreter at load time,
# so it needs the headers but not the library. OFF when cross-compiling for a
# Kobo, where KOReader's LuaJIT provides the symbols.
option(BIBLO_LUA_LINK "Link against liblua as well as using its headers" ON)
option(BIBLO_TESTS "Build the test program" ON)
option(BIBLO_LOAN_READER "Build the e-book loan reader" ON)

find_package(nlohmann_json 3.2.0 REQUIRED)
find_package(cpr REQUIRED)
find_package(CURL REQUIRED)   # the login.bib.dk walk drives libcurl directly

# One set of objects, compiled once, linked into both the C++ library and the Lua module.
add_library(biblo_core OBJECT
    src/catalogue.cpp
    src/client.cpp
    src/demo.cpp
    src/http.cpp
    src/live.cpp
    src/mock.cpp
    src/normalize.cpp
    src/operations.cpp
    src/patron.cpp
    src/prefetch.cpp
    src/reader_ops.cpp
    src/session.cpp
    src/sha256.cpp
    src/transport.cpp
    src/weblogin.cpp
)
target_include_directories(biblo_core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_options(biblo_core PRIVATE -Wall -Wextra)
target_compile_definitions(biblo_core PRIVATE
    BIBLO_VERSION="${PROJECT_VERSION}"
    BIBLO_DEFAULT_WDB_API_KEY="${BIBLO_WDB_API_KEY_FILE}")
target_link_libraries(biblo_core PUBLIC nlohmann_json::nlohmann_json)
target_link_libraries(biblo_core PRIVATE $<BUILD_INTERFACE:cpr::cpr> CURL::libcurl)
set_target_properties(biblo_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BIBLO_LOAN_READER)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    find_package(ZLIB REQUIRED)
    find_package(libzip CONFIG REQUIRED)
    find_package(LibXml2 REQUIRED)
    set(LOAN_READER_LIBS libzip::zip LibXml2::LibXml2 ZLIB::ZLIB OpenSSL::Crypto)
    target_sources(biblo_core PRIVATE src/loan_reader.cpp src/loan_cache.cpp)
    target_compile_definitions(biblo_core PRIVATE BIBLO_LOAN_READER)
    target_link_libraries(biblo_core PRIVATE ${LOAN_READER_LIBS})
endif()

# libbiblo.so: the C++ API (the Kindle app links this).
add_library(biblo SHARED $<TARGET_OBJECTS:biblo_core>)
target_link_libraries(biblo PRIVATE $<BUILD_INTERFACE:cpr::cpr> CURL::libcurl ${LOAN_READER_LIBS})
target_include_directories(biblo PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(biblo INTERFACE nlohmann_json::nlohmann_json)

# libbiblo_lua.so: a Lua C module, `require("libbiblo_lua")` in KOReader.
if(BIBLO_LUA)
    add_library(biblo_lua MODULE src/lua.cpp $<TARGET_OBJECTS:biblo_core>)
    set_target_properties(biblo_lua PROPERTIES PREFIX "lib")
    target_include_directories(biblo_lua PRIVATE ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(biblo_lua PRIVATE nlohmann_json::nlohmann_json $<BUILD_INTERFACE:cpr::cpr> CURL::libcurl ${LOAN_READER_LIBS})
    target_compile_options(biblo_lua PRIVATE -Wall -Wextra)
    if(BIBLO_LUA_LINK)
        find_package(Lua 5.1 REQUIRED)
        target_link_libraries(biblo_lua PRIVATE ${LUA_LIBRARIES})
    else()
        find_path(LUA_INCLUDE_DIR lua.h REQUIRED)
    endif()
    target_include_directories(biblo_lua PRIVATE ${LUA_INCLUDE_DIR})
endif()

if(BIBLO_TESTS)
    enable_testing()
    # doctest from the system (nixpkgs' doctest in the dev shell and the Nix
    # build). Without it only biblo-cli and the docs check are built.
    find_package(doctest QUIET)
    if(doctest_FOUND)
        # Linked from the objects, not libbiblo.so, so the tests reach internals.
        add_executable(biblo-test
            test/main.cpp
            test/normalize_test.cpp
            test/weblogin_test.cpp
            test/session_test.cpp
            test/mock_ops_test.cpp
            test/live_ops_test.cpp
            test/files_test.cpp
            test/loan_reader.cpp
            $<TARGET_OBJECTS:biblo_core>)
        target_include_directories(biblo-test PRIVATE ${PROJECT_SOURCE_DIR}/include)
        target_link_libraries(biblo-test PRIVATE doctest::doctest nlohmann_json::nlohmann_json cpr::cpr CURL::libcurl ${LOAN_READER_LIBS})
        target_compile_options(biblo-test PRIVATE -Wall -Wextra)
        target_compile_definitions(biblo-test PRIVATE
            BIBLO_MOCK_DIR="${PROJECT_SOURCE_DIR}/mock"
            BIBLO_TEST_FIXTURES="${PROJECT_SOURCE_DIR}/test/fixtures")
        if(BIBLO_LOAN_READER)
            target_compile_definitions(biblo-test PRIVATE BIBLO_LOAN_READER)
        endif()
        add_test(NAME biblo-test COMMAND biblo-test)
    else()
        message(WARNING "doctest not found: the unit tests are not built")
    endif()

    # The Lua module from LuaJIT, the way KOReader loads it.
    find_program(LUAJIT luajit)
    if(BIBLO_LUA AND LUAJIT)
        add_test(NAME lua-binding
            COMMAND ${LUAJIT} ${PROJECT_SOURCE_DIR}/test/lua_test.lua $<TARGET_FILE_DIR:biblo_lua> ${PROJECT_SOURCE_DIR}/mock)
    endif()

    add_executable(biblo-cli test/cli.cpp)
    target_link_libraries(biblo-cli PRIVATE biblo)

    # docs/operations.md must match what the code says; regenerate with
    #   biblo-cli --markdown include/biblo/biblo.h > docs/operations.md
    add_test(NAME operations-doc
        COMMAND ${CMAKE_COMMAND} -DCLI=$<TARGET_FILE:biblo-cli> -DSRC=${PROJECT_SOURCE_DIR}
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/operations.md -P ${PROJECT_SOURCE_DIR}/test/docs-check.cmake)
endif()

# Only when libbiblo is the project being built, not when another one (mcp/)
# pulls it in with add_subdirectory for its objects.
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    if(BIBLO_LUA)
        install(TARGETS biblo_lua LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    install(TARGETS biblo
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(DIRECTORY include/biblo DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(DIRECTORY mock/ DESTINATION ${CMAKE_INSTALL_DATADIR}/biblo/mock)
    if(BIBLO_TESTS)
        install(TARGETS biblo-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
endif()
