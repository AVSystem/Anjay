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
} server_test_env_t;

#define SCOPED_SERVER_TEST_ENV(Name)                       \
    SCOPED_PTR(server_test_env_t, server_test_env_destroy) \
    Name = server_test_env_create();

static server_test_env_t *server_test_env_create(void) {
    server_test_env_t *env = (__typeof__(env)) avs_calloc(1, sizeof(*env));
    AVS_UNIT_ASSERT_NOT_NULL(env);
    env->anjay = anjay_new(&CONFIG);
    AVS_UNIT_ASSERT_NOT_NULL(env->anjay);
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_object_install(env->anjay));
    return env;
}

static void server_test_env_destroy(server_test_env_t **env) {
    anjay_delete((*env)->anjay);
    avs_free(*env);
}

static const anjay_server_instance_t instance1 = {
    .ssid = 1,
    .lifetime = 42,
    .default_min_period = -1,
    .default_max_period = -1,
    .disable_timeout = -1,
    .binding = "U",
    .notification_storing = false
};

static const anjay_server_instance_t instance2 = {
    .ssid = 2,
    .lifetime = 424,
    .default_min_period = -1,
    .default_max_period = -1,
    .disable_timeout = -1,
    .binding = "U",
    .notification_storing = false
};

AVS_UNIT_TEST(server_object_api, purge_without_instances) {
    anjay_t *anjay = anjay_new(&CONFIG);
    AVS_UNIT_ASSERT_NOT_NULL(anjay);
    // Both an absent object and an installed empty object are successful
    // no-ops.
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_object_purge(anjay));
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_object_install(anjay));
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_object_purge(anjay));
    anjay_delete(anjay);
}

AVS_UNIT_TEST(server_object_api, add_instances_with_duplicated_ids) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_add_instance(env->anjay, &instance2, &iid));
}

AVS_UNIT_TEST(server_object_api, add_instances_with_duplicated_ssids) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    iid = 2;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance2, &iid));
    iid = 3;
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_add_instance(env->anjay, &instance2, &iid));
}

AVS_UNIT_TEST(server_object_api, set_lifetime) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_set_lifetime(env->anjay, iid, 1234));
}

AVS_UNIT_TEST(server_object_api, writes_during_transaction) {
    SCOPED_SERVER_TEST_ENV(env);

    server_repr_t *repr;
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    repr = _anjay_serv_get(*_anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                                         ANJAY_DM_OID_SERVER));
    AVS_UNIT_ASSERT_SUCCESS(_anjay_dm_transaction_begin(anjay));
    ANJAY_MUTEX_UNLOCK(env->anjay);

    // Public writes cannot join the outer transaction opened by Bootstrap.
    anjay_iid_t second_iid = 2;
    AVS_UNIT_ASSERT_FAILED(anjay_server_object_add_instance(
            env->anjay, &instance2, &second_iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_set_lifetime(env->anjay, iid, 1234));
    AVS_UNIT_ASSERT_FAILED(anjay_server_object_purge(env->anjay));
    ANJAY_MUTEX_LOCK(anjay, env->anjay);
    AVS_UNIT_ASSERT_TRUE(_anjay_dm_transaction_in_progress(anjay));
    AVS_UNIT_ASSERT_NULL(find_instance(repr, second_iid));
    AVS_UNIT_ASSERT_EQUAL(find_instance(repr, iid)->lifetime,
                          instance1.lifetime);
    AVS_UNIT_ASSERT_FAILED(_anjay_dm_transaction_finish(anjay, -1));
    ANJAY_MUTEX_UNLOCK(env->anjay);
}

AVS_UNIT_TEST(server_object_api, set_lifetime_zero) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_set_lifetime(env->anjay, iid, 0));
}

AVS_UNIT_TEST(server_object_api, set_lifetime_no_instances) {
    SCOPED_SERVER_TEST_ENV(env);
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_object_set_lifetime(env->anjay, 1, 1234));
}

static const anjay_server_instance_t instance_lifetime_zero = {
    .ssid = 1,
    .lifetime = 0,
    .default_min_period = -1,
    .default_max_period = -1,
    .disable_timeout = -1,
    .binding = "U",
    .notification_storing = false
};

AVS_UNIT_TEST(server_object_api, add_instances_with_inifinite_lifetime) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_object_add_instance(
            env->anjay, &instance_lifetime_zero, &iid));
}

AVS_UNIT_TEST(server_object_api, get_ssids_two_instances) {
    SCOPED_SERVER_TEST_ENV(env);
    anjay_iid_t iid = 1;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance1, &iid));
    iid = 2;
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_server_object_add_instance(env->anjay, &instance2, &iid));

    AVS_LIST(const anjay_ssid_t) ssids = anjay_server_get_ssids(env->anjay);

    anjay_ssid_t expected_ssids_arr[2] = { 1, 2 };
    size_t i = 0;
    const anjay_ssid_t *ssid_ptr;
    AVS_LIST_FOREACH(ssid_ptr, ssids) {
        AVS_UNIT_ASSERT_EQUAL(*ssid_ptr, expected_ssids_arr[i]);
        ++i;
    }
}

AVS_UNIT_TEST(server_object_api, get_ssids_no_instances) {
    SCOPED_SERVER_TEST_ENV(env);
    AVS_LIST(const anjay_ssid_t) ssids = anjay_server_get_ssids(env->anjay);
    AVS_UNIT_ASSERT_NULL(ssids);
}
