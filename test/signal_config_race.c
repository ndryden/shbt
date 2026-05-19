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
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

enum { kIterations = 10000 };

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
}

static void callback_one(int sig_num) {
  (void) sig_num;
}

static void callback_two(int sig_num) {
  (void) sig_num;
}

static void* update_exit_action(void* unused) {
  (void) unused;
  for (int i = 0; i < kIterations; ++i) {
    shbt_register_signal_handler(
      SIGUSR1, SHBT_EXIT_ACTION_RETURN,
      (i % 2) ? callback_one : callback_two);
  }
  return NULL;
}

static void* read_exit_action(void* unused) {
  (void) unused;
  for (int i = 0; i < kIterations; ++i) {
    shbt_sigaction_handler(SIGUSR1, NULL, NULL);
  }
  return NULL;
}

int main(void) {
#ifdef SIGUSR1
  int null_fd = open("/dev/null", O_WRONLY);
  if (null_fd >= 0) {
    dup2(null_fd, STDERR_FILENO);
    close(null_fd);
  }

  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "failed to register SIGUSR1 handler\n");
    return 1;
  }

  pthread_t writer;
  pthread_t reader;
  if (pthread_create(&writer, NULL, update_exit_action, NULL) != 0 ||
      pthread_create(&reader, NULL, read_exit_action, NULL) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    return 1;
  }
  pthread_join(writer, NULL);
  pthread_join(reader, NULL);
#endif
  return 0;
}
