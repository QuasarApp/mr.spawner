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
  test matrices with Qt 6.12.1, plus automated release builds and distribution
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
- **No lifecycle hooks and no MCP implementation** (interfaces and tests
  exist, implementations do not). Markdown skills are provided by the
  PromptBasedSkills plugin.
- **No built-in approvals, by design.** Like pi, the core does not ask before
  tool calls; isolation is the job of the environment (container/VM) or of an
  optional guard plugin built on the `tool_call` hook.

---

## To-do

### Phase 0 — "An agent that can act" (core) — P0

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 0.1 | **Agent loop (state-decision API):** observe → decide → tool call → observe; streaming output, cancellation, steering (queue a user message while the loop runs), retries, error recovery | Core | 12–15 pd | The single most important item; everything else builds on it. Depends on 0.2. |
| 0.2 | **Provider layer on top of `INetworkProtocol`:** chat completions, streaming, native function calling; model selection, thinking level, model listing; drivers for OpenAI-compatible APIs (covers most providers), Anthropic, and Ollama; API keys via `QuasarAppUtils::Config` | Core (drivers as plugins) | 12–15 pd | Without an LLM the agent is dead. A driver is a plugin, not core code. |
| 0.3 | **Session persistence:** `ContextSession` → JSONL on disk, resume, branching | Core | 5–6 pd | Cheap, high UX value. |
| 0.4 | **`mrspawner` CLI loop:** interactive chat + `--print` (one-shot) + `--json` (NDJSON event stream) for headless/CI use | mrspawner | 6–8 pd | Produces a usable product and CI/headless support in one step. |
| 0.5 | **`tool_call` hook in the tool bus:** an event fired before every tool call; a plugin may block the call (with a reason) or modify its arguments. No built-in approvals | Interfaces + Core | 2–3 pd | The only safety-related piece of the core. Approvals, plan mode, and sandboxing are plugins on top of it (2.2). |
| 0.6 | **Plugin trust:** load plugins only from the user plugin directory or an explicit `--plugin` path; project-local plugins require explicit trust | Core + mrspawner | 2 pd | Plugins are native code: loading them from a cloned repository would run that repository's code. |

