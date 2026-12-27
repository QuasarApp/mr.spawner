# The usage of the Mr.Spawner agent

Every use case of running the Mr.Spawner agent: the build of the project, the
command line of the `mrspawner` executable, the configuration file and the use
cases of the agent - a task with the model server of the agent, a task with an
**already running llama.cpp service**, a task with a model recommendation
configuration, the skills, the MCP servers, the context sessions, the bounds of
a run, the exit codes and the logging.

The documentation of every plugin of the project (with every use case of the
plugin) is in the [plugins](plugins/) directory; the example files of the agent
are in the [examples](../examples/README.md) directory. The fast install of the
agent (the `install.sh` / `uninstall.sh` scripts of the site, the latest stable
release of the project) is documented in the
[installation document](install.md).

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

  -a, -agent <name>      the agent that must be run (the name of the plugin
                         that provides the agent, e.g. agent_loop)
  -t, -task <text>       the task the agent works on
  -m, -model <name>      the AI model the agent uses (the path of the .gguf
                         model file of the llama.cpp protocol)
  -i, -maxIterations <count>
                         the maximum number of the decision steps of one task
                         run (below 1: the unlimited default of the agent)
  -w, -workDirectories <paths>
                         the working directories whitelist of the agent: a
                         comma separated list of directories the agent
                         modifies (the file tools of the base tools plugin
                         reject every mutation outside them), every
                         subdirectory of them is allowed recursively and the
                         access outside them is read-only; without the option
                         the whitelist carries the current working directory
                         of the process (the PWD of the run)
  -s, -skillsPath <path> the directory with the additional agent skills
  -c, -mcpServersPath <path>
                         the MCP server configuration of the McpServers plugin
  -e, -session <id>      the context session the agent works in (any id, e.g.
                         "my session"): the prior context of the session is
                         restored before the task runs, the task continues the
                         conversation and the new messages are stored in the
                         session (the session is created lazily when it does
                         not exist yet)
  -n, -sessionsPath <path>
                         the directory of the context session store (the
                         -session option; the default is ~/.agents/sessions)
  -o, -host <address>    the address of an already running model service (a
                         host or an http(s) URL): the agent connects to that
                         service (the manual mode of the LlamaCpp plugin,
                         the use case of section 5)
  -p, -port <port>       the port of the model service of the -host option
  -k, -token <token>     the API token of an already running model service
                         (the -host option): the agent sends it to the
                         service as the Bearer authentication token of the
                         model queries (a service that protects its endpoint
                         with an API key)
  -r, -reasoning <level> the abstract reasoning level of the AI model
                         ('off', 'low', 'mid' - the default - or
                         'max'): the agent resolves it against the
                         reasoning levels the model exposes and sends the
                         resolved level with the model queries
  -y, -yolo <bool>       the yolo mode of the agent as ONE bool state
                         (enabled/disabled, the default of every run is
                         enabled): with the enabled state the tools that
                         require the approval of the user run without
                         asking, with the disabled state the agent asks on
                         the console (Allow the tool call? [y/N]) before
                         it runs such a tool
  -h, -help              the help message
  -verbose <level>       the verbose level of the debug log of the run
  -fileLog <path>        the path of the log file of the run
