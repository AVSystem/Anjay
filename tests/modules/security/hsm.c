/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <avsystem/commons/avs_unit_test.h>

#include "tests/utils/hsm.h"
#include "tests/utils/utils.h"

#define HSM_KEY_KIND ANJAY_HSM_QUERY_KIND_SECURITY_KEY
#define HSM_CERT_KIND ANJAY_HSM_QUERY_KIND_SECURITY_CLIENT_CERT

static const char HSMCERT[] = "cert";
static const char HSM_OLD_KEY[] = "old key";
static const char HSM_NEW_KEY[] = "new key";

typedef struct {
    anjay_t *anjay;
    anjay_dm_installed_object_t obj;
    sec_repr_t *repr;
    hsm_test_storage_t storage;
} hsm_test_env_t;

static hsm_test_env_t *hsm_test_env_create(void) {
    hsm_test_env_t *env = (hsm_test_env_t *) avs_calloc(1, sizeof(*env));
    AVS_UNIT_ASSERT_NOT_NULL(env);
    hsm_test_storage_setup(&env->storage);
    const anjay_configuration_t config = {
        .endpoint_name = "hsm-test",
        .hsm_query_mapper = hsm_test_mapper,
        .hsm_query_mapper_arg = &env->storage
    };
    env->anjay = anjay_new(&config);
    AVS_UNIT_ASSERT_NOT_NULL(env->anjay);
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_install(env->anjay));
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    env->obj = *_anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                             ANJAY_DM_OID_SECURITY);
    ANJAY_MUTEX_UNLOCK(env->anjay);
    env->repr = _anjay_sec_get(env->obj);
    return env;
}

static void hsm_test_env_destroy(hsm_test_env_t **env) {
    anjay_delete((*env)->anjay);
    hsm_test_storage_cleanup();
    avs_free(*env);
}

static sec_instance_t *hsm_test_instance(hsm_test_env_t *env, anjay_iid_t iid) {
    AVS_LIST(sec_instance_t) it;
    AVS_LIST_FOREACH(it, env->repr->instances) {
        if (it->iid == iid) {
            return it;
        }
    }
    AVS_UNIT_ASSERT_TRUE(false);
    return NULL;
}

static void hsm_test_set_data(sec_key_or_data_t *value, const char *data) {
    _anjay_sec_key_or_data_cleanup(value);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_raw_buffer_from_data(
            &value->value.data, data, strlen(data) + 1));
}

static void hsm_test_configure_instance(sec_instance_t *instance) {
    instance->server_uri = avs_strdup("coaps://example.com");
    AVS_UNIT_ASSERT_NOT_NULL(instance->server_uri);
    instance->security_mode = ANJAY_SECURITY_CERTIFICATE;
    instance->ssid = (anjay_ssid_t) (instance->iid + 1);
    instance->present_resources[SEC_RES_SHORT_SERVER_ID] = true;
    hsm_test_set_data(&instance->public_cert_or_psk_identity, HSMCERT);
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_OLD_KEY);
}

static sec_instance_t *hsm_test_create_instance(hsm_test_env_t *env,
                                                anjay_iid_t iid) {
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    AVS_UNIT_ASSERT_SUCCESS(
            env->repr->def->handlers.instance_create(anjay, env->obj, iid));
    ANJAY_MUTEX_UNLOCK(env->anjay);
    sec_instance_t *instance = hsm_test_instance(env, iid);
    hsm_test_configure_instance(instance);
    return instance;
}

static int hsm_test_validate(hsm_test_env_t *env) {
    int result;
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    result = _anjay_sec_object_validate_and_process_keys(anjay, env->repr);
    ANJAY_MUTEX_UNLOCK(env->anjay);
    return result;
}

static void hsm_test_remove_instance(hsm_test_env_t *env, anjay_iid_t iid) {
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    AVS_UNIT_ASSERT_SUCCESS(
            env->repr->def->handlers.instance_remove(anjay, env->obj, iid));
    ANJAY_MUTEX_UNLOCK(env->anjay);
}

static void hsm_test_assert_query(const sec_key_or_data_t *value,
                                  anjay_hsm_query_kind_t kind,
                                  uint16_t slot,
                                  anjay_hsm_query_partition_t partition) {
    AVS_UNIT_ASSERT_EQUAL(value->type, SEC_KEY_AS_HSM_QUERY);
    AVS_UNIT_ASSERT_EQUAL(value->value.hsm_query.kind, kind);
    AVS_UNIT_ASSERT_EQUAL(value->value.hsm_query.args.security.slot, slot);
    AVS_UNIT_ASSERT_EQUAL(value->value.hsm_query.partition, partition);
}

