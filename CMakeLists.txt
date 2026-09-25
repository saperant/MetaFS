cmake_minimum_required(VERSION 3.16)
project(metafs VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

option(METAFS_BUILD_FUSE   "Build the FUSE filesystem adapter"   ON)
option(METAFS_BUILD_WEB    "Build the web server"                ON)
option(METAFS_WITH_POSTGRES "Build PostgreSQL database adapter"  OFF)
option(METAFS_WITH_MARIADB "Build MariaDB database adapter"      OFF)
option(METAFS_BUILD_TESTS  "Build unit tests"                    ON)

find_package(Threads REQUIRED)
find_package(SQLite3 3.22 REQUIRED)

find_package(OpenSSL)
# zlib (optional): PNG thumbnail compression/decompression. Without it
# the built-in thumbnail generator falls back to stored (uncompressed)
# DEFLATE blocks. PNG decode then requires no third-party code.
find_package(ZLIB)
if(ZLIB_FOUND)
  set(METAFS_HAVE_ZLIB ON)
endif()

# PostgreSQL support
# Note: Requires postgresql-devel or libpq-dev package to be installed
# Enable with -DMETAFS_WITH_POSTGRES=ON
if(METAFS_WITH_POSTGRES)
  find_path(PostgreSQL_INCLUDE_DIR
    NAMES libpq-fe.h
    PATHS /usr/include/postgresql /usr/local/include/postgresql /usr/include /usr/local/include
  )
  find_library(PostgreSQL_LIBRARY
    NAMES pq
    PATHS /usr/lib64 /usr/lib /usr/local/lib64 /usr/local/lib
  )
  
  if(PostgreSQL_INCLUDE_DIR AND PostgreSQL_LIBRARY)
    set(PostgreSQL_FOUND TRUE)
    message(STATUS "Found PostgreSQL: ${PostgreSQL_LIBRARY}")
    message(STATUS "  Includes: ${PostgreSQL_INCLUDE_DIR}")
  else()
    message(WARNING "PostgreSQL development files not found. Install postgresql-devel or libpq-dev. PostgreSQL adapter will not be built.")
    set(METAFS_WITH_POSTGRES OFF)
  endif()
endif()

# MariaDB support
if(METAFS_WITH_MARIADB)
  find_package(MariaDB REQUIRED)
endif()
if(OpenSSL_FOUND)
  set(METAFS_HAVE_OPENSSL ON)
endif()

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(FUSE3 fuse3)
else()
  find_package(FUSE3 QUIET)
  if(FUSE3_FOUND)
    set(FUSE3_FOUND TRUE)
  endif()
endif()

include(cmake/Warnings.cmake)

enable_testing()

add_subdirectory(src)
if(METAFS_BUILD_TESTS)
  add_subdirectory(tests)
endif()
