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
# json (deploy/mrspawner.json.in) and BOTH are enabled for EVERY
# platform - CQtDeployer itself decides what it can create on the
# current host and skips the rest with a warning (the same way the
# already enabled "deb" and "dmg" options do: the deb backend is
# created on the Linux hosts only, the dmg backend on the macOS hosts
# only, see the ConfigParser::getDistribution() of CQtDeployer).
# - appimage: the AppImage package of the Linux hosts (the appimage
#   backend prints a warning and is skipped on the other platforms).
# - qtifw: the Qt Installer Framework installer - the .run installer on
#   Linux, the .exe installer on Windows and the .app bundle of the
#   macOS hosts (the binarycreator and the installerbase tools are
#   bundled with CQtDeployer for every platform).
set(MRSPAWNER_APPIMAGE "true")
set(MRSPAWNER_QTIFW "true")

# The installer file name carries the platform-specific suffix, because
# the three backends name their output differently: the Linux backend
# adds NO suffix at all (the ".run" must be in the value), the Windows
# binarycreator appends the ".exe" suffix only when it is missing and
# the macOS backend appends the ".app" suffix of the bundle it creates.
if(WIN32)
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}.exe")
elseif(APPLE)
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}.app")
else()
    set(MRSPAWNER_QTIFW_OUT "${MRSPAWNER_DISTRO_FULL_NAME}.run")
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
# CQtDeployer. The LlamaCpp plugin is in the bundle too: the manual
# mode use case of the usage guide (a task with an already running
# llama.cpp service) needs the llama_cpp protocol of the plugin, and
# without the plugin the distributed agent registers no model protocol
# at all (the review of EndrII on PR #58: the AppImage of the branch
# loaded 5 plugins and reported "0 protocol(s)").
if(TARGET deploy${CURRENT_PROJECT})
    add_dependencies(deploy${CURRENT_PROJECT} mrspawner BaseTools PromptBasedSkills AgentLoop BinarySkills McpServers LlamaCpp)
endif()
