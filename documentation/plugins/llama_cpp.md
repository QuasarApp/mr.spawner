# The `llama_cpp` plugin

The llama.cpp inference support of the Mr.Spawner agent: the `llama_cpp` network
protocol with the auto, the manual and the config operating modes and the full
service lifecycle (install, start, health check, stop, cleanup).

| | |
|---|---|
| Plugin name | `llama_cpp` |
| Library | `src/plugins/LlamaCpp` (the `LlamaCpp` target) |
| Interfaces | `IPlugin`, `IProtocolProvider` |
| Protocol | `llama_cpp` (`ProtocolType::LlamaCpp`) |
| Configuration | the `llamaCpp*` settings (the table below) |
| Provides | the model protocol of the agent (the model queries) |

The plugin registers its `llama_cpp` protocol with the network protocol manager
of the plugin manager, so the agents of the agent plugins query their model
through it. The model query runs against the OpenAI compatible
`/v1/chat/completions` endpoint of the llama.cpp server: the server applies the
chat template of the model to the messages, so an instruction tuned model
answers the task of the agent instead of continuing the document of the agent
prompt. All three answer shapes of the server are accepted (the OpenAI compatible
chat answer, the chat style `content` field and the prompt style `completion`
field).

## The configuration of the plugin

Every setting is a key of the QuasarApp configuration of the host application
(the command line option, the `[General]` section of the configuration file or
the default value - the priority: command line > configuration file > default
value):

