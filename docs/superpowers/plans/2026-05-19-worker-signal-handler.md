# Worker Signal Handler Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add an in-process worker signal handling mode that moves backtrace generation and user callback execution out of the signal handler while preserving existing registration APIs.

**Architecture:** Keep best-effort mode as the default. Add worker mode control APIs, split worker and alt-stack implementation into focused files, and route worker-mode signal events through preallocated slots plus a pipe to a dedicated worker thread. Tests come first and are run only through `scripts/run_all_tests.sh`.

**Tech Stack:** C11, POSIX signals, pthreads, pipe/write, CMake/CTest, ASan/UBSan/TSan.

---

## File Structure

- Modify `include/shbt/shbt.h`: add public worker mode control APIs and document callback semantics by mode.
- Modify `include/shbt/shbt_internal.h`: add internal worker and alt-stack declarations used across implementation and direct-link tests.
- Modify `src/CMakeLists.txt`: add `shbt_worker.c` and `shbt_altstack.c` to `SHBT_SOURCES`.
- Modify `src/shbt_signal.c`: keep signal metadata, public registration, handler dispatch, and exit action handling; remove direct alt-stack ownership.
- Create `src/shbt_worker.c`: worker mode lifecycle, event slots, pipe notification, worker thread, worker callback execution, timeout state.
- Create `src/shbt_altstack.c`: internal alternate stack install and same-thread cleanup logic.
- Modify `test/CMakeLists.txt`: add worker functional, regression, ASan, and TSan tests.
- Create `test/worker_mode_api.c`: public API enable/disable/timeout functional test.
- Create `test/worker_callback_dispatch.c`: verifies callback and backtrace run on worker thread, not handler thread.
- Create `test/worker_timeout.c`: verifies timeout fallback returns and avoids direct handler backtrace.
- Create `test/worker_callback_race.c`: TSan regression for callback updates racing with signal event creation.
- Create `test/worker_enable_disable.c`: ASan regression for worker resource cleanup.
- Modify `scripts/run_all_tests.sh`: document and execute the new worker tests.
- Modify `README.md`: document worker mode, limitations, and migration.

---

### Task 1: Add Failing Public API Functional Test

**Files:**
- Create: `test/worker_mode_api.c`
- Modify: `test/CMakeLists.txt`

- [ ] **Step 1: Write the failing test**

Create `test/worker_mode_api.c`:

```c
/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <stdio.h>

#include "shbt/shbt.h"

int main(void) {
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_set_worker_timeout_ms(25)) {
    fprintf(stderr, "worker timeout update failed\n");
    return 1;
  }
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
  return 0;
}
```

Modify `test/CMakeLists.txt` by adding `worker_mode_api.c` to `TEST_SOURCES`:

```cmake
set(TEST_SOURCES
  no_error.c
  segfault.c
  ill.c
  intdiv.c
  intdiv2.c
  intdiv3.c
  bus.c
  wait.c
  demangle.c
  signal_registration.c
  worker_mode_api.c
  test_exception.cpp
  )
```

- [ ] **Step 2: Run the unified regression script to verify failure**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: normal build fails to compile `worker_mode_api.c` with undefined references or missing declarations for `shbt_enable_worker_mode`, `shbt_set_worker_timeout_ms`, and `shbt_disable_worker_mode`.

- [ ] **Step 3: Commit the failing test**

```bash
git add test/worker_mode_api.c test/CMakeLists.txt
git commit -m "test: add worker mode public API coverage"
```

---

### Task 2: Add Worker Callback Dispatch Functional Test

**Files:**
- Create: `test/worker_callback_dispatch.c`
- Modify: `test/CMakeLists.txt`

- [ ] **Step 1: Write the failing test**

Create `test/worker_callback_dispatch.c`:

