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

#define _XOPEN_SOURCE 500  // For additional signal information.
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shbt/shbt.h"
#include "shbt/shbt_internal.h"

#ifdef SHBT_HAVE_MPI
#include <mpi.h>
#endif

/** Internal information on signals. */
struct shbt_signal_info {
  /** Signal number. */
  int sig_num;
  /** Name of the signal. */
  const char* sig_name;
  /** Description of the signal. */
  const char* sig_desc;
  /** Action to take on exit. */
  atomic_int exit_action;
  /** Callback to invoke. */
  _Atomic(void (*)(int)) callback;
  /** Previous signal action restored during cleanup. */
  struct sigaction old_action;
  /** Whether old_action contains a saved signal handler. */
  bool has_old_action;
};

// Signal information and bookkeeping.
#define SHBT_SIGNAL_ENTRY(sig_num_, sig_name_, sig_desc_) \
  {.sig_num = (sig_num_), \
   .sig_name = (sig_name_), \
   .sig_desc = (sig_desc_)}
static struct shbt_signal_info sig_info[] = {
#ifdef SIGABRT
  SHBT_SIGNAL_ENTRY(SIGABRT, "ABRT", "Abort signal"),
#endif
#ifdef SIGALRM
  SHBT_SIGNAL_ENTRY(SIGALRM, "ALRM", "Timer signal"),
#endif
#ifdef SIGBUS
  SHBT_SIGNAL_ENTRY(SIGBUS, "BUS", "Bus error"),
#endif
#ifdef SIGCHLD
  SHBT_SIGNAL_ENTRY(SIGCHLD, "CHLD", "Child stopped or terminated"),
#endif
#ifdef SIGCLD
  SHBT_SIGNAL_ENTRY(SIGCLD, "CLD", "Child stopped or terminated"),
#endif
#ifdef SIGCONT
  SHBT_SIGNAL_ENTRY(SIGCONT, "CONT", "Continue if stopped"),
#endif
#ifdef SIGEMT
  SHBT_SIGNAL_ENTRY(SIGEMT, "EMT", "Emulator trap"),
#endif
#ifdef SIGFPE
  SHBT_SIGNAL_ENTRY(SIGFPE, "FPE", "Floating-point exception"),
#endif
#ifdef SIGHUP
  SHBT_SIGNAL_ENTRY(SIGHUP, "HUP", "Hangup detected"),
#endif
#ifdef SIGILL
  SHBT_SIGNAL_ENTRY(SIGILL, "ILL", "Illegal instruction"),
#endif
#ifdef SIGINFO
  SHBT_SIGNAL_ENTRY(SIGINFO, "INFO", "Power failure"),
#endif
#ifdef SIGINT
  SHBT_SIGNAL_ENTRY(SIGINT, "INT", "Interrupt"),
#endif
#ifdef SIGIO
  SHBT_SIGNAL_ENTRY(SIGIO, "IO", "I/O now possible"),
#endif
#ifdef SIGIOT
  SHBT_SIGNAL_ENTRY(SIGIOT, "IOT", "IOT trap (abort)"),
#endif
#ifdef SIGKILL
  SHBT_SIGNAL_ENTRY(SIGKILL, "KILL", "Kill"),
#endif
#ifdef SIGLOST
  SHBT_SIGNAL_ENTRY(SIGLOST, "LOST", "File lock lost"),
#endif
#ifdef SIGPIPE
  SHBT_SIGNAL_ENTRY(SIGPIPE, "PIPE", "Broken pipe"),
#endif
#ifdef SIGPOLL
  SHBT_SIGNAL_ENTRY(SIGPOLL, "POLL", "Pollable event"),
#endif
#ifdef SIGPROF
  SHBT_SIGNAL_ENTRY(SIGPROF, "PROF", "Profiling timer expired"),
#endif
#ifdef SIGPWR
  SHBT_SIGNAL_ENTRY(SIGPWR, "PWR", "Power failure"),
#endif
#ifdef SIGQUIT
  SHBT_SIGNAL_ENTRY(SIGQUIT, "QUIT", "Quit"),
#endif
#ifdef SIGSEGV
  SHBT_SIGNAL_ENTRY(SIGSEGV, "SEGV", "Invalid memory reference"),
#endif
#ifdef SIGSTKFLT
  SHBT_SIGNAL_ENTRY(SIGSTKFLT, "STKFLT", "Stack fault on coprocessor"),
#endif
#ifdef SIGSTOP
  SHBT_SIGNAL_ENTRY(SIGSTOP, "STOP", "Stop process"),
#endif
#ifdef SIGTSTP
  SHBT_SIGNAL_ENTRY(SIGTSTP, "TSTP", "Stop typed at terminal"),
#endif
#ifdef SIGSYS
  SHBT_SIGNAL_ENTRY(SIGSYS, "SYS", "Bad system call"),
#endif
#ifdef SIGTERM
  SHBT_SIGNAL_ENTRY(SIGTERM, "TERM", "Terminate"),
#endif
#ifdef SIGTRAP
  SHBT_SIGNAL_ENTRY(SIGTRAP, "TRAP", "Trace/breakpoint trap"),
#endif
#ifdef SIGTTIN
  SHBT_SIGNAL_ENTRY(SIGTTIN, "TTIN", "Terminal input for background process"),
#endif
#ifdef SIGTTOU
  SHBT_SIGNAL_ENTRY(SIGTTOU, "TTOU", "Terminal output for background process"),
#endif
#ifdef SIGURG
  SHBT_SIGNAL_ENTRY(SIGURG, "URG", "Urgent condition on socket"),
#endif
#ifdef SIGUSR1
  SHBT_SIGNAL_ENTRY(SIGUSR1, "USR1", "User-defined signal 1"),
#endif
#ifdef SIGUSR2
  SHBT_SIGNAL_ENTRY(SIGUSR2, "USR2", "User-defined signal 2"),
#endif
#ifdef SIGVTALRM
  SHBT_SIGNAL_ENTRY(SIGVTALRM, "VTALRM", "Virtual alarm clock"),
#endif
#ifdef SIGXCPU
  SHBT_SIGNAL_ENTRY(SIGXCPU, "XCPU", "CPU time limit exceeded"),
#endif
#ifdef SIGXFSZ
  SHBT_SIGNAL_ENTRY(SIGXFSZ, "XFSZ", "File size limit exceeded"),
#endif
#ifdef SIGWINCH
  SHBT_SIGNAL_ENTRY(SIGWINCH, "WINCH", "Window resize"),
#endif
  SHBT_SIGNAL_ENTRY(0, NULL, NULL)};

