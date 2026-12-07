# Mr.Spawner Roadmap

A short overview of the current state and future plans of the project.

## What is done now

### Project foundation

- **`mrspawner` CLI:** The agent executable entry point built with CMake (3.19+) and CQtDeployer-based distribution packaging.
- **Module structure:** `Interfaces` (public contracts only), `Core` (core project functionality), and `mrspawner` (the CLI), with Qt Core as the base dependency and the QuasarAppLib submodule providing the configuration system and CI/deploy helpers.
- **CI/CD:** Workflows on Windows, Linux, and macOS (`pr.yml`) for PR builds and test matrices with Qt 6.10.3, plus automated release builds and distribution uploads on `v*` tags (`cmake-multi-platform-build.yml`).
- **Documentation:** `README.md`, `AGENTS.md` (contributing and working agreement), and the `doc` target for generating Doxygen documentation.

### Public interfaces (`src/Interfaces`)

- **Agent contract:** `IAgent`.
- **Tool protocol:** `ITool`, `IToolProvider`, `IToolManager`, `ToolRequest`, and `ToolResult`.
- **Plugin system:** `IPlugin` and `IPluginManager` (built on top of the Qt plugin system).
- **Skills architecture:** `Skill` and `IToolSkillManager`.
- **MCP servers architecture:** `McpServer` and `IMcpServerManager`.
- **Network protocols architecture:** `INetworkProtocol` and `INetworkProtocolManager`.
- **Context storage architecture:** `IContextStorage`, `ContextMessage`, and `ContextSession`.

### Core implementation (`src/Core`)

- **`ToolManager`:** Executes registered tools using the `ToolRequest`/`ToolResult` protocol.
- **`PluginManager`:** Loads plugin libraries, registers their tools, and auto-wires tool providers.
- **`ContextStorage`:** Manages conversation context and sessions (`ContextSession` containing `ContextMessage` entries).

### BaseTools plugin (`src/plugins/BaseTools`)

- Core file and system tools: `read_file`, `write_file`, `edit_file`, `delete_file`, `list_dir`, `find_files`, `grep_search`, `run_command`, and `todo_write`.

### Tests

- QtTest-based test suite following the QuasarAppLib structure: the `tst_mrspawner.cpp` runner and unit test modules in `tests/units/` covering the core, tools, tool manager, plugin system, plugin manager, BaseTools plugin, context storage, skills, MCP servers, and network protocols.

---

## To-do

### 1. Universal Skills, State-Decision API & Computer Vision

- **Universal composite skills:** Implement `IToolSkillManager` to compose multi-step tool chains and orchestrated sub-processes into reusable skills.
- **State-decision loop API:** Design and implement a dedicated API for cyclic *state → decision* execution (observing environment state, evaluating context, and dispatching the next action).
- **Computer vision integration:** Add screen/window capture and visual state analysis capabilities to feed visual observations into the state-decision loop.

### 2. Local Network Protocol & `llama.cpp` Orchestration

- **Local inference protocol (`INetworkProtocol`):** Implement a local network protocol driver for `llama.cpp` endpoints.
- **Per-task deployment profiles:** Support configurable `llama.cpp` launch options (model weights, context size, GPU layers, sampling/quantization flags) tailored to specific tasks.
- **Auto & manual connection modes:** Support automatic lifecycle management (spawning and tearing down `llama.cpp` instances when needed) as well as manual attachment to an already running server.

### 3. Full MCP Server Support (Tools & Skills)

- **Complete `IMcpServerManager` implementation:** Connect to MCP servers, discover and expose their tools through `IToolManager`, and map server-provided skills/resources/prompts into the skills and context system.

### 4. Custom Tool Authoring Interfaces

- **Extensible tool contracts:** Refine and document ergonomic interfaces/helpers (`ITool`, `IToolProvider`, schemas, and error/result conventions) so developers can implement custom tools cleanly and register them via plugins or runtime providers.

### 5. Rust Plugin Binary Compatibility

- **Rust ABI bridge & loader:** Define a minimal, ABI-safe C-compatible plugin interface and loader support so Rust shared libraries (`cdylib`) can be loaded and integrated into the plugin/tool ecosystem without C++ ABI coupling.
