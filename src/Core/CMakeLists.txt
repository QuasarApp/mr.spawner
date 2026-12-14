#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The Core module is the main implementation of all project functions.
# It is built against Qt Core, the base dependency of the project.

set(CURRENT_PROJECT "Core")
add_definitions(-DCORE_LIBRARY)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

set(PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/public")

# Core is built as a SHARED library: the mrspawner executable links it and
# the plugins that need the project functions (the AgentLoop plugin links the
# Agent implementation of the agent loop) link the same library, so the
# process keeps a single copy of Core instead of a static copy inside every
# plugin next to the copy of the executable. The CORE_EXPORT macro of
# src/public/Core/global.h marks the exported classes of the library.
add_library(${CURRENT_PROJECT} SHARED ${SOURCE_CPP})

# Core implements the public interfaces of the project and is built
# against Qt Core, the base dependency of the project.
target_link_libraries(${CURRENT_PROJECT} PUBLIC Interfaces Qt${QT_VERSION_MAJOR}::Core)

# The header and the implementation file of one Core class live in the
# same folder (src/public/Core/), so the module has a single source
# folder and a single include directory.
target_include_directories(${CURRENT_PROJECT} PUBLIC ${PUBLIC_INCLUDE_DIR})

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/src/public/Core/global.h")