// Generic signal codes.
static const struct shbt_signal_code_info generic_codes[] = {
#ifdef SI_USER
  {SI_USER, "USER", "Signal sent via kill"},
#endif
#ifdef SI_KERNEL
  {SI_KERNEL, "KERNEL", "Signal sent by the kernel"},
#endif
#ifdef SI_QUEUE
  {SI_QUEUE, "QUEUE", "Signal sent via sigqueue"},
#endif
#ifdef SI_TIMER
  {SI_TIMER, "TIMER", "POSIX timer expired"},
#endif
#ifdef SI_MESGQ
  {SI_MESGQ, "MESGQ", "POSIX message queue state changed"},
#endif
#ifdef SI_ASYNCIO
  {SI_ASYNCIO, "ASYNCIO", "AIO completed"},
#endif
#ifdef SI_SIGIO
  {SI_SIGIO, "SIGIO", "Queued SIGIO"},
#endif
#ifdef SI_TKILL
  {SI_TKILL, "TKILL", "Signal sent via tkill/tgkill"},
#endif
  {0, NULL, NULL}};

// Information for signal codes for particular signals.
#ifdef SIGILL
static const struct shbt_signal_code_info sigill_codes[] = {
#ifdef ILL_ILLOPC
  {ILL_ILLOPC, "ILLOPC", "Illegal opcode"},
#endif
#ifdef ILL_ILLOPN
  {ILL_ILLOPN, "ILLOPN", "Illegal operand"},
#endif
#ifdef ILL_ILLADR
  {ILL_ILLADR, "ILLADR", "Illegal addressing mode"},
#endif
#ifdef ILL_ILLTRP
  {ILL_ILLTRP, "ILLTRP", "Illegal trap"},
#endif
#ifdef ILL_PRVOPC
  {ILL_PRVOPC, "PRVOPC", "Privileged opcode"},
#endif
#ifdef ILL_PRVREG
  {ILL_PRVREG, "PRVREG", "Privileged register"},
#endif
#ifdef ILL_COPROC
  {ILL_COPROC, "COPROC", "Coprocessor error"},
#endif
#ifdef ILL_BADSTK
  {ILL_BADSTK, "BADSTK", "Internal stack error"},
#endif
  {0, NULL, NULL}};