| Setting | Modes | Description |
|---------|-------|-------------|
| `llamaCppMode` | all | `auto` (the default), `manual` or `config` |
| `llamaCppUrl` | manual, all | the base URL of the service |
| `llamaCppToken` | all | the API token sent as the `Authorization: Bearer` header (only to the llama.cpp service) |
| `llamaCppBinaryPath` | auto | the explicit path of the llama-server binary |
| `llamaCppInstallDir` | auto | the install directory of the runtime (default `~/.mrspawner/llamacpp`) |
| `llamaCppDownloadUrl` | auto | the explicit release archive URL override |
| `llamaCppRelease` | auto | the pinned llama.cpp release tag of the download (empty: the latest published release is resolved dynamically) |
| `llamaCppLatestReleaseUrl` | auto | the URL of the latest release API (default: the GitHub releases list endpoint of llama.cpp) |
| `llamaCppChecksum` | auto | the expected SHA-256 checksum of the release archive (optional) |
| `llamaCppBackend` | auto | the backend of the release archive (`auto`, `cpu`, `cuda`, `vulkan`, ...) |
| `llamaCppCudaVersion` | auto | the CUDA version of the cuda backend archive |
| `llamaCppModel` | auto, config | the path of the `.gguf` model file |
| `llamaCppConfigPath` | config | the path of the model recommendation config file |
| `llamaCppPort` | auto, config | the port of the server managed by the plugin (the Mr.Spawner default is 9931; the llama.cpp server listens on 8080 by default) |
| `llamaCppStartTimeoutMs` | auto, config | the start health check timeout (default 60000) |
| `llamaCppMaxTokens` | all | the `max_tokens` value of the model queries (0: the server default) |
| `llamaCppReasoningLevel` | all | the abstract reasoning level of the model queries (`off`, `low`, `mid` - the default - or `max`; `medium` is an alias of `mid`) |
| `llamaCppReasoningLevels` | all | the explicit reasoning levels of the model (a comma-separated list; the fallback of the detection for a service that exposes no reasoning capabilities) |
| `llamaCppSessionPath` | auto, config | the directory of the session state of the agent sessions (issue #71): the managed server starts with `--slot-save-path <dir>/slot-state`, a transient staging directory of the plugin - the `/slots` save of a query writes the state file of the session there and the protocol collects it into the session store of the agent, the `/slots` restore of the next query reads the state file the protocol wrote back from the store (the session context is kept in the OWN store of the agent, not in the directory of the service - the review of EndrII on issue #83); the service of a manual mode connection saves its slot states to `<dir>` itself |

The API token is sent to the llama.cpp service only: the release API probe and
the release archive download never carry it, so the token is never leaked to
GitHub or to its release CDN.

## The use cases of the plugin

### 1. The auto mode: the agent installs the runtime and starts the model server

The default mode of the plugin. The protocol locates the llama-server binary (the
explicit `llamaCppBinaryPath`, the install directory or the `PATH`); when it is
missing the runtime is installed with the pre-built release archive of the
official llama.cpp GitHub releases and the server is started with the model of
the `-model` option:

```ini
[General]
llamaCppModel=/path/to/qwen2.5-1.5b-instruct-q4_k_m.gguf
llamaCppInstallDir=/path/to/the/runtime/directory
```

The install follows the install patterns of the official llama.cpp install
script: the runtime is not downloaded when it is already installed, the archive
is streamed into a temporary file of the install directory and is moved into its
final name only after the whole answer arrived and its checksum was verified,
the archive is extracted with libarchive (the tar/tar.gz archives of the
Linux/macOS releases and the zip archives of the Windows releases), the
extracted binary is made executable, the symbolic links of the archive (the
shared libraries of the releases) are recreated and the managed server is
started with the library directories of the install tree in its library path.

When neither `llamaCppDownloadUrl` nor `llamaCppRelease` is set the plugin does
not hardcode the llama.cpp version: the latest published release that provides
the release archive of the current platform is resolved dynamically at the
install time through the releases list API of the project (the binary releases
of llama.cpp are pre-releases and the stable tagged releases carry no binary
archives).

### 2. The manual mode: an already running llama.cpp service

The plugin connects to the existing service at the user provided `llamaCppUrl`
with the optional `llamaCppToken` API token; nothing is installed or started, the
service is only health checked and queried, and the disconnect leaves the
external service untouched:

```ini
[General]
llamaCppMode=manual
llamaCppUrl=http://127.0.0.1:8080
llamaCppToken=<the API token of the service>
llamaCppMaxTokens=512
```

```sh
./src/mrspawner/mrspawner -agent agent_loop \
    -task "What is 2 + 2? Answer with the number only." -maxIterations 4
```

The same mode is available from the command line of the agent with the `-host`
and `-port` options (the address of the service), the `-token` option (the
API token of a service that protects its endpoint with an API key) and the
`-m` option (the model of it): the agent injects the manual mode with the
address and the API token of the service into its configuration for the run
(the command line options of the agent are documented in
[usage.md](../usage.md)):

```sh
./src/mrspawner/mrspawner -agent agent_loop \
    -host 127.0.0.1 -port 8080 -m qwen2.5-1.5b-instruct-q4_k_m.gguf \
    -task "What is 2 + 2? Answer with the number only."
```

The use case of the whole agent run with this mode is documented in
[usage.md](../usage.md) (the manual mode use case).

The model query of the plugin carries the identifier of the model of the run in
the `model` field of the OpenAI compatible chat request: the `llamaCppModel`
setting (the `-m` option of the agent) when the agent selected a model,
otherwise the model the service itself serves - resolved with one
`GET /v1/models` probe of the plugin. The llama.cpp server serves one model and
ignores the field, while the other OpenAI compatible model services reject a
request without it; a service that provides no model list answers the query
without the field.

### 3. The reason of a rejected model query

A model service that rejects the query answers its reason in the `error` object
of its answer body (`{"error":{"message":"...","type":"..."}}` of the llama.cpp
server - for example
`request (60030 tokens) exceeds the available context size (32768 tokens), try
increasing it`). The plugin reports that reason with the HTTP status of the
answer (`The llama.cpp service rejected the model query (HTTP 400): ...`), so
the log of the run says what the service did not accept: the network stack
reports the status text of the request only (`server replied: Bad Request`),
which says nothing about the rejected request. The authentication challenges of
the service are reported with their own two-case message (the API token of the
service is missing or rejected).

### 4. The config mode: the model server from a recommendation configuration

The model recommendation configuration file of `llamaCppConfigPath` is read; it
contains the startup arguments of the llama.cpp server including the backend
selection, and the server is started accordingly:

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
    "args": ["--ctx-size", "4096"],
    "url": "http://127.0.0.1:8080",
    "token": "<the API token of an external service>"
}
```

The fields of the recommendation configuration: `name` (optional display name),
`model` (the required `.gguf` model file), `backend` (`auto`, `cpu`, `gpu`,
`cuda`, `vulkan` or `metal`, the default `auto`), `args` (the extra llama-server
arguments), `url` (connect to an existing service instead of launching one),
`token` (the API token) and `port` (the port of the launched server). The
backend is mapped to the GPU layer offload argument of the llama-server: `cpu`
maps to `-ngl 0`, every GPU backend maps to `-ngl 999` (the full offload) and
`auto` adds no offload argument.

[../../examples/llama-cpp-model.json](../../examples/llama-cpp-model.json) is
the example recommendation configuration of this use case.

### 5. Select the model of the run

The `-model` option of the agent selects the model of the protocol
(`INetworkProtocol::selectModel()`): the protocol stores it as the
`llamaCppModel` setting and reports it with its `models()`/`activeModel()`
accessors.

### 6. Bound the answer of the model

The `llamaCppMaxTokens` setting bounds the length of the generated answer (the
`max_tokens` field of the model query). Without it the server generates until the
model stops or its context fills, which a CPU server may do for longer than any
fixed total time of a request; the model query of the plugin is bounded by its
idle (transfer) timeout instead, so a long answer is not cut off.

### 7. The reasoning level of the model queries

The depth of the reasoning (the thinking) of the AI model is an abstract
selection (`llamaCppReasoningLevel`, the `-reasoning` option of the agent)
with four levels, resolved against the reasoning levels the active
model/template of the llama.cpp server exposes (issue #61):

| Level | Resolution |
|-------|------------|
| `off` | the reasoning of the queries is disabled (the `enable_thinking: false` thinking switch of the chat template, the `chat_template_kwargs` field of the request) |
| `low` | the lowest/first reasoning level the model exposes |
| `mid` (the default) | the level closest to the arithmetic mean of the reasoning levels of the model (a tie is broken deterministically to the weaker level) |
| `max` | the highest/last reasoning level the model exposes |

The available reasoning levels of the model are detected at the connection
time with the `/props` endpoint of the llama.cpp server (the
`chat_template_caps.reasoning_effort_levels` field of the answer - the
reasoning effort levels the chat template of the model supports). The
detected levels are mapped onto an ordered scale (the llama.cpp reasoning
effort scale: `off`/`none`, `minimal`, `low`, `medium`, `high`, `xhigh`,
`max`; the levels outside the scale are ordered after the known ones) and
the resolved level is sent with every model query in the `reasoning_effort`
field of the OpenAI compatible chat request. The resolved model-specific
level is logged next to the abstract selection of it (the transparency of
the mapping) and the protocol configuration reports it with the
`reasoningLevel`, `availableReasoningLevels` and `reasoningEffort` fields.

A model that exposes no reasoning levels (the capabilities probe of an
older llama.cpp server or of a non llama.cpp OpenAI compatible service)
falls back to the explicit `llamaCppReasoningLevels` setting (a
comma-separated list of the levels of the model); without any level the
query runs with the default of the model and the plugin reports that the
reasoning level has no effect on it. The `off` level of a model that does
not expose an `off`/`none` level disables the reasoning with the thinking
switch of the chat template and reports that the model may not support
that switch.

```ini
[General]
llamaCppReasoningLevel=max
```

```sh
./src/mrspawner/mrspawner -agent agent_loop -reasoning low \
    -task "What is 2 + 2? Answer with the number only."
