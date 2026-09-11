cmake_minimum_required(VERSION 3.21)
project(teamcord VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Svg Network WebSockets)
qt_standard_project_setup()

file(GLOB_RECURSE TEAMCORD_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)

qt_add_executable(teamcord WIN32 ${TEAMCORD_SOURCES})
target_include_directories(teamcord PRIVATE src)

qt_add_resources(teamcord "ui"
    PREFIX "/ui"
    BASE resources
    FILES resources/arrow-down.svg resources/arrow-up.svg resources/check.svg resources/radio.svg)
target_link_libraries(teamcord PRIVATE Qt6::Widgets Qt6::Svg Qt6::Network Qt6::WebSockets)
target_link_libraries(teamcord PRIVATE crypt32) # dpapi for the saved token

if(MSVC)
    target_compile_options(teamcord PRIVATE /utf-8 /W3 /permissive-)
endif()

# libcurl-impersonate: all network traffic goes through it so the tls and http/2
# fingerprint match chrome. prebuilt release, pinned and hash checked
set(CURL_IMPERSONATE_VERSION v2.3.2)
if(WIN32)
    set(_ci_asset "libcurl-impersonate-${CURL_IMPERSONATE_VERSION}.x86_64-win32.tar.gz")
    set(_ci_sha256 4c416b5e50716199c4f6541b660fdada9a049cd0bdb72e92bdee4d4da27d39db)
    set(_ci_dir "${CMAKE_BINARY_DIR}/_deps/curl-impersonate-${CURL_IMPERSONATE_VERSION}")
    if(NOT EXISTS "${_ci_dir}/lib/libcurl-impersonate_imp.lib")
        file(DOWNLOAD
            "https://github.com/lexiforest/curl-impersonate/releases/download/${CURL_IMPERSONATE_VERSION}/${_ci_asset}"
            "${CMAKE_BINARY_DIR}/_deps/${_ci_asset}"
            EXPECTED_HASH SHA256=${_ci_sha256}
            TLS_VERIFY ON)
        file(ARCHIVE_EXTRACT INPUT "${CMAKE_BINARY_DIR}/_deps/${_ci_asset}" DESTINATION "${_ci_dir}")
    endif()

    add_library(curl_impersonate SHARED IMPORTED)
    set_target_properties(curl_impersonate PROPERTIES
        IMPORTED_LOCATION "${_ci_dir}/lib/libcurl-impersonate.dll"
        IMPORTED_IMPLIB "${_ci_dir}/lib/libcurl-impersonate_imp.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${_ci_dir}/include")
    target_link_libraries(teamcord PRIVATE curl_impersonate)
    add_custom_command(TARGET teamcord POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_ci_dir}/lib/libcurl-impersonate.dll" "$<TARGET_FILE_DIR:teamcord>"
        VERBATIM)
else()
    message(FATAL_ERROR "only windows builds are set up so far")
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
