#
# Copyright (C) 2026-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The AgentLoop module is the agent loop plugin of the Mr.Spawner agent.
# It is a Qt plugin library (a MODULE target) that implements the
# IPlugin and the IAgentProvider interfaces: the plugin manager loads it
# at run time and provides the agent of the agent loop (the state ->
# decision -> tool call -> observation cycle of the IAgent interface).

set(CURRENT_PROJECT "AgentLoop")

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the Core module (the Agent implementation of
# the agent loop), the public interfaces of the project and Qt Core, the base
# dependency of the project. Core and Interfaces are shared libraries, so the
# plugin and the mrspawner executable run with the same copy of the project
# code in the process: the plugin does not carry a second copy of Core (and
# Interfaces) next to the copy of the executable.
target_link_libraries(${CURRENT_PROJECT} PRIVATE Core Interfaces Qt${QT_VERSION_MAJOR}::Core)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-agentloop.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-agentloop"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)
