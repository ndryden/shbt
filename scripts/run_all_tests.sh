#!/usr/bin/env bash
#
# Unified SHBT regression runner.
#
# Included test cases:
# - Every suite below runs twice:
#   1. best-effort mode with the default signal handler behavior;
#   2. worker mode with SHBT_WORKER_MODE=1, which enables worker dispatch from
#      shbt_register_signal_handler() without requiring a public API call.
# - Normal build, full CTest suite:
#   no_error, demangle, signal_registration, signal_errno_preserved,
#   test_exception, segfault, intdiv, intdiv2, intdiv3, bus, ill when
#   available on the host architecture, altstack_retry, dlclose_cleanup,
#   worker_mode_api, worker_callback_dispatch, worker_existing_callback,
#   worker_env_mode, worker_timeout, worker_enable_disable,
#   dlclose_altstack_thread, worker_dlclose_active.
# - UBSan build, label "ubsan":
#   ubsan_demangle_overflow verifies oversized Itanium ABI numbers fail
#   cleanly instead of triggering signed integer overflow.
# - ASan build, label "asan":
#   altstack_retry verifies sigaltstack failure frees the allocated alternate
#   stack and leaves registration retryable; dlclose_cleanup verifies cleanup
#   behavior when unloading the shared library; worker_enable_disable verifies
#   worker mode enable/disable cleanup paths; worker_callback_dispatch,
#   worker_existing_callback, worker_env_mode, and worker_timeout verify worker
#   event dispatch, environment-variable activation, pre-existing callback
#   migration, and timeout cleanup under ASan;
#   dlclose_altstack_thread and worker_dlclose_active verify unload cleanup
#   paths under ASan.
# - TSan build, label "tsan":
#   tsan_signal_config_race verifies signal handler reads racing with
#   configuration updates; tsan_signal_register_race verifies concurrent
#   registrations are protected; worker_callback_race verifies worker
#   callback updates racing with signal event dispatch.
#
# Optional environment:
# - SHBT_TEST_JOBS: parallel build jobs, default 2.

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JOBS="${SHBT_TEST_JOBS:-2}"

run() {
  printf '\n==> %s\n' "$*"
  "$@"
}

configure_build() {
  local build_dir="$1"
  shift
  run cmake -S "$ROOT_DIR" -B "$build_dir" "$@"
  run cmake --build "$build_dir" -j "$JOBS"
}

run_ctest_suite() {
  local suite_name="$1"
  local build_dir="$2"
  shift 2

  printf '\n==> %s: best-effort mode\n' "$suite_name"
  ctest --test-dir "$build_dir" "$@" --output-on-failure

  printf '\n==> %s: worker mode (SHBT_WORKER_MODE=1)\n' "$suite_name"
  cmake -E env SHBT_WORKER_MODE=1 \
    ctest --test-dir "$build_dir" "$@" --output-on-failure
}

configure_build "$ROOT_DIR/build" -DCMAKE_BUILD_TYPE=Release
run_ctest_suite "normal" "$ROOT_DIR/build"

configure_build "$ROOT_DIR/build-ubsan" \
  -DSHBT_SANITIZER=undefined \
  -DCMAKE_BUILD_TYPE=Debug
run_ctest_suite "ubsan" "$ROOT_DIR/build-ubsan" -L ubsan

configure_build "$ROOT_DIR/build-asan" \
  -DSHBT_SANITIZER=address \
  -DCMAKE_BUILD_TYPE=Debug
run_ctest_suite "asan" "$ROOT_DIR/build-asan" -L asan

configure_build "$ROOT_DIR/build-tsan" \
  -DSHBT_SANITIZER=thread \
  -DCMAKE_BUILD_TYPE=Debug
run_ctest_suite "tsan" "$ROOT_DIR/build-tsan" -L tsan