```

The QuasarApp library adds the two base options of every console application of
the project: `-verbose <level>` (the debug log) and `-fileLog <path>` (the log
file of the run).

Every option of the agent carries a **short single character form** (the first
name of the lines above: `-a`, `-t`, `-m`, ...): the short form works with the
single dash and the double dash form (`-a agent_loop`, `--a agent_loop` and
`-agent agent_loop` select the same option), and the help message of the run
(the `-h` option) lists the two forms of every option (`-a, --agent <name>`).
The `-m` and the `-h` options carried the short form before; every other
option of the agent carries it now (the review of EndrII on issue #95: "on our
side we must implement short options for all supported commands").

The value of an option is the argument that follows it (`-m foo`) or the text
attached to the option name with an equals sign (`-m=foo`). The command line is
parsed with the native single dash word option mode of the Qt
QCommandLineParser (the `ParseAsLongOptions` mode - the mode the Qt tools
`uic`, `rcc` parse their arguments with - selected by the `Params` class of
the QuasarApp library): a single dash token is recognized as an option only
when its name (the text before an attached `=` value) is the exact name of a
registered option, and an unknown single dash token is reported as the
unknown option with the name the user typed it (`-hos` -> `Unknown option
'hos'.` - the native error text of the Qt parser). A typo like `-taks` is
reported as an unknown option instead of running the `-t` option with the
value `aks` (the compacted short option form of the Qt QCommandLineParser,
where `-taks` would be the `-t` option with the value `aks`, is not accepted
- the review of ramanyankovichdev on PR #98).

Every option can also be set in the configuration file of the application
(`~/.config/QuasarApp/MrSpawner.ini` on Linux, the `[General]` section), with
the priority: **command line > configuration file > default value**.

The `-workDirectories` option carries the **working directories whitelist** of
the agent (the `workDirectories` setting of the configuration file carries the
same comma separated list with the same priority): the file tools of the agent
modify only the files inside the whitelisted directories and the access outside
them is read-only -

* the whitelist is a comma separated list of directories (for example
  `-workDirectories ../my-project,/tmp/scratch`): the user adds the
  directories the agent may modify, every subdirectory of them is allowed
  recursively;
* with the whitelist set, the mutations inside it (`write_file`,
  `edit_file`, `delete_file`) succeed as expected;
* every mutation attempt outside the whitelist (an absolute path, a
  `..` traversal out of the directories, a prefix bypass - a sibling
  directory that shares the prefix of a whitelisted directory - or a
  path that carries a whitelisted directory in the middle of the
  string) is rejected with an explicit permission error (the target
  path and the whitelist are named in the error, the rejection is fed
  back to the model as the observation and logged for the
  observability of the run);
* the boundary check resolves the target path with the Qt path
  functions only (`QFileInfo::absoluteFilePath()`, `QDir::cleanPath()`
  - the `..` components are resolved lexically) and tests it with the
  indexOf method against every directory of the list: the target is
  allowed when its path starts with the directory (the index of the
  directory prefix is 0, every subdirectory of them is allowed
  recursively; a prefix found somewhere in the middle of the string is
  not a match); the symlinks are not resolved by the check - the file
  system resolves them when the file is opened;
* reading files outside the whitelist (`read_file`, `list_dir`,
  `find_files`, `grep_search`) stays functional;
* without the option (and without the setting) the whitelist carries the
  current working directory of the process (the PWD of the run): the agent
  modifies only the files inside the directory the run was started from.

The `-yolo` option carries the **yolo mode** of the agent as ONE bool state
(enabled/disabled) - the approval policy of the tools that require the
approval of the user (the destructive tools of the project - `write_file`,
`edit_file`, `delete_file`, `run_command` - and the tools of the MCP servers
that report `requiresApproval`):

* the option takes the bool state of the mode: `true`/`false`, `1`/`0`,
  `yes`/`no`, `on`/`off` or `enabled`/`disabled` (case-insensitive), as in
  `mrspawner -agent agent_loop -task "..." -yolo false`; a value that is not
  a bool state aborts the run with an error (the exit code 1);
* **the yolo mode is enabled by default**: with the enabled state (the
  default of every run) such a tool runs without asking the user, the agent
  works on the task without waiting for an approval that may never come;
* with the **disabled state** the agent asks on the console
  (`Allow the tool call? [y/N]`, carrying the name, the description and the
  parameters of the call) before it runs such a tool - an answer of `y`/`yes`
  runs the tool, every other answer (and a closed input) rejects the tool call
  and the rejection is reported to the model as the observation;
* the mode can also be set in the configuration file (the `yolo` setting with
  the same bool state), the command line option overrides the configuration
  file (command line > configuration file > default).

The command line is validated before the configuration is parsed: an unknown
option aborts the run with the native error of the Qt QCommandLineParser (the
`Params` class of the QuasarApp library reports the parser error text) that
names the unknown option as the user typed it (the single dash form included -
the mistyped `-hos` argument is reported as the unknown option 'hos') and the
help hint (the exit code 1, the agent is not started) - a valid option of the
command line is never silently dropped together with an unknown one.

The `-host`, `-port`, `-token` and `-m` options take the address, the API
token and the model of an **already running** model service (the manual mode
use case of section 5): they are the flags the user knows from the
`llama-server` program of llama.cpp, but here they are options of the
`mrspawner` agent - the agent does not run the `llama-server` program, it
connects to the service that the user started. The `-token` option takes the
API token of a service that protects its endpoint with an API key (a
`llama-server` started with an API key): the agent sends it to the service
as the Bearer authentication token of its model queries. Every other flag of
the `llama-server` program is NOT an option of the agent, and the rest of
the configuration of the plugin (the token bound of the answers, ...) is
available with the `llamaCpp*` settings of the configuration file
([plugins/llama_cpp.md](plugins/llama_cpp.md)).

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

The `-model` option selects the model of the run only (issue #90): the agent
injects it into its configuration for the run with the Manual save mode (the
same pattern as the `-host`/`-port`/`-token` options), so the model of a run
never rewrites the configuration file of the user and never leaks into the
following runs; a persistent model is the `llamaCppModel` setting of the
configuration file.

Every setting of the plugin (the install directory of the runtime, the port of
the managed server, the backend of the release archive, ...) is documented in
[plugins/llama_cpp.md](plugins/llama_cpp.md).

## 5. Use case: a task with an already running llama.cpp service (the manual mode)

The agent does not have to install and start the model server itself: an
**already running llama.cpp service** (or any other OpenAI compatible model
server) is used with the **manual** mode of the plugin. The agent takes the
address of the service with its own `-host` and `-port` options (and the model
of it with `-m`): in this mode the plugin installs nothing, starts nothing and
stops nothing - it health checks the service of the user and queries it:

```sh
# 1. Start the model server yourself (the llama.cpp server of the user; the
#    --host, --port and -m flags of this line are the flags of the
#    llama-server program, not options of the agent).
llama-server --host 127.0.0.1 --port 8080 -m qwen2.5-1.5b-instruct-q4_k_m.gguf

