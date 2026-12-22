#!/usr/bin/env sh
#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#
# The fast uninstall script of the Mr.Spawner agent (issue #78).
#
# The script removes the install of the install script (scripts/
# install.sh) of the project:
#
#   1. it removes the mrspawner launcher of the bin directory of the user
#      (the default: $HOME/.local/bin/mrspawner) - the launcher is
#      removed only when it is the launcher of the install script (the
#      generated wrapper carries the MRSPAWNER_HOME marker),
#   2. it removes the install directory of the package (the default:
#      $HOME/.mrspawner) - the directory is removed only when it is a
#      mrspawner install: the .mrspawner-install marker of the install is
#      validated against the directory (the banner line of the install
#      script, the install directory recorded by the marker and the
#      package executable recorded by the marker) or the directory
#      carries the package executable of one of the two package layouts
#      (bin/mrspawner of the Linux / Windows packages, the mrspawner of
#      the archive root of the flat macOS package); a foreign directory
#      is refused with a message,
#   3. it prints the result of the uninstall.
#
# The install marker of the install (.mrspawner-install in the install
# directory) carries the directories of the install, so an install with
# non-default directories (the MRSPAWNER_INSTALL_DIR / MRSPAWNER_BIN_DIR
# environment variables of the install) is removed as well - run the
# uninstall with the same overrides you used for the install.
#
# The script is published in the root of the documentation site of the
# project (the scripts/build-docs.sh build copies it into the site), so
# the install is uninstalled with the one command of the issue:
#
#   curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
#
# and the same script runs from a checkout of the repository:
#
#   scripts/uninstall.sh
#
# Environment (the same overrides as the install script):
#   MRSPAWNER_INSTALL_DIR  the install directory (default:
#                          $HOME/.mrspawner),
#   MRSPAWNER_BIN_DIR      the directory of the launcher (default: the
#                          directory recorded in the install marker, or
#                          $HOME/.local/bin).
#
# The script is POSIX sh (the `curl | sh` form runs it under the system
# shell of every POSIX system): it carries no bash-only syntax and it
# never reads the standard input (the piped script body stays intact).

set -eu

info() {
    echo "==> $*"
}

fail() {
    echo "error: $*" >&2
    exit 1
}

HOME_DIR="${HOME:-}"

# The install directory: the MRSPAWNER_INSTALL_DIR override, or the
# default directory of the install script ($HOME/.mrspawner).
INSTALL_DIR="${MRSPAWNER_INSTALL_DIR:-${HOME_DIR:+$HOME_DIR/.mrspawner}}"
if [ -z "$INSTALL_DIR" ]; then
    fail "HOME is not set: set the MRSPAWNER_INSTALL_DIR environment variable to locate the install"
fi

MARKER_NAME=".mrspawner-install"
MARKER="$INSTALL_DIR/$MARKER_NAME"

# The directory of the launcher: the MRSPAWNER_BIN_DIR override, or the
# directory recorded in the install marker of the install (the install
# may have carried a non-default bin directory), or the default directory
# of the install script ($HOME/.local/bin).
BIN_DIR="${MRSPAWNER_BIN_DIR:-}"
if [ -z "$BIN_DIR" ] && [ -f "$MARKER" ]; then
    BIN_DIR="$(sed -n 's/^binDir=//p' "$MARKER" | head -n 1)"
fi
if [ -z "$BIN_DIR" ]; then
    if [ -n "$HOME_DIR" ]; then
        BIN_DIR="$HOME_DIR/.local/bin"
    else
        fail "HOME is not set and the install marker carries no binDir: set the MRSPAWNER_BIN_DIR environment variable"
    fi
fi

LAUNCHER="$BIN_DIR/mrspawner"

REMOVED=0

if [ -d "$INSTALL_DIR" ]; then
    TARGET_DIR="${INSTALL_DIR%/}"

    if [ -f "$MARKER" ]; then
        # The marker authorizes the removal of the install directory only
        # when it is the marker of the install script of THIS directory:
        # the banner line of the install script, the install directory
        # recorded by the marker equal to the directory that is going to
        # be removed and the package executable of the install recorded
        # by the marker (a foreign directory that carries or is given a
        # marker file, and the marker of another install, do not authorize
        # the removal of this directory).
        MARKER_DIR="$(sed -n 's/^installDir=//p' "$MARKER" | head -n 1)"
        MARKER_EXECUTABLE="$(sed -n 's/^executable=//p' "$MARKER" | head -n 1)"
        if [ -z "$MARKER_EXECUTABLE" ]; then
            # The markers of the installs of the older script versions
            # carry no executable field: the Linux layout executable of
            # the package (bin/mrspawner) is the recorded one for them.
            MARKER_EXECUTABLE="bin/mrspawner"
        fi

        if head -n 1 "$MARKER" | grep -q 'install marker of the mrspawner install script' \
                && [ -n "$MARKER_DIR" ] && [ "${MARKER_DIR%/}" = "$TARGET_DIR" ] \
                && [ -f "$INSTALL_DIR/$MARKER_EXECUTABLE" ]; then
            info "Removing the install directory ($INSTALL_DIR)"
            rm -rf "$INSTALL_DIR"
            REMOVED=1
        else
            fail "$INSTALL_DIR carries a $MARKER_NAME marker that does not belong to a mrspawner install of this directory (the marker must carry the banner of the install script, the install directory of this directory and the package executable of the install): refusing to remove it"
        fi
    elif [ -f "$INSTALL_DIR/bin/mrspawner" ] || [ -f "$INSTALL_DIR/mrspawner" ]; then
        # Without a marker the directory is removed only when it carries
        # the package executable of one of the two package layouts.
        info "Removing the install directory ($INSTALL_DIR)"
        rm -rf "$INSTALL_DIR"
        REMOVED=1
    else
        fail "$INSTALL_DIR exists but it is not a mrspawner install (no $MARKER_NAME marker and no mrspawner executable of the package): refusing to remove it"
    fi
else
    info "The install directory does not exist ($INSTALL_DIR)"
fi

if [ -f "$LAUNCHER" ]; then
    # The launcher is removed only when it is the launcher of the install
    # script (the MRSPAWNER_HOME marker of the generated wrapper): a
    # foreign mrspawner file of the bin directory is kept.
    if grep -q 'MRSPAWNER_HOME' "$LAUNCHER" 2>/dev/null; then
        info "Removing the launcher ($LAUNCHER)"
        rm -f "$LAUNCHER"
        REMOVED=1
    else
        info "The launcher is not the launcher of the install script, it is kept ($LAUNCHER)"
    fi
fi

if [ "$REMOVED" -eq 1 ]; then
    info "Mr.Spawner is uninstalled"
else
    info "Mr.Spawner is not installed ($INSTALL_DIR), there is nothing to remove"
fi