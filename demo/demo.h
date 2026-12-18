/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef DEMO_H
#define DEMO_H

#include <stdatomic.h>

#include <anjay/access_control.h>
#include <anjay/anjay.h>
#include <anjay/anjay_config.h>

#include <avsystem/commons/avs_list.h>
#include <avsystem/commons/avs_stream_file.h>
#include <avsystem/commons/avs_time.h>

#ifdef ANJAY_WITH_MODULE_FW_UPDATE
#    include "firmware_update.h"
#endif // ANJAY_WITH_MODULE_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#    include "advanced_firmware_update.h"
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_SW_MGMT
#    include "software_mgmt.h"
#endif // ANJAY_WITH_MODULE_SW_MGMT
#include "objects.h"

typedef int anjay_demo_object_get_instances_t(const anjay_dm_object_def_t **,
                                              AVS_LIST(anjay_iid_t) *);
typedef void anjay_demo_object_deleter_t(const anjay_dm_object_def_t **);
typedef void anjay_demo_object_notify_t(anjay_t *,
                                        const anjay_dm_object_def_t **);

typedef struct {
    const anjay_dm_object_def_t **obj_ptr;
    anjay_demo_object_get_instances_t *get_instances_func;
    anjay_demo_object_notify_t *time_dependent_notify_func;
    anjay_demo_object_deleter_t *release_func;
} anjay_demo_object_t;

typedef void anjay_update_handler_t(anjay_t *anjay);

struct anjay_demo_struct {
    anjay_t *anjay;

    AVS_LIST(anjay_demo_allocated_buffer_t) allocated_buffers;
    server_connection_args_t *connection_args;
#ifdef AVS_COMMONS_STREAM_WITH_FILE
#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
    const char *legacy_attr_storage_file;
#    endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
           // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#    ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    const char *persistence_dir;
#        ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
    const char *legacy_dm_persistence_file;
#        endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
#    endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE
#endif         // AVS_COMMONS_STREAM_WITH_FILE

    avs_sched_handle_t notify_time_dependent_job;
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    fw_update_logic_t fw_update;
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    advanced_fw_update_logic_t
            advanced_fw_update_logic_table[FW_UPDATE_IID_IMAGE_SLOTS];
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
    sw_mgmt_common_logic_t sw_mgmt_common;
    sw_mgmt_logic_t sw_mgmt_table[SW_MGMT_PACKAGE_COUNT];
#endif // ANJAY_WITH_MODULE_SW_MGMT

#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
    const anjay_dm_object_def_t **security_obj_ptr;
    const anjay_dm_object_def_t **server_obj_ptr;
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS

    AVS_LIST(anjay_demo_object_t) objects;

    AVS_LIST(anjay_update_handler_t *) installed_objects_update_handlers;

    // for testing purposes only: causes a Registration Update to be scheduled
    // immediately before calling anjay_delete
    bool schedule_update_on_exit;

    bool event_loop_with_error_handling;
};

const anjay_dm_object_def_t **demo_find_object(anjay_demo_t *demo,
                                               anjay_oid_t oid);

void demo_reload_servers(anjay_demo_t *demo);
void demo_advance_time(avs_time_duration_t duration);

#endif
