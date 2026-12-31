#!/usr/bin/env bash
#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#
# The smoke test of the Mr.Spawner agent (issue #55).
#
# The script launches the FINAL mrspawner executable of the project (the one
# the users run, not a test executable), gives an actual AI model to the agent
# and lets the agent perform a very short task with it:
#
#   1. the project is built (when the executable is not built yet),
#   2. the model of the run is provided (a .gguf model file: the given path or
#      the downloaded default model of the script),
#   3. the mrspawner executable runs the agent_loop agent with the model, the
#      LlamaCpp plugin installs the llama.cpp runtime and starts the local
#      model server itself (its auto mode),
#   4. the agent queries the model, processes the decisions and answers the
#      task, and the script verifies the outcome of the run: the exit code of
#      the executable, the completed state of the agent loop, the answer of
#      the model in the log and the absence of the Qt teardown warnings of a
#      plugin that leaves its process behind.
#
# The whole run is written into the smoke test log (the artifact of the CI
# run), so a failed run can be diagnosed from the log alone.
#
# Usage:
#   scripts/smoke-test.sh
#
# The environment variables (all of them are optional):
#   MRSPAWNER_SMOKE_BUILD_DIR   the build directory with the mrspawner
#                               executable (default: <repository>/build)
#   MRSPAWNER_SMOKE_WORK_DIR    the work directory of the run: the log and
#                               the isolated configuration of the run
#                               (default: <repository>/.smoke-test)
#   MRSPAWNER_SMOKE_MODEL       the path of the .gguf model file (default:
#                               the model of MRSPAWNER_SMOKE_MODEL_URL,
#                               downloaded into the work directory)
#   MRSPAWNER_SMOKE_MODEL_URL   the download URL of the default model
#   MRSPAWNER_SMOKE_TASK        the task of the agent
#                               (default: "What is 2 + 2? Answer with the
#                                number only.")
#   MRSPAWNER_SMOKE_EXPECT      the text the answer of the agent must contain
#                               (default: "4")
#   MRSPAWNER_SMOKE_MAX_TOKENS  the llamaCppMaxTokens value of the run
#                               (default: 128)
#   MRSPAWNER_SMOKE_INSTALL_DIR the install directory of the llama.cpp runtime
#                               of the LlamaCpp plugin (the llamaCppInstallDir
#                               setting of the run; default: the install
#                               directory of the plugin, ~/.mrspawner/llamacpp)
#   MRSPAWNER_SMOKE_TIMEOUT     the timeout of the agent run in seconds
#                               (default: 900)
#   CMAKE_PREFIX_PATH           the Qt installation of the build
#   QT_QMAKE_EXECUTABLE         the qmake of the Qt installation
#
# The script runs on Linux and on macOS: the parallel job count of the build
# is taken from `nproc` or from the POSIX `getconf _NPROCESSORS_ONLN` and the
# bound of the agent run from `timeout` or from the Homebrew `gtimeout` (both
# of them optional - a host without them builds and runs unbounded instead of
# failing with the exit code 127 of a missing tool).

set -euo pipefail

SCRIPT_DIRECTORY="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPOSITORY_DIR="$(cd "${SCRIPT_DIRECTORY}/.." && pwd)"

BUILD_DIR="${MRSPAWNER_SMOKE_BUILD_DIR:-${REPOSITORY_DIR}/build}"
WORK_DIR="${MRSPAWNER_SMOKE_WORK_DIR:-${REPOSITORY_DIR}/.smoke-test}"
MODEL_URL="${MRSPAWNER_SMOKE_MODEL_URL:-https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/resolve/main/qwen2.5-1.5b-instruct-q4_k_m.gguf}"
TASK="${MRSPAWNER_SMOKE_TASK:-What is 2 + 2? Answer with the number only.}"
EXPECT="${MRSPAWNER_SMOKE_EXPECT:-4}"
MAX_TOKENS="${MRSPAWNER_SMOKE_MAX_TOKENS:-128}"
RUN_TIMEOUT="${MRSPAWNER_SMOKE_TIMEOUT:-900}"
AGENT="${MRSPAWNER_SMOKE_AGENT:-agent_loop}"
# The install directory of the llama.cpp runtime of the LlamaCpp plugin
# (the llamaCppInstallDir setting of the run): the CI run keeps the runtime
# of the previous run in its cache directory, an empty value keeps the
# default install directory of the plugin (~/.mrspawner/llamacpp).
INSTALL_DIR="${MRSPAWNER_SMOKE_INSTALL_DIR:-}"