```c
/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

static pthread_t handler_thread;
static atomic_int callback_calls = 0;
static atomic_int callback_ran_on_handler_thread = 0;
static atomic_int backtrace_calls = 0;
static atomic_int backtrace_ran_on_handler_thread = 0;

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
  atomic_fetch_add_explicit(&backtrace_calls, 1, memory_order_relaxed);
  if (pthread_equal(pthread_self(), handler_thread)) {
    atomic_store_explicit(&backtrace_ran_on_handler_thread, 1,
                          memory_order_relaxed);
  }
}

static void callback(int sig_num) {
  (void) sig_num;
  atomic_fetch_add_explicit(&callback_calls, 1, memory_order_relaxed);
  if (pthread_equal(pthread_self(), handler_thread)) {
    atomic_store_explicit(&callback_ran_on_handler_thread, 1,
                          memory_order_relaxed);
  }
}

int main(void) {
#ifdef SIGUSR1
  handler_thread = pthread_self();
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_set_worker_timeout_ms(1000)) {
    fprintf(stderr, "worker timeout update failed\n");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN,
                                    callback)) {
    fprintf(stderr, "failed to register worker handler\n");
    return 1;
  }

  shbt_sigaction_handler(SIGUSR1, NULL, NULL);

  if (atomic_load_explicit(&callback_calls, memory_order_relaxed) != 1) {
    fprintf(stderr, "worker callback was not called\n");
    return 1;
  }
  if (atomic_load_explicit(&callback_ran_on_handler_thread,
                           memory_order_relaxed)) {
    fprintf(stderr, "callback ran on signal handler thread\n");
    return 1;
  }
  if (atomic_load_explicit(&backtrace_calls, memory_order_relaxed) != 1) {
    fprintf(stderr, "worker backtrace was not called\n");
    return 1;
  }
  if (atomic_load_explicit(&backtrace_ran_on_handler_thread,
                           memory_order_relaxed)) {
    fprintf(stderr, "backtrace ran on signal handler thread\n");
    return 1;
  }
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
#endif
  return 0;
}
```

Modify `test/CMakeLists.txt` after `signal_errno_preserved`:

```cmake
add_executable(worker_callback_dispatch
  worker_callback_dispatch.c
  ../src/shbt_signal.c
  ../src/shbt_worker.c
  ../src/shbt_altstack.c
  ../src/shbt_utils.c)
target_include_directories(worker_callback_dispatch PRIVATE
  "${CMAKE_BINARY_DIR}"
  "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(worker_callback_dispatch PRIVATE Threads::Threads)
add_test(NAME worker_callback_dispatch COMMAND worker_callback_dispatch)
```

- [ ] **Step 2: Run the unified regression script to verify failure**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: build fails because `src/shbt_worker.c` and `src/shbt_altstack.c` do not exist yet, or test fails because worker mode is not implemented.

- [ ] **Step 3: Commit the failing test**

```bash
git add test/worker_callback_dispatch.c test/CMakeLists.txt
git commit -m "test: add worker callback dispatch coverage"
```

---

### Task 3: Add Worker Timeout Regression Test

**Files:**
- Create: `test/worker_timeout.c`
- Modify: `test/CMakeLists.txt`

- [ ] **Step 1: Write the failing test**

Create `test/worker_timeout.c`:

```c
/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

static atomic_int backtrace_started = 0;
static atomic_int handler_returned = 0;

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
  atomic_store_explicit(&backtrace_started, 1, memory_order_release);
  while (!atomic_load_explicit(&handler_returned, memory_order_acquire)) {
    usleep(1000);
  }
}

int main(void) {
#ifdef SIGUSR1
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_set_worker_timeout_ms(1)) {
    fprintf(stderr, "worker timeout update failed\n");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "failed to register worker handler\n");
    return 1;
  }

  shbt_sigaction_handler(SIGUSR1, NULL, NULL);
  atomic_store_explicit(&handler_returned, 1, memory_order_release);

  for (int i = 0;
       i < 1000 &&
       !atomic_load_explicit(&backtrace_started, memory_order_acquire);
       ++i) {
    usleep(1000);
  }
  if (!atomic_load_explicit(&backtrace_started, memory_order_acquire)) {
    fprintf(stderr, "worker did not begin processing\n");
    return 1;
  }
#endif
  return 0;
}
```

