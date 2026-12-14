#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The Interfaces module is a super lightweight library. It contains all the
# public interfaces of the project. It has no project dependencies and is
# built against Qt Core, the base dependency of the project.

set(CURRENT_PROJECT "Interfaces")

# The library build defines INTERFACES_LIBRARY, so the classes of the module
# are exported from the shared library (see src/public/Interfaces/global.h);
# the consumers of the library (the mrspawner executable, the plugins and the
# tests) import them.
add_definitions(-DINTERFACES_LIBRARY)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

set(PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/public")

# The interfaces are built as a SHARED library: the mrspawner executable and
# every plugin of the project use the same interfaces, so the process keeps a
# single copy of them (the Q_OBJECT/Q_INTERFACES registration of the project
# and the metatypes of the interface classes) instead of a copy inside every
# plugin next to the copy of the executable.
add_library(${CURRENT_PROJECT} SHARED ${SOURCE_CPP})

target_link_libraries(${CURRENT_PROJECT} PUBLIC Qt${QT_VERSION_MAJOR}::Core)

target_include_directories(${CURRENT_PROJECT} PUBLIC ${PUBLIC_INCLUDE_DIR})
