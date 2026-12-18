/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef MOD_ACCESS_CONTROL_H
#define MOD_ACCESS_CONTROL_H

#include <assert.h>

#include <avsystem/commons/avs_stream_membuf.h>

#include <anjay/access_control.h>

#include <anjay_modules/anjay_dm_utils.h>
#include <anjay_modules/anjay_notify.h>
#include <anjay_modules/anjay_utils_core.h>

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
#    include <anjay_modules/anjay_utils_core.h>
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE

#include <avsystem/commons/avs_persistence.h>

VISIBILITY_PRIVATE_HEADER_BEGIN

#define ac_log(...) _anjay_log(access_control, __VA_ARGS__)

typedef struct {
    anjay_access_mask_t mask;
    anjay_ssid_t ssid;
} acl_entry_t;

typedef struct {
    anjay_oid_t oid;
    int32_t iid; // negative means "not set yet"; must be set before commit
} acl_target_t;

typedef struct {
    anjay_iid_t iid;
    acl_target_t target;
    anjay_ssid_t owner;
    bool has_acl;
    AVS_LIST(acl_entry_t) acl;
} access_control_instance_t;

typedef struct {
    AVS_LIST(access_control_instance_t) instances;
    // This approach differs from Security and Server Objects.  There is one
    // flag, but two states. this flag in "state" is used for transactions and
    // persistence, in "saved_state" it's used only for transactions.
    bool modified_since_persist;
} access_control_state_t;

typedef struct {
    anjay_dm_installed_object_t obj_def_ptr;
    const anjay_unlocked_dm_object_def_t *obj_def;
    access_control_state_t current;
    access_control_state_t saved_state;
    bool in_transaction;
    access_control_instance_t *last_accessed_instance;
    bool needs_validation;
    bool sync_in_progress;
} access_control_t;

static inline void _anjay_access_control_mark_modified(access_control_t *repr) {
    repr->current.modified_since_persist = true;
}

static inline void
_anjay_access_control_clear_modified(access_control_t *repr) {
    repr->current.modified_since_persist = false;
}

typedef const anjay_dm_installed_object_t obj_ptr_t;

access_control_t *
_anjay_access_control_from_obj_ptr(const anjay_dm_installed_object_t obj_ptr);

access_control_t *_anjay_access_control_get(anjay_unlocked_t *anjay);

void _anjay_access_control_clear_state(access_control_state_t *state);

int _anjay_access_control_clone_state(access_control_state_t *dest,
                                      const access_control_state_t *src);

int _anjay_access_control_validate_ssid(anjay_unlocked_t *anjay,
                                        anjay_ssid_t ssid);

int _anjay_access_control_add_instance(
        access_control_t *access_control,
        AVS_LIST(access_control_instance_t) instance,
        anjay_notify_queue_t *out_dm_changes);

AVS_LIST(access_control_instance_t)
_anjay_access_control_create_missing_ac_instance(const acl_target_t *target);

static inline bool _anjay_access_control_target_oid_valid(int32_t oid) {
    return oid >= 1 && oid != ANJAY_DM_OID_ACCESS_CONTROL && oid < UINT16_MAX;
}

static inline bool _anjay_access_control_target_iid_valid(int32_t iid) {
    // checks whether iid is within valid range for anjay_iid_t; otherwise
    // (canonically, iid == -1), it would mean that it is not present
    return iid == (anjay_iid_t) iid;
}

/**
 * Tries to restore Access Control Object Instances from given @p restore_ctx.
 *
 * @param anjay        ANJAY object with the Access Control module installed
 * @param restore_ctx  Persistence context to use.
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t
_anjay_access_control_restore(anjay_unlocked_t *anjay,
                              avs_persistence_context_t *restore_ctx);

avs_error_t
_anjay_access_control_persist(anjay_unlocked_t *anjay,
                              avs_persistence_context_t *persist_ctx);

/**
 * Tries to restore Access Control Object Instances from given @p restore_ctx.
 *
 * @param anjay        ANJAY object with the Access Control module installed
 * @param restore_ctx  Persistence context to use.
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t
_anjay_access_control_restore(anjay_unlocked_t *anjay,
                              avs_persistence_context_t *restore_ctx);

void _anjay_access_control_mark_persisted(anjay_unlocked_t *anjay);

bool _anjay_access_control_is_modified(anjay_unlocked_t *anjay);

VISIBILITY_PRIVATE_HEADER_END

#endif /* MOD_ACCESS_CONTROL_H */