Modify `test/CMakeLists.txt`:

```cmake
add_executable(worker_timeout
  worker_timeout.c
  ../src/shbt_signal.c
  ../src/shbt_worker.c
  ../src/shbt_altstack.c
  ../src/shbt_utils.c)
target_include_directories(worker_timeout PRIVATE
  "${CMAKE_BINARY_DIR}"
  "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(worker_timeout PRIVATE Threads::Threads)
add_test(NAME worker_timeout COMMAND worker_timeout)
set_tests_properties(worker_timeout PROPERTIES TIMEOUT 5)
```

- [ ] **Step 2: Run the unified regression script to verify failure**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: build or test failure until worker timeout behavior exists.

- [ ] **Step 3: Commit the failing test**

```bash
git add test/worker_timeout.c test/CMakeLists.txt
git commit -m "test: add worker timeout fallback coverage"
```

---

### Task 4: Add ASan Worker Enable/Disable Regression Test

**Files:**
- Create: `test/worker_enable_disable.c`
- Modify: `test/CMakeLists.txt`

- [ ] **Step 1: Write the failing test**

Create `test/worker_enable_disable.c`:

```c
/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <stdio.h>

#include "shbt/shbt.h"

int main(void) {
  for (int i = 0; i < 50; ++i) {
    if (!shbt_enable_worker_mode()) {
      fprintf(stderr, "enable failed at iteration %d\n", i);
      return 1;
    }
    if (!shbt_disable_worker_mode()) {
      fprintf(stderr, "disable failed at iteration %d\n", i);
      return 1;
    }
  }
  return 0;
}
```

Modify `test/CMakeLists.txt` in the ASan-capable section:

```cmake
if (SHBT_SANITIZER STREQUAL "address" OR NOT SHBT_SANITIZER)
  add_executable(worker_enable_disable worker_enable_disable.c)
  target_include_directories(worker_enable_disable PRIVATE
    "${CMAKE_BINARY_DIR}"
    "${CMAKE_SOURCE_DIR}/include")
  target_link_libraries(worker_enable_disable PRIVATE shbt)
  add_test(NAME worker_enable_disable COMMAND worker_enable_disable)
  if (SHBT_SANITIZER STREQUAL "address")
    set_tests_properties(worker_enable_disable PROPERTIES
      LABELS "asan")
  endif ()
endif ()
```

- [ ] **Step 2: Run the unified regression script to verify failure**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: build fails until public worker APIs are implemented.

- [ ] **Step 3: Commit the failing test**

```bash
git add test/worker_enable_disable.c test/CMakeLists.txt
git commit -m "test: add worker enable disable cleanup coverage"
```

---

### Task 5: Add TSan Worker Callback Race Regression Test

**Files:**
- Create: `test/worker_callback_race.c`
- Modify: `test/CMakeLists.txt`

- [ ] **Step 1: Write the failing test**

Create `test/worker_callback_race.c`:

