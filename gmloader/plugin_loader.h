#pragma once
#include "gml_plugin_api.h"

void load_plugins(struct zip *apk);
const gml_video_backend_t *get_video_backend();
