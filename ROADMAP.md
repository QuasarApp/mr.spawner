# Mr.Spawner Roadmap

A light and fast AI agent platform written in modern C++ (C++23).

**Design principle: the platform core stays almost empty.** The core provides
only the agent loop, tool bus, context storage, and public contracts.
Everything else — capabilities, workflows, guardrails, UI — is added on top as
**plugins, skills, and MCP servers**.

Effort estimates are given in person-days (pd) for a team of 1–2 C++ developers.
Priority: **P0** blocker, **P1** core, **P2** ecosystem, **P3** add-ons.

## What is done now

### Project foundation

- **`mrspawner` CLI:** the agent executable entry point built with CMake (3.19+)
  and CQtDeployer-based distribution packaging.
- **Module structure:** `Interfaces` (public contracts only), `Core` (core
  project functionality), and `mrspawner` (the CLI), with Qt Core as the base
  dependency and the QuasarAppLib submodule providing the configuration system
  and CI/deploy helpers.
- **CI/CD:** workflows on Windows, Linux, and macOS (`pr.yml`) for PR builds and
  test matrices with Qt 6.10.3, plus automated release builds and distribution
  uploads on `v*` tags (`cmake-multi-platform-build.yml`).
- **Documentation:** `README.md`, `AGENTS.md`, and the `doc` target for
  generating Doxygen documentation.

### Public interfaces (`src/Interfaces`)

- **Agent contract:** `IAgent`.
- **Tool protocol:** `ITool`, `IToolProvider`, `IToolManager`, `ToolRequest`,
  and `ToolResult`.
- **Plugin system:** `IPlugin` and `IPluginManager` (built on top of the Qt
  plugin system).
- **Skills architecture:** `Skill` and `IToolSkillManager`.
- **MCP servers architecture:** `McpServer` and `IMcpServerManager`.
- **Network protocols architecture:** `INetworkProtocol` and
  `INetworkProtocolManager`.
- **Context storage architecture:** `IContextStorage`, `ContextMessage`, and
  `ContextSession`.

### Core implementation (`src/Core`)

- **`ToolManager`:** executes registered tools using the
  `ToolRequest`/`ToolResult` protocol.
- **`PluginManager`:** loads plugin libraries, registers their tools, and
  auto-wires tool providers.
- **`ContextStorage`:** manages conversation context and sessions
  (`ContextSession` containing `ContextMessage` entries).

### BaseTools plugin (`src/plugins/BaseTools`)

- Core file and system tools: `read_file`, `write_file`, `edit_file`,
  `delete_file`, `list_dir`, `find_files`, `grep_search`, `run_command`, and
  `todo_write`.

### Tests

- QtTest-based test suite following the QuasarAppLib structure: the
  `tst_mrspawner.cpp` runner and unit test modules in `tests/units/` covering
  the core, tools, tool manager, plugin system, plugin manager, BaseTools
  plugin, context storage, skills, MCP servers, and network protocols.

### Current gaps

- **No agent loop.** `IAgent` is a contract only; there is no implementation
  that drives a *state → decision → tool call → observation* cycle. The agent
  currently cannot complete a single task.
- **No LLM client.** `INetworkProtocol` has no concrete drivers; nothing talks
  to a model yet.
- **Sessions are memory-only.** `ContextStorage` has no disk persistence,
  resume, or branching.
- **No approvals/gates, no lifecycle hooks, no skills/MCP implementations**
  (interfaces and tests exist, implementations do not).

---

## To-do

### Phase 0 — "An agent that can act" (core) — P0

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 0.1 | **Agent loop (state-decision API):** observe → decide → tool call → observe; streaming output, cancellation, retries, error recovery | Core | 12–15 pd | The single most important item; everything else builds on it. Depends on 0.2. |
| 0.2 | **Provider layer on top of `INetworkProtocol`:** chat completions, streaming, native function calling; drivers for OpenAI-compatible APIs (covers most providers), Anthropic, and Ollama; API keys via `QuasarAppUtils::Config` | Core (drivers as plugins) | 12–15 pd | Without an LLM the agent is dead. A driver is a plugin, not core code. |
| 0.3 | **Session persistence:** `ContextSession` → JSONL on disk, resume, branching | Core | 5–6 pd | Cheap, high UX value. |
| 0.4 | **`mrspawner` CLI loop:** interactive chat + `--print` (one-shot) + `--json` (NDJSON event stream) for headless/CI use | mrspawner | 6–8 pd | Produces a usable product and CI/headless support in one step. |
| 0.5 | **Approval gate as a core contract:** `IToolGuard`, per-category auto-approve (read / edit / command / mcp), YOLO mode, stdin confirmations | Interfaces + Core | 5 pd | Safety must live in the tool bus so every plugin does not reinvent it. |