```c
/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <pthread.h>
#include <signal.h>
#include <stdio.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

enum { kIterations = 5000 };

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
}

static void callback_one(int sig_num) {
  (void) sig_num;
}

static void callback_two(int sig_num) {
  (void) sig_num;
}

static void* register_callbacks(void* unused) {
  (void) unused;
  for (int i = 0; i < kIterations; ++i) {
    void (*callback)(int) = (i % 2) ? callback_one : callback_two;
    if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN,
                                      callback)) {
      fprintf(stderr, "register failed\n");
      return (void*) 1;
    }
  }
  return NULL;
}

static void* submit_events(void* unused) {
  (void) unused;
  for (int i = 0; i < kIterations; ++i) {
    shbt_sigaction_handler(SIGUSR1, NULL, NULL);
  }
  return NULL;
}

int main(void) {
#ifdef SIGUSR1
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "initial register failed\n");
    return 1;
  }

  pthread_t writer;
  pthread_t reader;
  if (pthread_create(&writer, NULL, register_callbacks, NULL) != 0 ||
      pthread_create(&reader, NULL, submit_events, NULL) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    return 1;
  }

  void* writer_result = NULL;
  void* reader_result = NULL;
  pthread_join(writer, &writer_result);
  pthread_join(reader, &reader_result);
  if (writer_result != NULL || reader_result != NULL) {
    return 1;
  }
#endif
  return 0;
}
```

Modify `test/CMakeLists.txt` inside `if (SHBT_SANITIZER STREQUAL "thread")`:

```cmake
add_executable(worker_callback_race
  worker_callback_race.c
  ../src/shbt_signal.c
  ../src/shbt_worker.c
  ../src/shbt_altstack.c
  ../src/shbt_utils.c)
target_include_directories(worker_callback_race PRIVATE
  "${CMAKE_BINARY_DIR}"
  "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(worker_callback_race PRIVATE Threads::Threads)
add_test(NAME tsan_worker_callback_race COMMAND worker_callback_race)
set_tests_properties(tsan_worker_callback_race PROPERTIES
  LABELS "tsan")
```

- [ ] **Step 2: Run the unified regression script to verify failure**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: TSan build fails or test fails until worker callback storage and event snapshots are implemented safely.

- [ ] **Step 3: Commit the failing test**

```bash
git add test/worker_callback_race.c test/CMakeLists.txt
git commit -m "test: add worker callback race coverage"
```

---

### Task 6: Add Public API Declarations and Source Files

**Files:**
- Modify: `include/shbt/shbt.h`
- Modify: `include/shbt/shbt_internal.h`
- Modify: `src/CMakeLists.txt`
- Create: `src/shbt_worker.c`
- Create: `src/shbt_altstack.c`

- [ ] **Step 1: Add public declarations**

In `include/shbt/shbt.h`, after `shbt_register_signal_exit_action`, add:

```c
/**
 * Enable worker signal handler mode.
 *
 * In worker mode, signal handlers notify a worker thread to print diagnostics
 * and invoke callbacks. Existing callbacks registered with
 * shbt_register_signal_handler run on the worker thread in this mode.
 */
bool shbt_enable_worker_mode(void);

/**
 * Disable worker signal handler mode.
 *
 * Returns false if worker mode is not enabled or if a worker event is being
 * processed.
 */
bool shbt_disable_worker_mode(void);

/**
 * Set the worker-mode wait budget in milliseconds.
 *
 * A value of 0 makes signal handlers notify the worker and continue with the
 * configured exit action without waiting.
 */
bool shbt_set_worker_timeout_ms(unsigned int timeout_ms);
```

- [ ] **Step 2: Add internal declarations**

In `include/shbt/shbt_internal.h`, add:

```c
typedef enum shbt_handler_mode {
  SHBT_HANDLER_MODE_BEST_EFFORT = 0,
  SHBT_HANDLER_MODE_WORKER
} shbt_handler_mode_t;

bool shbt_worker_enable_impl(void);
bool shbt_worker_disable_impl(void);
bool shbt_worker_set_timeout_ms_impl(unsigned int timeout_ms);
shbt_handler_mode_t shbt_worker_get_mode_impl(void);
bool shbt_worker_set_callback_impl(int sig_num, void (*callback)(int));
bool shbt_worker_submit_signal_event(int sig_num, siginfo_t* info,
                                     void* ucontext,
                                     shbt_exit_action_t exit_action);

bool shbt_altstack_install_for_current_thread_impl(void);
void shbt_altstack_cleanup_for_current_thread_impl(void);
```

