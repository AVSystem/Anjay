/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef ANJAY_TEST_HSM_H
#define ANJAY_TEST_HSM_H

#include <anjay/core.h>
#include <avsystem/commons/avs_crypto_pki.h>

typedef struct {
    char address[64];
    uint8_t data[64];
    size_t size;
} hsm_test_record_t;

typedef struct {
    hsm_test_record_t records[32];
    size_t record_count;
    unsigned writes;
    // Fail this write after clearing its target. Zero disables the failure.
    unsigned fail_write;
    unsigned mappings;
    // Return mapping_error on this call, or on every call if zero.
    unsigned fail_mapping;
    avs_error_t mapping_error;
    uint32_t slot_limit;
    bool fail_generation;
    // The mapper reuses this buffer. Descriptors must own their address copies.
    char address[64];
} hsm_test_storage_t;

// Install crypto mocks for one zero-initialized storage, with four slots.
void hsm_test_storage_setup(hsm_test_storage_t *storage);
void hsm_test_storage_cleanup(void);

// Format a stable address without invoking the mapper or changing its counters.
void hsm_test_address(char *out, size_t size, const anjay_hsm_query_t *query);

avs_error_t hsm_test_mapper(const char **out_address,
                            const anjay_hsm_query_t *query,
                            void *arg);

// Check the actual contents stored under the address for this logical query.
void hsm_test_assert_stored(hsm_test_storage_t *storage,
                            const anjay_hsm_query_t *query,
                            const void *data,
                            size_t size);

#endif // ANJAY_TEST_HSM_H
