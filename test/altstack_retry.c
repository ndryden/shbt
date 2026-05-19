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
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#include "shbt/shbt.h"

static int fail_next_sigaltstack = 1;
static int sigaltstack_calls = 0;
static int track_failed_stack_mapping = 0;
static void* failed_stack_mapping = NULL;
static int failed_stack_unmaps = 0;

enum { kSignalStackSize = 64 * 1024 };

int __real_sigaltstack(const stack_t* ss, stack_t* old_ss);
void* __real_mmap(void* addr, size_t length, int prot, int flags, int fd,
                  off_t offset);
int __real_munmap(void* addr, size_t length);

void* __wrap_mmap(void* addr, size_t length, int prot, int flags, int fd,
                  off_t offset) {
  void* ptr = __real_mmap(addr, length, prot, flags, fd, offset);
  if (track_failed_stack_mapping && length == kSignalStackSize &&
      failed_stack_mapping == NULL && ptr != MAP_FAILED) {
    failed_stack_mapping = ptr;
  }
  return ptr;
}

int __wrap_munmap(void* addr, size_t length) {
  if (addr != NULL && addr == failed_stack_mapping &&
      length == kSignalStackSize) {
    ++failed_stack_unmaps;
  }
  return __real_munmap(addr, length);
}

int __wrap_sigaltstack(const stack_t* ss, stack_t* old_ss) {
  if (ss != NULL && (ss->ss_flags & SS_DISABLE) == 0) {
    ++sigaltstack_calls;
  }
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

static void* register_on_thread(void* unused) {
  (void) unused;
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "thread registration should install altstack and succeed\n");
    return (void*) 1;
  }
  return NULL;
}

int main(void) {
#ifdef SIGUSR1
  track_failed_stack_mapping = 1;
  if (shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "first registration should fail\n");
    return 1;
  }
  track_failed_stack_mapping = 0;
  if (failed_stack_mapping == NULL) {
    fprintf(stderr, "failed stack mapping was not observed\n");
    return 1;
  }
  if (failed_stack_unmaps != 1) {
    fprintf(stderr, "failed stack mapping was not unmapped\n");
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
  pthread_t thread;
  if (pthread_create(&thread, NULL, register_on_thread, NULL) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    return 1;
  }
  void* thread_result = NULL;
  pthread_join(thread, &thread_result);
  if (thread_result != NULL) {
    return 1;
  }
  if (sigaltstack_calls != 3) {
    fprintf(stderr, "expected per-thread sigaltstack install, got %d calls\n",
            sigaltstack_calls);
    return 1;
  }
#endif
  return 0;
}