- [ ] **Step 3: Add new source files to CMake**

Modify `src/CMakeLists.txt`:

```cmake
set_full_path(THIS_DIR_SOURCES
  shbt_signal.c
  shbt_worker.c
  shbt_altstack.c
  shbt_backtrace.cpp
  shbt_utils.c
  demangle_ia64.c
  demangle_abi.cpp
  )
```

- [ ] **Step 4: Create minimal worker implementation**

Create `src/shbt_worker.c`:

```c
#define _XOPEN_SOURCE 500
#include <stdatomic.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

static _Atomic int shbt_worker_mode = SHBT_HANDLER_MODE_BEST_EFFORT;
static _Atomic unsigned int shbt_worker_timeout_ms = 2000;

bool shbt_enable_worker_mode(void) {
  return shbt_worker_enable_impl();
}

bool shbt_disable_worker_mode(void) {
  return shbt_worker_disable_impl();
}

bool shbt_set_worker_timeout_ms(unsigned int timeout_ms) {
  return shbt_worker_set_timeout_ms_impl(timeout_ms);
}

bool shbt_worker_enable_impl(void) {
  atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_WORKER,
                        memory_order_release);
  return true;
}

bool shbt_worker_disable_impl(void) {
  atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_BEST_EFFORT,
                        memory_order_release);
  return true;
}

bool shbt_worker_set_timeout_ms_impl(unsigned int timeout_ms) {
  atomic_store_explicit(&shbt_worker_timeout_ms, timeout_ms,
                        memory_order_release);
  return true;
}

shbt_handler_mode_t shbt_worker_get_mode_impl(void) {
  return (shbt_handler_mode_t) atomic_load_explicit(&shbt_worker_mode,
                                                    memory_order_acquire);
}

bool shbt_worker_set_callback_impl(int sig_num, void (*callback)(int)) {
  (void) sig_num;
  (void) callback;
  return true;
}

bool shbt_worker_submit_signal_event(int sig_num, siginfo_t* info,
                                     void* ucontext,
                                     shbt_exit_action_t exit_action) {
  (void) sig_num;
  (void) info;
  (void) ucontext;
  (void) exit_action;
  return false;
}
```

- [ ] **Step 5: Create minimal alt-stack wrapper**

Create `src/shbt_altstack.c`:

```c
#define _XOPEN_SOURCE 500
#include "shbt/shbt_internal.h"

bool shbt_altstack_install_for_current_thread_impl(void) {
  return true;
}

void shbt_altstack_cleanup_for_current_thread_impl(void) {}
```

- [ ] **Step 6: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: `worker_mode_api` passes; worker callback and timeout tests still fail because event processing is not implemented.

- [ ] **Step 7: Commit**

```bash
git add include/shbt/shbt.h include/shbt/shbt_internal.h src/CMakeLists.txt src/shbt_worker.c src/shbt_altstack.c
git commit -m "feat: add worker mode API skeleton"
```

---

### Task 7: Move Alt-Stack Ownership Into `shbt_altstack.c`

**Files:**
- Modify: `src/shbt_signal.c`
- Modify: `src/shbt_altstack.c`
- Modify: `include/shbt/shbt_internal.h`
- Test: existing `altstack_retry`, `dlclose_cleanup`

- [ ] **Step 1: Move existing globals and logic**

Move these globals from `src/shbt_signal.c` to `src/shbt_altstack.c`:

```c
static void* signal_handler_stack = NULL;
static pthread_t signal_handler_stack_thread;
static bool signal_handler_stack_thread_valid = false;
```

Implement `shbt_altstack_install_for_current_thread_impl()` with the current
64 KiB allocation, `sigaltstack`, failure cleanup, and thread tracking.

Implement `shbt_altstack_cleanup_for_current_thread_impl()` with the existing
same-thread cleanup rule:

