# The `base_tools` plugin

The base tools of the Mr.Spawner agent: the tools the agent uses to work on the
task (the filesystem operations, the project search, the terminal execution and
the task tracking).

| | |
|---|---|
| Plugin name | `base_tools` |
| Library | `src/plugins/BaseTools` (the `BaseTools` target) |
| Interfaces | `IPlugin`, `IToolProvider` |
| Configuration | `workDirectories` (the working directories whitelist of the file tools, see below) |
| Provides | 9 agent tools (registered with the tool manager of the agent) |

The plugin registers its tools with the tool manager of the plugin manager
automatically, so the tools are available to the agent of every agent plugin.
Every tool resolves its relative paths against the first directory of the
working directories whitelist (the current working directory of the process -
the PWD of the run - by default) and reports its failures as structured errors
(the missing parameter, the unknown parameter type, the file errors and the
working directories whitelist violations are named in the error message of the
result).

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

With the working directories whitelist set (the `workDirectories` setting
below), the file tools of the plugin modify only the files inside the
whitelisted directories: `write_file`, `edit_file` and `delete_file` reject
every mutation outside the whitelist with an explicit permission error (the
target path and the whitelist are named in the error and the rejection is
logged for the observability of the run), while the reads (`read_file`,
`list_dir`, `find_files`, `grep_search`) work everywhere.

## The configuration of the plugin

| Setting | Description | Default |
|---------|-------------|---------|
| `workDirectories` | The working directories whitelist of the file tools of the plugin (the `-workDirectories` option of the agent): a comma separated list of directories the agent may modify - every directory of the list and every subdirectory of it (recursively) accepts the mutations, every mutation outside the list is rejected with a permission error and the access outside the list is read-only; the first directory of the list is the working directory the tools resolve their relative paths against; the setting is read from the configuration service of the host application (the priority: command line > configuration file > default value, see [usage.md](../usage.md)). | the current working directory of the process (the PWD of the run) |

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

### 4. Restrict the file modifications to the working directories whitelist

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Fix the failing test of the project." \
    -workDirectories ../my-project
```

The user can add more directories to the whitelist (a comma separated list,
every subdirectory of them is allowed recursively):

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Fix the failing test of the project and drop the notes to the scratch directory." \
    -workDirectories ../my-project,/tmp/scratch
```

The `-workDirectories` option (the `workDirectories` setting of the
configuration file) bounds the file modifications of the agent to the working
directories whitelist: the mutations inside the whitelisted directories
(`write_file`, `edit_file`, `delete_file`) succeed as expected, every mutation
attempt outside the whitelist - an absolute path, a `..` traversal out of the
directories, a prefix bypass (a sibling directory that shares the prefix of a
whitelisted directory) or a path that carries a whitelisted directory in the
middle of the string - is rejected with an explicit permission error (the
rejection is logged for the observability of the run), and the reads outside
the whitelist stay functional (the agent can inspect the system, it can only
change the whitelisted directories). The check resolves the target path with
the Qt path functions only (`QFileInfo::absoluteFilePath()`, `QDir::cleanPath()`
- the `..` components are resolved lexically) and tests it with the indexOf
method against every directory of the list: the target is allowed when its
path starts with the directory (the index of the directory prefix is 0; a
prefix found somewhere in the middle of the string is not a match); the
symlinks are not resolved by the check - the file system resolves them when
the file is opened. Without
the option the whitelist carries the current working directory of the process
(the PWD of the run): the agent modifies only the files inside the directory
the run was started from.

## The verification of this documentation

The `baseToolsTest` slot of the test suite (`tests/units/basetoolstest.cpp`)
verifies every tool of the plugin: the parameters of every tool, the structured
errors of the missing and of the invalid parameters, the file operations, the
project search, the terminal execution (the exit code, the stdout, the stderr
and the timeout of the run), the checklist of the `todo_write` tool, the
approval requirement of the destructive tools and the working directories
whitelist of issue #60 (the default working directory of the run is the PWD of
the process, the mutations inside the whitelisted directories - including the
directories the user adds to the list and their recursive subdirectories -
succeed, the mutations outside the whitelist - the absolute paths, the `..`
traversals, the prefix bypasses and the paths that carry a whitelisted
directory in the middle of the string - are rejected with the permission error
and
the audit log, the reads outside it stay functional). The `documentationTest`
slot verifies that this document exists and that the plugin
it documents is a plugin of the project.