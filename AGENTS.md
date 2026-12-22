# AGENTS.md

Working agreement for AI agents and human contributors in this repository.

## Short description

Mr.Spawner is a light and fast AI agent written in modern C++ (C++23). It is
built with CMake (3.19+), Qt Core is the base dependency of the project, and
the code is split into small, dependency-ordered modules. The `tests` module
additionally needs the Qt6 Test component (QtTest), the Network component (the
fake HTTP services of the tests) and the HttpServer component (QHttpServer,
the Streamable HTTP MCP fixture server of the tests). The project is licensed
under GPLv3, see the [LICENSE](LICENSE) file.

## Architecture and structure

Dependency order (a module only depends on the modules below it; Qt Core is
the base dependency of all modules):

```
mrspawner (CLI executable, the agent entry point)
    ├── Core (shared library, all project functionality)
    │       └── Interfaces (shared library, public interfaces only)
    ├── Interfaces
    └── QuasarApp (the QuasarAppLib static library, the configuration system)
tests (QtTest executables)
    └── Core  (+ Qt::Core, Qt::Test)
```

Folder layout:

| Path | Description |
|------|-------------|
| `CMakeLists.txt` | Root project. Defines the `MRSPAWNER_TESTS` option and the version string `0.<commit-count>.<commit-hash>` (generated from git history via `updateGitVarsWithHash`), includes the QuasarApp CMake helpers from the `submodules/QuasarAppLib` submodule (the cmake include is internal to the library) and calls `initAll()`. |
| `src/Interfaces/` | Super lightweight shared library with all public project interfaces (e.g. `Interfaces/IAgent.h`). Built against Qt Core, the base dependency of the project; no project dependencies. All module files (the headers and the `Interfaces.cpp` translation unit that compiles their moc files) live in `src/public/Interfaces/`. The library is shared, so the `mrspawner` executable and the plugins of the project run with a single copy of the interfaces instead of a copy inside every plugin. Every class of the module carries the `INTERFACES_EXPORT` macro of `src/public/Interfaces/global.h` (`INTERFACES_LIBRARY` exports the class from the library, the consumers - the executable, the plugins and the tests - import it with `dllimport` on Windows): the import is required there for the `Q_OBJECT` classes, without it the consumers do not import the metaobject of the classes and their signal lookups fail on Windows ("QObject::connect: signal not found"). |
| `src/Core/` | Shared library that implements all project functions. Built against Qt Core. All module files live in one folder, `src/public/Core/` - the header and the implementation file of every class are in the same place (`core.h`, `agent.h`, `pluginmanager.h`, `toolmanager.h`, `contextstorage.h`, `toolskillmanager.h` with their `.cpp` files; `global.h` is generated from `global.h.in` at configure time). The library is shared (the `CORE_EXPORT` macro of `global.h` exports the classes of the library build and imports them in the consumers - the `dllimport` is required on Windows for the metaobject/signal lookups of the `Q_OBJECT` classes): the `mrspawner` executable and the plugins that need the project functions (the AgentLoop plugin links the `Agent` implementation of the agent loop) use the same copy of Core in the process, so no second copy of the module ends up inside a plugin next to the copy of the executable. |
| `src/mrspawner/` | The `mrspawner` CLI tool for running the agent. Depends on all modules except tests and on the `QuasarApp` target of QuasarAppLib; the `QuasarAppUtils::Config` class of QuasarAppLib is the main system of configuration of the console app. `deploy/mrspawner.json.in` configures the CQtDeployer distribution package: the zip/deb/dmg packages plus the AppImage and the Qt Installer Framework (qtifw) installers (issue #56) - every backend is enabled for every platform and CQtDeployer itself creates only the packages its host supports (the AppImage on the Linux hosts, the deb on the Linux hosts, the dmg on the macOS hosts, the qtifw installer as the `.run` file on Linux, the `.exe` file on Windows and the `.app` bundle on macOS), only the installer file name is platform specific (`MRSPAWNER_QTIFW_OUT` of the module CMakeLists, exported to the GitHub Actions environment next to `MRSPAWNER_DISTRO_FULL_NAME`). |
| `tests/` | QtTest-based test suite following the QuasarAppLib test suite structure (`QuasarAppTests/tst_quasarapp.cpp`): the main test runner is `tests/tst_mrspawner.cpp` (the `testMrSpawner` QObject), and every test class is a unit test module in `tests/units/` deriving from the `Test` base class (`tests/units/test.h`), started by the runner through `initTest()`. It builds the single `MrSpawner-tests` executable. |
| `submodules/QuasarAppLib/` | Git submodule (QuasarApp/QuasarAppLib). The QuasarApp static library (Params, Settings/Config, Locales, Global modules) and the QuasarApp CMake helpers (internal to the library at `CMake/`) that provide the `test`, `doc`, `deploy` and `release` CI targets and the deploy/version helpers used by `initAll()`. |
| `submodules/libarchive/` | Git submodule (libarchive/libarchive, pinned to v3.8.11). The archive library of the LlamaCpp plugin: the llama.cpp release archives (tar/tar.gz on Linux/macOS, zip on Windows) are extracted with libarchive instead of the system `tar` tool (issue #38 review). It is the only archive dependency the plugin declares - libarchive does not collect its own dependencies recursively (its CMake runs `find_package()` for every optional backend: zlib, lz4, lzma, zstd, ... and never vendors or downloads them), so the embedding project provides the backends it needs. Added with `EXCLUDE_FROM_ALL` and built as a static library (`archive_static`), the only libarchive target the plugin links. |
| `submodules/zlib/` | Git submodule (madler/zlib, pinned to v1.3.1). The gzip/deflate backend that the project provides for the libarchive build: the `ZLIB_INCLUDE_DIR`/`ZLIB_LIBRARY` normal variables of the LlamaCpp CMake scope (no cache entries are written) point the own `find_package(ZLIB)` run of libarchive at it, `ZLIB_LIBRARY` being the `zlibstatic` target name so its include directories and the build order propagate to `archive_static` and to the plugin. The static `zlibstatic` target provides the gzip/deflate support of the libarchive build on every platform (the Windows CI runners have no system zlib); the submodule is added with `EXCLUDE_FROM_ALL`, so only that static target is built. |
| `.github/workflows/` | `pr.yml` — PR build + test matrix (Windows, Linux, macOS with Qt 6.12.1). `cmake-multi-platform-build.yml` — release builds and distribution uploads on `v*` tags (zip everywhere; deb + AppImage + the qtifw `.run` installer on Linux; dmg + the qtifw `.app.zip` installer on macOS; the qtifw `.exe` installer on Windows). `smoke-test.yml` — the agent smoke test of issue #55: the Linux runner builds the project, downloads an actual GGUF model and runs `scripts/smoke-test.sh` for every pull request, nightly and on demand; the log of the run is uploaded as the `smoke-test-log` artifact. `deploy-docs.yml` — the documentation site deployment of issue #63: the Linux runner runs `scripts/build-docs.sh` (the Material-style site of the `mkdocs.yml` configuration with the Doxygen API reference embedded in its `api/` directory) and deploys the site to the `gh-pages` branch, replacing the Doxygen-only page. |
| `documentation/` | The documentation of the project (issue #55 review): `README.md` (the index of the documentation and the verification of it), `usage.md` — the usage of the agent with EVERY use case of running it (the command line, the configuration file, a task with the model server of the agent, a task with an ALREADY RUNNING llama.cpp service, a task with a model recommendation configuration, the skills, the MCP servers, the bounds of a run, the exit codes and the logging), `install.md` — the fast installation of the agent (the `install.sh` / `uninstall.sh` scripts of the site, issue #78) and `plugins/<name>.md` — the documentation of every plugin of the project with every use case of the plugin, every setting of it and the test that verifies it. The documentation is verified by the `documentationTest` slot of the test suite (`tests/units/documentationtest.cpp`). `site/` carries the sources of the Material-style documentation site of issue #63 (the `partials/header.html` template override with the Download and Read API buttons of the site header and the `assets/mrspawner.css` stylesheet), built by `scripts/build-docs.sh` from the `mkdocs.yml` configuration of the repository root. |
| `examples/` | The example files of the agent (issue #55): `README.md` (the index of the examples), `skills/code_style.md` (an example PromptBasedSkills skill), `mcp-servers.json` (an example MCP server configuration) and `llama-cpp-model.json` (an example llama.cpp model recommendation configuration). The usage of the examples is documented in `documentation/usage.md`. |
| `scripts/` | `smoke-test.sh` — the agent smoke test (issue #55): it builds the project when needed, provides an actual GGUF model, runs the final `mrspawner` executable with the `agent_loop` agent and the model (the LlamaCpp plugin installs the llama.cpp runtime and starts the model server in its auto mode) and verifies the completed state, the answer of the model and the clean shutdown of the plugins in the log of the run. `build-docs.sh` — the build of the Material-style documentation site (issue #63): it stages the documentation sources, generates the Doxygen API reference, builds the `mkdocs.yml` site and embeds the API reference and the legacy Doxygen URL redirect in it. `install.sh` and `uninstall.sh` — the fast install / uninstall scripts of the project (issue #78): `install.sh` resolves the latest stable release of the project (the GitHub releases API `releases/latest` endpoint, the latest non-prerelease release), downloads the zip distribution package of the platform (both package layouts of the releases — the Linux / Windows `bin/` package and the flat macOS package with the executable, the project libraries and the Qt frameworks in the archive root; the generated launcher carries the `LD_*` / `DYLD_*` loader paths and the executable of the layout of the package, the macOS distribution is published for Apple Silicon only) and installs it into `~/.mrspawner` with the `mrspawner` launcher in `~/.local/bin`; `uninstall.sh` removes that install (the `.mrspawner-install` marker of the install is validated against the directory and the recorded package executable before the removal); both are POSIX sh scripts published in the root of the documentation site by the `build-docs.sh` build (the `curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh` form of the issue) and verified by the `installScriptTest` unit test (`tests/units/installscripttest.cpp` — the static checks of the scripts + the isolated end-to-end fixtures that run the real scripts against a fake release API and fake packages of both layouts, Linux/macOS). |
| `doxygen.conf.in` | Doxygen configuration template used by the `doc` target. |

Design rules:

* Qt Core is the base dependency of the project and Qt classes (`QString`,
  `QJsonObject`, `QSharedPointer`, `QStringList`, `QObject`, ...) are the
  priority classes for the project classes over the standard library
  equivalents.
* `Interfaces` has no project dependencies (only Qt Core); `Core` depends on
  `Interfaces` and Qt Core.
* The header and the implementation file of one class (and therefore of one
  module) live in the same folder - a module keeps all of its `.h` and `.cpp`
  files in one place (`src/public/Core/`, `src/public/Interfaces/`,
  `src/plugins/<Name>/src/`); never split the files of one module across
  folders.
* Public headers belong to `src/public/`; anything private stays out of it.
* Generated files (`Core/global.h`, `mrspawner.json`, `doxygen.conf`, the
  `build/`, `Testing/` and `Distro/` directories) are produced at
  configure/build time and are git-ignored — never commit them.
* Every source file carries the GPLv3 header comment used by the existing files.

## Contributing rules

* Branch from `main`; do not commit directly to `main`.
* Keep `Interfaces` free of project dependencies and `Core` the only place for
  project functionality — new functionality belongs in `Core`, new public
  contracts in `Interfaces`. Prefer Qt Core classes for the project classes.
* Add or extend tests in `tests/` for new functionality; new test classes are
  added as unit test modules in `tests/units/` deriving from the `Test` base
  class (implementing the `test()` method) and registered as a `TestCase(...)`
  slot of the `testMrSpawner` runner in `tests/tst_mrspawner.cpp`.
* Follow the existing C++23 style (4-space indentation, `MrSpawner` namespace)
  and the GPLv3 file header.
* Do not edit the `submodules/QuasarAppLib` submodule — changes to the
  QuasarApp library or the build helpers belong to the QuasarApp/QuasarAppLib
  repository.
* A pull request is only mergeable when CI (build + tests on Windows, Linux
  and macOS) is green.

## Build instructions

```sh
# 1. Get the QuasarAppLib submodule (done automatically on fresh clones with --recurse-submodules)
git submodule update --init --recursive

# 2. Configure (Qt6 required: the Core component for all modules, the Test,
#    the Network and the HttpServer components for the tests module)
cmake -B build -DCMAKE_PREFIX_PATH=<path-to-Qt6> -DCMAKE_BUILD_TYPE=Release

# 3. Build
cmake --build build --config Release
```

To build without the tests module (Qt Test not required):

```sh
cmake -B build -DMRSPAWNER_TESTS=OFF
cmake --build build
```

Custom targets created by the QuasarApp CMake helpers (`initAll()`):

| Target | Description |
|--------|-------------|
| `make test` | Run the project test suite (needs QtTest and CQtDeployer) |
| `make doc` | Generate the Doxygen documentation (needs doxygen) |
| `make deploy` | Generate the distribution packages (needs CQtDeployer) |
| `make release` | Prepare the release of the project (needs CQtDeployer) |

## Testing instructions

Prerequisites: Qt6 (`Core`, `Test`, `Network` and `HttpServer` components),
the `cqtdeployer` executable in `PATH`, and a reachable `qmake` of the Qt
installation. The `test` targets deploy the test executables with CQtDeployer
before running them; CQtDeployer receives the qmake path via the
`QT_QMAKE_EXECUTABLE` variable, which the CI sets through the Qt installation
action. With a system Qt (e.g. distro packages) pass it explicitly at
configure time, e.g. `-DQT_QMAKE_EXECUTABLE=$(which qmake6)`.

```sh
# Configure with the tests enabled (default) and Qt
cmake -B build -DCMAKE_PREFIX_PATH=<path-to-Qt6> -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release

# Run the whole test suite
cmake --build build --target test

# Run a single test suite (the project has one test target)
cmake --build build --target testMrSpawner
```

* The `testMrSpawner` target deploys `MrSpawner-tests` into
  `Testing/MrSpawner/` (in the source tree) and executes it there, so the
  executable can also be run manually, e.g. `./Testing/MrSpawner/MrSpawner-tests`.
* QtTest writes a text report to `Testing/MrSpawner/test_report.txt`; CI uploads
  these files as the `unit-test-reports-*` artifacts.
* The same commands are used by the CI (`.github/workflows/pr.yml`), where
  `QT_ROOT_DIR` points to the installed Qt.
* The unit test suite runs hermetically (the tests use their own fake services
  and fixtures). The end to end check of the agent is the smoke test
  (`scripts/smoke-test.sh`, issue #55): it launches the final `mrspawner`
  executable with an actual GGUF model, lets the `agent_loop` agent perform a
  short task and verifies the answer in the log of the run; the
  `.github/workflows/smoke-test.yml` workflow runs it on the Linux runner and
  uploads the log as the `smoke-test-log` artifact.
