/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <avsystem/commons/avs_unit_test.h>

#include "tests/utils/utils.h"

static const anjay_configuration_t CONFIG = {
    .endpoint_name = "test"
};

typedef struct {
    anjay_t *anjay;
} security_test_env_t;

#define SCOPED_SERVER_TEST_ENV(Name)                           \
    SCOPED_PTR(security_test_env_t, security_test_env_destroy) \
    Name = security_test_env_create();

static security_test_env_t *security_test_env_create(void) {
    security_test_env_t *env = (__typeof__(env)) avs_calloc(1, sizeof(*env));
    AVS_UNIT_ASSERT_NOT_NULL(env);
    env->anjay = anjay_new(&CONFIG);
    AVS_UNIT_ASSERT_NOT_NULL(env->anjay);
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_install(env->anjay));
    return env;
}

static void security_test_env_destroy(security_test_env_t **env) {
    anjay_delete((*env)->anjay);
    avs_free(*env);
}

static const anjay_security_instance_t instance1 = {
    .ssid = 0,
    .server_uri = "coap://1.2.3.4",
    .bootstrap_server = false,
    .security_mode = ANJAY_SECURITY_NOSEC,
    .client_holdoff_s = -1,
    .bootstrap_timeout_s = -1
};

static const anjay_security_instance_t instance2 = {
    .ssid = 1,
    .server_uri = "coap://1.2.3.4",
    .bootstrap_server = false,
    .security_mode = ANJAY_SECURITY_NOSEC,
    .client_holdoff_s = -1,
    .bootstrap_timeout_s = -1
};

AVS_UNIT_TEST(security_object_api, purge_without_instances) {
    anjay_t *anjay = anjay_new(&CONFIG);
    AVS_UNIT_ASSERT_NOT_NULL(anjay);
    // Both an absent object and an installed empty object are successful
    // no-ops.
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_purge(anjay));
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_install(anjay));
    AVS_UNIT_ASSERT_SUCCESS(anjay_security_object_purge(anjay));
    anjay_delete(anjay);
}

AVS_UNIT_TEST(security_object_api, add_instances_with_duplicated_ids) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 0;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_security_object_add_instance(env->anjay, &instance2, &iid));
}

AVS_UNIT_TEST(security_object_api, add_instances_with_duplicated_ssids) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &instance1, &iid));
    iid = 2;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &instance2, &iid));
    iid = 3;
    AVS_UNIT_ASSERT_FAILED(
            anjay_security_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_security_object_add_instance(env->anjay, &instance2, &iid));
}

AVS_UNIT_TEST(security_object_api, add_instance_with_null_uri) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    static const anjay_security_instance_t instance = {
        .ssid = 0,
        .server_uri = NULL,
        .bootstrap_server = false,
        .security_mode = ANJAY_SECURITY_NOSEC,
        .client_holdoff_s = -1,
        .bootstrap_timeout_s = -1
    };
    AVS_UNIT_ASSERT_FAILED(
            anjay_security_object_add_instance(env->anjay, &instance, &iid));
}

AVS_UNIT_TEST(security_object_api, est_accepts_empty_credentials) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_security_instance_t config = instance1;
    config.server_uri = "coaps://example.com";
    config.security_mode = ANJAY_SECURITY_EST;
    anjay_iid_t iid = 7;
    // Enrollment can supply credentials after Bootstrap validation.
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(env->anjay, &config, &iid));
}

static void add_nosec_instance_and_assert_empty_credentials(
        anjay_t *anjay_locked, const anjay_security_instance_t *config) {
    anjay_iid_t iid = ANJAY_ID_INVALID;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_security_object_add_instance(anjay_locked, config, &iid));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    sec_repr_t *repr = _anjay_sec_get(*_anjay_dm_find_object_by_oid(
            _anjay_get_dm(anjay), ANJAY_DM_OID_SECURITY));
    sec_instance_t *instance = find_instance(repr, iid);
    AVS_UNIT_ASSERT_NOT_NULL(instance);
    AVS_UNIT_ASSERT_EQUAL(instance->public_cert_or_psk_identity.type,
                          SEC_KEY_AS_DATA);
    AVS_UNIT_ASSERT_NULL(instance->public_cert_or_psk_identity.value.data.data);
    AVS_UNIT_ASSERT_EQUAL(instance->private_cert_or_psk_key.type,
                          SEC_KEY_AS_DATA);
    AVS_UNIT_ASSERT_NULL(instance->private_cert_or_psk_key.value.data.data);
    AVS_UNIT_ASSERT_NULL(instance->server_public_key.data);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

AVS_UNIT_TEST(security_object_api, nosec_ignores_raw_credentials) {
    SCOPED_SERVER_TEST_ENV(env);
    const uint8_t data[] = "ignored";
    anjay_security_instance_t config = instance1;
    config.public_cert_or_psk_identity = data;
    config.public_cert_or_psk_identity_size = sizeof(data);
    config.private_cert_or_psk_key = data;
    config.private_cert_or_psk_key_size = sizeof(data);
    config.server_public_key = data;
    config.server_public_key_size = sizeof(data);
    // Supplied credentials must not reject NoSec or remain in the instance.
    add_nosec_instance_and_assert_empty_credentials(env->anjay, &config);
}

#ifdef ANJAY_WITH_SECURITY_STRUCTURED
AVS_UNIT_TEST(security_object_api, nosec_ignores_structured_credentials) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_security_instance_t config = instance1;
    config.public_cert =
            avs_crypto_certificate_chain_info_from_file("unused.crt");
    config.private_key =
            avs_crypto_private_key_info_from_file("unused.key", NULL);
    // External descriptors are ignored too. The files need not exist.
    add_nosec_instance_and_assert_empty_credentials(env->anjay, &config);
}
#endif // ANJAY_WITH_SECURITY_STRUCTURED

AVS_UNIT_TEST(security_object_api, add_instance_during_transaction) {
    SCOPED_SERVER_TEST_ENV(env);

    anjay_iid_t iid = ANJAY_ID_INVALID;
    sec_repr_t *repr;
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    repr = _anjay_sec_get(*_anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                                        ANJAY_DM_OID_SECURITY));
    AVS_UNIT_ASSERT_NULL(repr->instances);
    AVS_UNIT_ASSERT_SUCCESS(_anjay_dm_transaction_begin(anjay));
    ANJAY_MUTEX_UNLOCK(env->anjay);

    // A valid public insertion must not join Bootstrap's transaction.
    AVS_UNIT_ASSERT_FAILED(
            anjay_security_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_EQUAL(iid, ANJAY_ID_INVALID);
    AVS_UNIT_ASSERT_FAILED(anjay_security_object_purge(env->anjay));
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    AVS_UNIT_ASSERT_TRUE(_anjay_dm_transaction_in_progress(anjay));
    AVS_UNIT_ASSERT_NULL(repr->instances);
    AVS_UNIT_ASSERT_FAILED(_anjay_dm_transaction_finish(anjay, -1));
    ANJAY_MUTEX_UNLOCK(env->anjay);
}
