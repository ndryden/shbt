/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>

#include "shbt/shbt.h"

typedef bool (*register_signal_handler_t)(int, shbt_exit_action_t,
                                          void (*)(int));

static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t state_cond = PTHREAD_COND_INITIALIZER;
static register_signal_handler_t register_signal_handler_func = NULL;
static int thread_registered = 0;
static int allow_thread_exit = 0;

static void* register_handler_on_thread(void* unused) {
  (void) unused;
  if (!register_signal_handler_func(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "thread registration failed\n");
    return (void*) 1;
  }

  pthread_mutex_lock(&state_mutex);
  thread_registered = 1;
  pthread_cond_signal(&state_cond);
  while (!allow_thread_exit) {
    pthread_cond_wait(&state_cond, &state_mutex);
  }
  pthread_mutex_unlock(&state_mutex);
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

  register_signal_handler_func =
    (register_signal_handler_t) dlsym(handle, "shbt_register_signal_handler");
  if (register_signal_handler_func == NULL) {
    fprintf(stderr, "dlsym failed: %s\n", dlerror());
    dlclose(handle);
    return 1;
  }

  pthread_t thread;
  if (pthread_create(&thread, NULL, register_handler_on_thread, NULL) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    dlclose(handle);
    return 1;
  }

  pthread_mutex_lock(&state_mutex);
  while (!thread_registered) {
    pthread_cond_wait(&state_cond, &state_mutex);
  }
  pthread_mutex_unlock(&state_mutex);

  if (dlclose(handle) != 0) {
    fprintf(stderr, "dlclose failed: %s\n", dlerror());
    return 1;
  }

  pthread_mutex_lock(&state_mutex);
  allow_thread_exit = 1;
  pthread_cond_signal(&state_cond);
  pthread_mutex_unlock(&state_mutex);

  void* thread_result = NULL;
  pthread_join(thread, &thread_result);
  if (thread_result != NULL) {
    return 1;
  }
#else
  (void) argc;
  (void) argv;
#endif
  return 0;
}