# 2. Run the agent with the running service: the -host and -port options of
#    the agent take the address of that service, the -m option the model of it.
./src/mrspawner/mrspawner -agent agent_loop \
    -host 127.0.0.1 -port 8080 \
    -m qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -task "What is 2 + 2? Answer with the number only." \
    -maxIterations 4
```

The `-host` option takes a host or an http(s) URL (`-host http://127.0.0.1`
works as well), the `-port` option the port of the service (without it the
address carries its own port; a port without a host is the service of the
local host). The command line options of the manual mode are transient: they
are not written into the configuration file of the user, the next run without
the `-host` option runs in the default mode of the plugin again.

The distribution packages of the agent (the AppImage, the zip, the deb and
the installers of the `deploy` target) carry the LlamaCpp plugin, so this
use case works with the downloaded package as well:

```sh
./mrspawner_<version>_Linux_x86_64.AppImage -agent agent_loop \
    -host 127.0.0.1 -port 8080 -m <model> \
    -task "What is 2 + 2? Answer with the number only."
```

The same configuration can be saved in the configuration file of the
application instead of the command line (the `[General]` section):

```ini
#    ~/.config/QuasarApp/MrSpawner.ini
[General]
llamaCppMode=manual
llamaCppUrl=http://127.0.0.1:8080
llamaCppMaxTokens=512
```

The model of the running service can be selected with the `-m`/`-model` option
of the agent, and a service that protects its endpoint with an API key (a
`llama-server` started with an API key) is used with the `-token` option of
the agent: the plugin sends the token as the `Authorization: Bearer` header
of the model queries. A protected service answers the model queries of an
agent without a token with the HTTP 401 status, and the agent reports that
the service requires an API token and that no token is configured:

```sh
./src/mrspawner/mrspawner -agent agent_loop \
    -host 127.0.0.1 -port 8080 -token <the API token of the service> \
    -m qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -task "What is 2 + 2? Answer with the number only."
```

The same configuration can be saved in the configuration file of the
application instead of the command line (the `[General]` section):

```ini
[General]
llamaCppMode=manual
llamaCppUrl=https://my-model-server.example.com
llamaCppToken=<the API token of the service>
```

The model query of the agent carries the identifier of the model of the run in
the `model` field of the OpenAI compatible chat request: the model of the `-m`
option (or of the `llamaCppModel` setting) when the agent selected one -
validated against the model list of the service, a model the service does not
serve (the local `.gguf` path of an earlier local run) is replaced with the
model of the service with a warning - otherwise the model the service itself
serves - resolved with one
`GET /v1/models` probe of the plugin, so a service that requires the field of
the OpenAI compatible contract answers the query as well. A service that
provides no model list answers the query with the selected model or without
the field.

When the service rejects the model query, the agent reports the reason of the
service instead of the transport error of the network stack: the service
answers its reason in the `error` object of its answer body
(`{"error":{"message":"...","type":"..."}}` of the llama.cpp server), and the
plugin reports it with the HTTP status of the answer:

