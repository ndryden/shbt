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
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "shbt/shbt.h"

typedef bool (*register_signal_handler_t)(int, shbt_exit_action_t,
                                          void (*)(int));

static volatile sig_atomic_t old_handler_calls = 0;
static volatile sig_atomic_t replacement_handler_calls = 0;

static void old_usr1_handler(int sig_num) {
  (void) sig_num;
  old_handler_calls = 1;
}

static void replacement_usr1_handler(int sig_num) {
  (void) sig_num;
  replacement_handler_calls = 1;
}

static int install_handler(void (*handler)(int)) {
  struct sigaction action;
  action.sa_handler = handler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  return sigaction(SIGUSR1, &action, NULL);
}

static void* open_and_register(const char* lib_path) {
  void* handle = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
  if (handle == NULL) {
    fprintf(stderr, "dlopen failed: %s\n", dlerror());
    return NULL;
  }

  register_signal_handler_t register_signal_handler =
    (register_signal_handler_t) dlsym(handle, "shbt_register_signal_handler");
  if (register_signal_handler == NULL) {
    fprintf(stderr, "dlsym failed: %s\n", dlerror());
    dlclose(handle);
    return NULL;
  }

  if (!register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "failed to register SIGUSR1 handler\n");
    dlclose(handle);
    return NULL;
  }
  return handle;
}

static void* close_handle(void* handle) {
  if (dlclose(handle) != 0) {
    fprintf(stderr, "dlclose failed: %s\n", dlerror());
    return (void*) 1;
  }
  return NULL;
}

int main(int argc, char** argv) {
#ifdef SIGUSR1
  if (argc != 2) {
    fprintf(stderr, "expected path to libshbt\n");
    return 1;
  }

  if (install_handler(old_usr1_handler) < 0) {
    perror("sigaction");
    return 1;
  }
  void* handle = open_and_register(argv[1]);
  if (handle == NULL) {
    return 1;
  }
  if (dlclose(handle) != 0) {
    fprintf(stderr, "dlclose failed: %s\n", dlerror());
    return 1;
  }

  raise(SIGUSR1);
  if (old_handler_calls != 1) {
    fprintf(stderr, "SIGUSR1 handler was not restored after dlclose\n");
    return 1;
  }

  old_handler_calls = 0;
  replacement_handler_calls = 0;
  if (install_handler(old_usr1_handler) < 0) {
    perror("sigaction");
    return 1;
  }
  handle = open_and_register(argv[1]);
  if (handle == NULL) {
    return 1;
  }
  if (install_handler(replacement_usr1_handler) < 0) {
    perror("sigaction");
    return 1;
  }
  if (dlclose(handle) != 0) {
    fprintf(stderr, "dlclose failed: %s\n", dlerror());
    return 1;
  }
  raise(SIGUSR1);
  if (replacement_handler_calls != 1 || old_handler_calls != 0) {
    fprintf(stderr, "cleanup overwrote a newer SIGUSR1 handler\n");
    return 1;
  }

  old_handler_calls = 0;
  replacement_handler_calls = 0;
  if (install_handler(old_usr1_handler) < 0) {
    perror("sigaction");
    return 1;
  }
  handle = open_and_register(argv[1]);
  if (handle == NULL) {
    return 1;
  }
  pthread_t closer;
  if (pthread_create(&closer, NULL, close_handle, handle) != 0) {
    fprintf(stderr, "pthread_create failed\n");
    return 1;
  }
  void* thread_result = NULL;
  pthread_join(closer, &thread_result);
  if (thread_result != NULL) {
    return 1;
  }
  raise(SIGUSR1);
  if (old_handler_calls != 1) {
    fprintf(stderr, "cross-thread dlclose did not restore SIGUSR1 handler\n");
    return 1;
  }
#endif
  return 0;
}