```

### 8. The reasoning stream, the generation statistics and the context window tracking

The model queries of the plugin are streamed model queries: the chat request of
the query carries the `stream` flag of the OpenAI compatible contract with its
`stream_options` usage report, so the llama.cpp server answers it with a server
sent event stream and the plugin reports what the stream carries as it arrives:

* **The reasoning stream (the chain of thought):** a reasoning model produces
  its reasoning (the chain of thought) before its answer; the server carries the
  reasoning tokens in the `reasoning` (or the `reasoning_content`) field of the
  stream chunks. The plugin relays them as they arrive with the `reasoning`
  signal of the `INetworkProtocol` interface (and with the `reasoning` signal of
  the `IAgent` interface for the hosts of the agent), so the host of the agent
  displays the live reasoning output of the model as a separate section of the
  run, before the final answer of it (the `mrspawner` CLI prints the section
  `--- The reasoning of the model ---` + the reasoning tokens +
  `--- End of the reasoning of the model ---`). The answer chunks of the stream
  are relayed with the `response` signal of the protocol as well. A service
  that does not stream its queries (a service that ignores the `stream` flag of
  the request) answers with the complete JSON answer as before.
* **The generation statistics:** the final chunk of the stream carries the
  `timings` and the `usage` objects of the llama.cpp server: the generation
  speed of the model (`predicted_per_second`, tokens per second), the prompt
  processing speed of the service (`prompt_per_second`) and the token counts of
  the query. The plugin reports them through the `progress` signal of the
  protocol (`The model generated N tokens at R tokens/s ...; the M-token prompt
  was processed at S tokens/s ...`), so the host of the agent logs the
  generation speed and the prompt processing speed of every query. The measures
  the service does not report are left out of the report (a wrong number is
  never reported).
* **The context window tracking:** the context window size of the service is
  read with the `GET /props` probe of the connection (the
  `default_generation_settings.n_ctx` value of the llama.cpp server, with the
  fallbacks of the older servers) AND the reasoning capabilities of the active
  model/template (the `chat_template_caps.reasoning_effort_levels` field - the
  reasoning levels of the reasoning level selection of the section 7) with the
  SAME request; the probe is a best effort operation - a
  service that does not report its context window size keeps the connection
  (`contextSize` of the configuration report is 0 then). The context window
  usage of every query (the tokens the query occupies in the context window:
  the prompt tokens plus the completion tokens of it) is reported through the
  `progress` signal as well (`The context window uses U/T tokens (P%).`, or
  `The model query used U tokens of the context window (...)` when the service
  reports no context window size). The size the service reports is logged at
  the connection (`The context window of the llama.cpp service is T tokens.`)
  and carried by the `contextSize` field of the `configuration()` report of the
  protocol.

### 9. The session state restore of the context sessions

The agent runtime keeps the conversation contexts of its runs in the context
sessions of the context storage (issue #71, the `-session` option of the agent,
the [usage document](../usage.md)): every session stores its own ordered message
history and the agent restores the prior context of a session before the task
runs. For the llama.cpp backend the plugin does not replay the message history
from scratch on every turn of a session: the saved inference state (the KV cache
state dump) of the session is attached to the query with the runtime state
restore options of the llama.cpp server:

* the session context is kept in the OWN store of the agent - the session
  store directory of the context storage (the agent injects it into the
  `llamaCppSessionPath` setting automatically and carries it with the
  `sessionStateDir` parameter of the queries) - not in the directory of
  the model service (the review of EndrII on issue #83): the
  `llamaCppSessionPath` setting names the slot state directory of the
  service, the managed server (the auto mode and the config mode) starts
  with the `--slot-save-path <dir>/slot-state` option pointing at a
  transient staging directory of the plugin, so the `/slots` save and
  restore endpoints of the llama.cpp server are enabled; the service of a
  manual mode connection saves its slot states to `<dir>` itself;
* before a completion of a query of a session, the protocol writes the
  state stored in the store of the agent back to the slot state directory
  of the service and restores it (`POST /slots/0?action=restore` with the
  file name of the state), so the model continues from the saved context
  of the session - the restore is fed with the data of the agent, not
  with the state the service kept; the staged copy is removed after the
  restore (the service does not keep the state of the session);
* after a successful completion, the protocol saves the state of the slot
  (the processed prompt and the generated answer) to the state file
  (`POST /slots/0?action=save`) and collects it into the OWN session
  store of the agent, so the next turns of the session reuse it and the
  service does not hold the session state between turns; the save counts
  as successful only while the store of the agent holds the collected
  state (a save whose state could not be collected is reported as a
  failed save);
* the `/slots` requests carry the model name of the query in their `model`
  field (the model of the agent, otherwise the model of the model list of the
  service - resolved with the model list probe inside the operation when the
  agent has none): the multi-model router mode of the llama.cpp server
  (`--models-dir` / `--models-preset`) proxies every request to the model that
  serves it and rejects a request without a model name with the HTTP 400 status
  ("model name is missing from the request", issue #83), while a single-model
  server ignores the field;
* the state files are compatible-checked: the agent stores the model fingerprint
  of the run in the session state and the state file name carries the fingerprint
  hash - when the model, the quantization or the context parameters changed, the
  saved state is not restored (the agent warns in the log and replays the message
  history of the session);
* every failure of the restore or of the save is graceful: the query runs with
  the full message history (the replay fallback) and the reason is reported in
  the log (a service of a manual mode connection that carries no `/slots`
  endpoint, a state file that was removed, ...);
* a failed SAVE does not mark the saved state of the session as current: the
  protocol removes the stale state file of the failed save and reports the
  failure through `INetworkProtocol::sessionStateSaved()`, and the agent stores
  the model fingerprint of the run in the session state only after a successful
  save - so the next run of the session replays the message history instead of
  restoring the stale cache of an earlier query (the review of EndrII on
  PR #77).

The use case is verified by the `llamaCppTest` slot of the test suite
(`sessionStateRestoreAndSave()`: the state of the session is restored before the
completion and saved after it against the `/slots` endpoints of the fake service;
`sessionStateRestoreFailureFallsBackToReplay()`: a rejected restore does not
fail the query and the message history is replayed;
`sessionStateSaveFailureInvalidatesTheStaleStateFile()`: a rejected save removes
the stale state file and is reported through `sessionStateSaved()`;
`sessionStateRequestsCarryTheModelName()`: the `/slots` requests carry the model
name of the query (the configured model, otherwise the model resolved from the
service) against the router mode fake service that rejects a request without it
(issue #83);
`autoModeManagedServerLifecycle()`: the managed server is started with the
`--slot-save-path` argument of the setting) and by the `agentTest` slot
(`agentSessionStateInvalidatedOnModelChange()`: the fingerprint invalidation of
the saved state of a session;
`agentFingerprintIsKeptWhenTheStateSaveFails()`: the fingerprint of a run whose
state save failed is not stored in the session state).

### 10. The protocol API of a host application

A host application that embeds the agent uses the protocol through the
`INetworkProtocol` interface: `configuration()` (the resolved configuration of
the plugin as a JSON object - the API token is never reported in plain text, its
presence is reported with the `hasToken` field and the context window size of the
service with the `contextSize` field), `configure()` (the JSON
configuration applied to the `llamaCpp*` settings), `models()`/`activeModel()`/
`selectModel()`, `connect()`/`disconnect()`/`isConnected()`, `query()` (the model
query with the `prompt` parameter), `abort()` (the cancellation of an in-flight
query - the managed model server is NOT touched, so aborting one query does not
throw away the loaded model) and the four work status methods of the interface
(`contextTokensUsed()`, `contextTokensAvailable()`, `tokensGenerated()` and
`tokensPrefilled()`, see the next use case).

### 11. The work status of the agent run

The protocol reports the status of the work of the agent run with the four work
status methods of the `INetworkProtocol` interface (issue #72):

* `contextTokensUsed()` - the tokens the current context window uses (the prompt
  tokens prefilled for the last model query plus the tokens it generated - the
  agent resends the whole conversation with every query, so the last query
  carries the used window),
* `contextTokensAvailable()` - the total context tokens available (the `n_ctx`
  value of the `/props` endpoint of the llama.cpp server, read with a best
  effort probe of the connection - a service that does not provide the endpoint
  never fails the connection and reports the unknown size),
* `tokensGenerated()` - the total tokens generated by the model (the sum of the
  completion tokens of every model query of the session),
* `tokensPrefilled()` - the total tokens prefilled for the model (the sum of the
  prompt tokens of every model query of the session).

The token counts of the model queries are read from the `usage` object of the
OpenAI compatible chat answers of the service (`prompt_tokens` and
`completion_tokens`), with the `timings` object of the llama.cpp server answers
(`prompt_n` and `predicted_n`) as the fallback for the answers that carry no
`usage` field at all. A report is used only when it is COMPLETE - both fields
of the selected report must be present - so a missing count is never read as
an invented zero: a partial report (an object with one of its two required
counts) and a service that reports no token counts leave the work status
untouched (no invented numbers). The work status belongs to the running server
session: the counters are cleared when the server starts again. The `mrspawner`
executable displays the four values separated with the text borders of a
display box at the end of every run (the status of the work of the agent run);
a value the protocol does not report (the `0` unknown of the interface) is
displayed as `unknown` instead of a wrong number.

## The verification of this documentation

The `llamaCppTest` slot of the test suite (`tests/units/llamacppstest.cpp`)
verifies every mode of the plugin against the fake llama.cpp service of the test:
the plugin load and the protocol registration, the default auto mode, the
validation of the manual mode, the manual mode against a running service (the
`/v1/chat/completions` endpoint, the API token and the untouched external
service), the `model` field of the chat request (the model of the model list of
the service, the model of the agent over it and the query without the field when
the service provides no model list), the reason of a rejected query (the error
body of the service reported with the HTTP status of the answer), the streamed
model query (the live reasoning output of the model in the `reasoning` and in
the `reasoning_content` field shapes of the stream, the streamed answer chunks,
the generation statistics and the context window usage of the report, the
`stream`/`stream_options` fields of the chat request, the `/props` probe of the
connection and the query report of a service without a context window report),
the metrics of the non streaming JSON answer, the reasoning level mapping (the
`off`/`low`/`mid`/`max` resolution against the reasoning levels of the model -
the top, the bottom and the level closest to the arithmetic mean with the
deterministic tie-breaking - and the detection of the levels from the
`/props` capabilities of the service), the `off` level (the reasoning disabled
with the thinking switch of the chat template, with and without the levels of
the model), the query of a model without reasoning levels (no reasoning field,
the default of the model) and the single `/props` probe of the connection that
reads the context window size AND the reasoning capabilities of the model with
one request, the session state restore and save of the context sessions (the
`/slots` endpoints of the fake service, the replay fallback of a rejected
restore and the `--slot-save-path` argument of the managed server), the work
status of the agent run (the `/props` probe of the connection and the
`contextSize` configuration field, the token counters of the chat answers with
their `timings` fallback, the counters cleared by a repeated connection, the
unknown values of a service that reports none and the refusal of the PARTIAL
reports - an object that carries one of its two required counts only), the
install
failure, the install and the extraction of a fixture
release archive (including the symbolic links of the archive), the dynamic latest
release resolution, the lifecycle of the managed server, the configuration schema
validation, the config mode with and without the `url` field of the recommendation
configuration and the errors of the config mode. The `agentTest` slot verifies
the reasoning relay of the agent (the `reasoning` signal of the agent carries
the reasoning chunks of the protocol), the `networkProtocolManagerTest`
slot verifies the registry the protocol is registered with, and the agent smoke
test (`scripts/smoke-test.sh`) runs the whole chain with an actual model.
The `documentationTest` slot verifies that this document exists and that every
setting it documents is a setting the plugin really reads.