LOG_FILE="${WORK_DIR}/smoke-test.log"
MODEL_FILE="${MRSPAWNER_SMOKE_MODEL:-${WORK_DIR}/$(basename "${MODEL_URL}")}"

log() {
    echo "[smoke] $*"
}

fail() {
    log "FAILED: $*"
    log "The smoke test log is written into ${LOG_FILE}"
    exit 1
}

# The number of the parallel build jobs: `nproc` is a GNU coreutils tool that
# stock macOS does not ship, `getconf _NPROCESSORS_ONLN` is POSIX and reports
# the same count on Linux and on macOS. An empty result means that no tool is
# available and the build runs with the default job count of CMake.
cpuJobs() {
    if command -v nproc > /dev/null 2>&1; then
        nproc
        return 0
    fi

    if command -v getconf > /dev/null 2>&1; then
        local jobs
        jobs="$(getconf _NPROCESSORS_ONLN 2> /dev/null)" || return 1
        case "${jobs}" in
            '' | *[!0-9]*) return 1 ;;
        esac
        echo "${jobs}"
    fi
}

# The tool of the run bound: `timeout` is a GNU coreutils tool that stock
# macOS does not ship, the Homebrew coreutils formula installs it there as
# `gtimeout`. An empty result means that no tool is available and the agent
# run is not bounded by the script (the bound of the CI job applies).
runTimeoutCommand() {
    if command -v timeout > /dev/null 2>&1; then
        echo "timeout"
        return 0
    fi

    if command -v gtimeout > /dev/null 2>&1; then
        echo "gtimeout"
        return 0
    fi

    return 1
}

JOBS="$(cpuJobs || true)"
RUN_TIMEOUT_COMMAND="$(runTimeoutCommand || true)"

mkdir -p "${WORK_DIR}"
: > "${LOG_FILE}"

# 1. The executable of the project: the smoke test runs the final executable,
#    so it is built when it is not built yet.
MRSPAWNER="${BUILD_DIR}/src/mrspawner/mrspawner"
if [ ! -x "${MRSPAWNER}" ]; then
    log "The mrspawner executable is not built, the project is built into ${BUILD_DIR}"
    cmake -S "${REPOSITORY_DIR}" -B "${BUILD_DIR}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DMRSPAWNER_TESTS=OFF \
        ${CMAKE_PREFIX_PATH:+-DCMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH}"} \
        ${QT_QMAKE_EXECUTABLE:+-DQT_QMAKE_EXECUTABLE="${QT_QMAKE_EXECUTABLE}"} \
        >> "${LOG_FILE}" 2>&1
    if [ -n "${JOBS}" ]; then
        cmake --build "${BUILD_DIR}" --config Release --parallel "${JOBS}" >> "${LOG_FILE}" 2>&1
    else
        # No `nproc` and no `getconf` on this host: the build runs with the
        # default job count of CMake instead of failing on a missing tool.
        cmake --build "${BUILD_DIR}" --config Release >> "${LOG_FILE}" 2>&1
    fi
fi

[ -x "${MRSPAWNER}" ] || fail "The mrspawner executable was not built (${MRSPAWNER})"

# The plugin libraries of the build tree sit in the plugin search directory of
# the agent (<build>/plugins, the applicationDir/../.. search path of the
# executable), so the executable is started from its build directory.
PLUGIN_COUNT="$(find "${BUILD_DIR}/plugins" -maxdepth 1 -type f 2>/dev/null | wc -l)"
[ "${PLUGIN_COUNT}" -gt 0 ] || fail "The build directory has no plugin libraries (${BUILD_DIR}/plugins)"

# 2. The model of the run: an actual AI model in the GGUF format.
if [ ! -f "${MODEL_FILE}" ]; then
    log "The model is not available, it is downloaded from ${MODEL_URL}"
    mkdir -p "$(dirname "${MODEL_FILE}")"
    curl --fail --location --silent --show-error \
        --output "${MODEL_FILE}.tmp" "${MODEL_URL}" >> "${LOG_FILE}" 2>&1 \
        || fail "The model could not be downloaded from ${MODEL_URL}"
    mv "${MODEL_FILE}.tmp" "${MODEL_FILE}"