Sub-issues of #36 (one per sub-stage):
[0.1 agent loop](https://github.com/QuasarApp/mr.spawner/issues/41),
[0.2 provider layer](https://github.com/QuasarApp/mr.spawner/issues/42),
[0.3 session persistence](https://github.com/QuasarApp/mr.spawner/issues/43),
[0.4 CLI loop](https://github.com/QuasarApp/mr.spawner/issues/44),
[0.5 approval gate](https://github.com/QuasarApp/mr.spawner/issues/45).

**After Phase 0 the project is a minimal but alive agent** (feature parity with
minimal agent harnesses, and with a coding-agent CLI for the core workflow).

Estimated total: **40–49 pd ≈ 1.5–2 months** for one developer, ~1 month for two.

### Phase 1 — The empty platform ecosystem — P1

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 1.1 | **Agent Skills:** implement `IToolSkillManager` on the [Agent Skills](https://agentskills.io/specification) spec — `SKILL.md` with frontmatter, lazy loading (name + description in the system prompt, full instructions on demand), `/skill:name` commands, auto-discovery in `~/.mrspawner/skills/` and `.agents/skills/` | Core | 5 pd | Cheap and powerful: skills need no compilation. |
| 1.2 | **Rules:** auto-pickup `AGENTS.md` and `.mrspawner/rules/*.md` into the system prompt | Core | 2 pd | |
| 1.3 | **Lifecycle hooks in `PluginManager`:** `tool_call` (block/modify), `context_build`, `session_start/end`, `compaction` events; a guard plugin can cancel tool calls | Interfaces + Core | 8–10 pd | The main extensibility hook of the platform; the C++ equivalent of extension event APIs. Depends on 0.5. |
| 1.4 | **MCP client:** implement `IMcpServerManager` — stdio servers first (main case), JSON-RPC 2.0, tool discovery mapped into `IToolManager`; HTTP/SSE later | Core | 10–12 pd | Unlocks the entire existing MCP server ecosystem for free. Depends on 0.1. |
| 1.5 | **Context compaction:** automatic history compression near the context limit (LLM summarization) + a hook for custom compaction | Core | 4 pd | |
| 1.6 | **BaseTools completion:** `web_fetch`, `ask_question`, `apply_patch`, background `run_command` with streamed output, `list_code_definitions` | plugins/BaseTools | 5 pd | |

**After Phase 1 the "empty core" is fully extensible: plugins, skills, rules,
MCP, and hooks all work.**

Estimated total: **34–42 pd ≈ 1 month** for one developer.

### Phase 2 — Safety, parallelism, modes — P2

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 2.1 | **Checkpoints:** shadow-git repository, snapshot per tool call, diff/restore | Checkpoints **plugin** | 8 pd | Pure plugin built on hooks (1.3); core stays untouched. |
| 2.2 | **Plan / Act modes:** strict plan mode via a write-tool-blocking guard | Core guard + skill | 4 pd | Cheap if 0.5 and 1.3 are designed correctly. |
| 2.3 | **Parallel tool calls:** execute multiple `ToolRequest`s concurrently (QtConcurrent) | Core | 5 pd | Prerequisite for sub-agents. |
| 2.4 | **Sub-agents / teams:** a `task` tool spawning a nested `AgentLoop` with an isolated context | SubAgents **plugin** | 10–12 pd | Requires 2.3. |
| 2.5 | **Rust plugin ABI bridge:** minimal C-compatible plugin interface and loader so Rust `cdylib` shared libraries integrate into the plugin/tool ecosystem | Interfaces + loader | 8–10 pd | Removes the "slow to write tools in C++" objection. |
| 2.6 | **Token/cost tracking** in `ContextStorage` | Core | 2 pd | |

Estimated total: **37–45 pd ≈ 1 month** for one developer.

### Phase 3 — Add-ons (ONLY as plugins / skills / MCP) — P3

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 3.1 | **llama.cpp orchestrator:** launch profiles (weights, context size, GPU layers, sampling/quantization), auto & manual connection modes | Driver **plugin** for `INetworkProtocol` | 10–12 pd | Just another driver + lifecycle once 0.2 exists. |
| 3.2 | **Browser / computer-use plugin** (CDP: click, type, scroll, screenshots, console logs) and **computer-vision state analysis** (screen/window capture feeding observations into the state-decision loop) | Browser **plugin** | 15–20 pd | The most expensive item; only worth it once the core is stable. CV builds on the browser capture layer. |
| 3.3 | **Universal composite skills:** compose multi-step tool chains and orchestrated sub-processes into reusable skills | Core skills | 5 pd | |
| 3.4 | **Scheduler** (cron-driven agent runs) and **connectors** (Telegram / Slack / Discord; each chat thread maps to a session) | Plugins | 6–8 pd each | Irrelevant to the core by design. |
| 3.5 | **RPC mode:** control a running `mrspawner` process externally; C++ SDK for embedding | mrspawner + Core | 8 pd | Prerequisite for future GUI/TUI frontends. |
| 3.6 | **Terminal UI frontend** (themes, keybindings) and **marketplace** for skills/plugins/MCP servers (git repository + installer) | Separate module | 15–20 pd | Only once there is an ecosystem to distribute. |

Estimated total: **60–80 pd**.

---

## Resources summary

| Phase | Content | Estimate | Result |
|-------|---------|----------|--------|
| 0 | Agent loop, providers, sessions, CLI, approvals | 40–49 pd | A minimal, alive agent |
| 1 | Skills, rules, hooks, MCP, compaction, tools | 34–42 pd | Fully extensible empty platform |
| 2 | Checkpoints, plan/act, parallel tools, sub-agents, Rust ABI | 37–45 pd | Parity with full coding-agent cores |
| 3 | llama.cpp, browser/CV, scheduler, connectors, TUI, marketplace | 60–80 pd | Beyond existing agents, core untouched |

**Total: ~170–215 pd ≈ 3.5–4.5 developer-months.**

## Design rules for all phases

1. **The core never grows a feature.** New capabilities go into plugins, skills,
   or MCP servers. The core only ships the loop, the tool bus, context storage,
   and contracts.
2. **Contracts first.** New functionality starts as an interface in
   `Interfaces`, then gets a reference implementation, which itself should be a
   plugin wherever possible.
3. **Safety is a bus concern.** Approvals, guards, and hooks are enforced in the
   tool execution pipeline, not in individual tools.
4. **Every phase ships usable software:** Phase 0 is a working agent, Phase 1 is
   an extensible platform, Phase 2+ adds depth without touching the core.
