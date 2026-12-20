# The `base_tools` plugin

The base tools of the Mr.Spawner agent: the tools the agent uses to work on the
task (the filesystem operations, the project search, the terminal execution and
the task tracking).

| | |
|---|---|
| Plugin name | `base_tools` |
| Library | `src/plugins/BaseTools` (the `BaseTools` target) |
| Interfaces | `IPlugin`, `IToolProvider` |
| Configuration | `workDir` (the working directory boundary of the file tools, see below) |
| Provides | 9 agent tools (registered with the tool manager of the agent) |

The plugin registers its tools with the tool manager of the plugin manager
automatically, so the tools are available to the agent of every agent plugin.
Every tool resolves its relative paths against the working directory of the
agent (the `workDir` setting when it is set, the current directory of the run
otherwise) and reports its failures as structured errors (the missing
parameter, the unknown parameter type, the file errors and the working
directory boundary violations are named in the error message of the result).

## The tools of the plugin

| Tool | Parameters | Approval |
|------|------------|----------|
| `read_file` | `path` (required), `start_line`/`end_line` (int, optional), `numbered` (bool, optional) | no |
| `write_file` | `path` (required), `content` (required) | **yes** |
| `edit_file` | `path`, `old_string`, `new_string` (required), `replace_all` (bool, optional) | **yes** |
| `delete_file` | `path` (required), `recursive` (bool, optional) | **yes** |
| `list_dir` | `path` (optional), `show_hidden` (bool, optional) | no |
| `find_files` | `pattern` (required, a glob pattern), `path` (optional) | no |
| `grep_search` | `pattern` (required), `path`, `include` (glob filter), `is_regex` (bool), `context` (int) | no |
| `run_command` | `command` (required), `cwd`, `timeout` (int ms, default 30000) | **yes** |
| `todo_write` | `todos` (required, the array of the subtask items with a `content` and a `status`: `pending`, `in_progress`, `completed`) | no |

The tools that change the project or run a program (`write_file`, `edit_file`,
`delete_file`, `run_command`) report `ITool::requiresApproval()`: they run only
with the approval of the user (see the approval use case of the
[`agent_loop`](agent_loop.md) plugin). The dangerous commands of `run_command`
(e.g. `rm -rf /`) are rejected before the execution, the in-flight command is
stopped gracefully with `abort()` and the noise directories (`.git`,
`node_modules`, `build`, ...) are ignored by `list_dir`.

With the working directory boundary set (the `workDir` setting below), the
file tools of the plugin modify only the files inside the working directory:
`write_file`, `edit_file` and `delete_file` reject every mutation outside the
boundary with an explicit permission error (the target path and the working
directory are named in the error and the rejection is logged for the
observability of the run), while the reads (`read_file`, `list_dir`,
`find_files`, `grep_search`) work everywhere.

## The configuration of the plugin

| Setting | Description | Default |
|---------|-------------|---------|
| `workDir` | The working directory boundary of the file tools of the plugin (the `-workDir` option of the agent): with the setting set, the tools modify only the files inside the directory and the access outside it is read-only (every mutation outside the directory is rejected with a permission error); the setting is read from the configuration service of the host application (the priority: command line > configuration file > default value, see [usage.md](../usage.md)). | empty (the tools run without the restriction) |

## The use cases of the plugin

### 1. Let the agent read and change the project

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Fix the failing test of the project."
```

The agent reads the files of the project with `read_file`, finds the files with
`find_files` and `grep_search`, lists the directories with `list_dir`, changes
them with `write_file` and `edit_file` and removes the leftovers with
`delete_file`.

### 2. Let the agent run the build and the tests of the project

The `run_command` tool runs the shell commands of the project (the build, the
test suite, the linters) in the working directory of the agent and reports the
exit code, the stdout, the stderr and the timeout/truncation flags of the run,
so the agent can fix what the build reports:

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Build the project and fix every warning of the build."
```

### 3. Let the agent plan a multi step task

The `todo_write` tool maintains the checklist of the subtasks of the current
workflow (every item has a `content` and a `status`), so the agent tracks the
progress of a long task and reports the state of the plan.

### 4. Restrict the file modifications to a working directory

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Fix the failing test of the project." \
    -workDir ../my-project
```

The `-workDir` option (the `workDir` setting of the configuration file) bounds
the file modifications of the agent to the working directory: the mutations
inside the directory (`write_file`, `edit_file`, `delete_file`) succeed as
expected, every mutation attempt outside the directory - an absolute path, a
`..` traversal out of the directory, a prefix bypass (a sibling directory that
shares the prefix of the working directory) or a symlink that escapes it - is
rejected with an explicit permission error (the rejection is logged for the
observability of the run), and the reads outside the directory stay functional
(the agent can inspect the system, it can only change the working directory).

## The verification of this documentation

The `baseToolsTest` slot of the test suite (`tests/units/basetoolstest.cpp`)
verifies every tool of the plugin: the parameters of every tool, the structured
errors of the missing and of the invalid parameters, the file operations, the
project search, the terminal execution (the exit code, the stdout, the stderr
and the timeout of the run), the checklist of the `todo_write` tool, the
approval requirement of the destructive tools and the working directory
boundary of issue #60 (the mutations inside the working directory succeed, the
mutations outside it - the absolute paths, the `..` traversals, the prefix
bypasses and the symlink escapes - are rejected with the permission error and
the audit log, the reads outside it stay functional). The `documentationTest`
slot verifies that this document exists and that the plugin it documents is a
plugin of the project.