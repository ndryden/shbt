/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <stdio.h>

#include "shbt/shbt.h"

int main(void) {
  for (int i = 0; i < 50; ++i) {
    if (!shbt_enable_worker_mode()) {
      fprintf(stderr, "enable failed at iteration %d\n", i);
      return 1;
    }
    if (!shbt_disable_worker_mode()) {
      fprintf(stderr, "disable failed at iteration %d\n", i);
      return 1;
    }
  }
  return 0;
}
