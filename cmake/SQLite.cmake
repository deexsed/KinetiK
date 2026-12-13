include(FetchContent)

# SQLite 3.55.0 amalgamation, public domain. Only linked into the dedicated server and its tests.
FetchContent_Declare(kinetik_sqlite
    URL https://sqlite.org/2026/sqlite-amalgamation-3550000.zip
    URL_HASH SHA3_256=d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SYSTEM)
FetchContent_MakeAvailable(kinetik_sqlite)
add_library(kinetik-sqlite STATIC "${kinetik_sqlite_SOURCE_DIR}/sqlite3.c")
target_include_directories(kinetik-sqlite SYSTEM PUBLIC "${kinetik_sqlite_SOURCE_DIR}")
target_compile_definitions(kinetik-sqlite PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_DQS=0 SQLITE_TRUSTED_SCHEMA=0)
