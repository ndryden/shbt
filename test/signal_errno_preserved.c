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
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

void shbt_print_backtrace(print_func_t print_func) {
  (void) print_func;
  errno = ENOMEM;
}

int main(void) {
#ifdef SIGUSR1
  int null_fd = open("/dev/null", O_WRONLY);
  if (null_fd >= 0) {
    if (dup2(null_fd, STDERR_FILENO) < 0) {
      perror("dup2");
      close(null_fd);
      return 1;
    }
    close(null_fd);
  }

  if (!shbt_register_signal_handler(SIGUSR1, SHBT_EXIT_ACTION_RETURN, NULL)) {
    fprintf(stderr, "failed to register SIGUSR1 handler\n");
    return 1;
  }

  errno = EINTR;
  shbt_sigaction_handler(SIGUSR1, NULL, NULL);
  if (errno != EINTR) {
    fprintf(stderr, "signal handler changed errno to %d\n", errno);
    return 1;
  }
#endif
  return 0;
}
