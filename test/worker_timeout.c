/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

static atomic_int backtrace_started = 0;
static atomic_int backtrace_finished = 0;
static atomic_int allow_worker_finish = 0;

static int64_t monotonic_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return -1;
  }
  return ((int64_t) ts.tv_sec * 1000) + (ts.tv_nsec / 1000000);
}

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
  atomic_store_explicit(&backtrace_started, 1, memory_order_release);
  while (!atomic_load_explicit(&allow_worker_finish, memory_order_acquire)) {
    usleep(1000);
  }
  atomic_store_explicit(&backtrace_finished, 1, memory_order_release);
}

int main(void) {
#ifdef SIGUSR1
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_set_worker_timeout_ms(20)) {
    fprintf(stderr, "worker timeout update failed\n");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "failed to register worker handler\n");
    return 1;
  }

  int64_t started_ms = monotonic_ms();
  shbt_sigaction_handler(SIGUSR1, NULL, NULL);
  int64_t elapsed_ms = monotonic_ms() - started_ms;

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
  if (atomic_load_explicit(&backtrace_finished, memory_order_acquire)) {
    fprintf(stderr, "handler waited for worker completion instead of timing out\n");
    return 1;
  }
  if (elapsed_ms < 10) {
    fprintf(stderr, "worker timeout returned too early after %lld ms\n",
            (long long) elapsed_ms);
    return 1;
  }
  if (shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disabled while an event was active\n");
    return 1;
  }
  atomic_store_explicit(&allow_worker_finish, 1, memory_order_release);
  for (int i = 0;
       i < 1000 &&
       !atomic_load_explicit(&backtrace_finished, memory_order_acquire);
       ++i) {
    usleep(1000);
  }
  if (!atomic_load_explicit(&backtrace_finished, memory_order_acquire)) {
    fprintf(stderr, "worker did not finish after being released\n");
    return 1;
  }
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
#endif
  return 0;
}
