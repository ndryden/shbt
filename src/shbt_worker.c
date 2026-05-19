/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define _XOPEN_SOURCE 500
#include <errno.h>
#include <stdint.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

#define SHBT_WORKER_NUM_EVENTS 8
#ifdef NSIG
#define SHBT_WORKER_MAX_SIGNALS NSIG
#else
#define SHBT_WORKER_MAX_SIGNALS 128
#endif

struct shbt_worker_event {
  atomic_bool in_use;
  atomic_bool ready;
  atomic_bool done;
  int sig_num;
  siginfo_t info;
  bool has_info;
  shbt_exit_action_t exit_action;
  void (*callback)(int);
};

static struct shbt_worker_event shbt_worker_events[SHBT_WORKER_NUM_EVENTS];
static _Atomic(void (*)(int)) shbt_worker_callbacks[SHBT_WORKER_MAX_SIGNALS];
static _Atomic int shbt_worker_mode = SHBT_HANDLER_MODE_BEST_EFFORT;
static _Atomic unsigned int shbt_worker_timeout_ms = 2000;
static atomic_int shbt_worker_pipe_read_fd = -1;
static atomic_int shbt_worker_pipe_write_fd = -1;
static pthread_t shbt_worker_thread;
static atomic_bool shbt_worker_running = false;
static atomic_uint shbt_worker_active_submissions = 0;
static pthread_mutex_t shbt_worker_lifecycle_mutex = PTHREAD_MUTEX_INITIALIZER;

static void shbt_worker_close_pipe(void) {
  int read_fd = atomic_exchange_explicit(&shbt_worker_pipe_read_fd, -1,
                                         memory_order_acq_rel);
  if (read_fd >= 0) {
    close(read_fd);
  }
  int write_fd = atomic_exchange_explicit(&shbt_worker_pipe_write_fd, -1,
                                          memory_order_acq_rel);
  if (write_fd >= 0) {
    close(write_fd);
  }
}

static void shbt_worker_reset_callbacks(void) {
  for (size_t i = 0; i < SHBT_WORKER_MAX_SIGNALS; ++i) {
    atomic_store_explicit(&shbt_worker_callbacks[i], NULL,
                          memory_order_relaxed);
  }
}

static void shbt_worker_reset_events(void) {
  for (size_t i = 0; i < SHBT_WORKER_NUM_EVENTS; ++i) {
    atomic_store_explicit(&shbt_worker_events[i].in_use, false,
                          memory_order_relaxed);
    atomic_store_explicit(&shbt_worker_events[i].ready, false,
                          memory_order_relaxed);
    atomic_store_explicit(&shbt_worker_events[i].done, false,
                          memory_order_relaxed);
    shbt_worker_events[i].sig_num = 0;
    shbt_worker_events[i].has_info = false;
    shbt_worker_events[i].exit_action = SHBT_EXIT_ACTION_EXIT;
    shbt_worker_events[i].callback = NULL;
  }
}

static bool shbt_worker_has_active_events(void) {
  for (size_t i = 0; i < SHBT_WORKER_NUM_EVENTS; ++i) {
    if (atomic_load_explicit(&shbt_worker_events[i].in_use,
                             memory_order_acquire)) {
      return true;
    }
  }
  return false;
}

static bool shbt_worker_is_idle(void) {
  return atomic_load_explicit(&shbt_worker_active_submissions,
                              memory_order_acquire) == 0 &&
         !shbt_worker_has_active_events();
}

static void shbt_worker_wait_until_idle(void) {
  while (!shbt_worker_is_idle()) {
    usleep(1000);
  }
}

static int64_t shbt_worker_monotonic_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return -1;
  }
  return ((int64_t) ts.tv_sec * 1000) + (ts.tv_nsec / 1000000);
}

static bool shbt_worker_wait_for_done(struct shbt_worker_event* event,
                                      unsigned int timeout_ms) {
  if (timeout_ms == 0) {
    return false;
  }

  int64_t start_ms = shbt_worker_monotonic_ms();
  if (start_ms < 0) {
    unsigned int budget = timeout_ms * 1000U;
    if (budget / timeout_ms != 1000U) {
      budget = UINT_MAX;
    }
    for (unsigned int i = 0; i < budget; ++i) {
      if (atomic_load_explicit(&event->done, memory_order_acquire)) {
        return true;
      }
    }
    return false;
  }

  for (;;) {
    if (atomic_load_explicit(&event->done, memory_order_acquire)) {
      return true;
    }
    int64_t now_ms = shbt_worker_monotonic_ms();
    if (now_ms < 0 || now_ms - start_ms >= (int64_t) timeout_ms) {
      return false;
    }
  }
}

