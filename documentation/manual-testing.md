# The manual testing of the agent (issue #89)

The record of the full manual testing of the described features of the agent:
the review of the documentation, the download of the latest build of the GitHub
Releases (including the prereleases), the installation of the agent with the ZIP
archive and with the DEB package (and the fast install scripts), the CLI
verification, the testing of the remote llama.cpp backend of the issue and the
testing of the auto backend / the auto-deploy llama.cpp mode (every available
scenario). Every bug found during the testing is reported in its own issue of
the repository (the list of the issues at the end of this document).

| | |
|---|---|
| Date of the testing | 2026-12-26 |
| Build under test | `v0.0.207.ec06f433` (the latest build of the Releases, a prerelease - the release action marks every tag release prerelease) |
| Platform | Ubuntu 24.04.5 LTS, Linux x86_64 (the `Linux_x86_64` packages of the release) |
| Remote model service | the llama.cpp router mode service of issue #89 (`http://andrei-5700xt:9931`, build b13499, protected with the API token `1`, the model `unsloth/Qwen3.5-9B-MTP-GGUF:Q4_K_M` - a reasoning model that sleeps after 300 s idle) |
| Local model + runtime | the Qwen3-0.6B-Q8_0 GGUF model; the llama.cpp runtimes b13413 (installed) and b13718 (downloaded by the auto-deploy testing) |

## 1. The review of the documentation

The documentation of the [documentation/](README.md) directory was reviewed
before the testing: the index ([README.md](README.md)), the usage guide
([usage.md](usage.md) - the command line, the start up report, the auto/manual/
config mode use cases, the skills, the MCP servers, the bounds of a run, the
exit codes, the log, the smoke test and the context sessions), the installation
document ([install.md](install.md) - the fast install scripts) and the document
of every plugin ([plugins/](plugins/): the agent loop, the base tools, the
prompt based skills, the binary skills, the llama.cpp protocol and the MCP
servers). The use cases of the documents are the scenarios of the testing below.

## 2. The download and the installation of the agent

### 2.1 The ZIP archive

The `mrspawner_0.0.207.ec06f433_Linux_x86_64.zip` package (22.2 MB) of the
latest build was downloaded from the GitHub Releases and extracted: the package
carries the `bin/` directory (the executable, the six project plugin libraries
and the `qt.conf`), the `lib/` directory (the Qt and the project libraries),
the `plugins/` directory (the Qt plugins), the `icons/`, the `translations/`
and the `mrspawner.sh` run wrapper of the CQtDeployer package.

* `./mrspawner.sh -help` runs the agent from the package (the version
  `0.0.207.ec06f433` and the full option list are printed, the exit code 0).
* The `bin/mrspawner` executable alone does not run standalone (its RUNPATH
  points at the CI build directory - `libCore.so: cannot open shared object
  file`): the package is run through the `mrspawner.sh` wrapper (or through the
  launcher the install script generates), the known shape of the CQtDeployer
  packages of the project.

### 2.2 The DEB package

The `mrspawner_0.0.207.ec06f433_Linux_x86_64.deb` package (16.1 MB) was
installed with `dpkg -i`: the package installs the agent into `/opt/mrspawner`
and links `/usr/bin/mrspawner` to the run wrapper of the package. The `mrspawner`
command runs from any directory after the install (`-help` prints the version
and the options, the exit code 0), and every CLI and model run of this document
was executed with the DEB install of the latest build.

### 2.3 The fast install scripts

The `scripts/install.sh` / `scripts/uninstall.sh` scripts of the
[installation document](install.md) were run with an isolated HOME:

* `install.sh` resolved the latest STABLE release of the project (the
  `releases/latest` endpoint: `v0.0.143.09bc197` - the prerelease builds of the
  release action are not installed, the documented semantics), downloaded the
  `Linux_x86_64` zip package, installed it into `~/.mrspawner` and wrote the
  `mrspawner` launcher into `~/.local/bin` (with the PATH warning of the
  directory when it is not in the PATH of the shell); the installed launcher
  runs (`MrSpawner 0.0.143.09bc197`, the exit code 0).
* `uninstall.sh` removed the install directory and the launcher (the exit code
  0, the install directory is empty after it).

## 3. The CLI verification (the basic functionality)

