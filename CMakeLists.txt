cmake_minimum_required(VERSION 3.21)
project(teamcord VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Svg Network WebSockets)
qt_standard_project_setup()

# calls: voice channels and dm calls. needs opus and libdave, downloaded and built once on the
# first configure (see cmake/Voice.cmake). -DTEAMCORD_VOICE=OFF builds without calls and without
# downloading them
option(TEAMCORD_VOICE "Voice calls (downloads and builds opus and libdave once)" ON)

file(GLOB_RECURSE TEAMCORD_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)
if(NOT TEAMCORD_VOICE)
    list(FILTER TEAMCORD_SOURCES EXCLUDE REGEX "/src/voice/")
endif()

qt_add_executable(teamcord WIN32 ${TEAMCORD_SOURCES})
target_include_directories(teamcord PRIVATE src)

qt_add_resources(teamcord "ui"
    PREFIX "/ui"
    BASE resources
    FILES resources/arrow-down.svg resources/arrow-up.svg resources/check.svg resources/radio.svg
          resources/emoji.txt
          resources/licenses/boringssl.txt resources/licenses/brotli.txt resources/licenses/cares.txt resources/licenses/curl-impersonate.txt resources/licenses/curl.txt resources/licenses/lgpl-3.0.txt resources/licenses/nghttp2.txt resources/licenses/nghttp3.txt resources/licenses/ngtcp2.txt resources/licenses/qtkeychain.txt resources/licenses/unicode.txt resources/licenses/zlib.txt resources/licenses/zstd.txt
          resources/licenses/opus.txt resources/licenses/libdave.txt resources/licenses/mlspp.txt resources/licenses/nlohmann-json.txt resources/licenses/rnnoise.txt)
# our own licence, for help > third-party licenses
qt_add_resources(teamcord "license"
    PREFIX "/license"
    FILES LICENSE)
target_link_libraries(teamcord PRIVATE Qt6::Widgets Qt6::Svg Qt6::Network Qt6::WebSockets)
# zlib for the compressed gateway: windows qt carries its own (exported from QtCore), linux has the system one
if(WIN32)
    find_package(Qt6 REQUIRED COMPONENTS ZlibPrivate)
    target_link_libraries(teamcord PRIVATE Qt6::ZlibPrivate)
else()
    find_package(ZLIB REQUIRED)
    target_link_libraries(teamcord PRIVATE ZLIB::ZLIB)
endif()

if(MSVC)
    target_compile_options(teamcord PRIVATE /utf-8 /W3 /permissive-)
endif()

if(TEAMCORD_VOICE)
    include(cmake/Voice.cmake)
    find_package(Qt6 REQUIRED COMPONENTS Multimedia MultimediaWidgets)
    target_link_libraries(teamcord PRIVATE Qt6::Multimedia Qt6::MultimediaWidgets dave::dave opus::opus rnnoise::rnnoise)
    target_compile_definitions(teamcord PRIVATE TEAMCORD_VOICE=1)
    # dave.h would mark its functions as exported, they're imported from the dll here
    if(WIN32)
        target_compile_definitions(teamcord PRIVATE "DAVE_EXPORT=__declspec(dllimport)")
    endif()
    if(NOT WIN32)
        find_package(OpenSSL 3 REQUIRED)
        target_link_libraries(teamcord PRIVATE OpenSSL::Crypto)
    else()
        target_link_libraries(teamcord PRIVATE bcrypt)
    endif()
    # watching streams: windows decodes h264 itself (media foundation). elsewhere the system's
    # ffmpeg if it's there (libavcodec-dev / ffmpeg-devel), without it streams can't be watched
    if(WIN32)
        find_package(Qt6 REQUIRED COMPONENTS MultimediaPrivate)
        target_link_libraries(teamcord PRIVATE mfplat mfuuid wmcodecdspuuid ole32 mmdevapi dwmapi Qt6::MultimediaPrivate)
    else()
        find_package(PkgConfig)
        if(PkgConfig_FOUND)
            pkg_check_modules(AVCODEC IMPORTED_TARGET libavcodec libavutil)
        endif()
        if(AVCODEC_FOUND)
            target_link_libraries(teamcord PRIVATE PkgConfig::AVCODEC)
            target_compile_definitions(teamcord PRIVATE TEAMCORD_HAVE_AVCODEC=1)
        else()
            message(STATUS "libavcodec not found: streams can't be watched in this build")
        endif()
    endif()
    # next to the exe, like the curl dll
    foreach(_lib IN LISTS VOICE_RUNTIME)
        add_custom_command(TARGET teamcord POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_lib}" "$<TARGET_FILE_DIR:teamcord>"
            VERBATIM)
    endforeach()
    # the codec and the encryption load when a call starts, not with the window (qt's own
    # libraries can't be delay loaded, they export data)
    if(MSVC)
        target_link_options(teamcord PRIVATE "/DELAYLOAD:libdave.dll" "/DELAYLOAD:opus.dll")
        target_link_libraries(teamcord PRIVATE delayimp)
    endif()
