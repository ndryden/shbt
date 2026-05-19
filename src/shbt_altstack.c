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
#include <stdbool.h>
#include <sys/mman.h>

#include "shbt/shbt_internal.h"

#define SHBT_SIGNAL_STACK_SIZE (64 * 1024)
#define SHBT_ALTSTACK_STATE_SIZE sizeof(struct shbt_altstack_state)
#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

struct shbt_altstack_state {
  void* stack;
  bool installed;
};

static pthread_key_t shbt_altstack_key;
static pthread_once_t shbt_altstack_key_once = PTHREAD_ONCE_INIT;
static int shbt_altstack_key_result = 0;
static bool shbt_altstack_key_created = false;
static bool shbt_altstack_key_deleted = false;

static void shbt_altstack_free_state(void* value) {
  struct shbt_altstack_state* state = value;
  if (state == NULL) {
    return;
  }
  if (state->stack != NULL) {
    if (state->installed) {
      stack_t ss;
      ss.ss_sp = NULL;
      ss.ss_size = 0;
      ss.ss_flags = SS_DISABLE;
      sigaltstack(&ss, NULL);
    }
    munmap(state->stack, SHBT_SIGNAL_STACK_SIZE);
  }
  munmap(state, SHBT_ALTSTACK_STATE_SIZE);
}

static void shbt_altstack_make_key(void) {
  shbt_altstack_key_result =
    pthread_key_create(&shbt_altstack_key, shbt_altstack_free_state);
  shbt_altstack_key_created = shbt_altstack_key_result == 0;
}

static struct shbt_altstack_state* shbt_altstack_get_state(void) {
  if (pthread_once(&shbt_altstack_key_once, shbt_altstack_make_key) != 0 ||
      shbt_altstack_key_result != 0 || shbt_altstack_key_deleted) {
    return NULL;
  }
  struct shbt_altstack_state* state = pthread_getspecific(shbt_altstack_key);
  if (state != NULL) {
    return state;
  }
  state = mmap(NULL, SHBT_ALTSTACK_STATE_SIZE, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (state == MAP_FAILED) {
    return NULL;
  }
  if (pthread_setspecific(shbt_altstack_key, state) != 0) {
    munmap(state, SHBT_ALTSTACK_STATE_SIZE);
    return NULL;
  }
  return state;
}

bool shbt_altstack_install_for_current_thread_impl(void) {
  struct shbt_altstack_state* state = shbt_altstack_get_state();
  if (state == NULL) {
    return false;
  }
  if (state->stack != NULL) {
    return true;
  }

  state->stack = mmap(NULL, SHBT_SIGNAL_STACK_SIZE, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (state->stack == MAP_FAILED) {
    state->stack = NULL;
    return false;
  }

  stack_t ss;
  ss.ss_sp = state->stack;
  ss.ss_size = SHBT_SIGNAL_STACK_SIZE;
  ss.ss_flags = 0;
  if (sigaltstack(&ss, NULL) < 0) {
    munmap(state->stack, SHBT_SIGNAL_STACK_SIZE);
    state->stack = NULL;
    return false;
  }

  state->installed = true;
  return true;
}

void shbt_altstack_cleanup_for_current_thread_impl(void) {
  if (pthread_once(&shbt_altstack_key_once, shbt_altstack_make_key) != 0 ||
      shbt_altstack_key_result != 0 || shbt_altstack_key_deleted) {
    return;
  }
  struct shbt_altstack_state* state = pthread_getspecific(shbt_altstack_key);
  if (state == NULL) {
    return;
  }
  pthread_setspecific(shbt_altstack_key, NULL);
  shbt_altstack_free_state(state);
}

void shbt_altstack_prepare_for_unload_impl(void) {
  if (pthread_once(&shbt_altstack_key_once, shbt_altstack_make_key) != 0 ||
      shbt_altstack_key_result != 0 || !shbt_altstack_key_created ||
      shbt_altstack_key_deleted) {
    return;
  }
  pthread_key_delete(shbt_altstack_key);
  shbt_altstack_key_deleted = true;
}
