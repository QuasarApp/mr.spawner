#!/usr/bin/env bash
#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#
# The memory safety static analysis of the project (issue #69).
#
# The script runs the Safe C compiler (https://safe-c-project.github.io/) in
# its check mode over EVERY source file of the project:
#
#   1. the Safe C package of the pinned version is provided (the directory of
#      MRSPAWNER_SAFE_C_DIR - the CI run caches it between the runs - or the
#      release is downloaded and unpacked into it),
#   2. the project is configured with the CMake compile database exported
#      (the configure of the analysis keeps the system compiler: the Safe C
#      checkers run NEXT TO the build of the project - the Safe C project
#      recommends exactly this "check only, keep your compiler" mode for the
#      CI pipelines - and the database carries the exact flags of every
#      translation unit),
#   3. every translation unit of the project (the sources of src/ and tests/;
#      the submodules are third party code and the generated files of the
#      build tree are not the sources of the project) is checked with the Safe
#      C++ compiler (safec++) or the Safe C compiler (safecc, for C sources)
#      in check mode (-fsyntax-only): the memory safety analysis of the Safe C
#      project runs as a static analyzer over all the sources of the project;
#      the headers of the project are checked through the translation units
#      that include them,
#   4. every diagnostic of the run is written into the analysis report (the
#      artifact of the CI run) and the summary of the findings of the project
#      sources is printed (and added to the job summary of the CI run).
#
# The Safe C checkers refuse the constructs that are not on the memory safe
# subset of C/C++ (the borrow checker findings, the types that are not on the
# safe library list, ...), so the report of the run is the memory safety debt
# of the project: the Safe C project recommends running the analysis
# statically and working through the errors at your own pace ("Adopt it with
# no risk": the analysis does not replace the toolchain of the project). The
# run itself is the analysis: it fails only when the analysis could not run
# (a missing checker, a failed configure, ...); the findings of the project
# sources fail the run only in the strict mode (MRSPAWNER_SAFE_C_STRICT).
#
# Usage:
#   scripts/safe-c-analysis.sh
#
# The environment variables (all of them are optional):
#   MRSPAWNER_SAFE_C_DIR       the directory of the unpacked Safe C package
#                              (the one carrying bin/safecc and bin/safec++;
#                              default: <repository>/.safe-c - the pinned
#                              release is downloaded and unpacked into it when
#                              the checkers are not there yet)
#   MRSPAWNER_SAFE_C_VERSION   the Safe C release version of the download
#                              (default: 0.5.25)
#   MRSPAWNER_SAFE_C_BUILD_DIR the configure directory of the analysis with
#                              the CMake compile database
#                              (default: <repository>/.safe-c-build)
#   MRSPAWNER_SAFE_C_WORK_DIR  the work directory of the run: the analysis
#                              report and the downloaded package
#                              (default: <repository>/.safe-c-analysis)
#   MRSPAWNER_SAFE_C_STRICT    exit 1 when the project sources carry Safe C
#                              errors (default: the findings are reported only)
#   CMAKE_PREFIX_PATH          the Qt installation of the configure
#   QT_QMAKE_EXECUTABLE        the qmake of the Qt installation

set -euo pipefail

SCRIPT_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPOSITORY_DIR="$(cd "${SCRIPT_DIRECTORY}/.." && pwd)"

SAFE_C_DIR="${MRSPAWNER_SAFE_C_DIR:-${REPOSITORY_DIR}/.safe-c}"
SAFE_C_VERSION="${MRSPAWNER_SAFE_C_VERSION:-0.5.25}"
BUILD_DIR="${MRSPAWNER_SAFE_C_BUILD_DIR:-${REPOSITORY_DIR}/.safe-c-build}"
WORK_DIR="${MRSPAWNER_SAFE_C_WORK_DIR:-${REPOSITORY_DIR}/.safe-c-analysis}"
STRICT="${MRSPAWNER_SAFE_C_STRICT:-}"
REPORT="${WORK_DIR}/safe-c-analysis.log"

mkdir -p "$WORK_DIR"

