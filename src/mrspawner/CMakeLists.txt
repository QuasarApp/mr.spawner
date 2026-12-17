#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The mrspawner module is the CLI tool for running the agent.
# It depends on all project modules except tests.

set(CURRENT_PROJECT "mrspawner")

file(GLOB_RECURSE SOURCE_CPP
    "*.cpp" "*.h"
)

set(PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(${CURRENT_PROJECT} ${SOURCE_CPP})

# The mrspawner executable is linked against the QuasarAppLib static
# library (the QuasarApp target). The QuasarAppUtils::Config class of
# this library is the main system of configuration of the console app.
target_link_libraries(${CURRENT_PROJECT} PUBLIC Core Interfaces QuasarApp)

target_include_directories(${CURRENT_PROJECT} PUBLIC ${PUBLIC_INCLUDE_DIR})

# Prepare the distribution package of the mrspawner CLI. The package names
# are exported to the GitHub Actions environment, see the
# .github/workflows/cmake-multi-platform-build.yml release action.

SET(TARGET_DIR "${CMAKE_SOURCE_DIR}/Distro")
file(MAKE_DIRECTORY ${TARGET_DIR})

set(MRSPAWNER_DISTRO_NAME "mrspawner_${MRSPAWNER_VERSION}")
set(MRSPAWNER_DISTRO_FULL_NAME "${MRSPAWNER_DISTRO_NAME}_${CMAKE_SYSTEM_NAME}_${CMAKE_SYSTEM_PROCESSOR}")

# The AppImage and the Qt Installer Framework (qtifw) distribution
# packages (issue #56): both backends are configured through the deploy
# json (deploy/mrspawner.json.in) via the CMake variables below.
# - The appimage backend of CQtDeployer creates the AppImage package on
#   the Linux hosts only (the appimagetool backend is Linux-only).
# - The qtifw backend creates the .run installer on Linux and the .exe
#   installer on Windows; the qifOut value must carry the platform-
#   specific suffix (the binarycreator appends the ".exe" suffix only
#   when it is missing, and the Linux backend adds no suffix at all).
# - On the macOS hosts the qtifw backend would create an unsigned .app
#   bundle (a directory, not a single release asset, and it does not
#   pass the Gatekeeper check without a signing identity), so the macOS
#   hosts keep the DMG package only.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(MRSPAWNER_APPIMAGE "true")
    set(MRSPAWNER_QTIFW "true")
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}.run")
elseif(WIN32)
    set(MRSPAWNER_APPIMAGE "false")
    set(MRSPAWNER_QTIFW "true")
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}.exe")
else()
    set(MRSPAWNER_APPIMAGE "false")
    set(MRSPAWNER_QTIFW "false")
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}")
endif()

if(DEFINED ENV{GITHUB_ENV})
    file(APPEND $ENV{GITHUB_ENV} "MRSPAWNER_VERSION=${MRSPAWNER_VERSION}\n")
    file(APPEND $ENV{GITHUB_ENV} "MRSPAWNER_DISTRO_FULL_NAME=${MRSPAWNER_DISTRO_FULL_NAME}\n")
    file(APPEND $ENV{GITHUB_ENV} "MRSPAWNER_QTIFW_OUT=${MRSPAWNER_QTIFW_OUT}\n")
endif()

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/deploy/mrspawner.json")

addDeployFromCustomFile(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/deploy/mrspawner.json")

# The distribution bundle contains the project plugins next to the
# mrspawner CLI (see the "bin" list of deploy/mrspawner.json), so the
# deploy target must build the plugin libraries before running
# CQtDeployer.
if(TARGET deploy${CURRENT_PROJECT})
    add_dependencies(deploy${CURRENT_PROJECT} mrspawner BaseTools PromptBasedSkills AgentLoop BinarySkills McpServers)
endif()