#endif  // SIGILL
#ifdef SIGFPE
static const struct shbt_signal_code_info sigfpe_codes[] = {
#ifdef FPE_INTDIV
  {FPE_INTDIV, "INTDIV", "Integer divide by zero"},
#endif
#ifdef FPE_INTOVF
  {FPE_INTOVF, "INTOVF", "Integer overflow"},
#endif
#ifdef FPE_FLTDIV
  {FPE_FLTDIV, "FLTDIV", "Floating-point divide by zero"},
#endif
#ifdef FPE_FLTOVF
  {FPE_FLTOVF, "FLTOVF", "Floating-point overflow"},
#endif
#ifdef FPE_FLTUND
  {FPE_FLTUND, "FLTUND", "Floating-point underflow"},
#endif
#ifdef FPE_FLTRES
  {FPE_FLTRES, "FLTRES", "Floating-point inexact result"},
#endif
#ifdef FPE_FLTINV
  {FPE_FLTINV, "FLTINV", "Floating-point invalid operation"},
#endif
#ifdef FPE_FLTSUB
  {FPE_FLTSUB, "FLTSUB", "Subscript out of range"},
#endif
  {0, NULL, NULL}};
#endif  // SIGFPE
#ifdef SIGSEGV
static const struct shbt_signal_code_info sigsegv_codes[] = {
#ifdef SEGV_MAPERR
  {SEGV_MAPERR, "MAPERR", "Address not mapped to object"},
#endif
#ifdef SEGV_ACCERR
  {SEGV_ACCERR, "ACCERR", "Invalid permissions for mapped object"},
#endif
#ifdef SEGV_BNDERR
  {SEGV_BNDERR, "BNDERR", "Failed address bound checks"},
#endif
#ifdef SEGV_PKUERR
  {SEGV_PKUERR, "PKUERR", "Access denied by memory protection keys"},
#endif
  {0, NULL, NULL}};
#endif  // SIGSEGV
#ifdef SIGBUS
static const struct shbt_signal_code_info sigbus_codes[] = {
#ifdef BUS_ADRALN
  {BUS_ADRALN, "ADRALN", "Invalid address alignment"},
#endif
#ifdef BUS_ADRERR
  {BUS_ADRERR, "ADRERR", "Nonexistent physical address"},
#endif
#ifdef BUS_OBJERR
  {BUS_OBJERR, "OBJERR", "Object-specific hardware error"},
#endif
#ifdef BUS_MCEERR_AR
  {BUS_MCEERR_AR, "MCEERR_AR",
   "Hardware memory error consumed on a machine check"},
#endif
#ifdef BUS_MCEERR_AO
  {BUS_MCEERR_AO, "MCEERR_AO",
   "Hardware memory error detected in process but not consumed"},
#endif
  {0, NULL, NULL}};