Sub-issues of #36 (one per sub-stage):
[0.1 agent loop](https://github.com/QuasarApp/mr.spawner/issues/41),
[0.2 provider layer](https://github.com/QuasarApp/mr.spawner/issues/42),
[0.3 session persistence](https://github.com/QuasarApp/mr.spawner/issues/43),
[0.4 CLI loop](https://github.com/QuasarApp/mr.spawner/issues/44),
[0.5 `tool_call` hook](https://github.com/QuasarApp/mr.spawner/issues/45).

**After Phase 0 the project is a minimal but alive agent** (feature parity with
minimal agent harnesses, and with a coding-agent CLI for the core workflow).

Estimated total: **39–49 pd ≈ 1.5–2 months** for one developer, ~1 month for two.

### Phase 1 — The empty platform ecosystem — P1

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 1.1 | **Agent Skills:** implement `IToolSkillManager` on the [Agent Skills](https://agentskills.io/specification) spec — `SKILL.md` with frontmatter, lazy loading (name + description in the system prompt, full instructions on demand), `/skill:name` commands, auto-discovery in `~/.mrspawner/skills/` and `.agents/skills/` | Core | 5 pd | Cheap and powerful: skills need no compilation. |
| 1.2 | **Rules:** auto-pickup `AGENTS.md` and `.mrspawner/rules/*.md` into the system prompt | Core | 2 pd | |
| 1.3 | **Lifecycle hooks in `PluginManager`:** extends the `tool_call` hook (0.5) with `tool_result`, `context_build`, `session_start/end`, `compaction` events | Interfaces + Core | 8–10 pd | The main extensibility hook of the platform; the C++ equivalent of extension event APIs. Depends on 0.5. |
| 1.4 | **MCP client:** implement `IMcpServerManager` — stdio servers first (main case), JSON-RPC 2.0, tool discovery mapped into `IToolManager`; HTTP/SSE later | Core | 10–12 pd | Unlocks the entire existing MCP server ecosystem for free. Depends on 0.1. |
| 1.5 | **Context compaction:** automatic history compression near the context limit (LLM summarization) + a hook for custom compaction | Core | 4 pd | |
| 1.6 | **BaseTools completion:** `web_fetch`, `ask_question`, `apply_patch`, background `run_command` with streamed output, `list_code_definitions` | plugins/BaseTools | 5 pd | |
| 1.7 | **Plugin-registered commands and flags:** plugins add slash commands to the CLI loop and options to the `mrspawner` command line | Interfaces + mrspawner | 2–3 pd | Lets plugins (guard, checkpoints, sub-agents) expose their own controls without touching the CLI. |

**After Phase 1 the "empty core" is fully extensible: plugins, skills, rules,
MCP, and hooks all work.**

Estimated total: **36–41 pd ≈ 1 month** for one developer.

### Phase 2 — Safety, parallelism, modes — P2

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 2.1 | **Checkpoints:** shadow-git repository, snapshot per tool call, diff/restore | Checkpoints **plugin** | 8 pd | Pure plugin built on hooks (1.3); core stays untouched. |
| 2.2 | **Guard plugin (optional):** approvals per category (read / edit / command / mcp) with stdin confirmations, and a strict plan mode that blocks write tools | Guard **plugin** | 6 pd | Pure plugin on the `tool_call` hook (0.5); not loaded by default. |
| 2.3 | **Parallel tool calls:** execute multiple `ToolRequest`s concurrently (QtConcurrent) | Core | 5 pd | Prerequisite for sub-agents. |
| 2.4 | **Sub-agents / teams:** a `task` tool spawning a nested `AgentLoop` with an isolated context | SubAgents **plugin** | 10–12 pd | Requires 2.3. |
| 2.5 | **Plugin ABI compatibility:** plugin metadata declares the interface, Qt, and compiler versions; the loader refuses incompatible plugins with a clear error | Interfaces + Core | 3 pd | Native plugins break across Qt/compiler versions; required before a marketplace (3.5). Tools in other languages go through MCP (1.4) and binary skills, not a separate ABI. |
| 2.6 | **Token/cost tracking** in `ContextStorage` | Core | 2 pd | |

Estimated total: **34–36 pd ≈ 1 month** for one developer.

### Phase 3 — Add-ons (ONLY as plugins / skills / MCP) — P3

| # | Feature | Location | Estimate | Notes |
|---|---------|----------|----------|-------|
| 3.1 | **llama.cpp orchestrator:** launch profiles (weights, context size, GPU layers, sampling/quantization), auto & manual connection modes | Driver **plugin** for `INetworkProtocol` | 10–12 pd | Just another driver + lifecycle once 0.2 exists. |
| 3.2 | **Browser / computer-use plugin** (CDP: click, type, scroll, screenshots, console logs) and **computer-vision state analysis** (screen/window capture feeding observations into the state-decision loop) | Browser **plugin** | 15–20 pd | The most expensive item; only worth it once the core is stable. CV builds on the browser capture layer. |
| 3.3 | **Scheduler** (cron-driven agent runs) and **connectors** (Telegram / Slack / Discord; each chat thread maps to a session) | Plugins | 6–8 pd each | Irrelevant to the core by design. |
| 3.4 | **RPC mode:** control a running `mrspawner` process externally; C++ SDK for embedding | mrspawner + Core | 8 pd | Prerequisite for future GUI/TUI frontends. |
| 3.5 | **Terminal UI frontend** (themes, keybindings) and **marketplace** for skills/plugins/MCP servers (git repository + installer) | Separate module | 15–20 pd | Only once there is an ecosystem to distribute. |

Estimated total: **55–75 pd**.

---

## Resources summary

| Phase | Content | Estimate | Result |
|-------|---------|----------|--------|
| 0 | Agent loop, providers, sessions, CLI, `tool_call` hook, plugin trust | 39–49 pd | A minimal, alive agent |
| 1 | Skills, rules, hooks, MCP, compaction, tools, plugin commands | 36–41 pd | Fully extensible empty platform |
| 2 | Checkpoints, guard plugin, parallel tools, sub-agents, plugin ABI checks | 34–36 pd | Parity with full coding-agent cores |
| 3 | llama.cpp, browser/CV, scheduler, connectors, TUI, marketplace | 55–75 pd | Beyond existing agents, core untouched |

**Total: ~165–200 pd ≈ 3.5–4 developer-months.**

## Design rules for all phases

1. **The core never grows a feature.** New capabilities go into plugins, skills,
   or MCP servers. The core only ships the loop, the tool bus, context storage,
   and contracts.
2. **Contracts first.** New functionality starts as an interface in
   `Interfaces`, then gets a reference implementation, which itself should be a
   plugin wherever possible.
3. **Safety is a plugin concern.** The tool bus only exposes the `tool_call`
   hook; approvals and guards are optional plugins built on it, not core code
   and not code in individual tools. Without a guard plugin, run the agent in
   a container or VM.
4. **Every phase ships usable software:** Phase 0 is a working agent, Phase 1 is
   an extensible platform, Phase 2+ adds depth without touching the core.
