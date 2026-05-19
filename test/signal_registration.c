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

#define _POSIX_C_SOURCE 200112L
#define _XOPEN_SOURCE 500
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include "shbt/shbt.h"

int main(void) {
#ifdef SIGUSR1
  if (shbt_register_signal_handler(
        SIGUSR1, (shbt_exit_action_t) 123, NULL)) {
    fprintf(stderr, "invalid handler exit action should fail\n");
    return 1;
  }

  if (shbt_register_signal_exit_action(
        SIGUSR1, (shbt_exit_action_t) 123)) {
    fprintf(stderr, "invalid registered exit action should fail\n");
    return 1;
  }

  if (setenv("SHBT_SIGNAL_EXIT_ACTION", "EXIT_BAD", 1) != 0) {
    perror("setenv");
    return 1;
  }
  if (shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "invalid environment exit action should fail\n");
    return 1;
  }

  if (setenv("SHBT_SIGNAL_EXIT_ACTION", "RETURN", 1) != 0) {
    perror("setenv");
    return 1;
  }
  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_EXIT, NULL)) {
    fprintf(stderr, "valid environment exit action should succeed\n");
    return 1;
  }
  unsetenv("SHBT_SIGNAL_EXIT_ACTION");
#endif
  return 0;
}
