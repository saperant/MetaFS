function(metafs_add_test name sources)
  add_executable(${name} ${sources})
  target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src
                                             ${CMAKE_SOURCE_DIR}/tests)
  target_link_libraries(${name} PRIVATE
    metafs_accessapi metafs_cli metafs_localstorage metafs_sqlitedb
    metafs_opensslcrypto metafs_sqlauth metafs_thumbs metafs_extractors
    metafs_geo metafs_triggers)
  metafs_warnings(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

metafs_add_test(test_entities test_entities.cpp)
metafs_add_test(test_adapters test_adapters.cpp)
metafs_add_test(test_access test_access.cpp)

if(TARGET metafs_web)
  target_link_libraries(test_access PRIVATE metafs_web)
endif()

metafs_add_test(test_extract test_extract.cpp)
if(METAFS_HAVE_ZLIB)
  target_compile_definitions(test_extract PRIVATE METAFS_HAVE_ZLIB)
endif()
metafs_add_test(test_thumbs test_thumbs.cpp)
metafs_add_test(test_cli test_cli.cpp)
metafs_add_test(test_geo test_geo.cpp)
metafs_add_test(test_triggers test_triggers.cpp)
metafs_add_test(test_marc test_marc.cpp)
metafs_add_test(test_versions test_versions.cpp)
metafs_add_test(test_quota test_quota.cpp)
metafs_add_test(test_orphan test_orphan.cpp)
metafs_add_test(test_grants test_grants.cpp)
metafs_add_test(test_agg test_agg.cpp)
metafs_add_test(test_indexes test_indexes.cpp)
metafs_add_test(test_searches test_searches.cpp)
metafs_add_test(test_textprovider test_textprovider.cpp)
metafs_add_test(test_semantics test_semantics.cpp)
metafs_add_test(test_cite test_cite.cpp)
metafs_add_test(test_related test_related.cpp)
metafs_add_test(test_citation_export test_citation_export.cpp)
metafs_add_test(test_bug_replacement test_bug_replacement_to_trash.cpp)
metafs_add_test(test_e2e test_e2e.cpp)
metafs_add_test(test_collections test_collections.cpp)

# test_e2e exercises the FUSE adapter in-process (path resolution only,
# no mounting), so it needs the optional fuse target when it is built
if(TARGET metafs_fuse)
  target_link_libraries(test_e2e PRIVATE metafs_fuse)
endif()
