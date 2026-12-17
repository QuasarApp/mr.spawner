# The `prompt_based_skills` plugin

The minimal prompt-based (text) skills of the Mr.Spawner agent: every skill is
a Markdown (`*.md`) file of the skills directories.

| | |
|---|---|
| Plugin name | `prompt_based_skills` |
| Library | `src/plugins/PromptBasedSkills` (the `PromptBasedSkills` target) |
| Interfaces | `IPlugin`, `ISkillProvider` |
| Configuration | `skillsPath` (the `-skillsPath` option of the agent) |
| Provides | the text skills of the agent (the `Knowledge` category) |

A skill of this plugin is a Markdown file: the name of the skill is the file
name (without the extension) and the content of the file is the description of
the skill that is shown to the AI model. The activation of a skill returns its
Markdown content, so the agent learns the instruction from the activation result
and follows it in the following decision steps.

## The skills directories of the plugin

The plugin scans the skills directories in this order (the first directory that
defines a skill wins, so a skill can be overridden by a more specific
configuration):

1. the configured skills directory (the `skillsPath` setting, the `-skillsPath`
   option of the agent),
2. the `skills` subdirectory of the application directory,
3. the standard agent skills directory (`~/.agents/skills`).

Only the `*.md` files of the directories become skills; the other files of a
directory are skipped.

## The configuration of the plugin

| Setting | Description |
|---------|-------------|
| `skillsPath` | The directory with the additional agent skills (the `-skillsPath` option of the agent; the value is resolved with the priority: command line > configuration file > default value). |

```ini
; ~/.config/QuasarApp/MrSpawner.ini
[General]
skillsPath=/path/to/my/skills
```

## The use cases of the plugin

### 1. Give the agent a coding style instruction

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Review the code style of the project." \
    -skillsPath ../examples/skills
```

[../../examples/skills/code_style.md](../../examples/skills/code_style.md) is
the example skill of this use case: the agent loads the instruction with its
prompt and reviews the project with it.

### 2. Install a permanent skill of the user

A `*.md` file of the standard agent skills directory (`~/.agents/skills`) is a
skill of every run of the agent, without any option:

```sh
mkdir -p ~/.agents/skills
cp my-instruction.md ~/.agents/skills/my-instruction.md
./src/mrspawner/mrspawner -agent agent_loop -model <model> -task "..."
```

### 3. Override a skill of another directory

A skill name that is defined in more than one directory is loaded once, from
the first directory that defines it: the configured `skillsPath` directory has
the highest priority, so a project can ship its own version of a skill that
overrides the skill of the user.

## The verification of this documentation

The `promptBasedSkillsTest` slot of the test suite
(`tests/units/promptbasedskillstest.cpp`) verifies the plugin: the three layers
of the configuration resolution of the `skillsPath` setting (the command line,
the configuration file and the default value), the skill registration of the
plugin (the `*.md` files become skills, the other files are skipped), the
priority of the skills directories and the activation of a skill (the Markdown
content is the result of the activation). The `documentationTest` slot verifies
that this document exists, that the `skillsPath` setting it documents is a
setting the plugin really reads and that the example skill of the document is
the example skill of the repository.