```
[Error] The agent_loop agent did not complete the task (Failed state): The model
query failed after 4 attempt(s): The llama.cpp service rejected the model query
(HTTP 400): request (60030 tokens) exceeds the available context size (32768
tokens), try increasing it
```

The disconnect of the manual mode leaves the external service untouched: the
plugin stops only the server it started itself (the auto mode and the config
mode without the `url` field of the recommendation configuration).

This use case is verified by the `llamaCppTest` slot of the test suite
(`manualModeAgainstFakeService()`: the plugin connects to the fake service of
the test, queries its `/v1/chat/completions` endpoint and leaves the external
service untouched at the disconnect;
`chatRequestCarriesTheModelOfTheService()`: the chat request carries the model
of the service and the model of the agent wins over it;
`rejectedQueryReportsTheReasonOfTheService()`: the error of a rejected query
carries the reason of the service) and by the `documentationTest` slot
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
launching a server (the config mode with an external service): the `model`
field (the path of the local `.gguf` model file) is not required there - it is
an optional model identifier of the service then, validated against the model
list of the service (used when the service serves it, replaced with the model
of the service with a warning when it does not - the local path never reaches
the queries). The model of the queries is resolved like in the manual mode use
case: the selected model (the `model` field of the configuration, the
`llamaCppModel` setting, the `-model` option) when the service serves it,
otherwise the model the service itself serves (resolved with a `GET /v1/models`
probe - a multi-model (router mode) service validates the model identifier of
the queries against its model list).

The config mode resolves the llama-server binary of the launched server like the
auto mode does: the explicit `llamaCppBinaryPath`, the install directory
(`llamaCppInstallDir`, defaulted to `~/.mrspawner/llamacpp` - the install
directory of the auto mode - when it is not set) and the system `PATH`, so a
runtime installed by an auto mode run is the runtime of the config mode as
well.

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
* `-workDirectories <paths>` bounds the file modifications of the agent to the
  working directories whitelist (a comma separated list of directories, the
  PWD of the run by default; every subdirectory of them is allowed, the access
  outside the whitelist is read-only and every mutation outside it is
  rejected),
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
| 1 | The `-port` option carries a value that is not a port number (1 - 65535): the run is not started. |
| 1 | The `-yolo` option (or the `yolo` setting of the configuration file) carries a value that is not a bool state (enabled/disabled): the run is not started. |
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
  agent: ...`), so the log of the run is the work log of the agent. The tool
  call decisions carry the readable format of the decision: the name of the
  tool and the parameters of the call, one parameter per line
  (`The decision of the agent: the tool call 'write_file'` +
  `    parameters:` + `        path: ...`),
* the result of every tool call is logged as it happens too (`The tool 'X'
  finished with the result:`, `The tool 'X' failed: ...`, `The tool call 'X'
  was rejected: ...`), so the work of the tools is visible in the log of the
  run, not only the decisions of the model,
* the live reasoning output of the model is displayed as a separate section of
  the run while it arrives (`--- The reasoning of the model ---` + the reasoning
  tokens of the model, `--- End of the reasoning of the model ---` when the
  decision step of the model ends): a reasoning model (the chain of thought
  model of the llama.cpp server) shows its thinking before its answer, see
  [plugins/llama_cpp.md](plugins/llama_cpp.md),
* the generation statistics of every model query are logged as they arrive
  (`The model generated N tokens at R tokens/s ...; the M-token prompt was
  processed at S tokens/s ...`): the generation speed of the model (tokens per
  second) and the prompt processing speed of the service,
* the context window usage of every model query is logged as well (`The context
  window uses U/T tokens (P%).`): the tokens the query occupies in the context
  window of the service against the context window size the service reports for
  it (`The context window of the llama.cpp service is T tokens.` at the
  connection),
* the install and the start of the llama.cpp runtime of the auto mode are
  logged as they happen too (`The latest llama.cpp release is ...`,
  `Downloading the llama.cpp release archive ...`, `Extracting the llama.cpp
  release archive ...`, `The llama.cpp release is installed: ...` and `The
  llama.cpp server is running at ... (PID ...)`): the download, the extraction
  and the start of the runtime - the longest steps of a fresh install, minutes
  for the large CUDA release archives - are visible in the log of the run and
  no longer look like a hang (issue #94),
* the `/props` probe request of the connection is logged as well
  (`Requesting the model properties from '...' ...`): the probe waits for a
  cold-starting (sleeping) model of a multi-model service the way the model
  query does (issue #93), and the request line keeps that wait from looking
  like a hang of the connection,
* the final answer is logged with one log line per answer line (`The answer of
  the agent: ...`, the continuation lines of a multi-line answer indented),
* the status of the work of the run is displayed at the end of every run as a
  block separated with text borders (`The status of the work of the agent
  run:`): the tokens the current context window uses, the total context tokens
  available, the total tokens generated and the total tokens prefilled - the
  four work status values of the model protocol of the agent (issue #72), a
  value the protocol does not report displayed as `unknown`,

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

## 13. Use case: continue a conversation in a context session

The agent keeps the conversation contexts of its runs in the **context
sessions** of the context storage (issue #71): every session stores its own
ordered message history, and the `-session` option of the agent names the
session the run works in:

```sh
# 1. The first turn of the session: the session does not exist yet - it is
#    created lazily, the task runs in its fresh context and the messages of
#    the run (the task, the decisions, the tool observations and the answer)
#    are stored in the session.
./src/mrspawner/mrspawner -agent agent_loop \
    -model ../qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -session "my session" \
    -task "My name is Qwen. Remember it." \
    -maxIterations 4

