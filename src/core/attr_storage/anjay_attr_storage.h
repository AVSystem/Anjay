/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef ANJAY_ATTR_STORAGE_H
#define ANJAY_ATTR_STORAGE_H

#include <anjay/attr_storage.h>
#include <anjay/core.h>

#include <anjay_modules/anjay_attr_storage_utils.h>
#include <anjay_modules/anjay_utils_core.h>

#include <avsystem/commons/avs_persistence.h>

VISIBILITY_PRIVATE_HEADER_BEGIN

typedef struct as_object_entry as_object_entry_t;

typedef struct {
    avs_stream_t *persist_data;
    bool modified_since_persist;
} as_saved_state_t;

struct anjay_attr_storage_struct {
    AVS_LIST(as_object_entry_t) objects;
    bool modified_since_persist;
    as_saved_state_t saved_state;
    avs_sched_handle_t clear_nonexistent_entries_job;
    anjay_dm_t *dm;
};

static inline bool _anjay_dm_implements_any_object_default_attrs_handlers(
        const anjay_dm_installed_object_t *obj_ptr) {
    return _anjay_dm_handler_implemented(
                   obj_ptr, ANJAY_DM_HANDLER_object_read_default_attrs)
           || _anjay_dm_handler_implemented(
                      obj_ptr, ANJAY_DM_HANDLER_object_write_default_attrs);
}

static inline bool _anjay_dm_implements_any_instance_default_attrs_handlers(
        const anjay_dm_installed_object_t *obj_ptr) {
    return _anjay_dm_handler_implemented(
                   obj_ptr, ANJAY_DM_HANDLER_instance_read_default_attrs)
           || _anjay_dm_handler_implemented(
                      obj_ptr, ANJAY_DM_HANDLER_instance_write_default_attrs);
}

static inline bool _anjay_dm_implements_any_resource_attrs_handlers(
        const anjay_dm_installed_object_t *obj_ptr) {
    return _anjay_dm_handler_implemented(obj_ptr,
                                         ANJAY_DM_HANDLER_resource_read_attrs)
           || _anjay_dm_handler_implemented(
                      obj_ptr, ANJAY_DM_HANDLER_resource_write_attrs);
}

#ifdef ANJAY_WITH_LWM2M11
static inline bool _anjay_dm_implements_any_resource_instance_attrs_handlers(
        const anjay_dm_installed_object_t *obj_ptr) {
    return _anjay_dm_handler_implemented(
                   obj_ptr, ANJAY_DM_HANDLER_resource_instance_read_attrs)
           || _anjay_dm_handler_implemented(
                      obj_ptr, ANJAY_DM_HANDLER_resource_instance_write_attrs);
}
#endif // ANJAY_WITH_LWM2M11

int _anjay_attr_storage_init(anjay_attr_storage_t *as, anjay_dm_t *dm);
void _anjay_attr_storage_cleanup(anjay_attr_storage_t *as);

avs_error_t _anjay_attr_storage_transaction_begin(anjay_attr_storage_t *as);
int _anjay_attr_storage_transaction_validate(anjay_attr_storage_t *as);
void _anjay_attr_storage_transaction_commit(anjay_attr_storage_t *as);
avs_error_t _anjay_attr_storage_transaction_rollback(anjay_attr_storage_t *as);

int _anjay_attr_storage_notify(anjay_unlocked_t *anjay,
                               anjay_notify_queue_t queue);

/**
 * Attempts to restore attribute storage from specified @p restore_ctx.
 *
 * @param anjay     Anjay instance.
 * @param restore_ctx   Persistence context to use.
 * @returns AVS_OK in case of success, or an error code.
 *
 * NOTE: If restore fails, the Attribute Storage remains unchanged.
 */
avs_error_t _anjay_attr_storage_restore(anjay_unlocked_t *anjay,
                                        avs_persistence_context_t *restore_ctx);

/**
 * Dumps all set attributes using the @p persist_ctx.
 *
 * @param anjay         Anjay instance.
 * @param persist_ctx   Persistence context to use.
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t _anjay_attr_storage_persist(anjay_unlocked_t *anjay,
                                        avs_persistence_context_t *persist_ctx);

/**
 * Attempts to restore attribute storage from specified @p restore_ctx.
 *
 * Clears the current attributes before restoring. On success, replaces them
 * with the restored attributes and clears the modified-since-persist flag.
 * On failure, leaves the Attribute Storage empty.
 *
 * After commit, the caller shall schedule removal of entries absent from the
 * data model using
 * _anjay_attr_storage_schedule_clear_nonexistent_entries().
 *
 * The caller is responsible for holding the Anjay instance mutex and managing
 * the transaction: begin before restoring, validate and commit on success, or
 * roll back on failure to recover the previous attributes and modified flag.
 *
 * @param anjay         Anjay instance.
 * @param restore_ctx   Persistence context to use.
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t _anjay_attr_storage_restore(anjay_unlocked_t *anjay,
                                        avs_persistence_context_t *restore_ctx);
/**
 * Schedule removal of nonexistent entries after a successful restore
 * transaction commits.
 * On scheduling failure, return an error and keep the committed attributes.
 *
 * @param anjay         Anjay instance.
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t
_anjay_attr_storage_schedule_clear_nonexistent_entries(anjay_unlocked_t *anjay);

void _anjay_attr_storage_mark_persisted(anjay_unlocked_t *anjay);

bool _anjay_attr_storage_is_modified(anjay_unlocked_t *anjay);

extern const anjay_unlocked_dm_handlers_t _ANJAY_ATTR_STORAGE_HANDLERS;

VISIBILITY_PRIVATE_HEADER_END

#endif /* ANJAY_ATTR_STORAGE_H */