static void hsm_test_assert_record(hsm_test_env_t *env,
                                   const sec_key_or_data_t *value,
                                   const char *data) {
    AVS_UNIT_ASSERT_EQUAL(value->type, SEC_KEY_AS_HSM_QUERY);
    hsm_test_assert_stored(&env->storage, &value->value.hsm_query, data,
                           strlen(data) + 1);
}

static void hsm_test_assert_data(const sec_key_or_data_t *value,
                                 const char *data) {
    AVS_UNIT_ASSERT_EQUAL(value->type, SEC_KEY_AS_DATA);
    AVS_UNIT_ASSERT_EQUAL(value->value.data.size, strlen(data) + 1);
    AVS_UNIT_ASSERT_EQUAL_BYTES_SIZED(value->value.data.data, data,
                                      value->value.data.size);
}

static const sec_key_or_data_t *hsm_test_saved_key(const hsm_test_env_t *env) {
    AVS_UNIT_ASSERT_NOT_NULL(env->repr->saved_instances);
    return &env->repr->saved_instances->private_cert_or_psk_key;
}

static void hsm_test_assert_active_key(hsm_test_env_t *env,
                                       anjay_iid_t iid,
                                       uint16_t slot,
                                       anjay_hsm_query_partition_t partition,
                                       const char *data) {
    const sec_key_or_data_t *key =
            &hsm_test_instance(env, iid)->private_cert_or_psk_key;
    hsm_test_assert_query(key, HSM_KEY_KIND, slot, partition);
    hsm_test_assert_record(env, key, data);
}

AVS_UNIT_TEST(security_hsm, first_credentials_use_slot_zero_partition_a) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&instance->public_cert_or_psk_identity, HSM_CERT_KIND,
                          0, ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 2);
}

AVS_UNIT_TEST(security_hsm, separate_instances_use_separate_slots) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *first = hsm_test_create_instance(env, 7);
    sec_instance_t *second = hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&first->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_query(&second->private_cert_or_psk_key, HSM_KEY_KIND, 1,
                          ANJAY_HSM_QUERY_PARTITION_A);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 4);
}

AVS_UNIT_TEST(security_hsm, update_protects_saved_and_untouched_credentials) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *first = hsm_test_create_instance(env, 7);
    sec_instance_t *second = hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&first->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&first->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
    hsm_test_assert_query(&second->private_cert_or_psk_key, HSM_KEY_KIND, 1,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, &second->private_cert_or_psk_key, HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 5);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                               HSM_NEW_KEY);
    hsm_test_assert_active_key(env, 42, 1, ANJAY_HSM_QUERY_PARTITION_A,
                               HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, repeated_updates_use_same_partition) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, "first update");
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_set_data(&instance->private_cert_or_psk_key, "second update");
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           "second update");
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                               "second update");
}

AVS_UNIT_TEST(security_hsm, update_skips_slot_of_untouched_instance) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *first = hsm_test_create_instance(env, 7);
    sec_instance_t *second = hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&second->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&second->private_cert_or_psk_key, HSM_KEY_KIND, 1,
                          ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_assert_record(env, &first->private_cert_or_psk_key, HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, next_transaction_uses_opposite_partition) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                               HSM_NEW_KEY);
    instance = hsm_test_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, "third key");
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_A,
                               "third key");
}

