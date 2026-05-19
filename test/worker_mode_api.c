/* Copyright 2019 Nikoli Dryden
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 */

#define _XOPEN_SOURCE 500
#include <stdio.h>

#include "shbt/shbt.h"

int main(void) {
  if (!shbt_enable_worker_mode()) {
    fprintf(stderr, "worker mode enable failed\n");
    return 1;
  }
  if (!shbt_set_worker_timeout_ms(25)) {
    fprintf(stderr, "worker timeout update failed\n");
    return 1;
  }
  if (!shbt_disable_worker_mode()) {
    fprintf(stderr, "worker mode disable failed\n");
    return 1;
  }
  return 0;
}
