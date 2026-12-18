/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef EVENT_LOG_H
#define EVENT_LOG_H

#include <anjay/anjay.h>
#include <avsystem/commons/avs_log.h>

const anjay_dm_object_def_t **event_log_object_create(anjay_t *anjay,
                                                      anjay_ssid_t ssid);

// Start periodic checks for pending logs.
int event_log_object_start(const anjay_dm_object_def_t **def);

// Stop scheduling Send jobs before deleting Anjay, then release the object.
void event_log_object_stop(const anjay_dm_object_def_t **def);
void event_log_object_release(const anjay_dm_object_def_t **def);

int event_log_append(const anjay_dm_object_def_t *const *obj_ptr,
                     avs_log_level_t level,
                     const char *message);

#endif // EVENT_LOG_H
