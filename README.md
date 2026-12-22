

https://github.com/user-attachments/assets/2643d9ff-1416-4996-8b6d-fb30689bc24f

# Mr.Spawner

Light and fast AI agent written in modern C++.

## Installation

The fast install of the agent (the latest stable release of the project, Linux
and macOS, no root rights needed - the documentation:
[documentation/install.md](documentation/install.md)):

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh
```

The install downloads the zip distribution package of the platform, installs it
into `~/.mrspawner` and writes the `mrspawner` launcher into `~/.local/bin`.
The uninstall removes the install again:

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
```

## Project structure

| Module | Description |
|--------|-------------|
| **Core** (`src/Core`) | The main implementation of all project functions. Built against Qt Core, the base dependency of every module of the project. |
| **Interfaces** (`src/Interfaces`) | A super lightweight library that contains all public interfaces of the project. |
| **mrspawner** (`src/mrspawner`) | A CLI tool for running the agent. Depends on all modules except tests. |
| **tests** (`tests`) | The testing tool based on QtTest. Depends on Core and Qt. |

## Building

The project is built with CMake (3.19+). Qt6 is required for the whole project
(the Core component for every module, the Test, the Network and the HttpServer
components for the tests module).

```sh
cmake -B build -DCMAKE_PREFIX_PATH=<path-to-Qt6> -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

To build without the tests module (Qt Test not required):

```sh
cmake -B build -DMRSPAWNER_TESTS=OFF
cmake --build build
```

## Documentation

The [documentation](documentation/README.md) directory carries the documentation
of the project:

* [documentation/usage.md](documentation/usage.md) - the usage of the agent with
  **every use case** of running it: the command line of the `mrspawner`
  executable, the configuration file, a task with the model server of the agent
  (the auto mode of the LlamaCpp plugin), a task with an **already running
  llama.cpp service** (the manual mode), a task with a model recommendation
  configuration (the config mode), the skills, the MCP servers, the bounds of a
  run, the exit codes and the logging;
* [documentation/plugins/](documentation/plugins/) - the documentation of every
  plugin of the project (the `agent_loop`, the `base_tools`, the
  `prompt_based_skills`, the `binary_skills`, the `llama_cpp` and the
  `mcp_servers` plugins) with every use case of the plugin, every setting of it
  and the test that verifies it.

The [examples](examples/README.md) directory carries the example files of the
agent (an example skill, an example MCP server configuration and an example
llama.cpp model recommendation configuration).

The documentation is published as a Material-style website:
<https://quasarapp.github.io/mr.spawner/> (issue #63). The `Deploy
Documentation` workflow of the repository builds the site with the
`scripts/build-docs.sh` script (the MkDocs Material theme of the
[mkdocs.yml](mkdocs.yml) configuration): the theme gives every page the
sidebar navigation, the search, the responsive layout and the light/dark
theme, and the header of the site carries two action buttons - the **Download**
button (the latest release of the project) and the **Read API** button (the
Doxygen API reference, which the build embeds in the `api/` directory of the
site).

The documentation is verified by the `documentationTest` slot of the test suite:
the test checks that every plugin has a documentation file, that every documented
setting is a setting the plugin really reads, that every documented command line
option is an option the executable really accepts, that every example file of
the documentation exists and that every documentation page is navigable on the
documentation site.

## Smoke test

The `scripts/smoke-test.sh` script launches the final `mrspawner` executable
with an actual model and lets the agent perform a very short task with it (the
`Agent smoke test` workflow runs it on the Linux runner for every pull request
and nightly and uploads its log as the artifact of the run):

```sh
scripts/smoke-test.sh
```

## Build targets

|   Command or make target   |  Description    |
|------|------|
| **make test** | Runs the test suite of the project (needs QtTest and CQtDeployer) |
| **make doc** | Generates the documentation of the project (needs doxygen) |
| **make deploy** | Generates the distribution packages of the project (needs CQtDeployer) |
| **make release** | Prepares the release of the project (needs CQtDeployer) |

## CI

* `pr.yml` - pull request test action for Windows, Linux and macOS.
* `cmake-multi-platform-build.yml` - release build action, creates a GitHub
  release with the distribution packages on the `v*` tags (issue #56): the
  zip package on every platform, the deb package and the AppImage package on
  Linux, the dmg package and the Qt Installer Framework installer (the .app
  bundle of the macOS hosts, uploaded as its zip archive) on macOS and the
  Qt Installer Framework installer on Linux (.run) and Windows (.exe). Every
  deploy backend is enabled for every platform - CQtDeployer creates the
  packages its host platform supports and skips the rest with a warning.

## License

GPLv3 - see the [LICENSE](LICENSE) file.

