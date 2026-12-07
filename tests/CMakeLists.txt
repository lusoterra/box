# Unit tests (Qt Test, headless: QCoreApplication only, temp dirs, no
# network). Run with `ctest --test-dir build` or a single `-R` case.
#
# Each test is a thin executable: the app code lives in the box_core library
# (see the top-level CMakeLists.txt), so a test only compiles its own .cpp and
# links. Never list ../src/... sources here - that recompiles the app once per
# test (it used to be ~8x duplication and most of the test build time).
find_package(Qt6 REQUIRED COMPONENTS Test)

function(add_unit_test name)
    add_executable(${name} ${ARGN})
    target_link_libraries(${name} PRIVATE box_core Qt6::Test)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_unit_test(test_explicittags test_explicittags.cpp)
add_unit_test(test_filehash test_filehash.cpp)
add_unit_test(test_dedup test_dedup.cpp)
add_unit_test(test_hydrus test_hydrus.cpp)
add_unit_test(test_hydrusstore test_hydrusstore.cpp)
add_unit_test(test_sharecatalog test_sharecatalog.cpp)
add_unit_test(test_shareserver test_shareserver.cpp)
if(EXISTS "${CMAKE_SOURCE_DIR}/web/dist/index.html")
    set_source_files_properties("${CMAKE_SOURCE_DIR}/web/dist/index.html"
        PROPERTIES QT_RESOURCE_ALIAS "index.html")
    qt_add_resources(test_shareserver "share_web"
        PREFIX "/share"
        FILES "${CMAKE_SOURCE_DIR}/web/dist/index.html")
endif()
set_tests_properties(test_shareserver PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_csvbackup test_csvbackup.cpp)
add_unit_test(test_metaparser test_metaparser.cpp)
add_unit_test(test_genaimetadata test_genaimetadata.cpp)
add_unit_test(test_genaitags test_genaitags.cpp)
add_unit_test(test_genaistore test_genaistore.cpp)
add_unit_test(test_gallerydl test_gallerydl.cpp)
target_compile_definitions(test_gallerydl PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
add_unit_test(test_losnimport test_losnimport.cpp)
add_unit_test(test_remotesource test_remotesource.cpp)
add_unit_test(test_strayresolve test_strayresolve.cpp)
set_tests_properties(test_strayresolve PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_downloadplan test_downloadplan.cpp)
add_unit_test(test_migrations test_migrations.cpp)
set_tests_properties(test_migrations PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_settings test_settings.cpp)
add_unit_test(test_configmove test_configmove.cpp)
set_tests_properties(test_configmove PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_favdb test_favdb.cpp)
add_unit_test(test_cachejanitor test_cachejanitor.cpp)
add_unit_test(test_cache test_cache.cpp)
set_tests_properties(test_cache PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_cachepolicy test_cachepolicy.cpp)
add_unit_test(test_stray test_stray.cpp)
set_tests_properties(test_cachepolicy test_stray PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_tagtypes test_tagtypes.cpp)
add_unit_test(test_tagcountcache test_tagcountcache.cpp)
add_unit_test(test_mediasize test_mediasize.cpp)
add_unit_test(test_tagsuggest test_tagsuggest.cpp)
add_unit_test(test_favicon test_favicon.cpp)
add_unit_test(test_sidecarrefresh test_sidecarrefresh.cpp)
add_unit_test(test_sidecarintegrity test_sidecarintegrity.cpp)
add_unit_test(test_thumbloader test_thumbloader.cpp)
target_compile_definitions(test_thumbloader PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
add_unit_test(test_gifview test_gifview.cpp)
target_compile_definitions(test_gifview PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
set_tests_properties(test_gifview PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_metathread test_metathread.cpp)
set_tests_properties(test_metathread PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_videopane test_videopane.cpp)
target_compile_definitions(test_videopane PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
set_tests_properties(test_videopane PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_index test_index.cpp)
add_unit_test(test_queryor test_queryor.cpp)
add_unit_test(test_tagcolors test_tagcolors.cpp)
add_unit_test(test_stats test_stats.cpp)
set_tests_properties(test_stats PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_multipick test_multipick.cpp)
set_tests_properties(test_multipick PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_gridwindow test_gridwindow.cpp ../src/icons.qrc)
if(EXISTS "${CMAKE_SOURCE_DIR}/web/dist/index.html")
    set_source_files_properties("${CMAKE_SOURCE_DIR}/web/dist/index.html"
        PROPERTIES QT_RESOURCE_ALIAS "index.html")
    qt_add_resources(test_gridwindow "share_web"
        PREFIX "/share"
        FILES "${CMAKE_SOURCE_DIR}/web/dist/index.html")
endif()
set_tests_properties(test_gridwindow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_nuuru test_nuuru.cpp)
add_unit_test(test_e621 test_e621.cpp)
add_unit_test(test_enginedetect test_enginedetect.cpp)
add_unit_test(test_shuushuu test_shuushuu.cpp)
add_unit_test(test_animepictures test_animepictures.cpp)
add_unit_test(test_philomena test_philomena.cpp)
set_tests_properties(test_philomena PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_commentmarks test_commentmarks.cpp)
add_unit_test(test_hybooru test_hybooru.cpp)
add_unit_test(test_postmeta test_postmeta.cpp)
add_unit_test(test_metatext test_metatext.cpp)
add_unit_test(test_mediafilter test_mediafilter.cpp)
add_unit_test(test_powsolver test_powsolver.cpp)
add_unit_test(test_settingsexport test_settingsexport.cpp)
add_unit_test(test_ugoira test_ugoira.cpp)
target_compile_definitions(test_ugoira PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
add_unit_test(test_tabbar test_tabbar.cpp)
set_tests_properties(test_tabbar PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_welcomepage test_welcomepage.cpp ../src/icons.qrc)
target_compile_definitions(test_welcomepage PRIVATE
    TESTFILES_DIR="${CMAKE_SOURCE_DIR}/tests/files")
set_tests_properties(test_welcomepage PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_theme test_theme.cpp)
if(APP_THEME_FILES)
    qt_add_resources(test_theme "test_theme_resources"
        PREFIX "/themes"
        BASE "${CMAKE_SOURCE_DIR}/assets/themes"
        FILES ${APP_THEME_FILES})
endif()
set_tests_properties(test_theme PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_unit_test(test_scanner test_scanner.cpp)
add_unit_test(test_security test_security.cpp)

# Locale catalogues: the .qm files lrelease writes into the build dir must
# load and translate, so a locale that is present but empty fails here
# instead of silently falling back to English at runtime.
add_unit_test(test_i18n test_i18n.cpp)
target_compile_definitions(test_i18n PRIVATE BOX_QM_DIR="${CMAKE_BINARY_DIR}")
add_dependencies(test_i18n Box_lrelease)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME check_translations
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/check_translations.py
                     ${CMAKE_SOURCE_DIR}/translations)
endif()
