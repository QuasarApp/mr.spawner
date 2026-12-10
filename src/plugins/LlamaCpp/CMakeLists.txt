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
# guaranteed to be installed on the target system.
#
# libarchive is the only dependency the plugin declares: its CMake does
# not vendor the libraries of the optional formats it supports (it runs
# find_package() for every one of them - see the ENABLE_ZLIB/LZ4/LZMA/...
# options below), so the gzip/deflate support of the release archives is
# provided by the zlib git submodule of the project through the own
# FindZLIB run of libarchive (the ZLIB_INCLUDE_DIR/ZLIB_LIBRARY variables
# below). The submodule targets are built as static libraries and are
# linked into the plugin transitively through archive_static.
#
# The options below keep the libarchive build minimal (the library only,
# no command line tools, no tests, no install rules, no optional
# compression/crypto backends). They are set as NORMAL variables of this
# directory scope (not as global cache entries with FORCE): the libarchive
# CMakeLists runs with the CMP0077 NEW policy of its own
# cmake_minimum_required(VERSION 3.17), so its option() calls see the
# normal variables of the enclosing scope and do NOT create or overwrite
# the cache entries - the generic global options of the project (and of
# the other subprojects) stay untouched.
set(ENABLE_TEST OFF)
set(ENABLE_INSTALL OFF)
set(ENABLE_WERROR OFF)
set(ENABLE_COVERAGE OFF)
set(ENABLE_TAR OFF)
set(ENABLE_TAR_SHARED OFF)
set(ENABLE_CPIO OFF)
set(ENABLE_CPIO_SHARED OFF)
set(ENABLE_CAT OFF)
set(ENABLE_CAT_SHARED OFF)
set(ENABLE_UNZIP OFF)
set(ENABLE_UNZIP_SHARED OFF)
set(ENABLE_XATTR OFF)
set(ENABLE_ACL OFF)
set(ENABLE_ICONV OFF)
set(ENABLE_LIBB2 OFF)
set(ENABLE_LZ4 OFF)
set(ENABLE_LZMA OFF)
set(ENABLE_ZSTD OFF)
set(ENABLE_LZO OFF)
set(ENABLE_LIBXML2 OFF)
set(ENABLE_BSDXML OFF)
set(ENABLE_EXPAT OFF)
set(ENABLE_PCREPOSIX OFF)
set(ENABLE_PCRE2POSIX OFF)
# ENABLE_LIBGCC stays ON: the libarchive CMakeLists raises a FATAL_ERROR
# ("libgcc not found.") in the POSIX regex fallback branch when it is
# OFF and the platform libc has no regcomp (the Windows cross builds).
# The library itself does not use the POSIX regular expressions (only
# the disabled tar command line tool does), so finding libgcc there is
# harmless.
set(ENABLE_LIBGCC ON)
set(ENABLE_MBEDTLS OFF)
set(ENABLE_NETTLE OFF)
set(ENABLE_OPENSSL OFF)
set(ENABLE_MD OFF)
set(ENABLE_CNG OFF)

# The submodules of the plugin are added with EXCLUDE_FROM_ALL: only the
# static targets that are linked into the plugin (archive_static and its
# zlibstatic dependency) are built, the shared variants of the two
# libraries stay out of the default build. BUILD_SHARED_LIBS is not used
# anywhere in the project: the target type of the plugin is set by the
# qt_add_library() command below and the submodule targets are static by
# their own definition.
get_filename_component(MRSPAWNER_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../.. ABSOLUTE)

add_subdirectory(${MRSPAWNER_REPO_ROOT}/submodules/zlib
                 ${CMAKE_BINARY_DIR}/submodules/zlib EXCLUDE_FROM_ALL)

# The zlib of the libarchive build: the FindZLIB module of libarchive is
# pointed at the bundled zlib (the zlib.h of the submodule source tree and
# the zlibstatic target that is built from it), so libarchive gets the
# gzip/deflate support on every platform (the Windows runners have no
# system zlib). Both values are NORMAL variables of this directory scope
# (no cache entries are written and no global option of the project is
# overwritten): the libarchive CMakeLists runs in the subdirectory scope
# that inherits them, its find_package(ZLIB) sees the values and skips
# its own search, and the ZLIB_LIBRARIES list of FindZLIB takes the
# zlibstatic target name - target_link_libraries() of libarchive links
# that target, so its PUBLIC include directories (the source directory
# with zlib.h and the build directory with the generated zconf.h) and the
# build order propagate to the libarchive targets and to the plugin.
set(ZLIB_INCLUDE_DIR "${MRSPAWNER_REPO_ROOT}/submodules/zlib")
set(ZLIB_LIBRARY "zlibstatic")

add_subdirectory(${MRSPAWNER_REPO_ROOT}/submodules/libarchive
                 ${CMAKE_BINARY_DIR}/submodules/libarchive EXCLUDE_FROM_ALL)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

# The plugin target is created with the qt_add_library() command of Qt: it
# chooses the target type (the MODULE keyword of a plugin library) and it
# runs the Qt target finalization (the AUTOMOC/AUTOUIC/AUTORCC handling of
# the Qt headers and the plugin metadata) of the target.
qt_add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarAppLib configuration system (the QuasarAppUtils::Settings service
# provides the llamaCpp* settings of the plugin), the libarchive static
# library (the release archive extraction; its gzip/deflate support comes
# with the bundled zlibstatic target that libarchive links) and Qt Core
# and Qt Network.
target_link_libraries(${CURRENT_PROJECT} PRIVATE
    Interfaces QuasarApp archive_static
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
