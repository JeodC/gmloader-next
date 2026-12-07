#pragma once
#include <stdint.h>
#include "locket_image.h"

struct CallRing {
    uint32_t n, pad;
    struct {
        uint64_t target, ret;
    } e[1 << 12];
};
extern CallRing rt64_calls;

void report_target(const void *addr, const char *name);
void report_calls();
void report_init(uintptr_t text, uintptr_t text_end, const unsigned char *base, const locket_name *names,
                 uint32_t n_names, uintptr_t runner);
