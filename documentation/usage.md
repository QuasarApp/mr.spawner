# The usage of the Mr.Spawner agent

Every use case of running the Mr.Spawner agent: the build of the project, the
command line of the `mrspawner` executable, the configuration file and the use
cases of the agent - a task with the model server of the agent, a task with an
**already running llama.cpp service**, a task with a model recommendation
configuration, the skills, the MCP servers, the bounds of a run, the exit codes
and the logging.

The documentation of every plugin of the project (with every use case of the
plugin) is in the [plugins](plugins/) directory; the example files of the agent
are in the [examples](../examples/README.md) directory.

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

The QuasarApp library adds the two base options of every console application of
the project: `-verbose <level>` (the debug log) and `-fileLog <path>` (the log
file of the run).

Every option can also be set in the configuration file of the application
(`~/.config/QuasarApp/MrSpawner.ini` on Linux, the `[General]` section), with
the priority: **command line > configuration file > default value**.

The command line is validated before the configuration is parsed: an unknown
option aborts the run with an error that lists the unknown options and the
help hint (the exit code 1, the agent is not started) - a valid option of the
command line is never silently dropped together with an unknown one. The
`--host`, `--port` and `-m` flags of the `llama-server` command of the use
cases below are the flags of the model server program of the user, they are
NOT options of the `mrspawner` agent: the agent takes only the options listed
above and it learns the address of a running model service with the
`llamaCppUrl` setting of the configuration file (the manual mode use case of
section 5).

## 3. The start up report of the agent

The agent lists the registries it loaded at the start up - one entry per line:

```
[Info] The plugin manager loaded 6 plugin(s):
[Info]     - agent_loop
[Info]     - base_tools
...
[Info] The tool manager registered 13 tool(s):
[Info]     - read_file
...
[Info] The protocol manager registered 1 protocol(s):
[Info]     - llama_cpp
[Info] The plugin manager provides 1 agent(s):
[Info]     - agent_loop
```

## 4. Use case: a task with the model server of the agent (the auto mode)

The agent needs a model connection. The LlamaCpp plugin provides the
`llama_cpp` protocol, which installs the llama.cpp runtime and starts the local
model server with the model of the `-model` option (its **auto** mode, the
default mode of the plugin):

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

The model query runs through the OpenAI compatible `/v1/chat/completions`
endpoint of the llama.cpp server, so the server applies the chat template of the
model to the prompt: an instruction tuned model answers the task instead of
continuing the document of the agent prompt.

Every setting of the plugin (the install directory of the runtime, the port of
the managed server, the backend of the release archive, ...) is documented in
[plugins/llama_cpp.md](plugins/llama_cpp.md).

## 5. Use case: a task with an already running llama.cpp service (the manual mode)

The agent does not have to install and start the model server itself: an
**already running llama.cpp service** (or any other OpenAI compatible model
server) is used with the **manual** mode of the plugin. In this mode the plugin
installs nothing, starts nothing and stops nothing - it health checks the
service of the user and queries it:

The `llama-server` line of step 1 below is the model server program of the
user: its `--host`, `--port` and `-m` flags are NOT options of the `mrspawner`
agent (the agent takes only the options of section 2, and an unknown option
aborts the run with an error - see section 2). The agent learns the address of
the running service with the `llamaCppUrl` setting of step 2. The distribution
packages of the agent (the AppImage, the zip, the deb and the installers of the
`deploy` target) carry the LlamaCpp plugin, so this use case works with the
downloaded package as well.

```sh
# 1. Start the model server yourself (the llama.cpp server of the user).
llama-server --host 127.0.0.1 --port 8080 -m qwen2.5-1.5b-instruct-q4_k_m.gguf

# 2. Tell the agent to use the running service with the configuration file of
#    the application (the [General] section):
#    ~/.config/QuasarApp/MrSpawner.ini
[General]
llamaCppMode=manual
llamaCppUrl=http://127.0.0.1:8080
llamaCppMaxTokens=512
```

```sh
# 3. Run the agent with the running service: the agent installs no runtime and
#    starts no server, it only connects to the service of the user.
cd build
./src/mrspawner/mrspawner -agent agent_loop \
    -task "What is 2 + 2? Answer with the number only." \
    -maxIterations 4
```

The model of the running service can be selected with the `-model` option of
the agent, and a service that protects its endpoint with an API token is used
with the `llamaCppToken` setting (the plugin sends it as the `Authorization:
Bearer` header of the model queries):

```ini
[General]
llamaCppMode=manual
llamaCppUrl=https://my-model-server.example.com
llamaCppToken=<the API token of the service>
```

The disconnect of the manual mode leaves the external service untouched: the
plugin stops only the server it started itself (the auto mode and the config
mode without the `url` field of the recommendation configuration).

