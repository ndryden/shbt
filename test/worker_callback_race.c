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
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
#endif
  return 0;
}
