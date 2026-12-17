# Mr.Spawner

Light and fast AI agent written on modern C++.

## Project structure

| Module | Description |
|--------|-------------|
| **Core** (`src/Core`) | The main implementation of all project functions. Works without Qt. |
| **Interfaces** (`src/Interfaces`) | A super lightweight library that contains all public interfaces of the project. |
| **mrspawner** (`src/mrspawner`) | A CLI tool for running the agent. Depends on all modules except tests. |
| **tests** (`tests`) | The testing tool based on QtTest. Depends on Core and Qt. |

## Building

The project is builded with CMake (3.19+). Qt6 is required only for the
tests module, the `Core`, `Interfaces` and `mrspawner` modules work without Qt.

```sh
cmake -B build -DCMAKE_PREFIX_PATH=<path-to-Qt6> -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

To build without the tests module (no Qt required):

```sh
cmake -B build -DMRSPAWNER_TESTS=OFF
cmake --build build
```

## Usage example

The [examples](examples/README.md) directory carries a worked example of
running the agent: the command line of the `mrspawner` executable, a task with
an actual AI model (the LlamaCpp plugin installs the llama.cpp runtime and
starts the local model server with the model of the `-model` option), an
example skill, an example MCP server configuration and an example llama.cpp
model recommendation configuration.

```sh
cd build
./src/mrspawner/mrspawner -agent agent_loop -model <path-to-a-gguf-model> \
    -task "What is 2 + 2? Answer with the number only."
```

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
| **make test** | The run tests for a project (dependent of QtTest and CQtDeployer) |
| **make doc** | The generate a documentation for a project (dependent of doxygen) |
| **make deploy** | The generate distribution for a project (dependent of CQtDeployer) |
| **make release** | The prepare the release of a project (dependent of CQtDeployer) |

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