#endif  // SIGBUS
#ifdef SIGTRAP
static const struct shbt_signal_code_info sigtrap_codes[] = {
#ifdef TRAP_BRKPT
  {TRAP_BRKPT, "BRKPT", "Process breakpoint"},
#endif
#ifdef TRAP_TRACE
  {TRAP_TRACE, "TRACE", "Process trace trap"},
#endif
#ifdef TRAP_BRANCH
  {TRAP_BRANCH, "BRANCH", "Process taken branch trap"},
#endif
#ifdef TRAP_HWBKPT
  {TRAP_HWBKPT, "HWBKPT", "Hardware breakpoint/watchpoint"},
#endif
  {0, NULL, NULL}};
#endif  // SIGTRAP
#if defined(SIGIO) || defined(SIGPOLL)
static const struct shbt_signal_code_info sigpoll_codes[] = {
#ifdef POLL_IN
  {POLL_IN, "IN", "Data input available"},
#endif
#ifdef POLL_OUT
  {POLL_OUT, "OUT", "Output buffers available"},
#endif
#ifdef POLL_MSG
  {POLL_MSG, "MSG", "Input message available"},
#endif
#ifdef POLL_ERR
  {POLL_ERR, "ERR", "I/O error"},
#endif
#ifdef POLL_PRI
  {POLL_PRI, "PRI", "High priority input available"},
#endif
#ifdef POLL_HUP
  {POLL_HUP, "HUP", "Device disconnected"},
#endif
  {0, NULL, NULL}};
#endif  // defined(SIGIO) || defined(SIGPOLL)
#ifdef SIGSYS
static const struct shbt_signal_code_info sigsys_codes[] = {
#ifdef SYS_SECCOMP
  {SYS_SECCOMP, "SECCOMP", "Triggered by seccomp filter rule"},
#endif
  {0, NULL, NULL}};
#endif

#ifdef SHBT_HAVE_MPI
static int mpi_rank = -1;
#endif

static _Atomic bool shbt_is_cleaning_up = false;
static pthread_mutex_t shbt_registration_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool shbt_is_valid_exit_action(shbt_exit_action_t exit_action) {
  return exit_action == SHBT_EXIT_ACTION_EXIT ||
         exit_action == SHBT_EXIT_ACTION_RETURN ||
         exit_action == SHBT_EXIT_ACTION_RERAISE;
}

static bool shbt_worker_mode_env_enabled(void) {
  const char* env_worker_mode = getenv("SHBT_WORKER_MODE");
  return env_worker_mode != NULL && strcmp(env_worker_mode, "1") == 0;
}

static bool shbt_sync_worker_callbacks_locked(void) {
  for (size_t i = 0; sig_info[i].sig_name != NULL; ++i) {
    void (*callback)(int) =
      atomic_load_explicit(&sig_info[i].callback, memory_order_relaxed);
    if (!shbt_worker_set_callback_impl(sig_info[i].sig_num, callback)) {
      return false;
    }
  }
  return true;
}

bool shbt_enable_worker_mode(void) {
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    return false;
  }
  pthread_mutex_lock(&shbt_registration_mutex);
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  bool enabled = shbt_worker_enable_impl(shbt_sync_worker_callbacks_locked);
  pthread_mutex_unlock(&shbt_registration_mutex);
  return enabled;
}

bool shbt_disable_worker_mode(void) {
  pthread_mutex_lock(&shbt_registration_mutex);
  bool disabled = shbt_worker_disable_impl();
  pthread_mutex_unlock(&shbt_registration_mutex);
  return disabled;
}

bool shbt_set_worker_timeout_ms(unsigned int timeout_ms) {
  return shbt_worker_set_timeout_ms_impl(timeout_ms);
}

