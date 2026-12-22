# Mr.Spawner

### Your local AI agent at C++ speed. No extra magic — just results.

A lightweight, fast, and fully controllable agent for working with code, files, and the terminal.  
Launch local models in one click or connect to an already running `llama.cpp` server.

[**Get Started**](#-quick-start) **· [Documentation](usage.md) · [Plugins](#-modular-architecture) · [Examples](../examples/README.md)**

---

## Why Mr.Spawner?

| Blazing Fast Start | Modular Out of the Box | Full Control |
| :--- | :--- | :--- |
| Written in **modern C++**: minimal resource footprint and instant response without heavy runtimes. | Plug in only what you need: text and binary skills, built-in tools, and external **MCP servers**. | Run locally via **`llama.cpp`** — choose the built-in server (`auto`), an external instance (`manual`), or a recommendation config (`config`). |

---

## Quick Start

Install the latest stable release with a single command:

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh
```

To uninstall the agent, run:

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
```

> [**Learn more about installation and removal →**](install.md)

---

## Choose Your Workflow

* **"I want to run it right away"** — use **`auto`** mode: the agent automatically starts the built-in model server via `llama.cpp`.
* **"I already have a server running"** — connect in **`manual`** mode to an existing `llama.cpp` instance.
* **"I need fine-tuning for my hardware"** — use **`config`** mode with a model recommendation configuration.

[**Open the full Usage Guide (`usage.md`) →**](usage.md)

---

## Modular Architecture

Extend the agent for any task — from simple text instructions to full binary utilities and external protocols.

| Module | What It Gives You | Documentation |
| :--- | :--- | :--- |
| **Agent Loop** | Predictable execution cycle (`state → decision → tool call → observation`) and use cases. | [plugins/agent_loop.md](plugins/agent_loop.md) |
| **Base Tools** | Built-in toolkit: filesystem, project search, terminal, and task tracking. | [plugins/base_tools.md](plugins/base_tools.md) |
| **Prompt-Based Skills** | Create new skills with plain `.md` files without recompiling. | [plugins/prompt_based_skills.md](plugins/prompt_based_skills.md) |
| **Binary Skills** | Package documentation and executables into unified skill directories. | [plugins/binary_skills.md](plugins/binary_skills.md) |
| **Llama.cpp** | Flexible model protocol (`auto`, `manual`, `config`), detailed settings, and use cases. | [plugins/llama_cpp.md](plugins/llama_cpp.md) |
| **MCP Servers** | Connect to the **Model Context Protocol** ecosystem with ready-to-use configuration schemas. | [plugins/mcp_servers.md](plugins/mcp_servers.md) |

---

## Ready-to-Use Examples

Don't start from scratch. The [**`examples/`**](../examples/README.md) directory already includes templates:

* an example custom skill;
* a ready-to-use MCP server configuration;
* a model recommendation configuration for `llama.cpp`.

---

### Ready to try it?

[**Install**](install.md) · [**Read Usage Guide**](usage.md) · [**View on GitHub**](https://github.com/QuasarApp/mr.spawner)
