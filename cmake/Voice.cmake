# what calls need, built once when cmake first configures with TEAMCORD_VOICE on, into the build
# folder: opus (the audio codec) and libdave (discord's end to end encryption for calls, DAVE,
# required for joining any call) with what it needs (mlspp, nlohmann_json, and BoringSSL on
# windows or the system's OpenSSL elsewhere). Shared libraries with C apis, built for release:
# a debug teamcord uses them fine, and their C++ and crypto never meet ours. Everything is
# pinned and hash checked.
#
# Gives the imported targets dave::dave and opus::opus, and VOICE_RUNTIME (the dlls or sos to ship).

set(DAVE_VERSION 1.3.0)
set(_dave_root "${CMAKE_BINARY_DIR}/_deps/dave")
set(_dave_prefix "${_dave_root}/install")
set(_dave_stamp "${_dave_prefix}/built-${DAVE_VERSION}-opus1.5.2")

function(_dave_fetch name url hash out_dir)
    set(archive "${_dave_root}/dl/${name}.archive")
    if(NOT EXISTS "${archive}")
        message(STATUS "libdave: downloading ${name}")
        file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH SHA256=${hash} STATUS st TLS_VERIFY ON)
        list(GET st 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${archive}")
            message(FATAL_ERROR "libdave: couldn't download ${url}: ${st}")
        endif()
    endif()
    set(dir "${_dave_root}/src/${name}")
    if(NOT EXISTS "${dir}")
        file(MAKE_DIRECTORY "${dir}")
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${dir}")
    endif()
    # archives hold one top folder
    file(GLOB inner LIST_DIRECTORIES true "${dir}/*")
    list(LENGTH inner n)
    if(n EQUAL 1 AND IS_DIRECTORY "${inner}")
        set(${out_dir} "${inner}" PARENT_SCOPE)
    else()
        set(${out_dir} "${dir}" PARENT_SCOPE)
    endif()
endfunction()

function(_dave_build name src)
    set(bin "${_dave_root}/build/${name}")
    set(gen -G "${CMAKE_GENERATOR}")
    if(CMAKE_GENERATOR_PLATFORM)
        list(APPEND gen -A "${CMAKE_GENERATOR_PLATFORM}")
    endif()
    if(CMAKE_GENERATOR_TOOLSET)
        list(APPEND gen -T "${CMAKE_GENERATOR_TOOLSET}")
    endif()
    message(STATUS "libdave: building ${name}, once")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${src}" -B "${bin}" ${gen}
                -DCMAKE_BUILD_TYPE=Release
                "-DCMAKE_INSTALL_PREFIX=${_dave_prefix}"
                "-DCMAKE_PREFIX_PATH=${_dave_prefix}"
                -DCMAKE_POSITION_INDEPENDENT_CODE=ON
                -DCMAKE_POLICY_VERSION_MINIMUM=3.5
                "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
                "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
                ${ARGN}
        RESULT_VARIABLE r OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "libdave: configuring ${name} failed:\n${out}")
    endif()
    # built, then installed on its own: with visual studio an install target built in parallel can
    # go looking for the dll before the link that makes it has finished
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${bin}" --config Release --parallel
        RESULT_VARIABLE r OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "libdave: building ${name} failed:\n${out}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --install "${bin}" --config Release
        RESULT_VARIABLE r OUTPUT_VARIABLE out ERROR_VARIABLE out)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "libdave: installing ${name} failed:\n${out}")
    endif()
endfunction()

