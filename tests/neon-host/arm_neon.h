// arm_neon.h on a PC: SIMDe's portable NEON (github.com/simd-everywhere/simde, MIT; SIMDE= in the Makefile), so
// fbdev.c's NEON scale runs in test_fbdev without an ARM CPU or qemu (make flip-test-host)
#pragma once
#define SIMDE_ENABLE_NATIVE_ALIASES
#include <simde/arm/neon.h>
