cmake_minimum_required(VERSION 3.17)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Build out of source: cmake -S lib -B build")
endif()

project(biblo VERSION 0.2.0 LANGUAGES CXX)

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
    src/client.cpp
    src/http.cpp
    src/mock.cpp
    src/normalize.cpp
    src/weblogin.cpp
)
target_include_directories(biblo_core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_options(biblo_core PRIVATE -Wall -Wextra)
target_compile_definitions(biblo_core PRIVATE BIBLO_VERSION="${PROJECT_VERSION}")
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
    add_executable(biblo-test test/test.cpp)
    target_link_libraries(biblo-test PRIVATE biblo)
    target_compile_definitions(biblo-test PRIVATE BIBLO_MOCK_DIR="${PROJECT_SOURCE_DIR}/mock")
    add_test(NAME biblo-test COMMAND biblo-test)

    if(BIBLO_LOAN_READER)
        add_executable(biblo-reader-test test/loan_reader.cpp)
        target_link_libraries(biblo-reader-test PRIVATE biblo ${LOAN_READER_LIBS})
        add_test(NAME biblo-reader-test COMMAND biblo-reader-test)
    endif()

    add_executable(biblo-cli test/cli.cpp)
    target_link_libraries(biblo-cli PRIVATE biblo)
endif()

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
