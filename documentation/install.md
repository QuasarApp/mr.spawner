# The installation of Mr.Spawner

The fast install of the agent (issue #78): the `install.sh` script of the
project downloads the **latest stable release** of Mr.Spawner (the latest
non-prerelease [release](https://github.com/QuasarApp/mr.spawner/releases)
of the repository) and installs it on the machine, and the `uninstall.sh`
script removes that install again. Both scripts are published in the root
of the [documentation site](https://quasarapp.github.io/mr.spawner/), so
the agent is installed with one command:

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh
```

and the install is uninstalled with:

```sh
curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
```

The same scripts run from a checkout of the repository
(`scripts/install.sh`, `scripts/uninstall.sh`) - the site serves the
scripts of the repository verbatim (the `scripts/build-docs.sh` build of
the site copies them into the root of the site).

## What the install script does

1. It resolves the latest stable release of the project through the GitHub
   releases API: the `releases/latest` endpoint answers the latest
   **non-prerelease** release of the repository, so the prerelease builds
   of the release action are not installed.
2. It downloads the zip distribution package of the current platform
   (`mrspawner_<version>_<os>_<arch>.zip` - the self-contained
   CQtDeployer package of the project with the executable, the Qt
   libraries, the project plugins and the Qt plugins) with `curl` (or
   `wget`).
3. It extracts the package into the install directory of the project (the
   default: `~/.mrspawner`): an existing mrspawner install is replaced by
   the new package, a foreign non-empty directory is refused with a
   message.
4. It writes the `mrspawner` launcher into the bin directory of the user
   (the default: `~/.local/bin`): the launcher is a POSIX sh wrapper of
   the executable of the package that carries the library and the plugin
   paths of the package, so the agent runs from any directory.
5. It writes the `.mrspawner-install` marker of the install into the
   install directory (the uninstall script reads the recorded directories
   of the install from it) and prints the result of the install.

The install needs **no root rights** (the user directories are used) and
no build toolchain; it needs `curl` (or `wget`) and `unzip` (or
`python3`) next to a POSIX shell.

## The platforms of the install

The install supports the platforms of the distribution packages of the
release action of the project:

| System | Architectures | Package |
|--------|---------------|---------|
| Linux | x86_64, aarch64 | `mrspawner_<version>_Linux_<arch>.zip` |
| macOS | arm64 (Apple Silicon) | `mrspawner_<version>_Darwin_arm64.zip` |
| Windows | - | the `.exe` installer of the [releases page](https://github.com/QuasarApp/mr.spawner/releases) (the install script is a POSIX sh script) |

The macOS distribution of the project is built on an Apple Silicon host:
the releases carry the `Darwin_arm64` package only, so an Intel Mac
reports the reason instead of failing on the download of a missing
`Darwin_x86_64` asset.

The install script accepts both package layouts of the releases: the
Linux / Windows package carries the executable in the `bin/` directory of
the package (the libraries in `lib/`, the Qt plugins in `plugins/`), the
macOS package is the flat CQtDeployer package with the executable, the
project libraries and the Qt frameworks in the **root** of the archive.
The generated launcher of the install carries the library and the
framework paths of the loader of the platform (`LD_LIBRARY_PATH` on
Linux, `DYLD_LIBRARY_PATH` / `DYLD_FRAMEWORK_PATH` on macOS) and starts
the executable of the layout of the package.

## The environment of the install

Both scripts carry the same environment overrides:

| Variable | Default | Meaning |
|----------|---------|---------|
| `MRSPAWNER_INSTALL_DIR` | `~/.mrspawner` | the install directory of the package |
| `MRSPAWNER_BIN_DIR` | `~/.local/bin` | the directory of the `mrspawner` launcher |
| `MRSPAWNER_REPO` | `QuasarApp/mr.spawner` | the GitHub repository of the releases |
| `MRSPAWNER_API_URL` | `https://api.github.com` | the GitHub API base URL |

Run the uninstall with the same overrides you used for the install when
you installed with non-default directories (the install marker of the
install carries the recorded directories otherwise). If `~/.local/bin` is
not in the `PATH` of the shell, the install script prints the export line
that adds it to the `PATH`.

## The uninstall script

The uninstall script removes the install of the install script:

1. the `mrspawner` launcher of the bin directory (it is removed only when
   it is the launcher of the install script - the generated wrapper
   carries the `MRSPAWNER_HOME` marker),
2. the install directory of the package (it is removed only when it is a
   mrspawner install: the `.mrspawner-install` marker of the install is
   **validated** against the directory - the banner line of the install
   script, the install directory recorded by the marker and the package
   executable recorded by the marker - or the directory carries the
   package executable of one of the two package layouts; a foreign
   directory, a forged marker and a marker of another install are refused
   with a message).

The uninstall is idempotent: running it without an install reports that
there is nothing to remove (it does not fail).

## The verification of the installation

The `installScriptTest` unit test of the test suite verifies the scripts
against the project: the install script resolves the latest stable
release and installs the package of the platform, the uninstall script
removes the install, the build script of the site publishes both scripts
in the root of the site and this documentation page carries the two
commands of the issue.

The test also runs the REAL scripts as **isolated end-to-end fixtures**
(the Linux and macOS runners of the test suite; the scripts are POSIX sh
scripts): a fake release API (the `MRSPAWNER_API_URL` override of the
install, a `file://` base URL) and fake zip distribution packages of both
package layouts (the Linux `bin/` layout and the flat macOS layout)
verify the install of both layouts, the launcher run (the arguments and
the loader paths of the package reach the executable of the package), the
uninstall (the install directory and the launcher removed, the idempotent
second run) and the refusals (the foreign install directory, the forged
and the mismatched install marker, the Intel macOS report, the temporary
directory fallback of the machine without a working `mktemp`).