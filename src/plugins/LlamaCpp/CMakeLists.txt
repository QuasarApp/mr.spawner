#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The LlamaCpp module is the llama.cpp inference plugin of the Mr.Spawner
# agent. It is a Qt plugin library (a MODULE target) that implements the
# IPlugin and the IToolProvider interfaces: the plugin manager loads it
# at run time and registers the llama.cpp tools (llama_cpp_install,
# llama_cpp_start, llama_cpp_stop, llama_cpp_status and
# llama_cpp_inference) with the tool manager.

set(CURRENT_PROJECT "LlamaCpp")

# The plugin talks to the llama.cpp server over HTTP, so the Qt Network
# component (QNetworkAccessManager) is required in addition to Qt Core.
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarAppLib configuration system (the QuasarAppUtils::Settings service
# provides the llamaCpp* settings of the plugin) and Qt Core and Qt
# Network.
target_link_libraries(${CURRENT_PROJECT} PRIVATE
    Interfaces QuasarApp Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Network)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-llamacpp.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-llamacpp"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
