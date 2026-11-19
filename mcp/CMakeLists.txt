cmake_minimum_required(VERSION 3.17)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Build out of source: cmake -S mcp -B build/mcp")
endif()

file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../lib/VERSION" BIBLO_VERSION_FILE LIMIT_COUNT 1)
project(biblo-mcp VERSION ${BIBLO_VERSION_FILE} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
include(GNUInstallDirs)

find_package(nlohmann_json 3.2.0 REQUIRED)
find_package(cpr REQUIRED)
find_package(CURL REQUIRED)

option(BIBLO_MCP_TESTS "Build and register the MCP tests" ON)

# libbiblo's own build, for its object library: the objects are linked into
# one self-contained program, so there is no shared library to install.
set(LIBBIBLO ${PROJECT_SOURCE_DIR}/../lib)
set(BIBLO_TESTS OFF CACHE BOOL "" FORCE)
set(BIBLO_LUA OFF CACHE BOOL "" FORCE)
set(BIBLO_LOAN_READER OFF CACHE BOOL "" FORCE)
add_subdirectory(${LIBBIBLO} libbiblo EXCLUDE_FROM_ALL)

add_executable(biblo-mcp src/main.cpp $<TARGET_OBJECTS:biblo_core>)
target_include_directories(biblo-mcp PRIVATE ${LIBBIBLO}/include)
target_compile_options(biblo-mcp PRIVATE -Wall -Wextra)
target_link_libraries(biblo-mcp PRIVATE nlohmann_json::nlohmann_json cpr::cpr CURL::libcurl)

if(BIBLO_MCP_TESTS)
    enable_testing()
    add_test(NAME mcp-tools COMMAND biblo-mcp check-tools)
    add_test(NAME mcp-golden COMMAND bash ${PROJECT_SOURCE_DIR}/test/golden.sh $<TARGET_FILE:biblo-mcp> ${LIBBIBLO}/mock)
endif()

install(TARGETS biblo-mcp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# The demo data (BIBLO_MOCK=all), found next to the binary.
install(DIRECTORY ${LIBBIBLO}/mock/ DESTINATION ${CMAKE_INSTALL_DATADIR}/biblo/mock)
