# Mr.Spawner usage example

A worked example of running the Mr.Spawner agent: the build, the command line
of the agent, a real AI model as the brain of the agent, the skills and the
MCP servers of the agent.

## 1. Build the agent

```sh
git submodule update --init --recursive
cmake -B build -DCMAKE_PREFIX_PATH=<path-to-Qt6> -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The build produces the agent executable in `build/src/mrspawner/mrspawner`
(`mrspawner.exe` on Windows) and the plugin libraries of the agent in
`build/plugins/`. The executable loads the plugins of the `plugins` directory
next to it, so run it from the build directory (or copy the executable and the
`plugins` directory together, like the distribution packages of the `deploy`
target do).

## 2. The command line of the agent

```
mrspawner [options]

  -agent <name>          the agent that must be run (the name of the plugin
                         that provides the agent, e.g. agent_loop)
  -task <text>           the task the agent works on
  -model <name>          the AI model the agent uses (the path of the .gguf
                         model file of the llama.cpp protocol)
  -maxIterations <count> the maximum number of the decision steps of one task
                         run (below 1: the unlimited default of the agent)
  -skillsPath <path>     the directory with the additional agent skills
  -mcpServersPath <path> the MCP server configuration of the McpServers plugin
  -h, -help              the help message
```

Every option can also be set in the configuration file of the application
(`~/.config/QuasarApp/MrSpawner.ini` on Linux, the `[General]` section), with
the priority: command line > configuration file > default value.

The agent lists the registries it loaded at the start up - one entry per line:

```
[Info] The plugin manager loaded 6 plugin(s):
[Info]     - agent_loop
[Info]     - base_tools
...
[Info] The tool manager registered 13 tool(s):
[Info]     - read_file
...
```

## 3. Run a task with an actual model

The agent needs a model connection: the LlamaCpp plugin provides the `llama_cpp
protocol`, which installs the llama.cpp runtime and starts the local model
server with the model of the `-model` option (its auto mode).

```sh
# 1. Get a model of the Hugging Face (an instruction tuned GGUF model).
curl -L -o qwen2.5-1.5b-instruct-q4_k_m.gguf \
    https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/qwen2.5-1.5b-instruct-q4_k_m.gguf

# 2. Run the agent with the model and a short task.
cd build
./src/mrspawner/mrspawner -agent agent_loop \
    -model ../qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -task "What is 2 + 2? Answer with the number only." \
    -maxIterations 4
```

The agent starts the model server, drives the state -> decision -> tool call
-> observation cycle with the model and prints the decisions and the answer of
the agent:

```
[Info] The agent_loop agent runs the task with the ... model: What is 2 + 2? ...
[Info] The decision of the agent: 4
[Info] The agent_loop agent completed the task.
[Info] The answer of the agent: 4
```

The exit code of the executable is 0 when the agent completed the task and 1
when the task failed, was cancelled or the agent could not be started.

An already running llama.cpp service (or any OpenAI compatible model server)
is used with the manual mode of the plugin - no runtime is installed and no
server is started by the agent:

```sh
# ~/.config/QuasarApp/MrSpawner.ini
[General]
llamaCppMode=manual
llamaCppUrl=http://127.0.0.1:8080
llamaCppMaxTokens=512
```

The settings of the LlamaCpp plugin (`llamaCppMode`, `llamaCppUrl`,
`llamaCppToken`, `llamaCppModel`, `llamaCppInstallDir`, `llamaCppMaxTokens`,
...) are documented in `src/plugins/LlamaCpp/src/private/llamaservice.h`. A
model recommendation configuration file (the `config` mode of the plugin) is
an example in [llama-cpp-model.json](llama-cpp-model.json).

## 4. Give the agent skills

A skill is an instruction the agent loads with its prompt. The
PromptBasedSkills plugin reads the `*.md` files of the skills directories:
the directory of the `-skillsPath` option, the `skills` directory next to the
executable and `~/.agents/skills`.

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Review the code style of the project." \
    -skillsPath ../examples/skills
```

[skills/code_style.md](skills/code_style.md) is an example skill of this
directory. The BinarySkills plugin reads the skill DIRECTORIES (a `SKILL.md`
document with the executables of the skill) from the same directories.

## 5. Connect MCP servers

The McpServers plugin connects the Model Context Protocol (MCP) servers of the
configuration of the `-mcpServersPath` option (a JSON file with the server
definitions or a directory with `*.json` files) and registers the tools the
servers discovered with the tool bus of the agent.

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "List the files of the /tmp directory." \
    -mcpServersPath ../examples/mcp-servers.json
```

[mcp-servers.json](mcp-servers.json) is an example configuration with one
stdio server and one Streamable HTTP server.

## 6. The smoke test of the agent

`scripts/smoke-test.sh` runs the whole chain of the agent with an actual model
(the build, the model download, the model server of the LlamaCpp plugin, the
agent loop and the verification of the answer) and writes its whole log into
`.smoke-test/smoke-test.log`:

```sh
scripts/smoke-test.sh
```

The `Agent smoke test` workflow (`.github/workflows/smoke-test.yml`) runs the
same script on the Linux runner for every pull request and nightly, and
uploads the log of the run as its artifact.