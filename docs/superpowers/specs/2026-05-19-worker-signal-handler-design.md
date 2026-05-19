# Worker Signal Handler Design

## Context

SHBT currently provides best-effort crash diagnostics by running signal
printing, stack unwinding, demangling, and the user callback directly from the
installed signal handler. Recent fixes made the registration and cleanup paths
safer, added sanitizer coverage, and documented that the current handler is not
strictly POSIX async-signal-safe.

Four limitations remain:

- The handler still calls libunwind and symbol handling code.
- The user callback still runs in signal handler context in the default mode.
- `sigaltstack` is per-thread, so the library cannot automatically protect all
  current and future application threads.
- There is no stricter safety architecture that separates signal handling from
  expensive diagnostics.

The selected direction is to prioritize diagnostic quality while moving complex
work out of the signal handler by adding an in-process worker mode.

## Goals

- Keep the existing public registration API usable.
- Move backtrace generation, demangling, detailed output, and user callback
  execution out of the signal handler when worker mode is enabled.
- Keep the handler path small and readable.
- Avoid adding public callback or alt-stack management APIs.
- Preserve current best-effort behavior as the default for compatibility.
- Route all regression checks through `scripts/run_all_tests.sh`.

## Non-Goals

- This is not an external crash reporter. The worker still runs inside the
  crashing process and may be affected by corrupted process state.
- This does not guarantee reliable stack-overflow handling for every thread.
  `sigaltstack` remains per-thread.
- This does not make the default best-effort mode strictly async-signal-safe.
- This does not introduce a new callback signature.

## Public API

Add only worker mode controls:

```c
bool shbt_enable_worker_mode(void);
bool shbt_disable_worker_mode(void);
bool shbt_set_worker_timeout_ms(unsigned int timeout_ms);
```

Do not add public `shbt_set_worker_callback(...)`.
Do not add public `shbt_install_altstack_for_current_thread(...)`.

Existing registration APIs remain:

```c
bool shbt_register_signal_handler(int sig_num,
                                  shbt_exit_action_t exit_action,
                                  void (*callback)(int));

bool shbt_register_signal_handlers(const int sig_nums[],
                                   size_t num_sigs,
                                   shbt_exit_action_t exit_action,
                                   void (*callback)(int));

bool shbt_register_fatal_handlers(void);
```

Callback semantics depend on mode:

- `SHBT_HANDLER_MODE_BEST_EFFORT`: callback runs in the signal handler, matching
  current behavior and requiring async-signal-safe user code.
- `SHBT_HANDLER_MODE_WORKER`: callback is stored internally as a worker
  callback and runs on the worker thread, not from the signal handler.

The user migration path is:

```c
shbt_enable_worker_mode();
shbt_register_fatal_handlers();
```

No callback migration is required for callers that already pass
`void (*)(int)`.

## Internal Modules

Split implementation to keep responsibilities readable:

```text
src/shbt_signal.c
src/shbt_worker.c
src/shbt_altstack.c
include/shbt/shbt_internal.h
```

`shbt_signal.c` owns:

- Public registration APIs.
- Signal metadata lookup.
- Handler entry points.
- Mode-based dispatch between best-effort and worker handling.
- Exit action execution.

`shbt_worker.c` owns:

- Worker mode enable and disable.
- Pipe or eventfd setup.
- Worker thread lifecycle.
- Preallocated event slots.
- Worker callback storage.
- Worker timeout state.
- Worker thread main loop.

`shbt_altstack.c` owns:

- Internal alternate stack install and cleanup helpers.
- The current rule that only the thread that installed an alternate stack may
  free it.

Internal helper examples:

```c
bool shbt_worker_enable_impl(void);
bool shbt_worker_disable_impl(void);
bool shbt_worker_set_timeout_ms_impl(unsigned int timeout_ms);
bool shbt_set_worker_callback_impl(int sig_num, void (*callback)(int));
bool shbt_worker_submit_signal_event(int sig_num,
                                     const siginfo_t* info,
                                     void* ucontext,
                                     shbt_exit_action_t exit_action);

bool shbt_install_altstack_for_current_thread_impl(void);
void shbt_cleanup_altstack_for_current_thread_impl(void);
```

The exact internal signatures may change during implementation, but the
separation of responsibilities should remain.

## Runtime Flow

Worker mode initialization:

1. `shbt_enable_worker_mode()` allocates fixed event slots.
2. It creates a pipe or eventfd for handler-to-worker notification.
3. It starts the worker thread.
4. It switches the handler mode to `WORKER` only after all resources are ready.
5. On failure, it releases partial resources and leaves the mode unchanged.

