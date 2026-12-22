# Mr.Spawner Documentation

Mr.Spawner is a lightweight, fast AI agent written in modern C++ (see the
[repository](https://github.com/QuasarApp/mr.spawner)). This documentation
covers the agent and its plugins: a usage guide detailing every way to run the
agent, a dedicated page for each plugin covering its use cases, settings, and
verification tests, and the fast installation of the agent (the `install.sh` /
`uninstall.sh` scripts of the site).

## Sections

| [Usage Guide](usage.md) | [Installation](install.md) | [agent_loop](plugins/agent_loop.md) | [base_tools](plugins/base_tools.md) | [prompt_based_skills](plugins/prompt_based_skills.md) | [binary_skills](plugins/binary_skills.md) | [llama_cpp](plugins/llama_cpp.md) | [mcp_servers](plugins/mcp_servers.md) |
| :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |

<details open>
<summary><strong>Usage Guide</strong> — <code>usage.md</code></summary>

Building, CLI options, configuration file, and **all run modes**: using the agent's built-in model server (LlamaCpp `auto` mode), connecting to an **already running llama.cpp service** (`manual` mode), or using a model recommendation config (`config` mode). Also covers skills, MCP servers, run bounds, exit codes, and logging.

[Open usage.md](usage.md)
</details>

<details>
<summary><strong>Installation</strong> — <code>install.md</code></summary>

The fast install of the agent: the `install.sh` script downloads the latest stable release of the project and installs it on the machine, and the `uninstall.sh` script removes that install; both scripts are published in the root of the site (`curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh`).

[Open install.md](install.md)
</details>

<details>
<summary><strong>Agent Loop Plugin</strong> — <code>plugins/agent_loop.md</code></summary>

Core agent execution cycle (`state -> decision -> tool call -> observation`) and its use cases.

[Open plugins/agent_loop.md](plugins/agent_loop.md)
</details>

<details>
<summary><strong>Base Tools Plugin</strong> — <code>plugins/base_tools.md</code></summary>

Built-in tools available to the agent (filesystem, project search, terminal, and task tracking) and the use case for each tool.

[Open plugins/base_tools.md](plugins/base_tools.md)
</details>

<details>
<summary><strong>Prompt-Based Skills Plugin</strong> — <code>plugins/prompt_based_skills.md</code></summary>

Text-based (`.md`) skills and their use cases.

[Open plugins/prompt_based_skills.md](plugins/prompt_based_skills.md)
</details>

<details>
<summary><strong>Binary Skills Plugin</strong> — <code>plugins/binary_skills.md</code></summary>

Binary skills (skill directories containing documentation and executables) and their use cases.

[Open plugins/binary_skills.md](plugins/binary_skills.md)
</details>

<details>
<summary><strong>Llama.cpp Plugin</strong> — <code>plugins/llama_cpp.md</code></summary>

The llama.cpp model protocol (`auto`, `manual`, and `config` modes), every plugin setting, and use cases for each mode.

[Open plugins/llama_cpp.md](plugins/llama_cpp.md)
</details>

<details>
<summary><strong>MCP Servers Plugin</strong> — <code>plugins/mcp_servers.md</code></summary>

Model Context Protocol (MCP) servers, configuration, and use cases.

[Open plugins/mcp_servers.md](plugins/mcp_servers.md)
</details>

The [examples](../examples/README.md) directory contains sample files for the
agent: an example skill, an MCP server configuration, and a llama.cpp model
recommendation configuration.
