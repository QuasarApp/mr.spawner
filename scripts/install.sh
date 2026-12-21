#!/usr/bin/env sh
#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#
# The fast install script of the Mr.Spawner agent (issue #78).
#
# The script installs the LATEST STABLE release of the project (the
# latest non-prerelease GitHub release of the repository) on the current
# machine:
#
#   1. it resolves the latest stable release of the project through the
#      GitHub releases API (the releases/latest endpoint answers the
#      latest NON-prerelease release of the repository - the prerelease
#      builds of the release action are not installed),
#   2. it downloads the zip distribution package of the current platform
#      (the mrspawner_<version>_<os>_<arch>.zip release asset of the
#      release: the self-contained CQtDeployer package of the project
#      with the executable, the Qt libraries, the project plugins and the
#      Qt plugins),
#   3. it extracts the package into the install directory of the project
#      (the default: $HOME/.mrspawner) and writes the mrspawner launcher
#      (a POSIX sh wrapper of the executable of the package that carries
#      the library and the plugin paths of the package) into the bin
#      directory of the user (the default: $HOME/.local/bin),
#   4. it prints the result of the install (the version, the directories
#      and the uninstall command of the install).
#
# The script is published in the root of the documentation site of the
# project (the scripts/build-docs.sh build copies it into the site), so
# the agent is installed with the one command of the issue:
#
#   curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh
#
# and the same script runs from a checkout of the repository:
#
#   scripts/install.sh
#
# The uninstall of the install (the published copy):
#   curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
#
# Environment:
#   MRSPAWNER_REPO         the GitHub repository of the releases
#                          (default: QuasarApp/mr.spawner),
#   MRSPAWNER_API_URL      the GitHub API base URL
#                          (default: https://api.github.com),
#   MRSPAWNER_INSTALL_DIR  the install directory of the package
#                          (default: $HOME/.mrspawner),
#   MRSPAWNER_BIN_DIR      the directory of the mrspawner launcher
#                          (default: $HOME/.local/bin).
#
# The script is POSIX sh (the `curl | sh` form runs it under the system
# shell of every POSIX system): it carries no bash-only syntax and it
# never reads the standard input (the piped script body stays intact).

set -eu

SITE_URL="https://quasarapp.github.io/mr.spawner/"

info() {
    echo "==> $*"
}

fail() {
    echo "error: $*" >&2
    exit 1
}

# --- the configuration of the install (the environment overrides) ---

REPO="${MRSPAWNER_REPO:-QuasarApp/mr.spawner}"
API_URL="${MRSPAWNER_API_URL:-https://api.github.com}"

HOME_DIR="${HOME:-}"
if [ -z "$HOME_DIR" ]; then
    fail "HOME is not set: set the MRSPAWNER_INSTALL_DIR and the MRSPAWNER_BIN_DIR environment variables to install the project"
fi

INSTALL_DIR="${MRSPAWNER_INSTALL_DIR:-$HOME_DIR/.mrspawner}"
BIN_DIR="${MRSPAWNER_BIN_DIR:-$HOME_DIR/.local/bin}"

MARKER_NAME=".mrspawner-install"

# --- the platform of the machine (the package names of the release) ---

OS_NAME="$(uname -s)"
MACHINE_ARCH="$(uname -m)"

case "$OS_NAME" in
    Linux)
        PACKAGE_OS="Linux"
        ;;
    Darwin)
        PACKAGE_OS="Darwin"
        ;;
    *)
        fail "the install script supports Linux and macOS only (this system reports '$OS_NAME'): on Windows run the .exe installer of the releases page (https://github.com/$REPO/releases)"
        ;;
esac

case "$MACHINE_ARCH" in
    x86_64 | amd64)
        PACKAGE_ARCH="x86_64"
        ;;
    aarch64 | arm64)
        # The CMake system processor of the Linux ARM64 release host is
        # aarch64, the one of the macOS (Apple Silicon) host is arm64.
        if [ "$PACKAGE_OS" = "Darwin" ]; then
            PACKAGE_ARCH="arm64"
        else
            PACKAGE_ARCH="aarch64"
        fi
        ;;
    *)
        fail "the release has no distribution package for the '$MACHINE_ARCH' architecture"
        ;;