```c
if (signal_handler_stack != NULL && signal_handler_stack_thread_valid &&
    pthread_equal(signal_handler_stack_thread, pthread_self())) {
  stack_t ss;
  ss.ss_sp = NULL;
  ss.ss_size = 0;
  ss.ss_flags = SS_DISABLE;
  sigaltstack(&ss, NULL);
  free(signal_handler_stack);
  signal_handler_stack = NULL;
  signal_handler_stack_thread_valid = false;
}
```

- [ ] **Step 2: Call the helper from registration and cleanup**

In `shbt_register_signal_handler()`, replace direct alt-stack setup with:

```c
if (!shbt_altstack_install_for_current_thread_impl()) {
  pthread_mutex_unlock(&shbt_registration_mutex);
  return false;
}
```

In `shbt_cleanup()`, replace direct cleanup with:

```c
shbt_altstack_cleanup_for_current_thread_impl();
```

- [ ] **Step 3: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: existing `altstack_retry` and `dlclose_cleanup` pass.

- [ ] **Step 4: Commit**

```bash
git add src/shbt_signal.c src/shbt_altstack.c include/shbt/shbt_internal.h
git commit -m "refactor: isolate alternate stack handling"
```

---

### Task 8: Implement Worker Thread, Event Slots, and Callback Dispatch

**Files:**
- Modify: `src/shbt_worker.c`
- Modify: `src/shbt_signal.c`
- Test: `worker_callback_dispatch`

- [ ] **Step 1: Implement worker state**

In `src/shbt_worker.c`, replace the skeleton with state shaped like:

```c
#define SHBT_WORKER_NUM_EVENTS 8
#ifdef NSIG
#define SHBT_WORKER_MAX_SIGNALS NSIG
#else
#define SHBT_WORKER_MAX_SIGNALS 128
#endif

struct shbt_worker_event {
  atomic_bool in_use;
  atomic_bool done;
  int sig_num;
  siginfo_t info;
  bool has_info;
  shbt_exit_action_t exit_action;
  void (*callback)(int);
};

static struct shbt_worker_event shbt_worker_events[SHBT_WORKER_NUM_EVENTS];
static _Atomic(void (*)(int)) shbt_worker_callbacks[SHBT_WORKER_MAX_SIGNALS];
static int shbt_worker_pipe[2] = {-1, -1};
static pthread_t shbt_worker_thread;
static atomic_bool shbt_worker_running = false;
```

If `NSIG` is not available on a platform, define an internal conservative
constant guarded by `#ifndef NSIG`.

- [ ] **Step 2: Implement enable/disable**

`shbt_worker_enable_impl()` must:

1. Create a pipe.
2. Clear all event slots.
3. Start the worker thread.
4. Publish `SHBT_HANDLER_MODE_WORKER`.

`shbt_worker_disable_impl()` must:

1. Return `false` if any event slot is in use.
2. Publish `SHBT_HANDLER_MODE_BEST_EFFORT`.
3. Stop the worker thread by clearing `shbt_worker_running` and writing a wake
   byte to the pipe.
4. Join the worker thread.
5. Close pipe fds.

- [ ] **Step 3: Implement callback storage**

`shbt_worker_set_callback_impl(sig_num, callback)` stores the callback with an
atomic store indexed by `sig_num`.

`shbt_worker_submit_signal_event()` snapshots the callback into the chosen event
slot before notifying the worker.

- [ ] **Step 4: Implement worker thread**

The worker thread loops while running:

```c
while (atomic_load_explicit(&shbt_worker_running, memory_order_acquire)) {
  unsigned char event_index;
  ssize_t n = read(shbt_worker_pipe[0], &event_index, sizeof(event_index));
  if (n != sizeof(event_index)) {
    continue;
  }
  if (event_index >= SHBT_WORKER_NUM_EVENTS) {
    continue;
  }
  struct shbt_worker_event* event = &shbt_worker_events[event_index];
  if (!atomic_load_explicit(&event->in_use, memory_order_acquire)) {
    continue;
  }
  shbt_print_signal(event->sig_num, event->has_info ? &event->info : NULL);
  shbt_print_to_stderr("Backtrace:\n");
  shbt_print_backtrace(shbt_print_to_stderr);
  if (event->callback != NULL) {
    event->callback(event->sig_num);
  }
  atomic_store_explicit(&event->done, true, memory_order_release);
}
```

