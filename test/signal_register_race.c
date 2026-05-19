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
#include <pthread.h>
#include <signal.h>
#include <stdio.h>

#include "shbt/shbt.h"

enum {
  kNumThreads = 4,
  kIterations = 5000,
};

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
}

static void callback_one(int sig_num) {
  (void) sig_num;
}

static void callback_two(int sig_num) {
  (void) sig_num;
}

static void* register_signal_handler(void* thread_index_ptr) {
  int thread_index = *(int*) thread_index_ptr;
  for (int i = 0; i < kIterations; ++i) {
    void (*callback)(int) = ((i + thread_index) % 2) ? callback_one :
                                                        callback_two;
    if (!shbt_register_signal_handler(
          SIGUSR1, SHBT_EXIT_ACTION_RETURN, callback)) {
      fprintf(stderr, "failed to register SIGUSR1 handler\n");
      return (void*) 1;
    }
  }
  return NULL;
}

int main(void) {
#ifdef SIGUSR1
  pthread_t threads[kNumThreads];
  int thread_indices[kNumThreads];

  for (int i = 0; i < kNumThreads; ++i) {
    thread_indices[i] = i;
    if (pthread_create(&threads[i], NULL, register_signal_handler,
                       &thread_indices[i]) != 0) {
      fprintf(stderr, "pthread_create failed\n");
      return 1;
    }
  }

  for (int i = 0; i < kNumThreads; ++i) {
    void* thread_result = NULL;
    pthread_join(threads[i], &thread_result);
    if (thread_result != NULL) {
      return 1;
    }
  }
#endif
  return 0;
}