static void shbt_finish_signal_action(int sig_num,
                                      shbt_exit_action_t exit_action,
                                      int saved_errno) {
  if (exit_action == SHBT_EXIT_ACTION_EXIT) {
    _exit(EXIT_FAILURE);
  } else if (exit_action == SHBT_EXIT_ACTION_RETURN) {
    errno = saved_errno;
    return;
  } else if (exit_action == SHBT_EXIT_ACTION_RERAISE) {
    // Restore the default signal handler.
    struct sigaction sa;
    sa.sa_handler = SIG_DFL;
    sigfillset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(sig_num, &sa, NULL) < 0) {
      shbt_print_to_stderr(
        "SHBT: Error trying to restore default signal handler\n");
      _exit(EXIT_FAILURE);
    }
    raise(sig_num);  // Reraise the signal for the default handler.
  } else {
    shbt_print_to_stderr("SHBT: Unknown exit action\n");
    _exit(EXIT_FAILURE);
  }
}

struct shbt_signal_info* shbt_get_signal_info(int sig_num) {
  for (size_t i = 0; sig_info[i].sig_name != NULL; ++i) {
    if (sig_info[i].sig_num == sig_num) {
      return &sig_info[i];
    }
  }
  return NULL;
}

const struct shbt_signal_code_info* shbt_get_signal_code_info(
  const struct shbt_signal_code_info info_list[], int code_num) {
  for (size_t i = 0; info_list[i].code_name != NULL; ++i) {
    if (info_list[i].code_num == code_num) {
      return &info_list[i];
    }
  }
  return NULL;
}