Signal registration:

1. `shbt_register_signal_handler()` validates the signal and exit action.
2. It installs the alternate stack for the current registration thread through
   the internal alt-stack helper.
3. In best-effort mode, it stores callback for direct handler execution.
4. In worker mode, it calls `shbt_set_worker_callback_impl(sig_num, callback)`.
5. It installs the signal action.

Signal handling in worker mode:

1. Save `errno`.
2. Find signal configuration.
3. Copy fixed-size signal data into a preallocated event slot.
4. Snapshot the current callback pointer into the event slot.
5. Notify the worker using `write()`.
6. Wait briefly for worker completion using a small self-contained waiting
   loop.
7. If the worker completes, execute the configured exit action.
8. If the worker does not complete in time, print a minimal fixed fallback
   message with `write()` and execute the exit action.
9. For `RETURN`, restore `errno` before returning.

Worker processing:

1. Read an event id from the pipe or eventfd.
2. Print signal information.
3. Generate and print backtrace.
4. Demangle symbols.
5. Invoke the event's callback snapshot if non-null.
6. Mark the event complete.

## Timeout Strategy

Use a configurable worker timeout:

```c
bool shbt_set_worker_timeout_ms(unsigned int timeout_ms);
```

Default: `2000ms`.

The initial implementation should use a short bounded wait from the handler
without relying on non-signal-safe blocking primitives. The timeout is a best
effort budget rather than a precise timer. `timeout_ms == 0` means notify the
worker and immediately continue with the exit action.

If timeout expires, the handler prints:

```text
SHBT: worker timed out while handling signal
```

Then it continues with `EXIT`, `RERAISE`, or `RETURN`.

## Event Slots

Use a small fixed pool of event slots allocated during
`shbt_enable_worker_mode()`, for example 4 or 8 slots.

Each slot should include:

- In-use state.
- Generation id.
- Signal number.
- `siginfo_t` copy when available.
- Platform-specific `ucontext` copy or a fixed-size summary.
- Exit action snapshot.
- Callback snapshot.
- Completion state.

If no slot is available, the handler emits a minimal fallback message and
executes the exit action without running libunwind or callbacks.

## Alternate Stack Strategy

Do not expose a public alt-stack API.

`shbt_register_signal_handler()` continues to install an alternate stack for
the current thread through an internal helper. Worker mode makes the handler
smaller, so the library depends less on alternate stack capacity for normal
crash handling.

Document the remaining limitation:

- `sigaltstack` is per-thread.
- SHBT does not automatically install alternate stacks for future application
  threads.
- Stack-overflow handling in threads without an installed alternate stack is not
  guaranteed.

## Error Handling

Initialization failure:

- Return `false`.
- Preserve the previous mode.
- Free any resources allocated during the failed attempt.

Registration failure:

- Preserve previous signal configuration when possible.
- Do not publish a worker callback without a matching signal handler update.

Worker notification failure:

- Use `write()` to emit a minimal fallback message.
- Execute the exit action.

Disable failure:

- `shbt_disable_worker_mode()` returns `false` if an event is currently being
  processed.
- On success, stop the worker, close notification fds, release event slots, and
  switch back to best-effort mode.

## Testing

All tests must run through:

```bash
./scripts/run_all_tests.sh
```

Add or update tests for:

- Worker mode can be enabled and disabled without leaks.
- `shbt_register_signal_handler()` in worker mode accepts the existing callback
  parameter and stores it as a worker callback.
- Worker callback is invoked from worker context, not from the signal handler.
- Worker mode does not call `shbt_print_backtrace()` directly from the handler.
- Timeout path prints fallback output and still executes the exit action.
- No available event slot falls back without libunwind or callback execution.
- TSan covers worker callback updates racing with signal event creation.
- TSan covers worker event completion racing with handler timeout.
- ASan covers enable/disable resource cleanup.
- Existing best-effort tests continue to pass.

## Documentation

Update README and public headers to explain:

- Best-effort remains the default mode.
- Worker mode improves handler safety by moving complex diagnostics to a worker
  thread.
- Worker mode still runs inside the crashing process and can be affected by
  corrupted process state.
- Existing callbacks run in different contexts depending on mode.
- Alternate stack remains per-thread.

## Open Implementation Notes

- Prefer `pipe` first for portability; consider `eventfd` only behind a Linux
  conditional if needed.
- Keep handler-facing helper names explicit so reviewers can see which helpers
  are intended to be signal-handler-safe.
- Keep worker-only helpers separate from handler helpers to avoid accidental
  use of non-signal-safe APIs in the handler path.
