/* host stand-in for the runner harness (test_runner_chip.c): the fake
   clock the test moves */
#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);