static bool shbt_worker_write_byte(int fd, unsigned char byte) {
  for (;;) {
    ssize_t n = write(fd, &byte, sizeof(byte));
    if (n == (ssize_t) sizeof(byte)) {
      return true;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    return false;
  }
}

static void* shbt_worker_thread_main(void* unused) {
  (void) unused;
  int read_fd =
    atomic_load_explicit(&shbt_worker_pipe_read_fd, memory_order_acquire);
  if (read_fd < 0) {
    return NULL;
  }
  while (atomic_load_explicit(&shbt_worker_running, memory_order_acquire)) {
    unsigned char event_index = 0;
    ssize_t n = read(read_fd, &event_index, sizeof(event_index));
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n != (ssize_t) sizeof(event_index)) {
      continue;
    }
    if (!atomic_load_explicit(&shbt_worker_running, memory_order_acquire)) {
      break;
    }
    if (event_index >= SHBT_WORKER_NUM_EVENTS) {
      continue;
    }

    struct shbt_worker_event* event = &shbt_worker_events[event_index];
    if (!atomic_load_explicit(&event->in_use, memory_order_acquire)) {
      continue;
    }
    if (!atomic_load_explicit(&event->ready, memory_order_acquire)) {
      continue;
    }

    shbt_print_signal(event->sig_num, event->has_info ? &event->info : NULL);
    shbt_print_to_stderr("Backtrace:\n");
    shbt_print_backtrace(shbt_print_to_stderr);
    if (event->callback != NULL) {
      event->callback(event->sig_num);
    }
    atomic_store_explicit(&event->done, true, memory_order_release);
    atomic_store_explicit(&event->ready, false, memory_order_release);
    atomic_store_explicit(&event->in_use, false, memory_order_release);
  }
  return NULL;
}

bool shbt_worker_enable_impl(bool (*sync_callbacks)(void)) {
  pthread_mutex_lock(&shbt_worker_lifecycle_mutex);
  if (atomic_load_explicit(&shbt_worker_mode, memory_order_acquire) ==
      SHBT_HANDLER_MODE_WORKER) {
    pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
    return true;
  }

  shbt_worker_reset_events();
  shbt_worker_reset_callbacks();
  int pipe_fds[2];
  if (pipe(pipe_fds) != 0) {
    pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
    return false;
  }
  atomic_store_explicit(&shbt_worker_pipe_read_fd, pipe_fds[0],
                        memory_order_release);
  atomic_store_explicit(&shbt_worker_pipe_write_fd, pipe_fds[1],
                        memory_order_release);

  atomic_store_explicit(&shbt_worker_running, true, memory_order_release);
  if (pthread_create(&shbt_worker_thread, NULL, shbt_worker_thread_main,
                     NULL) != 0) {
    atomic_store_explicit(&shbt_worker_running, false, memory_order_release);
    shbt_worker_close_pipe();
    pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
    return false;
  }

  if (sync_callbacks != NULL && !sync_callbacks()) {
    atomic_store_explicit(&shbt_worker_running, false, memory_order_release);
    int write_fd =
      atomic_load_explicit(&shbt_worker_pipe_write_fd, memory_order_acquire);
    if (write_fd >= 0) {
      unsigned char wake = SHBT_WORKER_NUM_EVENTS;
      (void) shbt_worker_write_byte(write_fd, wake);
    }
    pthread_join(shbt_worker_thread, NULL);
    shbt_worker_close_pipe();
    pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
    return false;
  }

  atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_WORKER,
                        memory_order_release);
  pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
  return true;
}

static bool shbt_worker_stop_locked(bool wait_for_active) {
  if (atomic_load_explicit(&shbt_worker_mode, memory_order_acquire) !=
      SHBT_HANDLER_MODE_WORKER) {
    return false;
  }
  int expected_mode = SHBT_HANDLER_MODE_WORKER;
  if (!atomic_compare_exchange_strong_explicit(
        &shbt_worker_mode, &expected_mode, SHBT_HANDLER_MODE_STOPPING,
        memory_order_acq_rel, memory_order_acquire)) {
    return false;
  }

  if (wait_for_active) {
    shbt_worker_wait_until_idle();
  } else if (!shbt_worker_is_idle()) {
    atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_WORKER,
                          memory_order_release);
    return false;
  }

  atomic_store_explicit(&shbt_worker_running, false, memory_order_release);
  unsigned char wake = SHBT_WORKER_NUM_EVENTS;
  int write_fd =
    atomic_load_explicit(&shbt_worker_pipe_write_fd, memory_order_acquire);
  if (write_fd < 0 || !shbt_worker_write_byte(write_fd, wake)) {
    atomic_store_explicit(&shbt_worker_running, true, memory_order_release);
    atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_WORKER,
                          memory_order_release);
    return false;
  }
  pthread_join(shbt_worker_thread, NULL);
  shbt_worker_close_pipe();
  shbt_worker_reset_events();
  atomic_store_explicit(&shbt_worker_mode, SHBT_HANDLER_MODE_BEST_EFFORT,
                        memory_order_release);
  return true;
}

