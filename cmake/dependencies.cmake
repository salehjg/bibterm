# Every library is downloaded at a fixed version, checked against its SHA-256 and built here.
# For an offline build, put the same archives in one folder and pass -DBIBTERM_DEPS_DIR=<folder>.
include(FetchContent)
set(BIBTERM_DEPS_DIR "" CACHE PATH "Folder with the dependency archives, for offline builds")

function(bibterm_fetch name hash url)
    get_filename_component(file ${url} NAME)
    if(BIBTERM_DEPS_DIR)
        set(url ${BIBTERM_DEPS_DIR}/${file})
    endif()
    # SOURCE_SUBDIR points nowhere on purpose: only download, and let the code below decide what to build.
    FetchContent_Declare(${name} URL ${url} URL_HASH SHA256=${hash}
                         SOURCE_SUBDIR none ${ARGN})
    FetchContent_MakeAvailable(${name})
    set(${name}_SOURCE_DIR ${${name}_SOURCE_DIR} PARENT_SCOPE)
    set(${name}_BINARY_DIR ${${name}_BINARY_DIR} PARENT_SCOPE)
endfunction()

bibterm_fetch(sqlite c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782
              https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip)
bibterm_fetch(json 42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
              https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz)
bibterm_fetch(cli11 ffa9a30da295c5858fb5f91f9f45771bab09471d7010a34c7c68c857a330dd76
              https://github.com/CLIUtils/CLI11/releases/download/v2.7.2/CLI11.hpp DOWNLOAD_NO_EXTRACT ON)
bibterm_fetch(mbedtls bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
              https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2)

add_library(sqlite STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite SYSTEM PUBLIC ${sqlite_SOURCE_DIR})
target_compile_definitions(sqlite PRIVATE SQLITE_ENABLE_FTS5 SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION
                                          SQLITE_DEFAULT_MEMSTATUS=0)

add_library(json INTERFACE)
target_include_directories(json SYSTEM INTERFACE ${json_SOURCE_DIR}/include)

add_library(cli11 INTERFACE)
target_include_directories(cli11 SYSTEM INTERFACE ${cli11_SOURCE_DIR})

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${mbedtls_SOURCE_DIR} ${mbedtls_BINARY_DIR} EXCLUDE_FROM_ALL)

if(BIBTERM_TESTS)
    bibterm_fetch(doctest 174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331
                  https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz)
    add_library(doctest INTERFACE)
    target_include_directories(doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR}/doctest)
endif()