endif()

# qtkeychain: the saved token goes in the os credential store (credential manager on
# windows, secret service on linux, keychain on macos). pinned and hash checked, built static
include(FetchContent)
FetchContent_Declare(qtkeychain
    URL https://github.com/frankosterfeld/qtkeychain/archive/refs/tags/0.17.0.tar.gz
    URL_HASH SHA256=3b85c3929034b0a99da777130c34d99f006fcd3a9d56564159399a33fee0e504
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TRANSLATIONS OFF)
set(BUILD_TEST_APPLICATION OFF)
FetchContent_MakeAvailable(qtkeychain)
# the generated export header assumes a dll unless told otherwise
target_compile_definitions(qt6keychain PUBLIC QT6KEYCHAIN_STATIC_DEFINE)
target_link_libraries(teamcord PRIVATE qt6keychain)

# libcurl-impersonate: all network traffic goes through it so the tls and http/2
# fingerprint match chrome. prebuilt release, pinned and hash checked
set(CURL_IMPERSONATE_VERSION v2.3.2)
if(WIN32)
    set(_ci_platform x86_64-win32)
    set(_ci_sha256 4c416b5e50716199c4f6541b660fdada9a049cd0bdb72e92bdee4d4da27d39db)
    set(_ci_lib lib/libcurl-impersonate.dll)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    set(_ci_platform x86_64-linux-gnu)
    set(_ci_sha256 7716be1ec87f13ecc776c211003bd1122c345287829b1f18a494a5467c90ab1e)
    set(_ci_lib libcurl-impersonate.so.4)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(_ci_platform aarch64-linux-gnu)
    set(_ci_sha256 1cb74a3b5103df020c252f9efef5a779c87380ee6244b365a90a0e4f7086864e)
    set(_ci_lib libcurl-impersonate.so.4)
else()
    message(FATAL_ERROR "no libcurl-impersonate build set up for ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
endif()

set(_ci_asset "libcurl-impersonate-${CURL_IMPERSONATE_VERSION}.${_ci_platform}.tar.gz")
set(_ci_dir "${CMAKE_BINARY_DIR}/_deps/curl-impersonate-${CURL_IMPERSONATE_VERSION}-${_ci_platform}")
if(NOT EXISTS "${_ci_dir}/${_ci_lib}")
    file(DOWNLOAD
        "https://github.com/lexiforest/curl-impersonate/releases/download/${CURL_IMPERSONATE_VERSION}/${_ci_asset}"
        "${CMAKE_BINARY_DIR}/_deps/${_ci_asset}"
        EXPECTED_HASH SHA256=${_ci_sha256}
        TLS_VERIFY ON)
    file(ARCHIVE_EXTRACT INPUT "${CMAKE_BINARY_DIR}/_deps/${_ci_asset}" DESTINATION "${_ci_dir}")
endif()

add_library(curl_impersonate SHARED IMPORTED)
set_target_properties(curl_impersonate PROPERTIES
    IMPORTED_LOCATION "${_ci_dir}/${_ci_lib}"
    INTERFACE_INCLUDE_DIRECTORIES "${_ci_dir}/include")
if(WIN32)
    set_target_properties(curl_impersonate PROPERTIES IMPORTED_IMPLIB "${_ci_dir}/lib/libcurl-impersonate_imp.lib")
endif()
target_link_libraries(teamcord PRIVATE curl_impersonate)
# next to the exe so it runs from the build folder. on linux the rpath points there
add_custom_command(TARGET teamcord POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_ci_dir}/${_ci_lib}" "$<TARGET_FILE_DIR:teamcord>"
    VERBATIM)
if(UNIX)
    set_target_properties(teamcord PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endif()

# copy the qt dlls and plugins next to the exe so it runs without qt on PATH
if(WIN32)
    get_target_property(_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_qt_bin "${_qmake}" DIRECTORY)
    find_program(WINDEPLOYQT windeployqt HINTS "${_qt_bin}" REQUIRED)
    add_custom_command(TARGET teamcord POST_BUILD
        COMMAND "${WINDEPLOYQT}" --no-translations --no-opengl-sw --no-system-d3d-compiler
                --no-compiler-runtime "$<TARGET_FILE:teamcord>"
        COMMENT "Deploying Qt runtime"
        VERBATIM)
endif()
