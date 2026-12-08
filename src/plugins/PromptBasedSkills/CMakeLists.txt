#
# Copyright (C) 2026-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The PromptBasedSkills module is the minimal prompt-based (md) skills plugin of the
# Mr.Spawner agent. It is a Qt plugin library (a MODULE target) that
# implements the IPlugin and the ISkillProvider interfaces: the plugin
# manager loads it at run time and registers the skills of the plugin
# with the skill manager. Every skill is a Markdown (.md) file of the
# skills directory: the file name is the skill name and the file content
# is the skill description.

set(CURRENT_PROJECT "PromptBasedSkills")

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarAppLib configuration system (the QuasarAppUtils::Config of the host
# application, registered as the QuasarAppUtils::ISettings service, provides
# the "skillsPath" setting of the plugin) and Qt Core, the base
# dependency of the project.
target_link_libraries(${CURRENT_PROJECT} PRIVATE Interfaces QuasarApp Qt${QT_VERSION_MAJOR}::Core)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-promptbasedskills.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-promptbasedskills"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)