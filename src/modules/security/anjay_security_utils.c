/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <anjay_init.h>

#ifdef ANJAY_WITH_MODULE_SECURITY

#    include <stdint.h>
#    include <string.h>

#    include <anjay_modules/anjay_dm_utils.h>
#    include <anjay_modules/anjay_utils_core.h>

#    include "anjay_security_utils.h"

VISIBILITY_SOURCE_BEGIN

int _anjay_sec_validate_security_mode(int32_t security_mode) {
    switch (security_mode) {
    case ANJAY_SECURITY_NOSEC:
#    ifndef ANJAY_WITH_UNSECURE_CONNECTIONS
        security_log(ERROR, _("nosec connection not supported"));
        return ANJAY_ERR_NOT_IMPLEMENTED;
#    endif // ANJAY_WITH_UNSECURE_CONNECTIONS
    case ANJAY_SECURITY_PSK:
    case ANJAY_SECURITY_CERTIFICATE:
    case ANJAY_SECURITY_EST:
        return 0;
    case ANJAY_SECURITY_RPK:
        security_log(ERROR, _("Raw Public Key mode not supported"));
        return ANJAY_ERR_NOT_IMPLEMENTED;
    default:
        security_log(ERROR, _("Invalid Security Mode"));
        return ANJAY_ERR_BAD_REQUEST;
    }
}

int _anjay_sec_fetch_security_mode(anjay_unlocked_input_ctx_t *ctx,
                                   anjay_security_mode_t *out) {
    int32_t value;
    int retval = _anjay_get_i32_unlocked(ctx, &value);
    if (!retval) {
        retval = _anjay_sec_validate_security_mode(value);
    }
    if (!retval) {
        *out = (anjay_security_mode_t) value;
    }
    return retval;
}

static int _anjay_sec_validate_short_server_id(int32_t ssid) {
    return ssid > 0 && ssid <= UINT16_MAX ? 0 : -1;
}

int _anjay_sec_fetch_short_server_id(anjay_unlocked_input_ctx_t *ctx,
                                     anjay_ssid_t *out) {
    int32_t value;
    int retval = _anjay_get_i32_unlocked(ctx, &value);
    if (!retval) {
        retval = _anjay_sec_validate_short_server_id(value);
    }
    if (!retval) {
        *out = (anjay_ssid_t) value;
    }
    return retval;
}

#    ifdef ANJAY_WITH_SECURITY_STRUCTURED
int _anjay_sec_init_certificate_chain_resource(
        sec_key_or_data_t *out_resource,
        const avs_crypto_certificate_chain_info_t *in_value) {
    avs_crypto_certificate_chain_info_t *array = NULL;
    size_t array_element_count;
    if (avs_is_err(avs_crypto_certificate_chain_info_copy_as_array(
                &array, &array_element_count, *in_value))) {
        return -1;
    }
    assert(array || !array_element_count);
    assert(!out_resource->prev_ref);
    assert(!out_resource->next_ref);
    out_resource->type = SEC_KEY_AS_KEY_EXTERNAL;
    out_resource->value.key.info =
            avs_crypto_certificate_chain_info_from_array(array,
                                                         array_element_count)
                    .desc;
    out_resource->value.key.heap_buf = array;
    return 0;
}

int _anjay_sec_init_private_key_resource(
        sec_key_or_data_t *out_resource,
        const avs_crypto_private_key_info_t *in_value) {
    avs_crypto_private_key_info_t *private_key = NULL;
    if (avs_is_err(avs_crypto_private_key_info_copy(&private_key, *in_value))) {
        return -1;
    }
    assert(private_key);
    assert(!out_resource->prev_ref);
    assert(!out_resource->next_ref);
    out_resource->type = SEC_KEY_AS_KEY_EXTERNAL;
    out_resource->value.key.info = private_key->desc;
    out_resource->value.key.heap_buf = private_key;
    return 0;
}

int _anjay_sec_init_psk_identity_resource(
        sec_key_or_data_t *out_resource,
        const avs_crypto_psk_identity_info_t *in_value) {
    avs_crypto_psk_identity_info_t *psk_identity = NULL;
    if (avs_is_err(
                avs_crypto_psk_identity_info_copy(&psk_identity, *in_value))) {
        return -1;
    }
    assert(psk_identity);
    assert(!out_resource->prev_ref);
    assert(!out_resource->next_ref);
    out_resource->type = SEC_KEY_AS_KEY_EXTERNAL;
    out_resource->value.key.info = psk_identity->desc;
    out_resource->value.key.heap_buf = psk_identity;
    return 0;
}

int _anjay_sec_init_psk_key_resource(
        sec_key_or_data_t *out_resource,
        const avs_crypto_psk_key_info_t *in_value) {
    avs_crypto_psk_key_info_t *psk_key = NULL;
    if (avs_is_err(avs_crypto_psk_key_info_copy(&psk_key, *in_value))) {
        return -1;
    }
    assert(psk_key);
    assert(!out_resource->prev_ref);
    assert(!out_resource->next_ref);
    out_resource->type = SEC_KEY_AS_KEY_EXTERNAL;
    out_resource->value.key.info = psk_key->desc;
    out_resource->value.key.heap_buf = psk_key;
    return 0;
}
#    endif // ANJAY_WITH_SECURITY_STRUCTURED

