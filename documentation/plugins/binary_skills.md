# The `binary_skills` plugin

The binary skills of the Mr.Spawner agent: every skill is a directory that
bundles executable tools along with the Markdown (`.md`) documentation that
explains how they work.

| | |
|---|---|
| Plugin name | `binary_skills` |
| Library | `src/plugins/BinarySkills` (the `BinarySkills` target) |
| Interfaces | `IPlugin`, `ISkillProvider` |
| Configuration | `skillsPath` (the `-skillsPath` option of the agent) |
| Provides | the binary skills of the agent (the `Execute` category) |

A binary skill is a SUBDIRECTORY of a skills directory:

* the name of the skill is the name of the skill directory,
* the content of the primary Markdown documentation file (`SKILL.md`, or the
  first `.md` file of the directory in the name order) is the description of the
  skill that is shown to the AI model,
* the regular files of the directory except the Markdown documentation files are
  the **binaries** of the skill,
* a subdirectory without a Markdown documentation file is not a skill (it is
  skipped, e.g. a data or cache directory).

The activation of a binary skill returns its documentation content: the agent
learns the usage of the bundled binaries from the documentation and runs them
with the `run_command` tool of the agent. The context schema of the skill lists
the binaries of the skill (the `binaries` array of the schema).

A skill that bundles binaries reports `Skill::requiresApproval()`: the
activation of such a skill needs the approval of the user before use (the
binaries are executed by the agent), a skill without binaries needs no approval.

## The skills directories of the plugin

The plugin scans the skills directories in this order (the first directory that
defines a skill wins):

1. the configured skills directory (the `skillsPath` setting, the `-skillsPath`
   option of the agent),
2. the standard agent skills directory (`~/.agents/skills`).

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

### 1. Give the agent a tool bundle with an instruction

```
~/.agents/skills/
└── pdf_tools/
    ├── SKILL.md          the documentation of the skill (how the tools work)
    ├── pdf_info          the executable of the skill
    └── pdf_split         the executable of the skill
```

```sh
./src/mrspawner/mrspawner -agent agent_loop -model <model> \
    -task "Split the report of the user into the single pages." \
    -skillsPath /path/to/my/skills
```

The agent activates the `pdf_tools` skill, reads the documentation of the skill
from the activation result and runs the bundled binaries with the `run_command`
tool (with the approval of the user, because the skill bundles binaries).

### 2. Ship the tools of a skill with the project

A skill directory of the `-skillsPath` directory is a skill of the run only:
the project can ship the tools its task needs without installing them into the
home directory of the user.

### 3. Keep the text skills and the binary skills side by side

Both skills plugins read the same `skillsPath` directory: the `*.md` files of
the directory are the text skills of the PromptBasedSkills plugin and the
subdirectories of it are the binary skills of this plugin, so one directory can
carry both kinds of skills.

## The verification of this documentation

The `binarySkillsTest` slot of the test suite
(`tests/units/binaryskillstest.cpp`) verifies the plugin: the skill directories
of the configured skills directory become skills, a directory without a
Markdown documentation file is not a skill, the `SKILL.md` file is the primary
documentation of the skill, the non-Markdown files of the directory are the
binaries of the skill, the context schema of the skill lists its binaries, the
category of the skill is `Execute`, the approval requirement of the skill
follows its binaries and the activation returns the documentation content. The
`documentationTest` slot verifies that this document exists and that the
`skillsPath` setting it documents is a setting the plugin really reads.