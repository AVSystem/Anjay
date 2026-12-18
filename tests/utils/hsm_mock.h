/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef ANJAY_TEST_HSM_MOCK_H
#define ANJAY_TEST_HSM_MOCK_H

#include <avsystem/commons/avs_crypto_pki.h>
#include <avsystem/commons/avs_unit_mock_helpers.h>

// Include only in source files whose HSM calls need to be mocked.
extern AVS_UNIT_MOCK_DECLARE(avs_crypto_pki_engine_key_store);
#define avs_crypto_pki_engine_key_store(...) \
    AVS_UNIT_MOCK_WRAPPER(avs_crypto_pki_engine_key_store)(__VA_ARGS__)

extern AVS_UNIT_MOCK_DECLARE(avs_crypto_pki_engine_key_gen);
#define avs_crypto_pki_engine_key_gen(...) \
    AVS_UNIT_MOCK_WRAPPER(avs_crypto_pki_engine_key_gen)(__VA_ARGS__)

extern AVS_UNIT_MOCK_DECLARE(avs_crypto_pki_engine_certificate_store);
#define avs_crypto_pki_engine_certificate_store(...) \
    AVS_UNIT_MOCK_WRAPPER(avs_crypto_pki_engine_certificate_store)(__VA_ARGS__)

#endif // ANJAY_TEST_HSM_MOCK_H