void _anjay_sec_key_or_data_cleanup(sec_key_or_data_t *value) {
    if (!value->prev_ref && !value->next_ref) {
        switch (value->type) {
        case SEC_KEY_AS_DATA:
#    if defined(AVS_COMMONS_WITH_AVS_CRYPTO)
            avs_crypto_clear_buffer(value->value.data.data,
                                    value->value.data.capacity);
#    else
            memset(value->value.data.data, 0, value->value.data.capacity);
#    endif // defined(AVS_COMMONS_WITH_AVS_CRYPTO)

            _anjay_raw_buffer_clear(&value->value.data);
            break;
#    ifdef ANJAY_WITH_SECURITY_STRUCTURED
        case SEC_KEY_AS_KEY_EXTERNAL:
            if ((value->value.key.info.type == AVS_CRYPTO_SECURITY_INFO_PSK_KEY
                 || value->value.key.info.type
                            == AVS_CRYPTO_SECURITY_INFO_PRIVATE_KEY)
                    && value->value.key.info.source
                                   == AVS_CRYPTO_DATA_SOURCE_BUFFER) {
                void *buffer = (void *) (intptr_t)
                                       value->value.key.info.info.buffer.buffer;
                size_t buffer_size =
                        value->value.key.info.info.buffer.buffer_size;
#        if defined(AVS_COMMONS_WITH_AVS_CRYPTO)
                avs_crypto_clear_buffer(buffer, buffer_size);
#        else
                memset(buffer, 0, buffer_size);
#        endif // defined(AVS_COMMONS_WITH_AVS_CRYPTO)
            }
            avs_free(value->value.key.heap_buf);
            break;
#    endif // ANJAY_WITH_SECURITY_STRUCTURED
        default:
            AVS_UNREACHABLE("invalid value of sec_key_or_data_type_t");
        }
    } else {
        if (value->prev_ref) {
            value->prev_ref->next_ref = value->next_ref;
        }
        if (value->next_ref) {
            value->next_ref->prev_ref = value->prev_ref;
        }
    }
    memset(value, 0, sizeof(*value));
    assert(value->type == SEC_KEY_AS_DATA);
}

void _anjay_sec_destroy_instance_fields(sec_instance_t *instance) {
    if (!instance) {
        return;
    }
    avs_free((char *) (intptr_t) instance->server_uri);
    _anjay_sec_key_or_data_cleanup(&instance->public_cert_or_psk_identity);
    _anjay_sec_key_or_data_cleanup(&instance->private_cert_or_psk_key);
    _anjay_raw_buffer_clear(&instance->server_public_key);
#    ifdef ANJAY_WITH_LWM2M11
    AVS_LIST_CLEAR(&instance->enabled_ciphersuites);
    avs_free(instance->server_name_indication);
#    endif // ANJAY_WITH_LWM2M11
}

void _anjay_sec_destroy_instances(AVS_LIST(sec_instance_t) *instances_ptr) {
    AVS_LIST_CLEAR(instances_ptr) {
        _anjay_sec_destroy_instance_fields(*instances_ptr);
    }
}

static void sec_key_or_data_create_ref(sec_key_or_data_t *dest,
                                       sec_key_or_data_t *src) {
    *dest = *src;
    dest->prev_ref = src;
    dest->next_ref = src->next_ref;
    if (src->next_ref) {
        src->next_ref->prev_ref = dest;
    }
    src->next_ref = dest;
}

static int _anjay_sec_clone_instance(sec_instance_t *dest,
                                     sec_instance_t *src) {
    *dest = *src;

    // Clear owning fields before any allocation can fail. Cleanup must not
    // free source data that this copy does not yet own or share.
    dest->public_cert_or_psk_identity = (sec_key_or_data_t) { 0 };
    dest->private_cert_or_psk_key = (sec_key_or_data_t) { 0 };
    dest->server_public_key = ANJAY_RAW_BUFFER_EMPTY;
#    ifdef ANJAY_WITH_LWM2M11
    dest->server_name_indication = NULL;
    dest->enabled_ciphersuites = NULL;
#    endif // ANJAY_WITH_LWM2M11

    assert(src->server_uri);
    dest->server_uri = avs_strdup(src->server_uri);
    if (!dest->server_uri) {
        security_log(ERROR, _("Cannot clone Server Uri resource"));
        return -1;
    }

    sec_key_or_data_create_ref(&dest->public_cert_or_psk_identity,
                               &src->public_cert_or_psk_identity);
    sec_key_or_data_create_ref(&dest->private_cert_or_psk_key,
                               &src->private_cert_or_psk_key);

    if (_anjay_raw_buffer_clone(&dest->server_public_key,
                                &src->server_public_key)) {
        security_log(ERROR, _("Cannot clone Server Public Key resource"));
        return -1;
    }

#    ifdef ANJAY_WITH_LWM2M11
    if (src->server_name_indication
            && !(dest->server_name_indication =
                         avs_strdup(src->server_name_indication))) {
        security_log(ERROR, _("Cannot clone SNI resource"));
        return -1;
    }
    if (src->enabled_ciphersuites
            && !(dest->enabled_ciphersuites =
                         AVS_LIST_SIMPLE_CLONE(src->enabled_ciphersuites))) {
        security_log(ERROR, _("Cannot clone DTLS/TLS Ciphersuite resource"));
        return -1;
    }
#    endif // ANJAY_WITH_LWM2M11

    return 0;
}

AVS_LIST(sec_instance_t) _anjay_sec_clone_instances(const sec_repr_t *repr) {
    AVS_LIST(sec_instance_t) retval = NULL;
    AVS_LIST(sec_instance_t) current;
    AVS_LIST(sec_instance_t) *last;
    last = &retval;

    AVS_LIST_FOREACH(current, repr->instances) {
        if (!AVS_LIST_INSERT_NEW(sec_instance_t, last)
                || _anjay_sec_clone_instance(*last, current)) {
            security_log(ERROR, _("Cannot clone Security Object Instances"));
            _anjay_sec_destroy_instances(&retval);
            return NULL;
        }
        AVS_LIST_ADVANCE_PTR(&last);
    }
    return retval;
}

#endif // ANJAY_WITH_MODULE_SECURITY