void shbt_print_signal(int sig_num, siginfo_t* info) {
  char str_buf[128] = {0};  // Should be large enough for everything.
  shbt_itoa(sig_num, str_buf, sizeof(str_buf), 10, 0);
  struct shbt_signal_info* shbt_info = shbt_get_signal_info(sig_num);
  if (shbt_info == NULL) {
    // No info on what this signal is, so just do our best.
    shbt_print_to_stderr("Received unknown signal ");
    shbt_print_to_stderr(str_buf);
#ifdef SHBT_HAVE_MPI
    if (mpi_rank >= 0) {
      shbt_print_to_stderr(" on rank ");
      shbt_itoa(mpi_rank, str_buf, sizeof(str_buf), 10, 0);
      shbt_print_to_stderr(str_buf);
    }
#endif
    shbt_print_to_stderr("\n");
    return;
  }
  shbt_print_to_stderr("Received signal ");
  shbt_print_to_stderr(str_buf);
  shbt_print_to_stderr(" ");
  shbt_print_to_stderr(shbt_info->sig_name);
  shbt_print_to_stderr(" - ");
  shbt_print_to_stderr(shbt_info->sig_desc);
#ifdef SHBT_HAVE_MPI
  if (mpi_rank >= 0) {
    shbt_print_to_stderr(" on rank ");
    shbt_itoa(mpi_rank, str_buf, sizeof(str_buf), 10, 0);
    shbt_print_to_stderr(str_buf);
  }
#endif
  // Attempt to provide additional information when available.
  // Note: While SIGCHLD does provide additional info, it doesn't make much
  // sense to attempt to interpret it here, since the default action is to
  // ignore it.
  if (info != NULL) {
    // Attempt to gather generic information.
    bool was_code_generic = false;
    {
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(generic_codes, info->si_code);
      if (code_info != NULL) {
        was_code_generic = true;
        shbt_print_to_stderr("\n  ");
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else {
        // Only print a newline if we don't have a generic code here.
        shbt_print_to_stderr("\n");
      }
      // Print PID/UID info for kill/sigqueue.
      // TODO: It would make sense for tgkill to also fill this in, but there
      // is no documentation about that.
      if (
#ifdef SI_USER
        info->si_code == SI_USER ||
#endif
#ifdef SI_QUEUE
        info->si_code == SI_QUEUE
#else
        0
#endif
      ) {
        shbt_print_to_stderr(" - Source PID: ");
        shbt_itoa(info->si_pid, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
        shbt_print_to_stderr(" - UID: ");
        shbt_itoa(info->si_uid, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
    }
#ifdef SIGILL
    if (sig_num == SIGILL) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigill_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr(" - Fault occurred at address 0x");
      shbt_itoa((intptr_t) info->si_addr, str_buf, sizeof(str_buf), 16, 12);
      shbt_print_to_stderr(str_buf);
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGILL
#ifdef SIGFPE
    if (sig_num == SIGFPE) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigfpe_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr(" - Fault occurred at address 0x");
      shbt_itoa((intptr_t) info->si_addr, str_buf, sizeof(str_buf), 16, 12);
      shbt_print_to_stderr(str_buf);
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGFPE
#ifdef SIGSEGV
    if (sig_num == SIGSEGV) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigsegv_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr(" - Fault occurred at address 0x");
      shbt_itoa((intptr_t) info->si_addr, str_buf, sizeof(str_buf), 16, 12);
      shbt_print_to_stderr(str_buf);
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGSEGV
#ifdef SIGBUS
    if (sig_num == SIGBUS) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigbus_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr(" - Fault occurred at address 0x");
      shbt_itoa((intptr_t) info->si_addr, str_buf, sizeof(str_buf), 16, 12);
      shbt_print_to_stderr(str_buf);
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGBUS
#ifdef SIGTRAP
    if (sig_num == SIGTRAP) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigtrap_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr(" - Fault occurred at address 0x");
      shbt_itoa((intptr_t) info->si_addr, str_buf, sizeof(str_buf), 16, 12);
      shbt_print_to_stderr(str_buf);
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGTRAP
#if defined(SIGIO) || defined(SIGPOLL)
    if (
#ifdef SIGIO
        sig_num == SIGIO ||
#endif
#ifdef SIGPOLL
        sig_num == SIGPOLL
#else
        0
#endif
      ) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigpoll_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr("\n");
    } else
#endif  // defined(SIGIO) || defined(SIGPOLL)
#ifdef SIGSYS
    if (sig_num == SIGSYS) {
      shbt_print_to_stderr("  ");
      const struct shbt_signal_code_info* code_info =
        shbt_get_signal_code_info(sigsys_codes, info->si_code);
      if (code_info != NULL) {
        shbt_print_to_stderr(code_info->code_name);
        shbt_print_to_stderr(" - ");
        shbt_print_to_stderr(code_info->code_desc);
      } else if (!was_code_generic) {
        shbt_print_to_stderr("Unknown signal code ");
        shbt_itoa(info->si_code, str_buf, sizeof(str_buf), 10, 0);
        shbt_print_to_stderr(str_buf);
      }
      shbt_print_to_stderr("\n");
    } else
#endif  // SIGSYS
    {
      // No special info available.
      if (was_code_generic) {
        // Add newline for generic code.
        shbt_print_to_stderr("\n");
      }
    }
  }
}

void shbt_sigaction_handler(int sig_num, siginfo_t* info, void* void_ucontext) {
  int saved_errno = errno;
  struct shbt_signal_info* sig_info = shbt_get_signal_info(sig_num);
  if (sig_info == NULL) {
    // This should never happen, since this signal handler shouldn't be
    // registered if we can't get the SHBT signal info struct.
    shbt_print_to_stderr("SHBT: Could not get signal info in signal handler\n");
    _exit(EXIT_FAILURE);
  }
  shbt_exit_action_t exit_action = (shbt_exit_action_t) atomic_load_explicit(
    &sig_info->exit_action, memory_order_relaxed);
  if (shbt_worker_get_mode_impl() == SHBT_HANDLER_MODE_WORKER) {
    if (!shbt_worker_submit_signal_event(sig_num, info, void_ucontext,
                                         exit_action)) {
      shbt_print_to_stderr("SHBT: worker unavailable while handling signal\n");
    }
    shbt_finish_signal_action(sig_num, exit_action, saved_errno);
    return;
  }
  shbt_print_signal(sig_num, info);
  shbt_print_to_stderr("Backtrace:\n");
  shbt_print_backtrace(shbt_print_to_stderr);
  void (*callback)(int) =
    atomic_load_explicit(&sig_info->callback, memory_order_relaxed);
  if (callback != NULL) {
    callback(sig_num);
  }
  shbt_finish_signal_action(sig_num, exit_action, saved_errno);
}

bool shbt_register_signal_handler(int sig_num, shbt_exit_action_t exit_action,
                                  void (*callback)(int)) {
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    return false;
  }
  pthread_mutex_lock(&shbt_registration_mutex);
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  struct shbt_signal_info* sig_info = shbt_get_signal_info(sig_num);
  if (sig_info == NULL) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  if (!shbt_is_valid_exit_action(exit_action)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  shbt_exit_action_t selected_exit_action = exit_action;
  // Check for an environment variable overriding exit_action.
  char* env_exit_action = getenv("SHBT_SIGNAL_EXIT_ACTION");
  if (env_exit_action != NULL) {
    if (strcmp(env_exit_action, "EXIT") == 0) {
      selected_exit_action = SHBT_EXIT_ACTION_EXIT;
    } else if (strcmp(env_exit_action, "RETURN") == 0) {
      selected_exit_action = SHBT_EXIT_ACTION_RETURN;
    } else if (strcmp(env_exit_action, "RERAISE") == 0) {
      selected_exit_action = SHBT_EXIT_ACTION_RERAISE;
    } else {
      pthread_mutex_unlock(&shbt_registration_mutex);
      return false;
    }
  }
#ifdef SHBT_HAVE_MPI
  // Set up MPI rank.
  if (mpi_rank == -1) {
    int init_flag;
    MPI_Initialized(&init_flag);
    if (init_flag) {
      MPI_Comm_rank(MPI_COMM_WORLD, &mpi_rank);
    }
  }
#endif
  if (!shbt_altstack_install_for_current_thread_impl()) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  if (shbt_worker_get_mode_impl() != SHBT_HANDLER_MODE_WORKER &&
      shbt_worker_mode_env_enabled() &&
      !shbt_worker_enable_impl(shbt_sync_worker_callbacks_locked)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  struct sigaction sa;
  sa.sa_sigaction = &shbt_sigaction_handler;
  sigfillset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART | SA_SIGINFO | SA_ONSTACK;
  int previous_exit_action =
    atomic_load_explicit(&sig_info->exit_action, memory_order_relaxed);
  void (*previous_callback)(int) =
    atomic_load_explicit(&sig_info->callback, memory_order_relaxed);
  atomic_store_explicit(&sig_info->exit_action, (int) selected_exit_action,
                        memory_order_relaxed);
  atomic_store_explicit(&sig_info->callback, callback, memory_order_relaxed);
  if (shbt_worker_get_mode_impl() == SHBT_HANDLER_MODE_WORKER &&
      !shbt_worker_set_callback_impl(sig_num, callback)) {
    atomic_store_explicit(&sig_info->exit_action, previous_exit_action,
                          memory_order_relaxed);
    atomic_store_explicit(&sig_info->callback, previous_callback,
                          memory_order_relaxed);
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  struct sigaction old_action;
  if (sigaction(sig_num, &sa, &old_action) < 0) {
    atomic_store_explicit(&sig_info->exit_action, previous_exit_action,
                          memory_order_relaxed);
    atomic_store_explicit(&sig_info->callback, previous_callback,
                          memory_order_relaxed);
    if (shbt_worker_get_mode_impl() == SHBT_HANDLER_MODE_WORKER) {
      shbt_worker_set_callback_impl(sig_num, previous_callback);
    }
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  if (!sig_info->has_old_action) {
    sig_info->old_action = old_action;
    sig_info->has_old_action = true;
  }
  pthread_mutex_unlock(&shbt_registration_mutex);
  return true;
}

bool shbt_register_signal_handlers(const int sig_nums[], size_t num_sig,
                                   shbt_exit_action_t exit_action,
                                   void (*callback)(int)) {
  for (size_t i = 0; i < num_sig; ++i) {
    if (!shbt_register_signal_handler(sig_nums[i], exit_action, callback)) {
      return false;
    }
  }
  return true;
}

bool shbt_register_fatal_handlers() {
  const int sig_nums[] = {
#ifdef SIGABRT
    SIGABRT,
#endif
#ifdef SIGALRM
    SIGALRM,
#endif
#ifdef SIGBUS
    SIGBUS,
#endif
#ifdef SIGEMT
    SIGEMT,
#endif
#ifdef SIGFPE
    SIGFPE,
#endif
#ifdef SIGHUP
    SIGHUP,
#endif
#ifdef SIGILL
    SIGILL,
#endif
#ifdef SIGINT
    SIGINT,
#endif
#ifdef SIGIO
    SIGIO,
#endif
#ifdef SIGLOST
    SIGLOST,
#endif
#ifdef SIGPIPE
    SIGPIPE,
#endif
#ifdef SIGPROF
    SIGPROF,
#endif
#ifdef SIGPWR
    SIGPWR,
#endif
#ifdef SIGQUIT
    SIGQUIT,
#endif
#ifdef SIGSEGV
    SIGSEGV,
#endif
#ifdef SIGSTKFLT
    SIGSTKFLT,
#endif
#ifdef SIGSYS
    SIGSYS,
#endif
#ifdef SIGTERM
    SIGTERM,
#endif
#ifdef SIGTRAP
    SIGTRAP,
#endif
#ifdef SIGUSR1
    SIGUSR1,
#endif
#ifdef SIGUSR2
    SIGUSR2,
#endif
#ifdef SIGVTALRM
    SIGVTALRM,
#endif
#ifdef SIGXCPU
    SIGXCPU,
#endif
#ifdef SIGXFSZ
    SIGXFSZ,
#endif
    0};
  return shbt_register_signal_handlers(
    sig_nums, (sizeof(sig_nums) / sizeof(int)) - 1,  // Ignore last 0.
    SHBT_EXIT_ACTION_EXIT, NULL);
}

bool shbt_register_signal_exit_action(int sig_num,
                                      shbt_exit_action_t exit_action) {
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    return false;
  }
  pthread_mutex_lock(&shbt_registration_mutex);
  if (atomic_load_explicit(&shbt_is_cleaning_up, memory_order_acquire)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  struct shbt_signal_info* sig_info = shbt_get_signal_info(sig_num);
  if (sig_info == NULL) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  if (!shbt_is_valid_exit_action(exit_action)) {
    pthread_mutex_unlock(&shbt_registration_mutex);
    return false;
  }
  atomic_store_explicit(&sig_info->exit_action, (int) exit_action,
                        memory_order_relaxed);
  pthread_mutex_unlock(&shbt_registration_mutex);
  return true;
}

void __attribute__((destructor)) shbt_cleanup() {
  pthread_mutex_lock(&shbt_registration_mutex);
  atomic_store_explicit(&shbt_is_cleaning_up, true, memory_order_release);
  for (size_t i = 0; sig_info[i].sig_name != NULL; ++i) {
    if (sig_info[i].has_old_action) {
      struct sigaction current_action;
      if (sigaction(sig_info[i].sig_num, NULL, &current_action) == 0 &&
          (current_action.sa_flags & SA_SIGINFO) &&
          current_action.sa_sigaction == &shbt_sigaction_handler) {
        sigaction(sig_info[i].sig_num, &sig_info[i].old_action, NULL);
      }
      sig_info[i].has_old_action = false;
    }
  }
  shbt_altstack_cleanup_for_current_thread_impl();
  shbt_altstack_prepare_for_unload_impl();
  pthread_mutex_unlock(&shbt_registration_mutex);
  shbt_worker_cleanup_impl();
}
