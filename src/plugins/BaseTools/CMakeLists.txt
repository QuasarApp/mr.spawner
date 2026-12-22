#
# Copyright (C) 2026-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The BaseTools module is the base tools plugin of the Mr.Spawner agent.
# It is a Qt plugin library (a MODULE target) that implements the
# IPlugin and the IToolProvider interfaces: the plugin manager loads it
# at run time and registers the base tools (read_file, write_file,
# edit_file, delete_file, list_dir, find_files, grep_search,
# run_command, todo_write) with the tool manager.

set(CURRENT_PROJECT "BaseTools")

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarApp configuration library (the "workDir" setting of the host
# application is read through the QuasarAppUtils::ISettings service, the
# same way the PromptBasedSkills plugin reads its "skillsPath" setting)
# and Qt Core, the base dependency of the project.
target_link_libraries(${CURRENT_PROJECT} PRIVATE Interfaces QuasarApp Qt${QT_VERSION_MAJOR}::Core)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-basetools.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-basetools"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)