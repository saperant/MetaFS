# Core (entities + ports + use cases): vendor-free
add_library(metafs_core
  core/entities/Json.cpp
  core/entities/Query.cpp
  core/ports/storage/Storage.cpp
  core/citation/CitationFormat.cpp
  core/usecases/AccessService.cpp
  core/usecases/AuthService.cpp
  core/usecases/ExtractionService.cpp
  core/usecases/ThumbService.cpp
  core/usecases/TriggerService.cpp
  core/usecases/ArchiveService.cpp
)
target_include_directories(metafs_core PUBLIC ${CMAKE_SOURCE_DIR}/src)
metafs_warnings(metafs_core)
target_link_libraries(metafs_core PUBLIC Threads::Threads)
find_package(Threads REQUIRED)

# ---- adapters -----------------------------------------------------------

# SQLite database adapter (Database API)
add_library(metafs_sqlitedb
  adapters/sqlitedb/SqliteDatabase.cpp
)
target_include_directories(metafs_sqlitedb PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_sqlitedb PUBLIC metafs_core SQLite::SQLite3)
metafs_warnings(metafs_sqlitedb)

# PostgreSQL database adapter (Database API)
if(METAFS_WITH_POSTGRES AND PostgreSQL_FOUND)
  add_library(metafs_pgdb
    adapters/pgdb/PostgresDatabase.cpp
  )
  target_include_directories(metafs_pgdb PUBLIC ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(metafs_pgdb PUBLIC metafs_core)
  target_include_directories(metafs_pgdb SYSTEM PUBLIC ${PostgreSQL_INCLUDE_DIR})
  target_link_libraries(metafs_pgdb PUBLIC ${PostgreSQL_LIBRARY})
  metafs_warnings(metafs_pgdb)
endif()

# Local filesystem storage adapter (Storage API)
add_library(metafs_localstorage
  adapters/localstorage/LocalStorage.cpp
)
target_include_directories(metafs_localstorage PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_localstorage PUBLIC metafs_core)
metafs_warnings(metafs_localstorage)

# OpenSSL crypto adapter (Crypto API)
add_library(metafs_opensslcrypto
  adapters/opensslcrypto/OpenSslCrypto.cpp
)
target_include_directories(metafs_opensslcrypto PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_opensslcrypto PUBLIC metafs_core OpenSSL::Crypto)
metafs_warnings(metafs_opensslcrypto)

# SQL authenticator adapter (Auth API)
add_library(metafs_sqlauth
  adapters/sqlauth/SqlAuthenticator.cpp
)
target_include_directories(metafs_sqlauth PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_sqlauth PUBLIC metafs_core)
metafs_warnings(metafs_sqlauth)

# CLI support (smart values)
add_library(metafs_cli
  adapters/cli/SmartValues.cpp
  adapters/cli/DirWatcher.cpp
  adapters/cli/Cli.cpp
)
target_include_directories(metafs_cli PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_cli PUBLIC metafs_core metafs_accessapi)
target_compile_definitions(metafs_cli PUBLIC METAFS_VERSION="${METAFS_VERSION}")
metafs_warnings(metafs_cli)

# Metadata extractors (built-in handlers + external command plugins)
add_library(metafs_extractors
  adapters/extractors/BuiltInExtractors.cpp
  adapters/extractors/BuiltInAudioFormats.cpp
  adapters/extractors/CommandTextProvider.cpp
  adapters/extractors/BuiltInTextProviders.cpp
  adapters/extractors/CommandCitationProvider.cpp
  adapters/extractors/CommandSemanticsProvider.cpp
  adapters/extractors/BuiltInTextSemantics.cpp)
target_include_directories(metafs_extractors PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_extractors PUBLIC metafs_core)
if(METAFS_HAVE_ZLIB)
  target_compile_definitions(metafs_extractors PRIVATE METAFS_HAVE_ZLIB)
  target_link_libraries(metafs_extractors PUBLIC ZLIB::ZLIB)
endif()
metafs_warnings(metafs_extractors)

# Thumbnail generator (built-in image handler: PNG/JPEG/GIF decode, PNG
# encode) + the ThumbService use case (spec handbook 9, `thumb.*` keys).
add_library(metafs_thumbs
  adapters/thumbs/BuiltInThumbs.cpp
  adapters/thumbs/CommandPosterProvider.cpp
)
target_include_directories(metafs_thumbs PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_thumbs PUBLIC metafs_core)
if(METAFS_HAVE_ZLIB)
  target_compile_definitions(metafs_thumbs PUBLIC METAFS_HAVE_ZLIB)
  target_link_libraries(metafs_thumbs PUBLIC ZLIB::ZLIB)
endif()
metafs_warnings(metafs_thumbs)

# zlib DEFLATE adapter (marc +z archive compression, US-39). The
# factory returns nullptr when built without zlib, so callers degrade
# gracefully (compressed archives report a clear error).
add_library(metafs_compress
  adapters/compress/ZlibCompressor.cpp
)
target_include_directories(metafs_compress PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_compress PUBLIC metafs_core)
if(METAFS_HAVE_ZLIB)
  target_compile_definitions(metafs_compress PUBLIC METAFS_HAVE_ZLIB)
  target_link_libraries(metafs_compress PUBLIC ZLIB::ZLIB)
endif()
metafs_warnings(metafs_compress)

# External-command trigger plugins (spec programming guide 1.1)
add_library(metafs_triggers
  adapters/triggers/CommandTriggers.cpp
)
target_include_directories(metafs_triggers PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_triggers PUBLIC metafs_core)
metafs_warnings(metafs_triggers)

# Geonames lookup (GeoLookup port: cities500-style TSV dump)
add_library(metafs_geo
  adapters/geo/GeonamesLookup.cpp
  adapters/geo/NominatimLookup.cpp
)
target_include_directories(metafs_geo PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_geo PUBLIC metafs_core)
metafs_warnings(metafs_geo)

# Access API implementations (Local, Remote, Server)
add_library(metafs_accessapi
  accessapi/LocalAccessApi.cpp
  accessapi/RemoteAccessApi.cpp
  accessapi/RpcServer.cpp
  accessapi/TagViews.cpp
)
target_include_directories(metafs_accessapi PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(metafs_accessapi
  PUBLIC metafs_core metafs_sqlitedb metafs_localstorage
         metafs_opensslcrypto metafs_sqlauth metafs_extractors metafs_thumbs
         metafs_geo metafs_triggers metafs_compress)
metafs_warnings(metafs_accessapi)

# PostgreSQL Access API
if(METAFS_WITH_POSTGRES AND PostgreSQL_FOUND)
  add_library(metafs_pgaccessapi
    accessapi/PgAccessApi.cpp
  )
  target_include_directories(metafs_pgaccessapi PUBLIC ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(metafs_pgaccessapi
    PUBLIC metafs_accessapi metafs_pgdb)
  metafs_warnings(metafs_pgaccessapi)
endif()

# S3 storage adapter (Storage API) — requires OpenSSL
if(METAFS_HAVE_OPENSSL)
  add_library(metafs_s3storage
    adapters/s3storage/S3Storage.cpp
  )
  target_include_directories(metafs_s3storage PUBLIC ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(metafs_s3storage
    PUBLIC metafs_core metafs_opensslcrypto)
  metafs_warnings(metafs_s3storage)
endif()

# FUSE adapter (milestone 3)
if(METAFS_BUILD_FUSE AND FUSE3_FOUND)
  add_library(metafs_fuse
    adapters/fuse/FuseAdapter.cpp
  )
  target_include_directories(metafs_fuse PUBLIC ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(metafs_fuse PUBLIC metafs_accessapi)
  target_include_directories(metafs_fuse SYSTEM PRIVATE ${FUSE3_INCLUDE_DIRS})
  target_link_libraries(metafs_fuse PUBLIC ${FUSE3_LIBRARIES})
  metafs_warnings(metafs_fuse)
endif()

# Web server (milestone 6) — requires OpenSSL
if(METAFS_BUILD_WEB AND METAFS_HAVE_OPENSSL)
  add_library(metafs_web
    adapters/web/Jwt.cpp
    adapters/web/WebServer.cpp
  )
  target_include_directories(metafs_web PUBLIC ${CMAKE_SOURCE_DIR}/src)
  target_link_libraries(metafs_web PUBLIC metafs_accessapi)
  metafs_warnings(metafs_web)
endif()

# ---- executables ---------------------------------------------------------

add_executable(mfs bin/mfs_main.cpp)
target_link_libraries(mfs PRIVATE metafs_accessapi metafs_cli)
if(METAFS_WITH_POSTGRES AND PostgreSQL_FOUND)
  target_compile_definitions(mfs PRIVATE METAFS_WITH_POSTGRES)
  target_link_libraries(mfs PRIVATE metafs_pgaccessapi)
endif()
metafs_warnings(mfs)

add_executable(metafs-server bin/server_main.cpp)
target_link_libraries(metafs-server PRIVATE metafs_accessapi)
metafs_warnings(metafs-server)

if(TARGET metafs_fuse)
  add_executable(metafs-fuse bin/fuse_main.cpp)
  target_link_libraries(metafs-fuse PRIVATE metafs_fuse metafs_accessapi)
  metafs_warnings(metafs-fuse)
endif()

if(TARGET metafs_web)
  add_executable(metafs-web bin/web_main.cpp)
  target_link_libraries(metafs-web PRIVATE metafs_web metafs_accessapi)
  metafs_warnings(metafs-web)
endif()

# ---- install ------------------------------------------------------------
include(GNUInstallDirs)

install(TARGETS mfs metafs-server
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET metafs-fuse)
  install(TARGETS metafs-fuse RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(TARGET metafs-web)
  install(TARGETS metafs-web RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(DIRECTORY ${CMAKE_SOURCE_DIR}/src/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/metafs
        FILES_MATCHING PATTERN "*.hpp")
install(FILES ${CMAKE_SOURCE_DIR}/docs/plans/architecture.md
              ${CMAKE_SOURCE_DIR}/docs/plans/security.md
              ${CMAKE_SOURCE_DIR}/docs/plans/milestones.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES ${CMAKE_SOURCE_DIR}/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