The exit codes and the error messages of the command line were verified against
the table of the [usage document](usage.md) (section 10) - every documented
case matches:

| Command | Expected (the usage document) | Observed |
|---------|-------------------------------|----------|
| `-h` / `-help` / `--help` | the help message, the exit code 0 | the version + the option list, the exit code 0 |
| an unknown option (`-bogusOption`) | the run is not started, the error lists the unknown options + the help hint, the exit code 1 | the error + the hint, the exit code 1 (the option name is split into its characters - issue #95) |
| `-port 99999` / `-port abc` | the run is not started, the exit code 1 | "The -port option value ... is not a valid port number (1 - 65535)", the exit code 1 |
| `-yolo maybe` | the run is not started, the exit code 1 | "The yolo value 'maybe' is not a bool state ...", the exit code 1 |
| no `-task` | the warning, the exit code 1 | "The task was not provided (the -task option).", the exit code 1 |
| no `-agent` | the warning, the exit code 0 | "The agent name was not provided (the -agent option).", the exit code 0 |
| an unknown `-agent` | the run is not started, the exit code 1 | "The agent 'no_such_agent' is not provided by the loaded plugins.", the exit code 1 |
| `-fileLog <path>` | the log into the file | the log file written with the full log of the run |
| `-verbose 4` | the debug log | the debug messages of the run (the working options table, the plugin details) |

The start up report of the [usage document](usage.md) (section 3) matches the
run: the plugin manager loads the 6 plugins (agent_loop, prompt_based_skills,
llama_cpp, binary_skills, mcp_servers, base_tools), the tool manager registers
the 13 tools, the protocol manager registers the `llama_cpp` protocol and the
plugin manager provides the `agent_loop` agent (one entry per line).

The `-host`/`--host`, `-port`/`--port`, `-token`/`--token`, `-task`/`--task`
and `-agent`/`--agent` options: BOTH the single dash form of the documents and
the double dash form of the issue credentials are parsed by the agent (the
manual mode of the LlamaCpp plugin is entered with both forms - the run of the
double dash credentials completed with the answer of the model, the exit code
0).

## 4. The remote llama backend (the manual mode of the issue credentials)

The remote llama.cpp router mode service of the issue
(`--token "1" --port 9931 --host http://andrei-5700xt`) was tested with the
manual mode of the agent (the `-host`/`-port`/`-token` options):

| Scenario | Result |
|----------|--------|
| the manual mode with the token of the issue (`-host http://andrei-5700xt -port 9931 -token 1`) | the connection, the model list probe and the chat query succeed; the task completes with the answer of the model, the exit code 0 |
| the reasoning stream of the model | the `--- The reasoning of the model ---` section is displayed live (the chain of thought of the Qwen3.5 model), closed with the end marker at the decision |
| the generation statistics + the context window | `The model generated N tokens at R tokens/s ...; the M-token prompt was processed at S tokens/s ...` and `The context window uses U/T tokens (P%).` are logged (the warm run reports the real 131072-token window of the service) |
| the work status of the run | the status box of the four work status values at the end of the run (the used/available context tokens, the generated/prefilled tokens) |
| the service WITHOUT the token | the run fails with the documented two-case report: "The llama.cpp service requires an API token (HTTP 401): no API token is configured ... Provide the API token of the service (the -token option ... or the llamaCppToken setting)", the exit code 1 |
| the service with a WRONG token | "The llama.cpp service rejected the configured API token (HTTP 401): check the llamaCppToken setting or the -token option of the agent.", the exit code 1 |
| the explicit model of the run (`-m "unsloth/Qwen3.5-9B-MTP-GGUF:Q4_K_M"`) | the query carries the model of the option, the task completes, the exit code 0 |
| `-reasoning off` | the selection is reported once with the connection log, NO per-query warning, the task completes, the exit code 0 |
| `-reasoning max` | the task completes, the exit code 0 |
| the context sessions (two runs with `-session "issue89 test"`) | the first run stores the conversation ("My name is Bob."), the second run continues it and answers the name ("Bob"), both runs the exit code 0 |
| the `-yolo false` mode + the tool approval | the agent asks "Allow the tool call? [y/N]" before the `write_file` tool, the approved call runs (the file is created), the exit code 0 |
| the `-workDirectories` boundary | the `write_file` call to a path outside the whitelist is blocked ("The write_file operation was blocked: the target path ... is outside the working directories whitelist ..."), the rejection is fed back to the model, the file is NOT created |
| the skills (`-skillsPath examples/skills`) | the skill manager registers the skills of the directory (the `agent_style` + the `code_style` skills), the run completes |
| the MCP servers (`-mcpServersPath examples/mcp-servers.json`) | the MCP server manager registers the 2 servers of the example configuration (0 configuration errors), the run completes |

The cold start of the remote service (the model sleeps after 300 s idle) is
reported in issue #93: the `/props` probe of the connection gives up after the
10 s health timeout while the router loads the model child, so the first run of
a session reports the unknown context window size (the warm runs report the
real 131072-token window).

## 5. The auto backend / the auto-deploy llama.cpp mode

Every available scenario of the auto mode of the LlamaCpp plugin was tested:

| Scenario | Result |
|----------|--------|
| the auto mode with the runtime installed at the default directory + the `-model` option | the binary is found (no download), the managed server starts, the task completes with the answer of the model, the context window of the service is reported (40960 tokens), the server is stopped at the disconnect (no leftover process), the exit code 0 |
| the AUTO-DEPLOY: the auto mode with an EMPTY install directory | the plugin resolves the latest published llama.cpp release dynamically (b13718), downloads the `llama-b13718-bin-ubuntu-x64.tar.gz` archive (24.8 MB), extracts it with libarchive into the install directory, starts the managed server with the model, the task completes, the exit code 0 (the silent install - issue #94) |
| the auto mode WITHOUT the model | the managed server starts without a model, the model list of the server is empty, the query is answered without the `model` field and the server rejects it ("model name is missing from the request", the HTTP 400) - the run fails with the service reason after the retries, the exit code 1 |
| the config mode with the `url` field against a SINGLE-MODEL service | the connection to the existing service, the task completes with the answer, the context window is reported, the exit code 0 |
| the config mode with the `url` field against the MULTI-MODEL (router) service | the run fails: the `model` field of the recommendation config is required (issue #91) and the local path it carries is sent as the model identifier of the query, which the router rejects ("model '<path>' not found", the HTTP 400 - issue #91) |
| the config mode with the model + the backend + the port (the launched server shape) | the connection fails when the binary is not on the PATH: "The llama-server binary is not available. Install it with the llama.cpp protocol in the auto mode ..." - even when the runtime IS installed at the default install directory of the auto mode (issue #92) |

## 6. The bugs found during the testing

Every bug found during the manual testing is reported in its own issue of the
repository:

| Issue | The bug |
|-------|---------|
| [#90](https://github.com/QuasarApp/mr.spawner/issues/90) | The `-model` option rewrites the configuration file of the user (auto mode): the persisted model leaks into the following runs and the runs against another service fail with the HTTP 400 "model not found" |
| [#91](https://github.com/QuasarApp/mr.spawner/issues/91) | The config mode with the `url` field (an external service) is broken against multi-model services: the `model` field is required and the local path is sent as the model identifier |
| [#92](https://github.com/QuasarApp/mr.spawner/issues/92) | The config mode does not see the runtime installed by the auto mode (the default install directory is auto-mode only); the error of the config mode suggests a fix that does not work |
| [#93](https://github.com/QuasarApp/mr.spawner/issues/93) | The `/props` probe of the connection gives up after 10 s on a cold-starting (sleeping) router model: the context window size and the reasoning levels are lost for the whole run |
| [#94](https://github.com/QuasarApp/mr.spawner/issues/94) | The auto-deploy runtime installation and the managed server start are silent: the lifecycle messages the service emits are never logged |
| [#95](https://github.com/QuasarApp/mr.spawner/issues/95) | The unknown option error of the single dash command line splits the option name into its characters |

## 7. The verification of this document

The manual testing of this document is the testing record of issue #89; the
features it describes are verified by the test suite of the project (the
`documentationTest` slot verifies the shape of the documentation of the project,
the `llamaCppTest` slot verifies every mode of the LlamaCpp plugin against the
fake service of the tests and the `agentTest` slot verifies the agent runtime).
The bugs found during the testing are the issues #90-#95 of the repository
(the fixes belong to the issues themselves).