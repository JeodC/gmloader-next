#pragma once
#include <stdint.h>
#include "gml_plugin_api.h"

bool rt64_init(const gml_plugin_api_t *api);
void *rt64_own(uint32_t position);
void *rt64_lookup(const char *name);
