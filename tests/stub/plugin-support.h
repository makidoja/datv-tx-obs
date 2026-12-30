#pragma once
#include <util/base.h>
#define PLUGIN_NAME "datv-tx-obs"
#define PLUGIN_VERSION "0.1.0"
#ifdef __cplusplus
extern "C" {
#endif
void obs_log(int log_level, const char *format, ...);
#ifdef __cplusplus
}
#endif
