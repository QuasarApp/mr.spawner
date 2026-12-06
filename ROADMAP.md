# Mr.Spawner Roadmap

A short overview of the current state of the project.

## What is done now

### Project foundation

* The `mrspawner` CLI entry point (the agent executable) built with CMake
  (3.19+) and the CQtDeployer-based distribution packaging.
* The module structure: `Interfaces` (public contracts only), `Core` (all
  project functionality) and `mrspawner` (the CLI), with Qt Core as the base
  dependency and the QuasarAppLib submodule providing the configuration
  system and the CI/deploy helpers.
* CI on Windows, Linux and macOS (`pr.yml`): PR build + test matrix with Qt
  6.10.3; release builds and distribution uploads on `v*` tags
  (`cmake-multi-platform-build.yml`).
* The project documentation: `README.md`, `AGENTS.md` (the contributing and
  working agreement) and the `doc` target for the Doxygen documentation.

### Public interfaces (`src/Interfaces`)

* The agent contract: `IAgent`.
* The tool protocol: `ITool`, `IToolProvider`, `IToolManager`, `ToolRequest`
  and `ToolResult`.
* The plugin system: `IPlugin` and `IPluginManager` (built on the Qt plugin
  system).
* The skills architecture: `Skill` and `IToolSkillManager`.
* The MCP servers architecture: `McpServer` and `IMcpServerManager`.
* The network protocols architecture: `INetworkProtocol` and
  `INetworkProtocolManager`.
* The context storage architecture: `IContextStorage`, `ContextMessage` and
  `ContextSession`.

### Core implementation (`src/Core`)

* `ToolManager` - the tool manager that runs the registered tools by the
  `ToolRequest`/`ToolResult` protocol.
* `PluginManager` - the plugin system implementation that loads the plugin
  libraries, registers the plugin tools and auto-wires the tool providers.
* `ContextStorage` - the context storage manager with the sessions system
  like in Cline (sessions of `ContextMessage`s).

### The BaseTools plugin (`src/plugins/BaseTools`)

The first plugin with the basic file and system tools: `read_file`,
`write_file`, `edit_file`, `delete_file`, `list_dir`, `find_files`,
`grep_search`, `run_command` and `todo_write`.

### Tests

* The QtTest-based test suite following the QuasarAppLib test suite
  structure: the `tst_mrspawner.cpp` runner and the unit test modules in
  `tests/units/` covering the core, the tools, the tool manager, the
  plugin system, the plugin manager, the BaseTools plugin, the context
  storage, the skills, the MCP servers and the network protocols.

## To-do