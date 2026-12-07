#pragma once
#ifdef DEBUG
#include <stdint.h>
#include "gml_plugin_api.h"

struct TraceRing {
    uint32_t n, pad;
    struct {
        uint64_t id, ret, a0, a1, a2, pad[3];
    } e[1 << 21];
};
extern "C" TraceRing rt64_trace;

void debug_error(const char *msg);
void debug_init(const gml_plugin_api_t *api, const LLVMVars *llvm, uintptr_t text, uintptr_t text_end,
                uintptr_t runner, bool x64);
void debug_crash(const void *context);
#endif
