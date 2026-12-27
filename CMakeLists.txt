cmake_minimum_required(VERSION 3.24)
project(bibterm VERSION 0.1.0 LANGUAGES C CXX)

option(BIBTERM_TESTS "Build the tests" ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(GNUInstallDirs)
include(cmake/dependencies.cmake)

add_library(bibterm_options INTERFACE)
target_compile_options(bibterm_options INTERFACE -Wall -Wextra)
target_compile_definitions(bibterm_options INTERFACE BIBTERM_VERSION="${PROJECT_VERSION}")
target_include_directories(bibterm_options INTERFACE src)
# The programs should need nothing but the C library at run time.
target_link_options(bibterm_options INTERFACE -static-libstdc++ -static-libgcc)

add_library(bibterm_base STATIC src/core/util.cpp src/core/versions.cpp src/rpc/channel.cpp src/rpc/socket.cpp)
target_link_libraries(bibterm_base PUBLIC bibterm_options json PRIVATE mbedcrypto)

add_library(bibterm_core STATIC
    src/core/sqlite.cpp src/core/database.cpp src/core/file_store.cpp src/core/journal.cpp
    src/core/search_index.cpp src/core/passages.cpp src/core/query.cpp src/core/bibtex.cpp src/core/csl.cpp
    src/core/fold.cpp src/core/process.cpp src/core/document_text.cpp src/core/documents.cpp)
target_link_libraries(bibterm_core PUBLIC bibterm_base sqlite)
target_precompile_headers(bibterm_core PRIVATE <nlohmann/json.hpp>)  # only to compile faster

add_library(bibterm_engine_lib STATIC
    src/engine/defaults.cpp src/engine/settings.cpp src/engine/location.cpp src/engine/engine.cpp src/engine/files.cpp src/engine/import.cpp
    src/engine/http.cpp src/engine/lookup.cpp src/engine/openalex.cpp src/engine/ai.cpp src/engine/assistant.cpp
    src/engine/backup.cpp src/engine/move.cpp src/engine/wipe.cpp src/engine/check.cpp src/engine/server.cpp)
target_link_libraries(bibterm_engine_lib PUBLIC bibterm_core PRIVATE httplib)
target_precompile_headers(bibterm_engine_lib REUSE_FROM bibterm_core)
set_source_files_properties(src/engine/http.cpp PROPERTIES COMPILE_DEFINITIONS
    "BIBTERM_CERTIFICATES=\"${cacert_SOURCE_DIR}/cacert-2026-12-03.pem\"")

add_executable(bibterm-pdf src/pdf/main.cpp)
target_link_libraries(bibterm-pdf PRIVATE bibterm_options json mupdf)

add_library(bibterm_client STATIC
    src/client/client.cpp src/client/workspace.cpp src/client/backup.cpp src/client/display.cpp
    src/client/citations.cpp src/client/editing.cpp src/client/library.cpp src/client/importing.cpp
    src/client/migrate.cpp src/client/zotero.cpp src/client/papis.cpp)
target_link_libraries(bibterm_client PUBLIC bibterm_core PRIVATE fkyaml)

add_executable(bibterm-engine src/engine/main.cpp)
target_link_libraries(bibterm-engine PRIVATE bibterm_engine_lib cli11)

add_executable(bibterm
    src/cli/main.cpp src/cli/common.cpp src/cli/items.cpp src/cli/files.cpp src/cli/records.cpp
    src/cli/maintenance.cpp src/cli/ai.cpp)
target_link_libraries(bibterm PRIVATE bibterm_client cli11)
target_precompile_headers(bibterm PRIVATE <CLI11.hpp> <nlohmann/json.hpp>)

add_library(bibterm_tui_lib STATIC src/tui/keys.cpp src/tui/list.cpp src/tui/box.cpp src/tui/app.cpp
    src/tui/places.cpp src/tui/pages.cpp src/tui/data.cpp src/tui/adding.cpp src/tui/commands.cpp src/tui/copying.cpp)
target_link_libraries(bibterm_tui_lib PUBLIC bibterm_client ftxui::component)
add_executable(bibterm-tui src/tui/main.cpp)
target_link_libraries(bibterm-tui PRIVATE bibterm_tui_lib cli11)

install(TARGETS bibterm bibterm-tui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT client)
install(TARGETS bibterm-engine bibterm-pdf RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT engine)

if(BIBTERM_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
