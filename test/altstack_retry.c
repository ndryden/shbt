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
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "shbt/shbt.h"

static int fail_next_sigaltstack = 1;
static int sigaltstack_calls = 0;
static int track_failed_stack_alloc = 0;
static void* failed_stack_alloc = NULL;
static int failed_stack_frees = 0;

enum { kSignalStackSize = 64 * 1024 };

int __real_sigaltstack(const stack_t* ss, stack_t* old_ss);
void* __real_malloc(size_t size);
void __real_free(void* ptr);

void* __wrap_malloc(size_t size) {
  void* ptr = __real_malloc(size);
  if (track_failed_stack_alloc && size == kSignalStackSize &&
      failed_stack_alloc == NULL) {
    failed_stack_alloc = ptr;
  }
  return ptr;
}

void __wrap_free(void* ptr) {
  if (ptr != NULL && ptr == failed_stack_alloc) {
    ++failed_stack_frees;
  }
  __real_free(ptr);
}

int __wrap_sigaltstack(const stack_t* ss, stack_t* old_ss) {
  ++sigaltstack_calls;
  if (fail_next_sigaltstack) {
    fail_next_sigaltstack = 0;
    errno = ENOMEM;
    return -1;
  }
  return __real_sigaltstack(ss, old_ss);
}

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
}

int main(void) {
#ifdef SIGUSR1
  track_failed_stack_alloc = 1;
  if (shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "first registration should fail\n");
    return 1;
  }
  track_failed_stack_alloc = 0;
  if (failed_stack_alloc == NULL) {
    fprintf(stderr, "failed stack allocation was not observed\n");
    return 1;
  }
  if (failed_stack_frees != 1) {
    fprintf(stderr, "failed stack allocation was not freed\n");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "second registration should retry and succeed\n");
    return 1;
  }
  if (sigaltstack_calls != 2) {
    fprintf(stderr, "expected 2 sigaltstack calls, got %d\n",
            sigaltstack_calls);
    return 1;
  }
#endif
  return 0;
}