# 2. The next turn: the session with the id exists - its full prior context
#    is restored before the task runs, so the agent continues the
#    conversation (the model answers the name of the previous turn).
./src/mrspawner/mrspawner -agent agent_loop \
    -model ../qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -session "my session" \
    -task "What is my name?" \
    -maxIterations 4
```

The session id is any string (`-session "my session"` works): the context
storage maps it to a safe storage key (a slug with a short hash of the id), so
spaces and special characters never break the session files. The sessions are
stored as JSON files in the session store directory - the `-sessionsPath`
directory (the default is `~/.agents/sessions`) - and the updated context is
persisted back to the store after every message of the run (the checkpoints of
the run), so the next turn of the session reuses it:

```ini
#    ~/.config/QuasarApp/MrSpawner.ini
[General]
session=my session
sessionsPath=/home/user/.agents/sessions
```

The message history of the session is the single source of truth of the
session (the backend-agnostic session architecture - the review of EndrII on
issue #83): the agent continues a session by sending its message history with
the task, and switching the model backend always continues the session
seamlessly from the history stored in the context storage. The agent resumes
a session by asking the model protocol to restore the native session of the
backend (`INetworkProtocol::restoreSession()`, with the stored
`backend_session_id` handle of the session state): a backend that restores its
native session continues the run with its agent instructions and the new
messages only, and a backend that reports "not restored" (the llama.cpp
backend - the server replaces the context of a slot with the prompt of every
request) continues the session by sending the message history with the task.

For the llama.cpp backend the session context is kept in the OWN store of the
agent - the session store directory - and not in the directory of the model
service (the review of EndrII on issue #83): the protocol writes the state
stored in the agent's store back to the model server before the `/slots`
restore of the query runs and collects the state file the `/slots` save
endpoint wrote into the agent's store after the completion, so the sessions do
not depend on the state the service kept (the managed model server saves its
slot state to a transient staging directory - `--slot-save-path`, the
`llamaCppSessionPath` setting, injected by the agent automatically; the
[plugins/llama_cpp.md](plugins/llama_cpp.md) document carries the session
state restore use case). The commit step of the run stores the updated message
history and the backend session handle (if any) in the session store, and when
the model, the quantization or the context parameters changed since the last
run of the session the saved state is invalidated: the agent warns in the log
and replays the message history of the session instead.

The sessions system is verified by the `contextStorageTest` slot of the test
suite (the session id normalization, the lazy creation and the state
persistence), by the `agentTest` slot (`agentRunsInContextSession()`,
`agentRestoresThePriorContextOfTheSession()`,
`agentSessionStateInvalidatedOnModelChange()`,
`agentFingerprintIsKeptWhenTheStateSaveFails()` and
`agentResumesTheNativeBackendSessionOfTheSession()`) and by the `llamaCppTest`
slot (the session state restore/save flow of the plugin: the stored state is
written back to the service before the `/slots` restore and the saved state is
collected into the agent's session store, `sessionStateRestoreAndSave()` and
`sessionStateStoredInTheAgentSessionStore()`).