bool shbt_worker_disable_impl(void) {
  pthread_mutex_lock(&shbt_worker_lifecycle_mutex);
  bool stopped = shbt_worker_stop_locked(false);
  pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
  return stopped;
}

void shbt_worker_cleanup_impl(void) {
  pthread_mutex_lock(&shbt_worker_lifecycle_mutex);
  (void) shbt_worker_stop_locked(true);
  pthread_mutex_unlock(&shbt_worker_lifecycle_mutex);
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
  if (sig_num < 0 || sig_num >= SHBT_WORKER_MAX_SIGNALS) {
    return false;
  }
  atomic_store_explicit(&shbt_worker_callbacks[sig_num], callback,
                        memory_order_release);
  return true;
}

bool shbt_worker_submit_signal_event(int sig_num, siginfo_t* info,
                                     void* ucontext,
                                     shbt_exit_action_t exit_action) {
  (void) ucontext;
  atomic_fetch_add_explicit(&shbt_worker_active_submissions, 1,
                            memory_order_acq_rel);
  if (atomic_load_explicit(&shbt_worker_mode, memory_order_acquire) !=
      SHBT_HANDLER_MODE_WORKER) {
    atomic_fetch_sub_explicit(&shbt_worker_active_submissions, 1,
                              memory_order_acq_rel);
    return false;
  }
  int write_fd =
    atomic_load_explicit(&shbt_worker_pipe_write_fd, memory_order_acquire);
  if (sig_num < 0 || sig_num >= SHBT_WORKER_MAX_SIGNALS ||
      write_fd < 0) {
    atomic_fetch_sub_explicit(&shbt_worker_active_submissions, 1,
                              memory_order_acq_rel);
    return false;
  }

  size_t event_index = SHBT_WORKER_NUM_EVENTS;
  for (size_t i = 0; i < SHBT_WORKER_NUM_EVENTS; ++i) {
    bool expected = false;
    if (atomic_compare_exchange_strong_explicit(
          &shbt_worker_events[i].in_use, &expected, true,
          memory_order_acq_rel, memory_order_acquire)) {
      event_index = i;
      break;
    }
  }
  if (event_index == SHBT_WORKER_NUM_EVENTS) {
    atomic_fetch_sub_explicit(&shbt_worker_active_submissions, 1,
                              memory_order_acq_rel);
    return false;
  }

  struct shbt_worker_event* event = &shbt_worker_events[event_index];
  atomic_store_explicit(&event->done, false, memory_order_release);
  event->sig_num = sig_num;
  if (info != NULL) {
    memcpy(&event->info, info, sizeof(event->info));
    event->has_info = true;
  } else {
    event->has_info = false;
  }
  event->exit_action = exit_action;
  event->callback = atomic_load_explicit(&shbt_worker_callbacks[sig_num],
                                         memory_order_acquire);
  atomic_store_explicit(&event->ready, true, memory_order_release);

  unsigned char pipe_event_index = (unsigned char) event_index;
  if (!shbt_worker_write_byte(write_fd, pipe_event_index)) {
    atomic_store_explicit(&event->ready, false, memory_order_release);
    atomic_store_explicit(&event->in_use, false, memory_order_release);
    atomic_fetch_sub_explicit(&shbt_worker_active_submissions, 1,
                              memory_order_acq_rel);
    return false;
  }

  unsigned int timeout_ms =
    atomic_load_explicit(&shbt_worker_timeout_ms, memory_order_acquire);
  bool completed = shbt_worker_wait_for_done(event, timeout_ms);
  if (!completed) {
    shbt_print_to_stderr("SHBT: worker timed out while handling signal\n");
  }
  atomic_fetch_sub_explicit(&shbt_worker_active_submissions, 1,
                            memory_order_acq_rel);
  return true;
}
