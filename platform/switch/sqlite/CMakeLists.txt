cmake_minimum_required(VERSION 3.20)
project(RomMSwitchSQLite C)

set(SQLITE_SOURCE "" CACHE PATH "SQLite amalgamation directory")
set(NX_VFS_SOURCE "" CACHE FILEPATH "Patched native Switch VFS")
set(LIBNX_INCLUDE_DIR "/opt/devkitpro/libnx/include"
    CACHE PATH "libnx headers")

add_library(sqlite3 STATIC
    "${SQLITE_SOURCE}/sqlite3.c"
    "${NX_VFS_SOURCE}"
)

set_target_properties(sqlite3 PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(sqlite3 PRIVATE
    "${SQLITE_SOURCE}"
    "${LIBNX_INCLUDE_DIR}"
)

target_compile_definitions(sqlite3 PRIVATE
    SQLITE_OS_OTHER=1
    SQLITE_THREADSAFE=1
    SQLITE_TEMP_STORE=3
    SQLITE_OMIT_WAL
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_MAX_MMAP_SIZE=0
)