AVS_UNIT_TEST(security_hsm,
              new_instance_reuses_deleted_slot_in_other_partition) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_remove_instance(env, 7);
    sec_instance_t *replacement = hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_query(&replacement->private_cert_or_psk_key, HSM_KEY_KIND,
                          0, ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    AVS_UNIT_ASSERT_EQUAL(AVS_LIST_SIZE(env->repr->instances), 1);
    hsm_test_assert_active_key(env, 42, 0, ANJAY_HSM_QUERY_PARTITION_B,
                               HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, mixed_instance_updates_and_removal) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_create_instance(env, 7);
    hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_A,
                               HSM_OLD_KEY);
    hsm_test_assert_active_key(env, 42, 1, ANJAY_HSM_QUERY_PARTITION_A,
                               HSM_OLD_KEY);

    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&hsm_test_instance(env, 7)->private_cert_or_psk_key,
                      HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                               HSM_NEW_KEY);
    hsm_test_assert_active_key(env, 42, 1, ANJAY_HSM_QUERY_PARTITION_A,
                               HSM_OLD_KEY);

    // Cancel a batch of changes, then commit a replacement that takes slot 0
    // while instance 42 still holds slot 1.
    for (int commit = 0; commit < 2; ++commit) {
        AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
        hsm_test_remove_instance(env, 7);
        sec_instance_t *replacement = hsm_test_create_instance(env, 69);
        hsm_test_set_data(&replacement->private_cert_or_psk_key, "key for 69");
        if (commit) {
            AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
        }
        hsm_test_set_data(&hsm_test_instance(env, 42)->private_cert_or_psk_key,
                          "updated key for 42");
        AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));

        hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_NEW_KEY);
        const sec_instance_t *saved_42 =
                AVS_LIST_NEXT(env->repr->saved_instances);
        AVS_UNIT_ASSERT_NOT_NULL(saved_42);
        AVS_UNIT_ASSERT_EQUAL(saved_42->iid, 42);
        hsm_test_assert_record(env, &saved_42->private_cert_or_psk_key,
                               HSM_OLD_KEY);

        if (commit) {
            AVS_UNIT_ASSERT_SUCCESS(
                    _anjay_sec_transaction_commit_impl(env->repr));
            hsm_test_assert_active_key(env, 69, 0, ANJAY_HSM_QUERY_PARTITION_A,
                                       "key for 69");
            hsm_test_assert_active_key(env, 42, 1, ANJAY_HSM_QUERY_PARTITION_B,
                                       "updated key for 42");
        } else {
            // In one validation pass, IID 42 takes the first free key slot.
            hsm_test_assert_active_key(env, 42, 0, ANJAY_HSM_QUERY_PARTITION_A,
                                       "updated key for 42");
            hsm_test_assert_active_key(env, 69, 1, ANJAY_HSM_QUERY_PARTITION_B,
                                       "key for 69");
            AVS_UNIT_ASSERT_SUCCESS(
                    _anjay_sec_transaction_rollback_impl(env->repr));
            hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                                       HSM_NEW_KEY);
            hsm_test_assert_active_key(env, 42, 1, ANJAY_HSM_QUERY_PARTITION_A,
                                       HSM_OLD_KEY);
        }
        AVS_UNIT_ASSERT_EQUAL(AVS_LIST_SIZE(env->repr->instances), 2);
    }
}

AVS_UNIT_TEST(security_hsm, reset_preserves_saved_partition) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    // Cancel the first reset, then repeat it and keep the new credentials.
    for (int commit = 0; commit < 2; ++commit) {
        AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
        ANJAY_MUTEX_LOCK(anjay, env->anjay);
        AVS_UNIT_ASSERT_SUCCESS(
                env->repr->def->handlers.instance_reset(anjay, env->obj, 7));
        ANJAY_MUTEX_UNLOCK(env->anjay);
        sec_instance_t *instance = hsm_test_instance(env, 7);
        hsm_test_configure_instance(instance);
        hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
        AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
        hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND,
                              0, ANJAY_HSM_QUERY_PARTITION_B);
        hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
        if (commit) {
            AVS_UNIT_ASSERT_SUCCESS(
                    _anjay_sec_transaction_commit_impl(env->repr));
            hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_B,
                                       HSM_NEW_KEY);
        } else {
            AVS_UNIT_ASSERT_SUCCESS(
                    _anjay_sec_transaction_rollback_impl(env->repr));
            hsm_test_assert_active_key(env, 7, 0, ANJAY_HSM_QUERY_PARTITION_A,
                                       HSM_OLD_KEY);
        }
    }
}

AVS_UNIT_TEST(security_hsm, rollback_restores_old_reference_and_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    sec_key_or_data_t discarded = instance->private_cert_or_psk_key;
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    instance = hsm_test_instance(env, 7);
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           HSM_OLD_KEY);
    hsm_test_assert_record(env, &discarded, HSM_NEW_KEY);
}