- [ ] **Step 5: Dispatch from signal handler**

In `shbt_sigaction_handler()`, before the best-effort backtrace path:

```c
if (shbt_worker_get_mode_impl() == SHBT_HANDLER_MODE_WORKER) {
  if (shbt_worker_submit_signal_event(sig_num, info, void_ucontext,
                                      exit_action)) {
    shbt_finish_signal_action(sig_num, exit_action, saved_errno);
    return;
  }
  shbt_print_to_stderr("SHBT: worker unavailable while handling signal\n");
  shbt_finish_signal_action(sig_num, exit_action, saved_errno);
  return;
}
```

Extract existing exit-action logic into a small internal helper such as:

```c
static void shbt_finish_signal_action(int sig_num,
                                      shbt_exit_action_t exit_action,
                                      int saved_errno);
```

- [ ] **Step 6: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: `worker_callback_dispatch` passes. Timeout test may still fail until Task 9.

- [ ] **Step 7: Commit**

```bash
git add src/shbt_worker.c src/shbt_signal.c
git commit -m "feat: dispatch signal diagnostics through worker"
```

---

### Task 9: Implement Worker Wait Budget and Timeout Fallback

**Files:**
- Modify: `src/shbt_worker.c`
- Modify: `src/shbt_signal.c`
- Test: `worker_timeout`

- [ ] **Step 1: Add bounded wait inside submit**

In `src/shbt_worker.c`, after notifying the worker, wait for completion with a
bounded loop. The implementation may use a coarse loop budget derived from
`timeout_ms`; it must not call pthread condition variables from the signal
handler path.

Expected shape:

```c
static bool shbt_worker_wait_for_done(struct shbt_worker_event* event,
                                      unsigned int timeout_ms) {
  if (timeout_ms == 0) {
    return false;
  }
  unsigned int budget = timeout_ms * 1000U;
  for (unsigned int i = 0; i < budget; ++i) {
    if (atomic_load_explicit(&event->done, memory_order_acquire)) {
      return true;
    }
  }
  return false;
}
```

- [ ] **Step 2: Release event slots correctly**

When done or timed out, clear `in_use` only after the handler no longer needs
the slot. Use `done` and `in_use` atomics consistently.

- [ ] **Step 3: Add timeout fallback message**

If wait expires, write:

```c
shbt_print_to_stderr("SHBT: worker timed out while handling signal\n");
```

Then return control to `shbt_sigaction_handler()` to execute the exit action.

- [ ] **Step 4: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: `worker_timeout` passes and all earlier tests remain green.

- [ ] **Step 5: Commit**

```bash
git add src/shbt_worker.c src/shbt_signal.c
git commit -m "feat: add worker timeout fallback"
```

---

### Task 10: Wire Worker Tests Into Sanitizer Labels and Script Docs

**Files:**
- Modify: `test/CMakeLists.txt`
- Modify: `scripts/run_all_tests.sh`

- [ ] **Step 1: Label worker tests**

In `test/CMakeLists.txt`:

- Label `worker_enable_disable` as `asan`.
- Label `worker_callback_race` as `tsan`.
- Keep `worker_callback_dispatch` and `worker_timeout` in the normal full suite.

Expected CMake fragments:

```cmake
if (SHBT_SANITIZER STREQUAL "address")
  set_tests_properties(worker_enable_disable PROPERTIES
    LABELS "asan")
endif ()
```

```cmake
set_tests_properties(tsan_worker_callback_race PROPERTIES
  LABELS "tsan")
```