esac

# --- the download of a URL (curl or wget) ---

fetch() {
    # fetch <url> <target>: the download of a URL into the target file
    # with curl or with wget (the first one that is available).
    if command -v curl >/dev/null 2>&1; then
        if curl -fSL --retry 3 --retry-delay 1 -o "$2" "$1"; then
            return 0
        fi

        return 1
    elif command -v wget >/dev/null 2>&1; then
        if wget -q -O "$2" "$1"; then
            return 0
        fi

        return 1
    fi

    fail "neither curl nor wget is available: one of them is required to download the release package"
}

# --- the temporary directory of the download ---

if command -v mktemp >/dev/null 2>&1; then
    TMP_DIR="$(mktemp -d)" || TMP_DIR="/tmp/mrspawner-install.$$"
else
    TMP_DIR="/tmp/mrspawner-install.$$"
fi

trap 'rm -rf "$TMP_DIR"' EXIT INT TERM

# --- the latest stable release of the project ---

RELEASE_JSON="$TMP_DIR/release.json"
RELEASE_URL="$API_URL/repos/$REPO/releases/latest"

info "Resolving the latest stable release of $REPO"
fetch "$RELEASE_URL" "$RELEASE_JSON" \
    || fail "the latest stable release could not be resolved ($RELEASE_URL): check the releases page of the project (https://github.com/$REPO/releases)"

TAG_NAME="$(sed -n 's/.*"tag_name"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "$RELEASE_JSON" | head -n 1)"
if [ -z "$TAG_NAME" ]; then
    fail "the releases API answer carries no tag_name ($RELEASE_URL)"
fi

VERSION="${TAG_NAME#v}"
info "The latest stable release: $TAG_NAME"

# --- the distribution package of the current platform ---

ASSET="mrspawner_${VERSION}_${PACKAGE_OS}_${PACKAGE_ARCH}.zip"

# The download URL of the package: the asset URL of the release answer
# (the asset name carries the platform and the architecture of the
# package), or - when the answer carries no such asset - the direct
# download URL of the release asset of the tag.
ASSET_URL="$(tr -d '\n' < "$RELEASE_JSON" \
    | grep -o "\"browser_download_url\"[[:space:]]*:[[:space:]]*\"[^\"]*_${PACKAGE_OS}_${PACKAGE_ARCH}\.zip\"" \
    | sed -e 's/.*:[[:space:]]*"//' -e 's/"$//' \
    | head -n 1)"

if [ -z "$ASSET_URL" ]; then
    ASSET_URL="https://github.com/$REPO/releases/download/$TAG_NAME/$ASSET"
    info "The release answer carries no $ASSET asset, the direct download URL is used"
fi

PACKAGE="$TMP_DIR/$ASSET"

info "Downloading $ASSET"
fetch "$ASSET_URL" "$PACKAGE" || fail "the download of the release package failed ($ASSET_URL)"

# --- the extraction of the package ---

STAGE_DIR="$TMP_DIR/stage"
mkdir -p "$STAGE_DIR"

if command -v unzip >/dev/null 2>&1; then
    unzip -q "$PACKAGE" -d "$STAGE_DIR" || fail "the release package could not be extracted ($PACKAGE)"
elif command -v python3 >/dev/null 2>&1; then
    python3 -m zipfile -e "$PACKAGE" "$STAGE_DIR" || fail "the release package could not be extracted ($PACKAGE)"
else
    fail "neither unzip nor python3 is available: one of them is required to extract the release package"
fi

if [ ! -f "$STAGE_DIR/bin/mrspawner" ]; then
    fail "the downloaded package carries no bin/mrspawner executable ($ASSET)"
fi

# --- the install of the package ---

# An existing mrspawner install is replaced by the new package; a foreign
# non-empty directory is not touched (the install fails with a message).
if [ -e "$INSTALL_DIR" ]; then
    if [ -f "$INSTALL_DIR/bin/mrspawner" ] || [ -f "$INSTALL_DIR/$MARKER_NAME" ]; then
        info "Removing the previous install ($INSTALL_DIR)"
        rm -rf "$INSTALL_DIR"
    else
        fail "$INSTALL_DIR exists and is not a mrspawner install: choose another directory with the MRSPAWNER_INSTALL_DIR environment variable"
    fi
