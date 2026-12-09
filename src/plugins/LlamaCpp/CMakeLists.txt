#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The LlamaCpp module is the llama.cpp inference plugin of the Mr.Spawner
# agent. It is a Qt plugin library (a MODULE target) that implements the
# IPlugin and the IProtocolProvider interfaces: the plugin manager loads it
# at run time and registers the llama_cpp network protocol (the
# INetworkProtocol implementation of the plugin) with the protocol manager.

set(CURRENT_PROJECT "LlamaCpp")

# The plugin talks to the llama.cpp server over HTTP, so the Qt Network
# component (QNetworkAccessManager) is required in addition to Qt Core.
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)

# The tar archive support of the plugin: the llama.cpp release archives
# (.tar.gz on Linux/macOS, .zip on Windows) are extracted with the
# libarchive library instead of the system tar tool, which is not
# guaranteed to be installed on the target system. libarchive and its
# gzip/deflate dependency zlib are git submodules of the project and are
# built as static libraries that are linked into the plugin module.
#
# The options below keep the libarchive build minimal (the library only,
# no command line tools, no tests, no install rules, no optional
# compression/crypto backends); they are set as cache variables with
# FORCE because the option() calls of the libarchive CMakeLists run with
# the CMP0077 policy of their own cmake_minimum_required scope.
set(ENABLE_TEST OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_WERROR OFF CACHE BOOL "" FORCE)
set(ENABLE_COVERAGE OFF CACHE BOOL "" FORCE)
set(ENABLE_TAR OFF CACHE BOOL "" FORCE)
set(ENABLE_TAR_SHARED OFF CACHE BOOL "" FORCE)
set(ENABLE_CPIO OFF CACHE BOOL "" FORCE)
set(ENABLE_CPIO_SHARED OFF CACHE BOOL "" FORCE)
set(ENABLE_CAT OFF CACHE BOOL "" FORCE)
set(ENABLE_CAT_SHARED OFF CACHE BOOL "" FORCE)
set(ENABLE_UNZIP OFF CACHE BOOL "" FORCE)
set(ENABLE_UNZIP_SHARED OFF CACHE BOOL "" FORCE)
set(ENABLE_XATTR OFF CACHE BOOL "" FORCE)
set(ENABLE_ACL OFF CACHE BOOL "" FORCE)
set(ENABLE_ICONV OFF CACHE BOOL "" FORCE)
set(ENABLE_LIBB2 OFF CACHE BOOL "" FORCE)
set(ENABLE_LZ4 OFF CACHE BOOL "" FORCE)
set(ENABLE_LZMA OFF CACHE BOOL "" FORCE)
set(ENABLE_ZSTD OFF CACHE BOOL "" FORCE)
set(ENABLE_LZO OFF CACHE BOOL "" FORCE)
set(ENABLE_LIBXML2 OFF CACHE BOOL "" FORCE)
set(ENABLE_BSDXML OFF CACHE BOOL "" FORCE)
set(ENABLE_EXPAT OFF CACHE BOOL "" FORCE)
set(ENABLE_PCREPOSIX OFF CACHE BOOL "" FORCE)
set(ENABLE_PCRE2POSIX OFF CACHE BOOL "" FORCE)
# ENABLE_LIBGCC stays ON: the libarchive CMakeLists raises a FATAL_ERROR
# ("libgcc not found.") in the POSIX regex fallback branch when it is
# OFF and the platform libc has no regcomp (the Windows cross builds).
# The library itself does not use the POSIX regular expressions (only
# the disabled tar command line tool does), so finding libgcc there is
# harmless.
set(ENABLE_LIBGCC ON CACHE BOOL "" FORCE)
set(ENABLE_MBEDTLS OFF CACHE BOOL "" FORCE)
set(ENABLE_NETTLE OFF CACHE BOOL "" FORCE)
set(ENABLE_OPENSSL OFF CACHE BOOL "" FORCE)
set(ENABLE_MD OFF CACHE BOOL "" FORCE)
set(ENABLE_CNG OFF CACHE BOOL "" FORCE)

# BUILD_SHARED_LIBS is scoped to the plugin subdirectory (a normal
# variable): libarchive builds only its static archive_static target and
# the Qt libraries of the project keep their explicit library types.
set(BUILD_SHARED_LIBS OFF)

# The zlib submodule is built as a static library (zlibstatic) and the
# FindZLIB module of libarchive is pointed at it (the bundled zlib.h and
# the built zlibstatic library), so libarchive gets the gzip support on
# every platform (the Windows runners have no system zlib). The paths are
# resolved against the repository root (not CMAKE_SOURCE_DIR) so the
# module also works when the project is embedded in another project.
#
# The ZLIB_LIBRARY value is the zlibstatic target name (not a file path
# and not the $<TARGET_FILE:zlibstatic> generator expression): the
# libarchive CMake runs try_compile checks with ZLIB_LIBRARY at configure
# time (the ZLIB_WINAPI/ZLIB_DLL checks on Windows) and a generator
# expression there fails the check project generation ("No target
# zlibstatic"); with the target name, target_link_libraries() of
# libarchive links the zlibstatic target, so its PUBLIC include
# directories (the source directory with zlib.h and the build directory
# with the generated zconf.h) and the build order propagate to the
# libarchive targets.
get_filename_component(MRSPAWNER_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)

add_subdirectory(${MRSPAWNER_REPO_ROOT}/submodules/zlib ${CMAKE_BINARY_DIR}/submodules/zlib)

set(ZLIB_INCLUDE_DIR "${MRSPAWNER_REPO_ROOT}/submodules/zlib"
    CACHE FILEPATH "The bundled zlib headers of the Mr.Spawner build" FORCE)
set(ZLIB_LIBRARY "zlibstatic"
    CACHE FILEPATH "The bundled zlib target of the Mr.Spawner build" FORCE)

add_subdirectory(${MRSPAWNER_REPO_ROOT}/submodules/libarchive ${CMAKE_BINARY_DIR}/submodules/libarchive)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarAppLib configuration system (the QuasarAppUtils::Settings service
# provides the llamaCpp* settings of the plugin), the libarchive static
# library with its bundled zlib (the release archive extraction) and Qt
# Core and Qt Network.
target_link_libraries(${CURRENT_PROJECT} PRIVATE
    Interfaces QuasarApp archive_static zlibstatic
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-llamacpp.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-llamacpp"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