AVS_UNIT_TEST(security_hsm, commit_keeps_new_reference_and_old_hsm_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    sec_key_or_data_t old = instance->private_cert_or_psk_key;
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    AVS_UNIT_ASSERT_NULL(env->repr->saved_instances);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           HSM_NEW_KEY);
    hsm_test_assert_record(env, &old, HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, failed_write_keeps_raw_data_and_saved_record) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    env->storage.fail_write = env->storage.writes + 1;
    AVS_UNIT_ASSERT_FAILED(hsm_test_validate(env));
    hsm_test_assert_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    hsm_test_assert_record(env,
                           &hsm_test_instance(env, 7)->private_cert_or_psk_key,
                           HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, failed_rewrite_does_not_erase_saved_partition) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_set_data(&instance->private_cert_or_psk_key, "failed replacement");
    env->storage.fail_write = env->storage.writes + 1;
    AVS_UNIT_ASSERT_FAILED(hsm_test_validate(env));
    hsm_test_assert_data(&instance->private_cert_or_psk_key,
                         "failed replacement");
    hsm_test_assert_record(env, hsm_test_saved_key(env), HSM_OLD_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    hsm_test_assert_record(env,
                           &hsm_test_instance(env, 7)->private_cert_or_psk_key,
                           HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, rollback_after_only_first_credential_was_written) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->public_cert_or_psk_identity, "new cert");
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    env->storage.fail_write = env->storage.writes + 2;
    AVS_UNIT_ASSERT_FAILED(hsm_test_validate(env));
    hsm_test_assert_query(&instance->public_cert_or_psk_identity, HSM_CERT_KIND,
                          0, ANJAY_HSM_QUERY_PARTITION_B);
    hsm_test_assert_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    instance = hsm_test_instance(env, 7);
    hsm_test_assert_record(env, &instance->public_cert_or_psk_identity,
                           HSMCERT);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           HSM_OLD_KEY);
}

AVS_UNIT_TEST(security_hsm, full_slot_pool_does_not_overwrite_existing_record) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    env->storage.slot_limit = 1;
    sec_instance_t *first = hsm_test_create_instance(env, 7);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    sec_instance_t *second = hsm_test_create_instance(env, 42);
    AVS_UNIT_ASSERT_FAILED(hsm_test_validate(env));
    hsm_test_assert_data(&second->public_cert_or_psk_identity, HSMCERT);
    hsm_test_assert_record(env, &first->private_cert_or_psk_key, HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 2);
}

AVS_UNIT_TEST(security_hsm, mapper_error_keeps_raw_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    env->storage.mapping_error = avs_errno(AVS_EIO);
    AVS_UNIT_ASSERT_FAILED(hsm_test_validate(env));
    hsm_test_assert_data(&instance->public_cert_or_psk_identity, HSMCERT);
    hsm_test_assert_data(&instance->private_cert_or_psk_key, HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 0);
}

AVS_UNIT_TEST(security_hsm, no_offload_keeps_raw_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    env->storage.mapping_error = ANJAY_ERR_HSM_NO_OFFLOAD;
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_data(&instance->public_cert_or_psk_identity, HSMCERT);
    hsm_test_assert_data(&instance->private_cert_or_psk_key, HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 0);
}

AVS_UNIT_TEST(security_hsm, raw_buffer_rollback_restores_old_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    env->storage.mapping_error = ANJAY_ERR_HSM_NO_OFFLOAD;
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    hsm_test_assert_data(hsm_test_saved_key(env), HSM_OLD_KEY);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    hsm_test_assert_data(&hsm_test_instance(env, 7)->private_cert_or_psk_key,
                         HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 0);
}

AVS_UNIT_TEST(security_hsm, raw_buffer_commit_keeps_new_data) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    sec_instance_t *instance = hsm_test_create_instance(env, 7);
    env->storage.mapping_error = ANJAY_ERR_HSM_NO_OFFLOAD;
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_set_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_SUCCESS(hsm_test_validate(env));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_commit_impl(env->repr));
    hsm_test_assert_data(&instance->private_cert_or_psk_key, HSM_NEW_KEY);
    AVS_UNIT_ASSERT_NULL(env->repr->saved_instances);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 0);
}

AVS_UNIT_TEST(security_hsm,
              public_add_offloads_credentials_without_transaction) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    const anjay_security_instance_t config = {
        .ssid = 1,
        .server_uri = "coaps://example.com",
        .security_mode = ANJAY_SECURITY_CERTIFICATE,
        .public_cert_or_psk_identity = (const uint8_t *) HSMCERT,
        .public_cert_or_psk_identity_size = sizeof(HSMCERT),
        .private_cert_or_psk_key = (const uint8_t *) HSM_OLD_KEY,
        .private_cert_or_psk_key_size = sizeof(HSM_OLD_KEY)
    };
    anjay_iid_t iid = 42;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &config, &iid));
    AVS_UNIT_ASSERT_FALSE(env->repr->in_transaction);
    const sec_instance_t *instance = hsm_test_instance(env, iid);
    hsm_test_assert_query(&instance->public_cert_or_psk_identity, HSM_CERT_KIND,
                          0, ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, &instance->public_cert_or_psk_identity,
                           HSMCERT);
    hsm_test_assert_query(&instance->private_cert_or_psk_key, HSM_KEY_KIND, 0,
                          ANJAY_HSM_QUERY_PARTITION_A);
    hsm_test_assert_record(env, &instance->private_cert_or_psk_key,
                           HSM_OLD_KEY);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 2);
}