fi

INSTALL_PARENT="$(dirname "$INSTALL_DIR")"
mkdir -p "$INSTALL_PARENT" || fail "the parent directory of the install directory could not be created ($INSTALL_PARENT)"
mv "$STAGE_DIR" "$INSTALL_DIR" || fail "the install directory could not be created ($INSTALL_DIR)"

# The install marker: the uninstall script reads the recorded directories
# of the install from it.
{
    echo "# The install marker of the mrspawner install script (issue #78): the uninstall script of the project removes the install with the recorded directories."
    echo "version=$VERSION"
    echo "tag=$TAG_NAME"
    echo "installDir=$INSTALL_DIR"
    echo "binDir=$BIN_DIR"
    echo "launcher=$BIN_DIR/mrspawner"
    echo "package=$ASSET"
} > "$INSTALL_DIR/$MARKER_NAME"

# --- the mrspawner launcher of the bin directory ---

mkdir -p "$BIN_DIR" || fail "the bin directory could not be created ($BIN_DIR)"

# The launcher is written only over the launcher of the install script: a
# foreign mrspawner file of the bin directory is kept (the install fails
# with a message).
if [ -e "$BIN_DIR/mrspawner" ] || [ -L "$BIN_DIR/mrspawner" ]; then
    if grep -q 'MRSPAWNER_HOME' "$BIN_DIR/mrspawner" 2>/dev/null; then
        info "Replacing the previous launcher ($BIN_DIR/mrspawner)"
    else
        fail "$BIN_DIR/mrspawner exists and it is not the launcher of the install script: remove it or choose another directory with the MRSPAWNER_BIN_DIR environment variable"
    fi
fi

# The install directory is embedded into the launcher as a single quoted
# path (the single quotes of the path are escaped for the sh quoting).
INSTALL_DIR_ESCAPED="$(printf '%s' "$INSTALL_DIR" | sed "s/'/'\\\\''/g")"

cat > "$BIN_DIR/mrspawner" <<EOF
#!/bin/sh
#
# The mrspawner launcher of the install script of the Mr.Spawner project
# (issue #78): it starts the mrspawner executable of the install
# directory with the library and the plugin paths of the distribution
# package of the project (the executable of the package is linked against
# the Qt libraries and the plugins of the package next to it).
MRSPAWNER_HOME='$INSTALL_DIR_ESCAPED'

LD_LIBRARY_PATH="\$MRSPAWNER_HOME/lib\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH

QT_PLUGIN_PATH="\$MRSPAWNER_HOME/plugins\${QT_PLUGIN_PATH:+:\$QT_PLUGIN_PATH}"
export QT_PLUGIN_PATH

QT_QPA_PLATFORM_PLUGIN_PATH="\$MRSPAWNER_HOME/plugins/platforms\${QT_QPA_PLATFORM_PLUGIN_PATH:+:\$QT_QPA_PLATFORM_PLUGIN_PATH}"
export QT_QPA_PLATFORM_PLUGIN_PATH

exec "\$MRSPAWNER_HOME/bin/mrspawner" "\$@"
EOF

chmod +x "$BIN_DIR/mrspawner" || fail "the launcher could not be made executable ($BIN_DIR/mrspawner)"

# --- the result of the install ---

case ":$PATH:" in
    *":$BIN_DIR:"*)
        ;;
    *)
        info "WARNING: $BIN_DIR is not in the PATH of the shell"
        info "         add it to the PATH to run the 'mrspawner' command directly:"
        info "         export PATH=\"$BIN_DIR:\$PATH\""
        ;;
esac

info "Mr.Spawner $VERSION is installed"
info "  install directory: $INSTALL_DIR"
info "  launcher:          $BIN_DIR/mrspawner"
info "Run the agent:       mrspawner --help"
info "Uninstall the agent: curl -fsSL ${SITE_URL}uninstall.sh | sh"