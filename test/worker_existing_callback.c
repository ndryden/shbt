/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

static pthread_t handler_thread;
static atomic_int callback_calls = 0;
static atomic_int callback_ran_on_handler_thread = 0;

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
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
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN,
                                    callback)) {
    fprintf(stderr, "failed to register handler before worker mode\n");
    return 1;
  }
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }

  shbt_sigaction_handler(SIGUSR1, NULL, NULL);

  if (atomic_load_explicit(&callback_calls, memory_order_relaxed) != 1) {
    fprintf(stderr, "pre-existing callback was not called by worker\n");
    return 1;
  }
  if (atomic_load_explicit(&callback_ran_on_handler_thread,
                           memory_order_relaxed)) {
    fprintf(stderr, "pre-existing callback ran on signal handler thread\n");
    return 1;
  }
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
#endif
  return 0;
}