#ifdef ANJAY_WITH_SECURITY_STRUCTURED
static void hsm_test_external_credentials(avs_crypto_data_source_t source) {
    SCOPED_PTR(hsm_test_env_t, hsm_test_env_destroy)
    env = hsm_test_env_create();
    anjay_security_instance_t config = {
        .ssid = 1,
        .server_uri = "coaps://example.com",
        .security_mode = ANJAY_SECURITY_CERTIFICATE
    };
    switch (source) {
    case AVS_CRYPTO_DATA_SOURCE_ENGINE:
        config.public_cert =
                avs_crypto_certificate_chain_info_from_engine("external cert");
        config.private_key =
                avs_crypto_private_key_info_from_engine("external key");
        break;
    case AVS_CRYPTO_DATA_SOURCE_FILE:
        config.public_cert =
                avs_crypto_certificate_chain_info_from_file("external.crt");
        config.private_key =
                avs_crypto_private_key_info_from_file("external.key", NULL);
        break;
    case AVS_CRYPTO_DATA_SOURCE_BUFFER:
        config.public_cert =
                avs_crypto_certificate_chain_info_from_buffer(HSMCERT,
                                                              sizeof(HSMCERT));
        config.private_key = avs_crypto_private_key_info_from_buffer(
                HSM_OLD_KEY, sizeof(HSM_OLD_KEY), NULL);
        break;
    default:
        AVS_UNIT_ASSERT_TRUE(false);
        return;
    }
    anjay_iid_t iid = 7;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &config, &iid));
    sec_key_or_data_t *key =
            &hsm_test_instance(env, iid)->private_cert_or_psk_key;
    AVS_UNIT_ASSERT_EQUAL(key->type, SEC_KEY_AS_KEY_EXTERNAL);
    AVS_UNIT_ASSERT_EQUAL(key->value.key.info.source, source);
    void *heap = key->value.key.heap_buf;
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_begin_impl(env->repr));
    hsm_test_remove_instance(env, iid);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_sec_transaction_rollback_impl(env->repr));
    key = &hsm_test_instance(env, iid)->private_cert_or_psk_key;
    AVS_UNIT_ASSERT_TRUE(key->value.key.heap_buf == heap);
    AVS_UNIT_ASSERT_EQUAL(key->value.key.info.source, source);
    switch (source) {
    case AVS_CRYPTO_DATA_SOURCE_ENGINE:
        AVS_UNIT_ASSERT_EQUAL_STRING(key->value.key.info.info.engine.query,
                                     "external key");
        break;
    case AVS_CRYPTO_DATA_SOURCE_FILE:
        AVS_UNIT_ASSERT_EQUAL_STRING(key->value.key.info.info.file.filename,
                                     "external.key");
        break;
    case AVS_CRYPTO_DATA_SOURCE_BUFFER:
        AVS_UNIT_ASSERT_EQUAL_BYTES_SIZED(
                key->value.key.info.info.buffer.buffer, HSM_OLD_KEY,
                sizeof(HSM_OLD_KEY));
        break;
    default:
        AVS_UNIT_ASSERT_TRUE(false);
    }
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_purge(env->anjay));
    AVS_UNIT_ASSERT_EQUAL(env->storage.mappings, 0);
    AVS_UNIT_ASSERT_EQUAL(env->storage.writes, 0);
}

AVS_UNIT_TEST(security_hsm, external_engine_survives_delete_and_rollback) {
    hsm_test_external_credentials(AVS_CRYPTO_DATA_SOURCE_ENGINE);
}

AVS_UNIT_TEST(security_hsm, external_file_survives_delete_and_rollback) {
    hsm_test_external_credentials(AVS_CRYPTO_DATA_SOURCE_FILE);
}

AVS_UNIT_TEST(security_hsm, external_buffer_survives_delete_and_rollback) {
    hsm_test_external_credentials(AVS_CRYPTO_DATA_SOURCE_BUFFER);
}
#endif

#undef HSM_KEY_KIND
#undef HSM_CERT_KIND
