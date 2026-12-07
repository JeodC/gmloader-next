#pragma once
#include <stdint.h>
#include "gml_plugin_api.h"

void ops_set_image(int nvars);
bool ops_init(const gml_plugin_api_t *api);
void *ops_own(uint32_t position);
void *ops_lookup(const char *name);
