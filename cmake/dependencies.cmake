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

bibterm_fetch(httplib f80415b523826eba32ce12cbcea998e90b0af70074216335baa1b61c677e5ed6
              https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.72.0/httplib.h DOWNLOAD_NO_EXTRACT ON)
bibterm_fetch(fkyaml bff5c74a025568a7561b131068056cac5061540d7712a24814c5b7c119e39e88
              https://raw.githubusercontent.com/fktn-k/fkYAML/v0.4.2/single_include/fkYAML/node.hpp
              DOWNLOAD_NO_EXTRACT ON)
bibterm_fetch(ftxui 45819c1e54914783d4a1ca5633885035d74146778a1f74e1213cdb7b76340e71
              https://github.com/ArthurSonzogni/FTXUI/archive/refs/tags/v6.1.9.tar.gz)
bibterm_fetch(cacert e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12
              https://curl.se/ca/cacert-2026-12-03.pem DOWNLOAD_NO_EXTRACT ON)
bibterm_fetch(mupdf 4052527c5064dc15033f8c2d842665afd409be520c9f52945ef703e5dec9d3ea
              https://mupdf.com/downloads/archive/mupdf-1.28.7-source.tar.gz DOWNLOAD_EXTRACT_TIMESTAMP ON)

add_library(sqlite STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite SYSTEM PUBLIC ${sqlite_SOURCE_DIR})
target_compile_definitions(sqlite PRIVATE SQLITE_ENABLE_FTS5 SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION
                                          SQLITE_DEFAULT_MEMSTATUS=0)

add_library(json INTERFACE)
target_include_directories(json SYSTEM INTERFACE ${json_SOURCE_DIR}/include)

add_library(cli11 INTERFACE)
target_include_directories(cli11 SYSTEM INTERFACE ${cli11_SOURCE_DIR})

add_library(fkyaml INTERFACE)
target_include_directories(fkyaml SYSTEM INTERFACE ${fkyaml_SOURCE_DIR})

set(FTXUI_QUIET ON CACHE BOOL "" FORCE)
set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${ftxui_SOURCE_DIR} ${ftxui_BINARY_DIR} EXCLUDE_FROM_ALL SYSTEM)

set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(${mbedtls_SOURCE_DIR} ${mbedtls_BINARY_DIR} EXCLUDE_FROM_ALL)

add_library(httplib INTERFACE)
target_include_directories(httplib SYSTEM INTERFACE ${httplib_SOURCE_DIR})
target_compile_definitions(httplib INTERFACE CPPHTTPLIB_MBEDTLS_SUPPORT CPPHTTPLIB_MBEDTLS_SINGLE_THREADED)
target_link_libraries(httplib INTERFACE mbedtls mbedx509 mbedcrypto)

# MuPDF has its own Makefile. Left out: fonts that only drawing needs, writing Word files, and everything from
# the system. The archive's time stamps are kept above, or make may want Python to generate files again.
find_program(BIBTERM_MAKE NAMES gmake make REQUIRED)
cmake_host_system_information(RESULT cores QUERY NUMBER_OF_PHYSICAL_CORES)
set(BIBTERM_MUPDF_JOBS ${cores} CACHE STRING "How many files of MuPDF to compile at once")
set(mupdf_libraries ${mupdf_BINARY_DIR}/libmupdf.a ${mupdf_BINARY_DIR}/libmupdf-third.a)
add_custom_command(
    OUTPUT ${mupdf_libraries}
    COMMAND ${CMAKE_COMMAND} -E env --unset=MAKEFLAGS --unset=MAKELEVEL
            ${BIBTERM_MAKE} -j${BIBTERM_MUPDF_JOBS} --silent libs build=release OUT=${mupdf_BINARY_DIR}
            CC=${CMAKE_C_COMPILER} CXX=${CMAKE_CXX_COMPILER} "XCFLAGS=-DTOFU -DTOFU_CJK_EXT -w"
            tesseract=yes barcode=no extract=no USE_SYSTEM_LIBS=no HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no HAVE_LIBCRYPTO=no
    WORKING_DIRECTORY ${mupdf_SOURCE_DIR}
    COMMENT "Building MuPDF, which takes a few minutes")
add_custom_target(mupdf_build DEPENDS ${mupdf_libraries})
find_package(Threads REQUIRED)
add_library(mupdf INTERFACE)
add_dependencies(mupdf mupdf_build)
target_include_directories(mupdf SYSTEM INTERFACE ${mupdf_SOURCE_DIR}/include)
target_link_libraries(mupdf INTERFACE ${mupdf_libraries} Threads::Threads m)

if(BIBTERM_TESTS)
    bibterm_fetch(doctest 174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331
                  https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz)
    add_library(doctest INTERFACE)
    target_include_directories(doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR}/doctest)
endif()