fi
[ -s "${MODEL_FILE}" ] || fail "The model file is empty (${MODEL_FILE})"
log "The model of the run: ${MODEL_FILE}"

# 3. The configuration of the run: the run gets an isolated configuration
#    directory (the XDG_CONFIG_HOME variable), so the smoke test never writes
#    into the configuration of the user and never reads the settings of an
#    earlier run. The llamaCppMaxTokens value bounds the answer of the model:
#    a CPU server generates until the model stops or its context fills without
#    it.
CONFIG_DIR="${WORK_DIR}/config"
mkdir -p "${CONFIG_DIR}/QuasarApp"
{
    echo "[General]"
    echo "llamaCppMaxTokens=${MAX_TOKENS}"
    if [ -n "${INSTALL_DIR}" ]; then
        echo "llamaCppInstallDir=${INSTALL_DIR}"
    fi
} > "${CONFIG_DIR}/QuasarApp/MrSpawner.ini"

# 4. The agent run: the final executable, the actual model and a very short
#    task. The LlamaCpp plugin installs the llama.cpp runtime and starts the
#    local model server with the model in its auto mode, the agent_loop agent
#    queries the model with it and answers the task. The run gets 8 decision
#    steps (not 4): a premature text answer or a malformed decision of the
#    small model of the run is fed back as an observation and consumes a
#    step of its own (issue #104), so a tight bound fails the run on a
#    recovery step instead of on the task itself.
log "The agent ${AGENT} runs the task: ${TASK}"
RUN_EXIT=0
(
    cd "${BUILD_DIR}" || exit 1
    export XDG_CONFIG_HOME="${CONFIG_DIR}"

    if [ -n "${RUN_TIMEOUT_COMMAND}" ]; then
        # The run is bounded (the exit code 124 of `timeout`/`gtimeout` is the
        # "did not finish in time" case of the verification below).
        "${RUN_TIMEOUT_COMMAND}" "${RUN_TIMEOUT}" "${MRSPAWNER}" \
            -agent "${AGENT}" \
            -model "${MODEL_FILE}" \
            -task "${TASK}" \
            -maxIterations 8
    else
        # No `timeout` and no `gtimeout` on this host (stock macOS): the run
        # is not bounded by the script instead of failing with the exit code
        # 127 of a missing tool.
        log "No timeout tool is available, the agent run is not bounded"
        "${MRSPAWNER}" \
            -agent "${AGENT}" \
            -model "${MODEL_FILE}" \
            -task "${TASK}" \
            -maxIterations 8
    fi
) >> "${LOG_FILE}" 2>&1 || RUN_EXIT=$?

log "The mrspawner executable exited with the code ${RUN_EXIT}"

# 5. The verification of the run.
if [ "${RUN_EXIT}" -eq 124 ]; then
    fail "The agent run did not finish in ${RUN_TIMEOUT} seconds"
fi

if [ "${RUN_EXIT}" -ne 0 ]; then
    fail "The mrspawner executable exited with the code ${RUN_EXIT}"
fi

grep -q "agent completed the task" "${LOG_FILE}" \
    || fail "The agent loop did not report the completed state"

# The expected answer is searched in the ANSWER LINES of the log only: the
# whole log carries the expected text of other lines as well (the `q4_k_m`
# quantization of the model file name, the `6 plugin(s)` start up report of
# the plugins), so a `grep` of the whole log passes even when the model never
# answered the task - the default expected text is a single `4`.
ANSWER_LINES="$(grep "The answer of the agent:" "${LOG_FILE}" || true)"

if [ -z "${ANSWER_LINES}" ]; then
    fail "The agent reported no answer of the model"
fi

if ! printf '%s\n' "${ANSWER_LINES}" | grep -Fq "${EXPECT}"; then
    fail "The answer of the agent does not contain the expected text '${EXPECT}' (${ANSWER_LINES})"
fi

# The shutdown of the agent is clean when no plugin leaves its process behind:
# the Qt message handler reports a QProcess that is destroyed while its process
# still runs with this warning (the model server of the LlamaCpp plugin).
if grep -q "QProcess: Destroyed while process" "${LOG_FILE}"; then
    fail "A plugin process was destroyed while it was still running"
fi

log "The agent answered the task, the smoke test PASSED"
log "The smoke test log is written into ${LOG_FILE}"