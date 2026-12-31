# The `agent_loop` plugin

The agent loop of the Mr.Spawner agent: the plugin library that provides the
agent functionality (the state -> decision -> tool call -> observation cycle of
the `IAgent` interface) as a plugin.

| | |
|---|---|
| Plugin name | `agent_loop` |
| Library | `src/plugins/AgentLoop` (the `AgentLoop` target) |
| Interfaces | `IPlugin`, `IAgentProvider` |
| Configuration | none (the agent reads its systems from the plugin manager) |
| Provides | the agent of the project (the `Agent` class of the Core module) |

The plugin implements the `IAgentProvider` interface: the plugin manager loads
the library, initializes the plugin, takes over the provided agent
(`PluginManager::agent()`) and connects the tool manager, the skill manager,
the MCP server manager and the network protocol manager of the agent with it
automatically. The agent itself is the `Agent` class of the Core module - the
plugin is the plugin-system entry point of the agent loop functionality, so the
agent can be replaced by another agent plugin without touching the host
application.

## The use cases of the plugin

### 1. Run a task with the agent (the `-agent agent_loop` option)

The agent of the run is selected with the name of the plugin that provides it
(`IAgent` has no name of its own, the registry key of the plugin manager is the
plugin name):

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "What is 2 + 2? Answer with the number only."
```

The agent drives the loop until the task is completed, failed or cancelled and
prints the decisions and the answer of the model (the exit code of the
executable is 0 for a completed task and 1 otherwise - see
[usage.md](../usage.md)).

### 2. Bound the run with the iteration limit

The default iteration limit of the agent is unlimited (`Agent::DefaultMaxIterations`):
the agent works on the task until the task is done. A concrete limit bounds one
run:

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "..." -maxIterations 4
```

The loop stops with the `Failed` state only when the caller set a concrete limit
and the model does not complete the task within those steps, or when the model
answers with a malformed tool call in every step (`Agent::MaxInvalidDecisions`,
3 steps). A plain text announcement before the first tool call is fed back
without a separate failure limit; the normal iteration limit bounds that
recovery loop.

### 3. Run the agent with the tools, the skills and the MCP servers of the agent

The plugin manager connects the registries of the agent with the agent of the
plugin automatically: the tool calls of the model decisions are executed with
the tool manager (the tools of the BaseTools plugin and the tools the MCP
servers discovered), the skills are registered with the skill manager and the
model queries run through the default protocol of the network protocol manager.

### 4. Approve the tools that need the approval of the user (the yolo mode)

A tool that reports `ITool::requiresApproval()` (the destructive tools of the
BaseTools plugin: `write_file`, `edit_file`, `delete_file`, `run_command`, and
the MCP servers configured with `requiresApproval`) is subject to the approval
of the user. The agent runs in the **yolo mode by default**
(`IAgent::setYoloMode()`): in the yolo mode such a tool runs without asking the
user, so the agent works on the task without waiting for an approval that may
never come.

With the yolo mode disabled (the `-yolo` option of the executable with a
`false` bool state value or the `yolo` configuration setting with a `false`
value), the agent emits the
`approvalRequested` signal before the tool call step and the host application
asks the user. The `mrspawner` CLI answers the request with an interactive
console question (`Allow the tool call? [y/N]`, carrying the name, the
description and the parameters of the call): an answer of `y`/`yes` grants the
approval with `IAgent::setToolApproved(toolName, true)` and the tool runs;
every other answer (and a closed input) leaves the approval ungranted - the
tool call is rejected (`ToolStatus::Rejected`, the tool does not run) and the
rejection is reported to the model as the observation of the next decision
step. The result of every tool call (the output, the failure or the rejection
of it) is reported with the `observationMade` signal, so the work of the tools
is visible in the log of the run.

### 5. Cancel a running task

`IAgent::cancel()` stops a RUNNING loop: the in-flight model query and tool call
are aborted and the loop ends with the `Cancelled` state. A cancel that arrives
when no loop runs is ignored, so it never affects a later run.

### 6. Retry the failed model calls and recover from the failed tool calls

A failed model query is retried up to `maxRetries()` times (3 by default); a
failed tool call (including an unknown tool), a rejected tool call and a
malformed tool call decision are reported to the model as the observation, so
the model self-corrects in the next decision step.

The decision parsing accepts BOTH tool call formats of the agent: the single
JSON object with the `"tool"` key of the instructions
(`{"tool": "<tool name>", "parameters": {...}}`) and the XML function call
format of the models that were trained with it (the `<function=name>` block
with the `<parameter=key>value</parameter>` entries, issue #88 - the shape a
reasoning model answers with when it concludes that it needs to execute a
command). An answer in either format runs the tool call of the loop, so the
session does not end with a tool call text as the answer of the agent; an
answer in either format that is malformed is fed back to the model as the
error observation instead of completing the task.

A plain text answer before any tool call of the run is a premature
announcement of the model (issue #104): a status or intent text ("I will
test the tools now") is not the final result of the task, so it is fed
back as the observation instead of ending the task with the `Completed`
state - the model calls the tool it announced. A text answer completes
the task only after a tool call of the run, or as the explicit completion
object `{"done": true, "answer": "<final result>"}` for a task that needs
no tools (the instructions of the agent require exactly one decision per
step - a tool call or the explicit completion). A malformed completion
object is fed back like a malformed tool call. Repeated announcements are
fed back in the same way and do not fail the task after a fixed number of
steps; the normal iteration limit bounds a run that never reaches a tool
call or an explicit completion.

## The configuration of the plugin

The plugin reads no configuration settings: the agent of the plugin takes its
systems (the tool manager, the skill manager, the MCP server manager and the
network protocol manager) from the plugin manager of the host application, and
the run of the agent is configured with the options of the executable (the
`-agent`, the `-task` and the `-maxIterations` options - see
[usage.md](../usage.md)).

## The plugin metadata

The `data()` method of the plugin reports the name, the version, the description,
the current iteration limit (`maxIterations`) and the retry limit of the agent
(`maxRetries`) of the plugin.

## The verification of this documentation

The `agentTest` slot of the test suite (`tests/units/agenttest.cpp`) verifies
the agent of the plugin: the states of the loop, the task run until the task is
done, the iteration limit, the cancellation of a running loop, the tool approval
gate and the yolo mode (the tool that needs the approval runs without asking in
the yolo mode of the default, and the approval gate asks with it disabled), the
`observationMade` report of the tool results, the retries and the error
recovery (the malformed JSON and the malformed XML function call decisions are
fed back to the model, the XML function call of issue #88 is executed as a tool
call, the premature text announcement of issue #104 is fed back instead of
completing the task and the explicit `{"done": true, "answer": ...}` completion
completes a task without tools), the metatype registration of the decision signals and the plugin
wiring of the plugin manager. The `documentationTest` slot verifies that this
document exists and that the plugin it documents is a plugin of the project.