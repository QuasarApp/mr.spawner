# The examples of Mr.Spawner

The example files of the Mr.Spawner agent. The usage of the agent with **every
use case** of running it (the command line, the configuration file, a task with
the model server of the agent, a task with an **already running llama.cpp
service**, a task with a model recommendation configuration, the skills and the
MCP servers) is documented in
[documentation/usage.md](../documentation/usage.md), and the documentation of
every plugin of the project is in
[documentation/plugins/](../documentation/plugins/).

| File | Description |
|------|-------------|
| [skills/code_style.md](skills/code_style.md) | An example skill of the PromptBasedSkills plugin (a `*.md` instruction the agent loads with its prompt). The use case of the skills is documented in [documentation/usage.md](../documentation/usage.md) and in [documentation/plugins/prompt_based_skills.md](../documentation/plugins/prompt_based_skills.md). |
| [mcp-servers.json](mcp-servers.json) | An example MCP server configuration of the McpServers plugin: one stdio server and one Streamable HTTP server. The configuration format of the plugin is documented in [documentation/plugins/mcp_servers.md](../documentation/plugins/mcp_servers.md). |
| [llama-cpp-model.json](llama-cpp-model.json) | An example llama.cpp model recommendation configuration (the config mode of the LlamaCpp plugin): the model, the backend and the extra arguments of the llama-server. The recommendation format of the plugin is documented in [documentation/plugins/llama_cpp.md](../documentation/plugins/llama_cpp.md). |

## The example skill

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Review the code style of the project." \
    -skillsPath ../examples/skills
```

## The example MCP server configuration

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "List the files of the /tmp directory." \
    -mcpServersPath ../examples/mcp-servers.json
```

## The example model recommendation configuration

```ini
; ~/.config/QuasarApp/MrSpawner.ini
[General]
llamaCppMode=config
llamaCppConfigPath=/path/to/examples/llama-cpp-model.json
```
