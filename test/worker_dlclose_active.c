/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>

#include "shbt/shbt.h"

typedef bool (*enable_worker_mode_t)(void);
typedef bool (*register_signal_handler_t)(int, shbt_exit_action_t,
                                          void (*)(int));
typedef bool (*set_worker_timeout_ms_t)(unsigned int);
typedef void (*sigaction_handler_t)(int, siginfo_t*, void*);

static atomic_int callback_started = 0;
static atomic_int release_callback = 0;
static atomic_int dlclose_finished = 0;

static void blocking_callback(int sig_num) {
  (void) sig_num;
  atomic_store_explicit(&callback_started, 1, memory_order_release);
  while (!atomic_load_explicit(&release_callback, memory_order_acquire)) {
    usleep(1000);
  }
}

static void* close_handle(void* handle) {
  if (dlclose(handle) != 0) {
    fprintf(stderr, "dlclose failed: %s\n", dlerror());
    return (void*) 1;
  }
  atomic_store_explicit(&dlclose_finished, 1, memory_order_release);
  return NULL;
}

int main(int argc, char** argv) {
#ifdef SIGUSR1
  if (argc != 2) {
    fprintf(stderr, "expected path to libshbt\n");
    return 1;
  }

  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (handle == NULL) {
    fprintf(stderr, "dlopen failed: %s\n", dlerror());
    return 1;
  }

  enable_worker_mode_t enable_worker_mode =
    (enable_worker_mode_t) dlsym(handle, "shbt_enable_worker_mode");
  set_worker_timeout_ms_t set_worker_timeout_ms =
    (set_worker_timeout_ms_t) dlsym(handle, "shbt_set_worker_timeout_ms");
  register_signal_handler_t register_signal_handler =
    (register_signal_handler_t) dlsym(handle, "shbt_register_signal_handler");
  sigaction_handler_t sigaction_handler =
    (sigaction_handler_t) dlsym(handle, "shbt_sigaction_handler");
  if (enable_worker_mode == NULL || set_worker_timeout_ms == NULL ||
      register_signal_handler == NULL || sigaction_handler == NULL) {
    fprintf(stderr, "dlsym failed: %s\n", dlerror());
    dlclose(handle);
    return 1;
  }

  if (!enable_worker_mode() || !set_worker_timeout_ms(20) ||
      !register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN,
                               blocking_callback)) {
    fprintf(stderr, "failed to configure worker mode\n");
    dlclose(handle);
    return 1;
  }

  sigaction_handler(SIGUSR1, NULL, NULL);
  for (int i = 0;
       i < 1000 &&
       !atomic_load_explicit(&callback_started, memory_order_acquire);
       ++i) {
    usleep(1000);
  }
  if (!atomic_load_explicit(&callback_started, memory_order_acquire)) {
    fprintf(stderr, "worker callback did not start\n");
    dlclose(handle);
    return 1;
  }

  pthread_t closer;
  if (pthread_create(&closer, NULL, close_handle, handle) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    atomic_store_explicit(&release_callback, 1, memory_order_release);
    dlclose(handle);
    return 1;
  }

  usleep(100000);
  if (atomic_load_explicit(&dlclose_finished, memory_order_acquire)) {
    fprintf(stderr, "dlclose returned while worker callback was active\n");
    atomic_store_explicit(&release_callback, 1, memory_order_release);
    pthread_join(closer, NULL);
    return 1;
  }

  atomic_store_explicit(&release_callback, 1, memory_order_release);
  void* close_result = NULL;
  pthread_join(closer, &close_result);
  if (close_result != NULL ||
      !atomic_load_explicit(&dlclose_finished, memory_order_acquire)) {
    return 1;
  }
#else
  (void) argc;
  (void) argv;
#endif
  return 0;
}
