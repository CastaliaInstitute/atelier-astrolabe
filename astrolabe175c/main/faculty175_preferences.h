#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Cross-device face-selection synchronization with the Bridge register. */
esp_err_t faculty175_preferences_init(void);

/** Start the background sync worker. Requires Bridge URL/token in secrets. */
void faculty175_preferences_start(void);

/** Queue an immediate sync because the locally selected face changed. */
void faculty175_preferences_notify_local_change(void);

/** True when a Bridge endpoint and token are configured. */
bool faculty175_preferences_enabled(void);

#ifdef __cplusplus
}
#endif