# The Safe C release package of the host architecture (the Linux packages of
# the project releases: safe-c-v<version>, https://safe-c-project.github.io/
# docs/install/).
case "$(uname -m)" in
  x86_64 | amd64) SAFE_C_ARCH="x86_64" ;;
  aarch64 | arm64) SAFE_C_ARCH="arm64" ;;
  *)
    echo "The Safe C static analysis has no release package for $(uname -m)." >&2
    exit 1
    ;;
esac

# 1. The Safe C compiler package of the run: the directory of the environment
#    variable carries the unpacked package (the CI run caches it between the
#    runs), otherwise the pinned release is downloaded and unpacked into it.
if [ ! -x "${SAFE_C_DIR}/bin/safec++" ] || [ ! -x "${SAFE_C_DIR}/bin/safecc" ]; then
  echo "The Safe C package is not unpacked in ${SAFE_C_DIR}:"
  echo "downloading safe-c-v${SAFE_C_VERSION} for linux-${SAFE_C_ARCH}."
  mkdir -p "$SAFE_C_DIR"
  ARCHIVE="${WORK_DIR}/safe-c-linux-${SAFE_C_ARCH}.tar.gz"
  curl -fsSL -o "$ARCHIVE" \
    "https://github.com/safe-c-project/safe-c/releases/download/safe-c-v${SAFE_C_VERSION}/safe-c-linux-${SAFE_C_ARCH}.tar.gz"
  tar -xzf "$ARCHIVE" --strip-components=1 -C "$SAFE_C_DIR"
  rm -f "$ARCHIVE"
fi
"${SAFE_C_DIR}/bin/safec++" --version