This use case is verified by the `llamaCppTest` slot of the test suite
(`manualModeAgainstFakeService()`: the plugin connects to the fake service of
the test, queries its `/v1/chat/completions` endpoint and leaves the external
service untouched at the disconnect) and by the `documentationTest` slot
(`documentedManualModeUseCase()`: the configuration of this use case is applied
to the plugin and the plugin resolves it to the manual mode with the documented
URL).

## 6. Use case: a task with a model recommendation configuration (the config mode)

The **config** mode of the plugin starts the model server from a model
recommendation configuration file: the file carries the model, the backend
(cpu, gpu, cuda, vulkan, metal or auto) and the extra arguments of the
llama-server:

```ini
[General]
llamaCppMode=config
llamaCppConfigPath=/path/to/my-model.json
```

```json
{
    "name": "Qwen 2.5 1.5B instruct (CPU)",
    "model": "/absolute/path/to/qwen2.5-1.5b-instruct-q4_k_m.gguf",
    "backend": "cpu",
    "port": 9931,
    "args": ["--ctx-size", "4096"]
}
```

[../examples/llama-cpp-model.json](../examples/llama-cpp-model.json) is the
example recommendation configuration of this use case. A recommendation
configuration with a `url` field connects to the service of that URL instead of
launching a server (the config mode with an external service).

## 7. Use case: give the agent skills

A skill is an instruction the agent loads with its prompt.

* The **PromptBasedSkills** plugin reads the `*.md` files of the skills
  directories: the directory of the `-skillsPath` option, the `skills` directory
  next to the executable and `~/.agents/skills`.
* The **BinarySkills** plugin reads the skill DIRECTORIES (a `SKILL.md` document
  with the executables of the skill) from the `-skillsPath` directory and from
  `~/.agents/skills`.

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Review the code style of the project." \
    -skillsPath ../examples/skills
```

[../examples/skills/code_style.md](../examples/skills/code_style.md) is the
example skill of this use case.

## 8. Use case: connect MCP servers

The McpServers plugin connects the Model Context Protocol (MCP) servers of the
configuration of the `-mcpServersPath` option (a JSON file with the server
definitions or a directory with `*.json` files; the standard `~/.agents/mcp`
directory is scanned too) and registers the tools the servers discovered with
the tool bus of the agent.

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "List the files of the /tmp directory." \
    -mcpServersPath ../examples/mcp-servers.json
```

[../examples/mcp-servers.json](../examples/mcp-servers.json) is the example
configuration of this use case (one stdio server and one Streamable HTTP
server).

## 9. Use case: bound the run of the agent

* `-maxIterations <count>` bounds the number of the decision steps of one task
  run (below 1: the unlimited default of the agent),
* the `llamaCppMaxTokens` setting bounds the length of the answer of the model
  (without it a CPU server generates until the model stops or its context
  fills),
* the `llamaCppStartTimeoutMs` setting bounds the start health check of the
  managed model server (default 60000 ms),
* the `requestTimeoutMs` field of an MCP server configuration bounds one MCP
  request (default 30000 ms).

## 10. The exit codes of the agent

| Exit code | Meaning |
|-----------|---------|
| 1 | The command line carries an unknown option: the run is not started (the error lists the unknown options and the help hint). |
| 0 | The agent completed the task (the answer of the model is in the log). |
| 0 | No `-agent` option was given: the agent was not started (a warning). |
| 1 | The task failed, was cancelled or the agent could not be started. |
| 1 | The `-agent` option names an agent no loaded plugin provides. |
| 1 | No `-task` option was given. |
| 1 | No model protocol is registered, or the protocol was not connected. |

## 11. The log of the run

* `-verbose <level>` writes the debug log of the run,
* `-fileLog <path>` writes the log into a file (the path of the executable with
  the `.log` suffix by default),
* the decisions of the agent are logged as they are made (`The decision of the
  agent: ...`), so the log of the run is the work log of the agent.

## 12. The smoke test of the agent

`scripts/smoke-test.sh` runs the whole chain of the agent with an actual model
(the build, the model download, the model server of the LlamaCpp plugin, the
agent loop and the verification of the answer) and writes its whole log into
`.smoke-test/smoke-test.log`:

```sh
scripts/smoke-test.sh
```

The `Agent smoke test` workflow (`.github/workflows/smoke-test.yml`) runs the
same script on the Linux runner for every pull request and nightly, and uploads
the log of the run as its artifact.

The script verifies the exit code of the executable, the completed state of the
agent loop, the answer of the model and the clean shutdown of the plugins: the
expected answer (`MRSPAWNER_SMOKE_EXPECT`, the `4` by default) is matched in
the answer lines of the log only (`The answer of the agent: ...`), because the
whole log carries the same text in other lines as well (the `q4_k_m`
quantization of the model file name).

The script runs on Linux and on macOS: the parallel job count of the build is
taken from `nproc` or from the POSIX `getconf _NPROCESSORS_ONLN`, and the bound
of the run from `timeout` or from the Homebrew `gtimeout` - a host without one
of them builds and runs unbounded instead of failing on a missing tool.