if(NOT EXISTS "${_dave_stamp}")
    _dave_fetch(opus "https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz"
        65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1 opus_src)
    _dave_build(opus "${opus_src}" -DBUILD_SHARED_LIBS=ON -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF)

    _dave_fetch(json "https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz"
        d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d json_src)
    _dave_build(json "${json_src}" -DJSON_BuildTests=OFF -DJSON_Install=ON)

    if(WIN32)
        # no assembly, so no nasm needed. a call's worth of crypto doesn't miss it
        _dave_fetch(boringssl "https://github.com/google/boringssl/archive/refs/tags/0.20261020.0.tar.gz"
            fb43aac7fbd323c9dfa1f45fe92a1c01142433c05b23fe34f61d6ba8b13b642e bssl_src)
        _dave_build(boringssl "${bssl_src}" -DOPENSSL_NO_ASM=1 -DBUILD_TESTING=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL)
        set(_ssl_args
            "-DOPENSSL_ROOT_DIR=${_dave_prefix}"
            "-DOPENSSL_INCLUDE_DIR=${_dave_prefix}/include"
            "-DOPENSSL_CRYPTO_LIBRARY=${_dave_prefix}/lib/crypto.lib"
            "-DOPENSSL_SSL_LIBRARY=${_dave_prefix}/lib/ssl.lib"
            -DREQUIRE_BORINGSSL=ON)
    else()
        find_package(OpenSSL 3 REQUIRED)
        set(_ssl_args)
    endif()

    _dave_fetch(mlspp "https://github.com/cisco/mlspp/archive/1cc50a124a3bc4e143a787ec934280dc70c1034d.tar.gz"
        7a9d6318627e548903bc65c3dc5a4de4a90290983efea9a49af8561ed3f999f5 mlspp_src)
    # libdave doesn't use these two, as in its own build
    file(READ "${mlspp_src}/lib/CMakeLists.txt" _lib)
    string(REPLACE "add_subdirectory(mls_ds)\n" "" _lib "${_lib}")
    string(REPLACE "add_subdirectory(mls_vectors)\n" "" _lib "${_lib}")
    file(WRITE "${mlspp_src}/lib/CMakeLists.txt" "${_lib}")
    _dave_build(mlspp "${mlspp_src}" -DDISABLE_GREASE=ON -DMLS_CXX_NAMESPACE=mlspp -DTESTING=OFF ${_ssl_args})

    _dave_fetch(libdave "https://github.com/discord/libdave/archive/refs/tags/v${DAVE_VERSION}/cpp.tar.gz"
        2e01ec2fb5f0f47852198d17da49605b8800bc9712397068acbb3046306ed23d dave_src)
    # warnings are theirs to fix, not a reason for our build to fail
    file(READ "${dave_src}/cpp/CMakeLists.txt" _cm)
    string(REPLACE "/W4 /WX" "/W3" _cm "${_cm}")
    string(REPLACE "-Wall -pedantic -Wextra -Werror -Wimplicit-int-conversion" "-Wall" _cm "${_cm}")
    string(REPLACE "-Wall -pedantic -Wextra -Werror" "-Wall" _cm "${_cm}")
    file(WRITE "${dave_src}/cpp/CMakeLists.txt" "${_cm}")
    _dave_build(libdave "${dave_src}/cpp" -DBUILD_SHARED_LIBS=ON -DTESTING=OFF ${_ssl_args})

    file(WRITE "${_dave_stamp}" "")
endif()

# what got installed: dlls and import libraries on windows, .sos elsewhere
function(_voice_import target name)
    if(WIN32)
        file(GLOB dll "${_dave_prefix}/bin/*${name}*.dll")
        file(GLOB imp "${_dave_prefix}/lib/*${name}*.lib")
    else()
        file(GLOB dll "${_dave_prefix}/lib*/lib${name}.so" "${_dave_prefix}/lib*/lib${name}.so.*")
        set(imp "${dll}")
    endif()
    list(GET dll 0 dll)
    list(GET imp 0 imp)
    if(NOT dll OR NOT imp)
        message(FATAL_ERROR "voice: ${name} was built, but isn't where it should be in ${_dave_prefix}")
    endif()
    add_library(${target} SHARED IMPORTED GLOBAL)
    set_target_properties(${target} PROPERTIES
        IMPORTED_LOCATION "${dll}"
        INTERFACE_INCLUDE_DIRECTORIES "${_dave_prefix}/include")
    if(WIN32)
        set_target_properties(${target} PROPERTIES IMPORTED_IMPLIB "${imp}")
    endif()
    set(VOICE_RUNTIME ${VOICE_RUNTIME} "${dll}" PARENT_SCOPE)
    message(STATUS "voice: ${dll}")
endfunction()

set(VOICE_RUNTIME)
_voice_import(dave::dave dave)
_voice_import(opus::opus opus)

# rnnoise: noise suppression for the microphone (xiph's, a small recurrent network). plain C with
# its model in the release, compiled in here rather than built on its own
_dave_fetch(rnnoise "https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz"
    90fce4b00b9ff24c08dbfe31b82ffd43bae383d85c5535676d28b0a2b11c0d37 _rnnoise_src)
enable_language(C)
add_library(rnnoise STATIC
    "${_rnnoise_src}/src/denoise.c" "${_rnnoise_src}/src/rnn.c" "${_rnnoise_src}/src/pitch.c"
    "${_rnnoise_src}/src/kiss_fft.c" "${_rnnoise_src}/src/celt_lpc.c" "${_rnnoise_src}/src/nnet.c"
    "${_rnnoise_src}/src/nnet_default.c" "${_rnnoise_src}/src/parse_lpcnet_weights.c"
    "${_rnnoise_src}/src/rnnoise_data.c" "${_rnnoise_src}/src/rnnoise_tables.c")
# its plain C path (what msvc takes) includes opus's os_support.h, which the release doesn't have:
# all it wants from it is OPUS_CLEAR
file(WRITE "${_dave_root}/rnnoise-shim/os_support.h"
    "#pragma once\n#include <string.h>\n#define OPUS_CLEAR(dst, n) (memset((dst), 0, (n) * sizeof(*(dst))))\n")
target_include_directories(rnnoise PUBLIC "${_rnnoise_src}/include" PRIVATE "${_rnnoise_src}/src" "${_dave_root}/rnnoise-shim")
# linked in, nothing to export or import
target_compile_definitions(rnnoise PUBLIC "RNNOISE_EXPORT=" PRIVATE _USE_MATH_DEFINES)
set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(rnnoise PRIVATE /W0)
else()
    target_compile_options(rnnoise PRIVATE -w)
    target_link_libraries(rnnoise PRIVATE m)
endif()
add_library(rnnoise::rnnoise ALIAS rnnoise)
