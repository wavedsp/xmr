cmake_minimum_required(VERSION 3.24)
# The version is set only in src/version.h.
file(STRINGS src/version.h XMR_VERSION_LINES REGEX "^#define XMR_VERSION_(MAJOR|MINOR|PATCH) +[0-9]+")
string(REGEX REPLACE ".*MAJOR +([0-9]+).*MINOR +([0-9]+).*PATCH +([0-9]+).*" "\\1.\\2.\\3" XMR_VERSION "${XMR_VERSION_LINES}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/version.h)
project(xmr VERSION ${XMR_VERSION} LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTKMM REQUIRED IMPORTED_TARGET gtkmm-4.0)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)
pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET fontconfig)
pkg_check_modules(POPPLER REQUIRED IMPORTED_TARGET poppler-glib cairo)
find_package(ZLIB REQUIRED)
include(GNUInstallDirs)

# MD4C, pinned to the same commit and hash as WinMR.
include(FetchContent)
FetchContent_Declare(md4c
    URL https://codeload.github.com/mity/md4c/tar.gz/7fc1815a5eeba2af7d6120a76202bf59f3b6e6e4
    URL_HASH SHA256=924d9a5443b7fa44a341feb027ae7bfd5db7696278920b17474799dce06ed959
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR unused
)
FetchContent_MakeAvailable(md4c)
add_library(xmr_parser STATIC
    "${md4c_SOURCE_DIR}/src/md4c.c"
    "${md4c_SOURCE_DIR}/src/entity.c"
)
target_include_directories(xmr_parser PUBLIC "${md4c_SOURCE_DIR}/src")
set_target_properties(xmr_parser PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(XMR_WARNINGS $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>)

add_library(xmr_core STATIC
    src/core/MdDocument.cpp
    src/core/Highlight.cpp
    src/core/Emoji.cpp
    src/core/Chapters.cpp
    src/core/Epub.cpp
    src/core/Dictionary.cpp
    src/core/PdfEngine.cpp
    src/core/PdfText.cpp
    src/core/PdfTitle.cpp
    src/core/PdfTextWorker.cpp
)
target_include_directories(xmr_core PUBLIC src)
target_link_libraries(xmr_core PUBLIC xmr_parser PkgConfig::GLIB PkgConfig::POPPLER
    PRIVATE PkgConfig::FONTCONFIG ZLIB::ZLIB)
target_compile_options(xmr_core PRIVATE ${XMR_WARNINGS})

add_executable(xmr
    src/main.cpp
    src/XmrApp.cpp
    src/HelpWindow.cpp
    src/PdfView.cpp
    src/TranslatePopup.cpp
    src/BookPictures.cpp
)
target_include_directories(xmr PRIVATE src)
target_link_libraries(xmr PRIVATE xmr_core PkgConfig::GTKMM)
target_compile_definitions(xmr PRIVATE
    XMR_INSTALL_ASSET_DIR="${CMAKE_INSTALL_FULL_DATADIR}/xmr/assets"
)
target_compile_options(xmr PRIVATE ${XMR_WARNINGS})

option(XMR_DICTIONARY "Download the Chinese-English dictionary for translation" ON)
if(XMR_DICTIONARY)
    include(cmake/Dictionary.cmake)
    install(DIRECTORY "${XMR_DICTIONARY_DIR}/" DESTINATION ${CMAKE_INSTALL_DATADIR}/xmr/assets/dictionary OPTIONAL)
endif()

install(TARGETS xmr RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY assets/ DESTINATION ${CMAKE_INSTALL_DATADIR}/xmr/assets)
install(
    FILES data/org.tianwang.xmr.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
)
install(
    DIRECTORY assets/icons/hicolor/
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor
)
install(
    FILES LICENSE THIRD_PARTY_NOTICES.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR}
)

# GNOME Shell only rescans an icon theme when its top directory changes, so a new icon in an existing
# hicolor folder stays invisible until the next login. Refresh the theme and desktop database
# (skipped for staged DESTDIR/package builds, whose package manager triggers do this).
install(CODE "
if(\"\$ENV{DESTDIR}\" STREQUAL \"\")
    set(_hicolor \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/icons/hicolor\")
    find_program(_icon_cache gtk-update-icon-cache)
    if(EXISTS \"\${_hicolor}/icon-theme.cache\" AND _icon_cache)
        execute_process(COMMAND \"\${_icon_cache}\" -q -f -t \"\${_hicolor}\")
    else()
        file(TOUCH_NOCREATE \"\${_hicolor}\")
    endif()
    find_program(_desktop_database update-desktop-database)
    if(_desktop_database)
        execute_process(COMMAND \"\${_desktop_database}\" -q \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/applications\")
    endif()
endif()")

# Lets the program find its icon when run straight from the build tree.
add_custom_command(TARGET xmr POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_SOURCE_DIR}/assets"
            "$<TARGET_FILE_DIR:xmr>/assets"
)
if(XMR_DICTIONARY AND EXISTS "${XMR_DICTIONARY_DIR}")
    add_custom_command(TARGET xmr POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${XMR_DICTIONARY_DIR}"
                "$<TARGET_FILE_DIR:xmr>/assets/dictionary"
    )
endif()

include(CTest)
if(BUILD_TESTING)
    configure_file(tests/fonts.conf.in "${CMAKE_BINARY_DIR}/tests/fonts.conf" @ONLY)
    foreach(test IN ITEMS Document Epub Dictionary Pdf)
        string(TOLOWER ${test} name)
        add_executable(xmr_${name}_tests tests/${test}Tests.cpp)
        target_link_libraries(xmr_${name}_tests PRIVATE xmr_core)
        target_compile_options(xmr_${name}_tests PRIVATE ${XMR_WARNINGS})
        target_compile_definitions(xmr_${name}_tests PRIVATE XMR_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
    endforeach()
    target_link_libraries(xmr_pdf_tests PRIVATE ZLIB::ZLIB)
    if(XMR_DICTIONARY AND EXISTS "${XMR_DICTIONARY_DIR}/cedict_ts.u8")
        target_compile_definitions(xmr_dictionary_tests PRIVATE XMR_CEDICT="${XMR_DICTIONARY_DIR}/cedict_ts.u8")
    endif()
    add_test(NAME markdown_rendering COMMAND xmr_document_tests)
    add_test(NAME epub_reading COMMAND xmr_epub_tests)
    set_tests_properties(epub_reading PROPERTIES ENVIRONMENT "FONTCONFIG_FILE=${CMAKE_BINARY_DIR}/tests/fonts.conf")
    add_test(NAME dictionary_lookup COMMAND xmr_dictionary_tests)
    add_test(NAME pdf_reading COMMAND xmr_pdf_tests)
endif()