# 2. The project is configured with the CMake compile database of the run: the
#    configure keeps the system compiler of the host (the Safe C checkers run
#    next to the build of the project), the database carries the exact flags
#    of every translation unit of the project.
CMAKE_ARGS=(-B "$BUILD_DIR" -S "$REPOSITORY_DIR" -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
if [ -n "${CMAKE_PREFIX_PATH:-}" ]; then
  CMAKE_ARGS+=("-DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}")
fi
if [ -n "${QT_QMAKE_EXECUTABLE:-}" ]; then
  CMAKE_ARGS+=("-DQT_QMAKE_EXECUTABLE=${QT_QMAKE_EXECUTABLE}")
fi
cmake "${CMAKE_ARGS[@]}"

# 3. Every translation unit of the project is checked with the Safe C compiler
#    in its check mode, the report of the run is written and the summary of
#    the findings is printed. The run fails only when the analysis could not
#    run; the strict mode (MRSPAWNER_SAFE_C_STRICT) fails it on the findings
#    of the project sources too.
export REPOSITORY_DIR SAFE_C_DIR BUILD_DIR REPORT STRICT
python3 - <<'PYTHON'
import collections
import json
import os
import re
import shlex
import subprocess
import sys

repo = os.environ["REPOSITORY_DIR"]
safe_bin = os.path.join(os.environ["SAFE_C_DIR"], "bin")
build_dir = os.environ["BUILD_DIR"]
report_path = os.environ["REPORT"]
strict = os.environ.get("STRICT", "").strip().lower() in ("1", "true", "yes", "on")

database_path = os.path.join(build_dir, "compile_commands.json")
if not os.path.isfile(database_path):
    sys.exit("The CMake compile database is missing: " + database_path)

with open(database_path, encoding="utf-8") as stream:
    database = json.load(stream)

# The sources of the project: the src/ and the tests/ trees of the repository
# (the submodules are third party code, the generated files of the build tree
# are not the sources of the project).
project_prefixes = (
    os.path.join(repo, "src") + os.sep,
    os.path.join(repo, "tests") + os.sep,
)

entries = []
for entry in database:
    source = entry.get("file", "")
    if source.startswith(project_prefixes):
        entries.append(entry)

if not entries:
    sys.exit("The compile database carries no translation unit of the project.")

# The diagnostics of the clang driver: "<file>:<line>:<column>: <severity>: ...".
diagnostic_re = re.compile(r"^(\S+?):(\d+):(\d+):\s+(fatal error|error|warning):")


def is_project_source(path):
    return path.startswith(project_prefixes)


checked = 0
project_errors = 0
project_warnings = 0
external_diagnostics = 0
timeouts = []
per_file = collections.Counter()
sections = []

for index, entry in enumerate(entries, start=1):
    source = entry["file"]
    if "arguments" in entry:
        argv = list(entry["arguments"])
    else:
        argv = shlex.split(entry.get("command", ""))
    if not argv:
        continue
    # The C sources are checked with the Safe C compiler (safecc), the C++
    # sources with the Safe C++ compiler (safec++); the output file and the
    # compile-only flag of the compile command are dropped (the check mode
    # generates no files and the driver warns about the unused flag) and the
    # unlimited error limit keeps every finding of the translation unit in the
    # report.
    suffix = os.path.splitext(source)[1].lower()
    checker = os.path.join(safe_bin, "safecc" if suffix == ".c" else "safec++")
    command = [checker]
    skip_next = False
    for argument in argv[1:]:
        if skip_next:
            skip_next = False
            continue
        if argument == "-o":
            skip_next = True
            continue
        if argument == "-c":
            continue
        command.append(argument)
    command.extend(["-fsyntax-only", "-ferror-limit=0"])

    timed_out = False
    try:
        process = subprocess.run(
            command,
            cwd=entry.get("directory", repo),
            capture_output=True,
            text=True,
            timeout=600,
        )
        output = (process.stdout or "") + (process.stderr or "")
    except subprocess.TimeoutExpired as expired:
        timed_out = True
        output = ""
        for captured in (expired.stdout, expired.stderr):
            if isinstance(captured, bytes):
                output += captured.decode(errors="replace")
            elif captured:
                output += captured
        output += "\nThe Safe C check timed out after 600 s.\n"

    file_errors = 0
    file_warnings = 0
    for line in output.splitlines():
        match = diagnostic_re.match(line)
        if not match:
            continue
        location = match.group(1)
        severity = match.group(4)
        if severity == "warning":
            if is_project_source(location):
                file_warnings += 1
                project_warnings += 1
            else:
                external_diagnostics += 1
        else:
            if is_project_source(location):
                file_errors += 1
                project_errors += 1
            else:
                external_diagnostics += 1

    checked += 1
    if file_errors or file_warnings:
        per_file[source] = file_errors + file_warnings
    if timed_out:
        timeouts.append(source)
    sections.append("--- " + source + " ---\n" + output.rstrip("\n"))
    print(
        "[" + str(index) + "/" + str(len(entries)) + "] " + source + ": "
        + str(file_errors) + " errors / " + str(file_warnings) + " warnings in the project sources",
        flush=True,
    )

summary_lines = [
    "The Safe C static analysis of the project (issue #69).",
    "Checked translation units of the project: " + str(checked),
    "Findings of the project sources: " + str(project_errors) + " errors / "
    + str(project_warnings) + " warnings",
    "Diagnostics of the external headers (Qt, the submodules, the system): "
    + str(external_diagnostics),
]
if timeouts:
    summary_lines.append("The checkers timed out on: " + ", ".join(timeouts))
summary_lines.append("")
summary_lines.append("The findings of the project sources (the memory safety debt of the project):")
for source, count in per_file.most_common():
    summary_lines.append("  " + str(count) + "  " + source)
summary = "\n".join(summary_lines)

with open(report_path, "w", encoding="utf-8") as stream:
    stream.write(summary)
    stream.write("\n\n== The full diagnostics of the run ==\n\n")
    stream.write("\n\n".join(sections))
    stream.write("\n")

print(summary)

step_summary = os.environ.get("GITHUB_STEP_SUMMARY")
if step_summary:
    with open(step_summary, "a", encoding="utf-8") as stream:
        stream.write("## The Safe C static analysis\n\n```text\n" + summary + "\n```\n")

if strict and project_errors > 0:
    sys.exit("The strict mode: the project sources carry " + str(project_errors) + " Safe C errors.")
sys.exit(0)
PYTHON
