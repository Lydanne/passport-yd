#pragma once

#include <assert.h>
#include "demo_test_stubs.h"

typedef unsigned portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) do { assert(!*(mux)); *(mux) = 1; } while (0)
#define portEXIT_CRITICAL(mux) do { assert(*(mux) == 1); *(mux) = 0; } while (0)
