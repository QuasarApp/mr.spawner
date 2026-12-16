#
# Copyright (C) 2026-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

# The McpServers module is the Model Context Protocol (MCP) servers plugin of
# the Mr.Spawner agent. It is a Qt plugin library (a MODULE target) that
# implements the IPlugin, the IMcpServerProvider and the IToolProvider
# interfaces: the plugin manager loads it at run time, registers the MCP
# servers of the plugin with the MCP server manager and registers the
# gateway tools of the plugin with the tool manager. Every MCP server of
# the MCP configuration is one MCPServer: the stdio transport (a server
# process with its stdin/stdout JSON-RPC message stream) and the Streamable
# HTTP transport (the endpoint URL of the server) are supported.

set(CURRENT_PROJECT "McpServers")

# The plugin talks to the MCP servers over the Streamable HTTP transport, so
# the Qt Network component (QNetworkAccessManager) is required in addition to
# Qt Core, the base dependency of the project. The project is built against
# Qt 6 only (the root project resolves the Qt major version with
# find_package(QT NAMES Qt6 Qt5 ...)), so the Qt 6 components are named
# directly instead of the ${QT_VERSION_MAJOR} spelling of the Qt 5
# compatibility.
find_package(Qt6 COMPONENTS Network REQUIRED)

file(GLOB_RECURSE SOURCE_CPP
    "src/*.cpp"
    "src/*.h"
)

add_library(${CURRENT_PROJECT} MODULE ${SOURCE_CPP})

# The plugin is built against the public interfaces of the project, the
# QuasarAppLib configuration system (the QuasarAppUtils::Config of the host
# application, registered as the QuasarAppUtils::ISettings service, provides
# the "mcpServersPath" setting of the plugin), Qt Core (the base dependency
# of the project) and Qt Network (the Streamable HTTP transport of the MCP
# protocol runs as an asynchronous QNetworkAccessManager request).
target_link_libraries(${CURRENT_PROJECT} PRIVATE
    Interfaces QuasarApp
    Qt6::Core Qt6::Network)

target_include_directories(${CURRENT_PROJECT} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The version macro of the plugin implementation and the plugin metadata
# JSON file (Q_PLUGIN_METADATA FILE of the plugin class).
target_compile_definitions(${CURRENT_PROJECT} PRIVATE
    MRSPAWNER_PLUGIN_VERSION="${MRSPAWNER_VERSION}")

configure_file_in(${CURRENT_PROJECT} "${CMAKE_CURRENT_SOURCE_DIR}/mrspawner-mcpservers.json")

set_target_properties(${CURRENT_PROJECT} PROPERTIES
    OUTPUT_NAME "mrspawner-mcpservers"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
)
