cmake_minimum_required(VERSION 3.21)
project(teamcord VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Svg Network)
qt_standard_project_setup()

file(GLOB_RECURSE TEAMCORD_SOURCES CONFIGURE_DEPENDS src/*.cpp src/*.h)

qt_add_executable(teamcord WIN32 ${TEAMCORD_SOURCES})
target_include_directories(teamcord PRIVATE src)

qt_add_resources(teamcord "ui"
    PREFIX "/ui"
    BASE resources
    FILES resources/arrow-down.svg resources/arrow-up.svg resources/check.svg resources/radio.svg)
target_link_libraries(teamcord PRIVATE Qt6::Widgets Qt6::Svg Qt6::Network)

if(MSVC)
    target_compile_options(teamcord PRIVATE /utf-8 /W3 /permissive-)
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
