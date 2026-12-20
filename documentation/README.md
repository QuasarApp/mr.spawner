# The documentation of Mr.Spawner

Mr.Spawner is a light and fast AI agent written in modern C++ (see the
[repository](https://github.com/QuasarApp/mr.spawner)). This documentation
describes the agent and its plugins: the usage guide with every use case of
running the agent, and one page per plugin of the project with its use cases,
its settings and the test that verifies it.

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
example files of the agent: an example skill, an example MCP server
configuration and an example llama.cpp model recommendation configuration.

## The documentation site

The documentation is published as a Material-style website:
<https://quasarapp.github.io/mr.spawner/> (issue #63). The `Deploy
Documentation` workflow of the repository builds the site with the
`scripts/build-docs.sh` script: the MkDocs Material theme gives every page the
sidebar navigation, the search, the responsive layout and the light/dark
theme, and the header of the site carries two action buttons - the Download
button (the latest release of the project) and the Read API button (the
Doxygen API reference, which the build embeds in the `api/` directory of the
site).

## The verification of the documentation

The `documentationTest` slot of the test suite
(`tests/units/documentationtest.cpp`) verifies the documentation: every plugin
of the project has a documentation file, every configuration setting documented
for a plugin is a setting the plugin really reads (and the other way around),
every command line option documented in the usage document is an option the
`mrspawner` executable really accepts, every example file of the documentation
exists and carries the documented content, every test slot that the
documentation names as the verification of a use case is a real slot of the
test runner, and every documentation page is navigable on the site.