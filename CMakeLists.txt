cmake_minimum_required(VERSION 3.16)
project(metafs VERSION 0.1.0 LANGUAGES C CXX)

# ---- Semantic version tied to Git tags ----
# Versioning scheme (embedded in the CLI as METAFS_VERSION):
#   * exactly on a vX.Y.Z tag         -> X.Y.Z
#   * exactly on a vX.Y.Z-pre tag     -> X.Y.Z-pre (e.g. v0.1.0-alpha)
#   * N commits after a vX.Y.Z tag    -> X.Y.(Z+1)-dev.N+g<abbrev sha>
#     (a semver pre-release: sorts before the eventual X.Y.(Z+1) release)
#   * N commits after a vX.Y.Z-pre tag -> X.Y.Z-pre.N+g<abbrev sha>
#     (0.1.0-alpha.2 sorts after 0.1.0-alpha)
#   * uncommitted changes in the tree -> appends +dirty to build metadata
#   * no .git or no v* tag (tarball)  -> the project VERSION above
find_package(Git QUIET)
set(METAFS_VERSION "${PROJECT_VERSION}")
if(Git_FOUND)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} describe --tags --match "v[0-9]*" --long --dirty
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE _git_describe
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _git_describe_ok)
  if(_git_describe_ok EQUAL 0 AND _git_describe MATCHES
     "^v([0-9]+)\\.([0-9]+)\\.([0-9]+)(-[0-9A-Za-z.-]+)?-([0-9]+)-g([0-9a-f]+)(-dirty)?$")
    set(_major ${CMAKE_MATCH_1})
    set(_minor ${CMAKE_MATCH_2})
    set(_patch ${CMAKE_MATCH_3})
    set(_pre "")
    if(NOT "${CMAKE_MATCH_4}" STREQUAL "")
      string(SUBSTRING ${CMAKE_MATCH_4} 1 -1 _pre)
    endif()
    set(_n ${CMAKE_MATCH_5})
    set(_sha ${CMAKE_MATCH_6})
    if(_n EQUAL 0)
      set(METAFS_VERSION "${_major}.${_minor}.${_patch}")
      if(NOT _pre STREQUAL "")
        set(METAFS_VERSION "${METAFS_VERSION}-${_pre}")
      endif()
    elseif(_pre STREQUAL "")
      math(EXPR _next_patch "${_patch} + 1")
      set(METAFS_VERSION "${_major}.${_minor}.${_next_patch}-dev.${_n}+g${_sha}")
    else()
      set(METAFS_VERSION
          "${_major}.${_minor}.${_patch}-${_pre}.${_n}+g${_sha}")
    endif()
    if(CMAKE_MATCH_7)
      if(_n EQUAL 0)
        set(METAFS_VERSION "${METAFS_VERSION}+dirty")
      else()
        set(METAFS_VERSION "${METAFS_VERSION}.dirty")
      endif()
    endif()
  endif()
endif()
message(STATUS "MetaFS version: ${METAFS_VERSION}")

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
# zlib (required): PNG thumbnails and the marc +z archive compression.
# A hard requirement so local and CI builds behave identically.
find_package(ZLIB REQUIRED)
set(METAFS_HAVE_ZLIB ON)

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
