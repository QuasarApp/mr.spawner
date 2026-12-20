# The documentation of Mr.Spawner

The documentation of the Mr.Spawner agent: the usage of the agent (every use
case of running it) and the documentation of every plugin of the project
(again with every use case of the plugin).

| Document | Description |
|----------|-------------|
| [usage.md](usage.md) | The usage of the agent: the build, the command line, the configuration file and **every use case** of running the agent - a task with the model server of the agent (the auto mode of the LlamaCpp plugin), a task with an **already running llama.cpp service** (the manual mode), a task with a model recommendation configuration (the config mode), the skills, the MCP servers, the bounds of a run, the exit codes and the logging. |
| [plugins/agent_loop.md](plugins/agent_loop.md) | The `agent_loop` plugin: the agent of the project (the state -> decision -> tool call -> observation cycle) and its use cases. |
| [plugins/base_tools.md](plugins/base_tools.md) | The `base_tools` plugin: the tools of the agent (the filesystem, the project search, the terminal and the task tracking) and the use case of every tool. |
| [plugins/prompt_based_skills.md](plugins/prompt_based_skills.md) | The `prompt_based_skills` plugin: the text (md) skills of the agent and its use cases. |
| [plugins/binary_skills.md](plugins/binary_skills.md) | The `binary_skills` plugin: the binary skills of the agent (a skill directory with the documentation and the executables) and its use cases. |
| [plugins/llama_cpp.md](plugins/llama_cpp.md) | The `llama_cpp` plugin: the llama.cpp model protocol (the auto, the manual and the config modes), every setting of the plugin and the use case of every mode. |
| [plugins/mcp_servers.md](plugins/mcp_servers.md) | The `mcp_servers` plugin: the Model Context Protocol (MCP) servers of the agent, their configuration and the use cases of the plugin. |

The [examples](../examples/README.md) directory of the repository carries the
example files of the agent (an example skill, an example MCP server
configuration and an example llama.cpp model recommendation configuration).

The documentation is published as a Material-style documentation site (issue
#63): the `scripts/build-docs.sh` script of the repository builds the site
(the MkDocs Material theme: every documentation page with the sidebar
navigation, the search, the responsive layout and the light/dark theme, the
Download button of the latest release and the Read API button of the Doxygen
API reference) and the `Deploy Documentation` workflow deploys it to
https://quasarapp.github.io/mr.spawner/.

## The verification of the documentation

The documentation is verified by the `documentationTest` slot of the test suite
(`tests/units/documentationtest.cpp`): the test checks that every plugin of the
project has a documentation file, that every configuration setting documented
for a plugin is a setting the plugin really reads (and the other way around),
that every command line option documented in the usage document is an option
the `mrspawner` executable really accepts, that every example file of the
documentation exists and carries the documented content, and that every test
slot the documentation names as the verification of a use case is a real slot
of the test runner.