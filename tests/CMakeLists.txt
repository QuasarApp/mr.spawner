#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#

cmake_minimum_required(VERSION 3.19)

# The tests module is the testing tool based on QtTest.
# It depends on Core and Qt.

find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Test REQUIRED)

# The llama.cpp plugin unit test runs a local fake llama.cpp HTTP service
# (QTcpServer), so the Qt Network component is required for the tests.
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)

# The MCP servers plugin unit test runs a local Streamable HTTP MCP fixture
# server, which is a Qt HTTP server (QHttpServer of the Qt HttpServer
# module): the HttpServer component is required for the tests (it depends on
# the WebSockets component, so the CI installs both modules with aqtinstall).
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS HttpServer REQUIRED)

# The deployTest targets run cqtdeployer and create the deployment folders
# inside the common ${DIR_FOR_TESTING} directory. If that parent directory
# does not exist yet, the parallel cqtdeployer instances race on its
# creation. Create the directory in a dedicated target that every deploy
# target depends on.
add_custom_target(
    prepareTestDir
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DIR_FOR_TESTING}
    COMMENT "Create the ${DIR_FOR_TESTING} directory for the parallel test deployments")

# The deployTest<Name> targets of the addTestsArg helper pass the
# QT_ROOT_DIR variable to the cqtdeployer libDir option. It must contain
# the Qt installation directory, otherwise the Qt libraries of the test
# executable are classified as system libraries and are not deployed.
set(QT_ROOT_DIR "$ENV{QT_ROOT_DIR}")
message("QT_ROOT_DIR = ${QT_ROOT_DIR}")

# The test suite of the project follows the QuasarAppLib test suite
# structure (submodules/QuasarAppLib/QuasarAppTests/tst_quasarapp.cpp):
# the main test runner is tests/tst_mrspawner.cpp and every test class
# is a unit test module in the tests/units directory, started by
# the runner through the initTest() method. The whole suite builds one
# test executable.
set(TEST_EXEC ${PROJECT_NAME}-tests)

file(GLOB TEST_SOURCE_CPP
    "*.cpp"
    "units/*.cpp" "units/*.h")

add_executable(${TEST_EXEC} ${TEST_SOURCE_CPP})
target_include_directories(${TEST_EXEC} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${TEST_EXEC} PRIVATE Qt${QT_VERSION_MAJOR}::Test Core Qt${QT_VERSION_MAJOR}::Network Qt${QT_VERSION_MAJOR}::HttpServer QuasarApp)
# The QuasarAppLib configuration system (the QuasarApp target) is linked
# into the test executable: the PromptBasedSkills and the LlamaCpp unit
# tests provide the "skillsPath"/"llamaCpp*" settings of the plugins
# through a QuasarAppUtils::Config registered as the QuasarAppUtils::ISettings
# service (the same shared library instance that the plugins use).

# Register the test executable with the QuasarApp CI test targets. The
# test argument makes QtTest write the test_report.txt report.
#
# WORKAROUND for the addTestsArg helper of the QuasarApp CMake layer
# (QuasarApp/CMake c91ce41, pulled in by the QuasarAppLib main update,
# issue #25): the helper reads the undefined ${target_name} variable
# instead of its own testExec parameter in the get_target_property call
# (CMake/QuasarAppCITargets.cmake), which fails the configure step. The
# helper reads variables from the caller scope, so defining target_name
# here provides the missing value. The variable becomes a no-op when the
# upstream helper is fixed to use its testExec parameter.
set(target_name ${TEST_EXEC})
addTestsArg(${PROJECT_NAME} ${TEST_EXEC} "-o;test_report.txt;-txt")

add_dependencies(deployTest${PROJECT_NAME} ${TEST_EXEC} prepareTestDir)

# The BaseTools unit test loads the BaseTools plugin library from the build
# tree: the path of the built plugin library is passed to the test as a
# compile definition and the test executable depends on the plugin
# target, so the plugin is always built before the test runs.
target_compile_definitions(${TEST_EXEC} PRIVATE
    BASETOOLS_PLUGIN_PATH="$<TARGET_FILE:BaseTools>"
    PROMPTBASEDSKILLS_PLUGIN_PATH="$<TARGET_FILE:PromptBasedSkills>"
    AGENTLOOP_PLUGIN_PATH="$<TARGET_FILE:AgentLoop>"
    BINARYSKILLS_PLUGIN_PATH="$<TARGET_FILE:BinarySkills>")
add_dependencies(${TEST_EXEC} BaseTools PromptBasedSkills AgentLoop BinarySkills)
add_dependencies(deployTest${PROJECT_NAME} BaseTools PromptBasedSkills AgentLoop BinarySkills)

# The LlamaCpp unit test loads the LlamaCpp plugin library from the build
# tree: the path of the built plugin library is passed to the test as a
# compile definition and the test executable depends on the plugin
# target, so the plugin is always built before the test runs.
target_compile_definitions(${TEST_EXEC} PRIVATE
    LLAMACPP_PLUGIN_PATH="$<TARGET_FILE:LlamaCpp>")
add_dependencies(${TEST_EXEC} LlamaCpp)
add_dependencies(deployTest${PROJECT_NAME} LlamaCpp)

# The McpServers unit test loads the MCP servers plugin library from the
# build tree: the path of the built plugin library is passed to the test as
# a compile definition and the test executable depends on the plugin
# target, so the plugin is always built before the test runs.
target_compile_definitions(${TEST_EXEC} PRIVATE
    MCPSERVERS_PLUGIN_PATH="$<TARGET_FILE:McpServers>")
add_dependencies(${TEST_EXEC} McpServers)
add_dependencies(deployTest${PROJECT_NAME} McpServers)

# The llama.cpp plugin unit test verifies the release archive extraction
# with the fixture archives of the tests/fixtures directory (the tar.gz
# fixture of the Linux/macOS releases, the zip fixture of the Windows
# releases): the path of the fixtures directory is passed to the test as
# a compile definition.
target_compile_definitions(${TEST_EXEC} PRIVATE
    LLAMACPP_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# The documentation test verifies the documentation of the project (the
# documentation/ directory) against the code of the project: it reads the
# documentation files, the plugin sources and the mrspawner main function from
# the source tree, so the path of the source directory of the project is passed
# to the test as a compile definition (the same pattern as the fixtures
# directory of the llama.cpp plugin test above).
target_compile_definitions(${TEST_EXEC} PRIVATE
    MRSPAWNER_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# The run options unit test of the mrspawner executable (issue #90) runs the
# built executable with the -model option of the issue scenario and an
# isolated configuration directory: the path of the built mrspawner executable
# is passed to the test as a compile definition and the test executable
# depends on the mrspawner target, so the executable is always built before
# the test runs (the same pattern as the command line test of the issue #95
# and the plugin paths of the tests above).
target_compile_definitions(${TEST_EXEC} PRIVATE
    MRSPAWNER_EXECUTABLE_PATH="$<TARGET_FILE:mrspawner>")
add_dependencies(${TEST_EXEC} mrspawner)
