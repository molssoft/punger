cmake_minimum_required(VERSION 3.20)
project(punger LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# x86-64 disassembler (decoder + formatter only).
include(FetchContent)
set(ZYDIS_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(ZYDIS_BUILD_DOXYGEN OFF CACHE BOOL "" FORCE)
set(ZYDIS_FEATURE_ENCODER OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(Zydis
    GIT_REPOSITORY https://github.com/zyantific/zydis.git
    GIT_TAG v4.1.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Zydis)

# SQLite amalgamation, built as a minimal static library.
FetchContent_Declare(sqlite3_src
    URL https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(sqlite3_src)

add_library(sqlite3 STATIC ${sqlite3_src_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite3 SYSTEM PUBLIC ${sqlite3_src_SOURCE_DIR})
target_compile_definitions(sqlite3 PRIVATE
    SQLITE_THREADSAFE=0           # single-threaded: no mutexes
    SQLITE_OMIT_LOAD_EXTENSION    # no dlopen / extension loading
    SQLITE_OMIT_DEPRECATED
    SQLITE_OMIT_SHARED_CACHE
    SQLITE_OMIT_PROGRESS_CALLBACK
    SQLITE_OMIT_DECLTYPE
    SQLITE_OMIT_AUTHORIZATION
    SQLITE_OMIT_UTF16
    SQLITE_DQS=0                  # strict: no double-quoted string literals
    SQLITE_DEFAULT_MEMSTATUS=0
    SQLITE_LIKE_DOESNT_MATCH_BLOBS
    SQLITE_MAX_EXPR_DEPTH=0
    SQLITE_USE_ALLOCA
    # Only plain tables, indexes, transactions and basic SELECT/INSERT/UPDATE/DELETE.
    SQLITE_OMIT_JSON
    SQLITE_OMIT_FOREIGN_KEY
    SQLITE_OMIT_AUTOVACUUM
    SQLITE_OMIT_EXPLAIN
    SQLITE_OMIT_TRACE
    SQLITE_OMIT_COMPLETE
    SQLITE_OMIT_GENERATED_COLUMNS
    SQLITE_OMIT_TEMPDB
    SQLITE_OMIT_INCRBLOB
    SQLITE_OMIT_GET_TABLE
    SQLITE_OMIT_TCL_VARIABLE
    SQLITE_OMIT_BUILTIN_TEST
    SQLITE_OMIT_LOCALTIME
    SQLITE_OMIT_INTROSPECTION_PRAGMAS)
target_compile_options(sqlite3 PRIVATE -Os)
# Third-party code: silence its warnings.
set_target_properties(sqlite3 PROPERTIES C_STANDARD 11)

add_executable(punger
    src/main.cpp
    src/analysis.cpp
    src/c_code.cpp
    src/disassembly.cpp
    src/exporter.cpp
    src/console.cpp
    src/database.cpp
    src/menu_view.cpp
    src/table_view.cpp
    src/drives.cpp
    src/drive_picker.cpp
    src/file_browser.cpp
    src/file_info.cpp
    src/frame.cpp
    src/hex_view.cpp
    src/ir.cpp
    src/lifter.cpp
    src/signature.cpp
    src/text_view.cpp
    src/ini_file.cpp
    src/pe_info.cpp
    src/settings.cpp
)

target_link_libraries(punger PRIVATE Zydis sqlite3)