- [ ] **Step 2: Update unified script header**

In `scripts/run_all_tests.sh`, extend the included test list:

```bash
# - Worker mode functional tests:
#   worker_mode_api, worker_callback_dispatch, worker_timeout.
# - ASan build, label "asan":
#   altstack_retry, dlclose_cleanup, worker_enable_disable.
# - TSan build, label "tsan":
#   tsan_signal_config_race, tsan_signal_register_race,
#   tsan_worker_callback_race.
```

- [ ] **Step 3: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected:

- normal full suite includes worker mode functional tests.
- ASan label includes worker cleanup regression.
- TSan label includes worker callback race regression.

- [ ] **Step 4: Commit**

```bash
git add test/CMakeLists.txt scripts/run_all_tests.sh
git commit -m "test: include worker mode in unified regression"
```

---

### Task 11: Update README and Public Header Documentation

**Files:**
- Modify: `README.md`
- Modify: `include/shbt/shbt.h`

- [ ] **Step 1: Document worker mode in README**

Add a "Worker mode" subsection near "Build Options" or "Example":

````markdown
### Worker Mode

By default, SHBT keeps its historical best-effort behavior: the signal handler
prints diagnostics directly. This is useful for simple crash diagnostics but is
not strictly POSIX async-signal-safe.

Worker mode moves detailed diagnostics and registered callbacks to a dedicated
worker thread:

```C
shbt_enable_worker_mode();
shbt_register_fatal_handlers();
```

In worker mode, callbacks registered through `shbt_register_signal_handler`
run on the worker thread instead of inside the signal handler. The worker still
runs inside the crashing process, so corrupted process state can still prevent
complete diagnostics. If the worker does not finish within the configured wait
budget, the signal handler prints a minimal timeout message and continues with
the configured exit action.
````

- [ ] **Step 2: Document public APIs in header comments**

Update `include/shbt/shbt.h` comments for callback semantics and worker APIs.

- [ ] **Step 3: Run tests**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected: all tests pass; documentation changes do not affect build.

- [ ] **Step 4: Commit**

```bash
git add README.md include/shbt/shbt.h
git commit -m "docs: document worker signal handler mode"
```

---

### Task 12: Final Verification

**Files:**
- No source edits expected.

- [ ] **Step 1: Run unified regression**

Run:

```bash
./scripts/run_all_tests.sh
```

Expected:

- normal full suite passes.
- UBSan label passes.
- ASan label passes.
- TSan label passes.

- [ ] **Step 2: Run diff hygiene check**

Run:

```bash
git diff --check
```

Expected: no output and exit code 0.

- [ ] **Step 3: Review status**

Run:

```bash
git status --short
```

Expected: only generated build directories or intentionally untracked local
tooling remain.

- [ ] **Step 4: Commit any final test/doc adjustments**

If the final verification required a small adjustment:

```bash
git add <changed-files>
git commit -m "test: finalize worker mode regression coverage"
```

Do not commit `build/`, `build-asan/`, `build-tsan/`, `build-ubsan/`, or
`.codex`.

---

## Self-Review

Spec coverage:

- Public worker mode controls are covered by Task 1 and Task 6.
- Callback reuse through `shbt_register_signal_handler()` is covered by Task 2,
  Task 5, Task 8, and Task 10.
- No public callback or alt-stack APIs are introduced; Task 6 only adds the
  three approved public functions.
- Alt-stack internals are covered by Task 7 and existing `altstack_retry`.
- Timeout behavior is covered by Task 3 and Task 9.
- ASan/TSan coverage is covered by Task 4, Task 5, and Task 10.
- Documentation is covered by Task 11.
- Unified regression through `scripts/run_all_tests.sh` is required in every
  verification step.

No placeholders remain. Function names used in tests match the public API
approved in the design. Internal helper names match the design document and are
allowed to remain internal.
