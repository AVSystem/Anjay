/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <anjay_init.h>

#include <assert.h>
#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include <avsystem/commons/avs_errno.h>
#include <avsystem/commons/avs_memory.h>
#include <avsystem/commons/avs_stream_net.h>
#include <avsystem/commons/avs_stream_v_table.h>

#include <avsystem/coap/coap.h>

#include <anjay/core.h>
#include <anjay/stats.h>

#include <anjay_modules/anjay_dm_utils.h>
#include <anjay_modules/anjay_time_defs.h>

#include <anjay_config_log.h>

#include "anjay_core.h"
#include "coap/anjay_content_format.h"
#include "coap/anjay_msg_details.h"

#include "anjay_bootstrap_core.h"
#include "anjay_dm_core.h"
#include "anjay_downloader.h"
#include "anjay_io_core.h"
#include "anjay_servers_utils.h"
#include "anjay_utils_private.h"
#ifdef ANJAY_WITH_LWM2M_GATEWAY
#    include <string.h>
#endif // ANJAY_WITH_LWM2M_GATEWAY

#include "dm/anjay_dm_write_attrs.h"

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
#    include "anjay_persistence_frame.h"
#    include "attr_storage/anjay_attr_storage.h"
#    include "modules/access_control/anjay_mod_access_control.h"
#    include "modules/security/anjay_mod_security.h"
#    include "modules/server/anjay_mod_server.h"
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE

VISIBILITY_SOURCE_BEGIN

#ifndef ANJAY_VERSION
#    define ANJAY_VERSION "4.0.0"
#endif // ANJAY_VERSION

#ifdef ANJAY_WITH_LWM2M11
static anjay_lwm2m_version_config_t ALL_VERSIONS = {
    .minimum_version = ANJAY_LWM2M_VERSION_1_0,
    .maximum_version =
#    ifdef ANJAY_WITH_LWM2M12
            ANJAY_LWM2M_VERSION_1_2
#    else  // ANJAY_WITH_LWM2M12
            ANJAY_LWM2M_VERSION_1_1
#    endif // ANJAY_WITH_LWM2M12
};
#endif // ANJAY_WITH_LWM2M11

static int init_anjay(anjay_unlocked_t *anjay,
                      const anjay_configuration_t *config) {
#ifdef ANJAY_WITH_THREAD_SAFETY
    if (!(anjay->coap_sched = avs_sched_new("Anjay CoAP", NULL))) {
        _anjay_log_oom();
        return -1;
    }
#endif // ANJAY_WITH_THREAD_SAFETY

#ifdef ANJAY_WITH_LWM2M11
    if (config->lwm2m_version_config) {
        if (config->lwm2m_version_config->maximum_version
                < config->lwm2m_version_config->minimum_version) {
            anjay_log(ERROR,
                      _("lwm2m_version_config->maximum_version must not be "
                        "less than lwm2m_version_config->minimum_version"));
            return -1;
        } else if (config->lwm2m_version_config->minimum_version
                           < ALL_VERSIONS.minimum_version
                   || config->lwm2m_version_config->maximum_version
                              > ALL_VERSIONS.maximum_version) {
            anjay_log(ERROR, _("invalid values in lwm2m_version_config"));
            return -1;
        }
        anjay->lwm2m_version_config = *config->lwm2m_version_config;
    } else {
        anjay->lwm2m_version_config = ALL_VERSIONS;
    }

    anjay->initial_trust_store.use_system_wide = config->use_system_trust_store;
    anjay->rebuild_client_cert_chain = config->rebuild_client_cert_chain;

    avs_error_t err;
    if (avs_is_err((err = avs_crypto_certificate_chain_info_copy_as_list(
                            &anjay->initial_trust_store.certs,
                            config->trust_store_certs)))
            || avs_is_err(
                       (err = avs_crypto_cert_revocation_list_info_copy_as_list(
                                &anjay->initial_trust_store.crls,
                                config->trust_store_crls)))) {
        anjay_log(ERROR, _("Could not copy trust store: ") "%s",
                  AVS_COAP_STRERROR(err));
        return -1;
    }
#endif // ANJAY_WITH_LWM2M11

#ifdef ANJAY_WITH_BOOTSTRAP
    bool legacy_server_initiated_bootstrap =
            !config->disable_legacy_server_initiated_bootstrap;
#    ifdef ANJAY_WITH_LWM2M11
    legacy_server_initiated_bootstrap =
            (legacy_server_initiated_bootstrap
             && anjay->lwm2m_version_config.minimum_version
                        == ANJAY_LWM2M_VERSION_1_0);
#    endif // ANJAY_WITH_LWM2M11
    _anjay_bootstrap_init(anjay, legacy_server_initiated_bootstrap);
#endif // ANJAY_WITH_BOOTSTRAP
       // defined(ANJAY_WITH_EST_ENGINE_SUPPORT)

    anjay->dtls_version = config->dtls_version;

    if (!config->endpoint_name) {
        anjay_log(ERROR, _("endpoint name must not be null"));
        return -1;
    }
    anjay->endpoint_name = avs_strdup(config->endpoint_name);
    if (!anjay->endpoint_name) {
        anjay_log(ERROR, _("endpoint name could not be copied"));
        return -1;
    }

    anjay->confirmable_notification_status_cb =
            config->confirmable_notification_status_cb;

#ifdef ANJAY_WITH_CONN_STATUS_API
    anjay->server_connection_status_cb = config->server_connection_status_cb;

    if (anjay->server_connection_status_cb) {
        anjay->server_connection_status_cb_arg =
                config->server_connection_status_cb_arg;
    }
#endif // ANJAY_WITH_CONN_STATUS_API
#ifdef ANJAY_WITH_SSL_ERROR_API
    anjay->ssl_error_cb = config->ssl_error_cb;

    if (anjay->ssl_error_cb) {
        anjay->ssl_error_cb_arg = config->ssl_error_cb_arg;
    }
#endif // ANJAY_WITH_SSL_ERROR_API

    anjay->server_communication_error_cb =
            config->server_communication_error_cb;

    if (anjay->server_communication_error_cb) {
        anjay->server_communication_error_cb_arg =
                config->server_communication_error_cb_arg;
    }

    anjay->socket_config = config->socket_config;
    anjay->udp_listen_port = config->udp_listen_port;

    const char *error_msg;
#ifdef WITH_AVS_COAP_UDP
    if (config->udp_tx_params) {
        if (!avs_coap_udp_tx_params_valid(config->udp_tx_params, &error_msg)) {
            anjay_log(ERROR,
                      _("UDP CoAP transmission parameters are invalid: ") "%s",
                      error_msg);
            return -1;
        }
        anjay->udp_tx_params = *config->udp_tx_params;
    } else {
        anjay->udp_tx_params =
                (avs_coap_udp_tx_params_t) ANJAY_COAP_DEFAULT_UDP_TX_PARAMS;
    }
    anjay->udp_exchange_timeout = AVS_COAP_DEFAULT_EXCHANGE_MAX_TIME;

    size_t msg_cache_size = ANJAY_DEFAULT_MESSAGE_CACHE_SIZE;
    if (config->msg_cache_size) {
        msg_cache_size = *config->msg_cache_size;
    }

    if (msg_cache_size) {
        anjay->udp_response_cache =
                avs_coap_udp_response_cache_create(msg_cache_size);
        if (!anjay->udp_response_cache) {
            _anjay_log_oom();
            return -1;
        }
    }
#endif // WITH_AVS_COAP_UDP

    if (config->udp_dtls_hs_tx_params) {
        if (!avs_time_duration_less(config->udp_dtls_hs_tx_params->min,
                                    config->udp_dtls_hs_tx_params->max)) {
            anjay_log(ERROR,
                      _("UDP DTLS Handshake transmission parameters are "
                        "invalid: min >= max"));
            return -1;
        }
        anjay->udp_dtls_hs_tx_params = *config->udp_dtls_hs_tx_params;
    } else {
        anjay->udp_dtls_hs_tx_params = (avs_net_dtls_handshake_timeouts_t)
                ANJAY_DTLS_DEFAULT_UDP_HS_TX_PARAMS;
    }

    if (_anjay_copy_default_tls_ciphersuites(
                &anjay->default_tls_ciphersuites,
                &config->default_tls_ciphersuites)) {
        return -1;
    }

#ifdef ANJAY_WITH_LWM2M11
    anjay->queue_mode_preference = ANJAY_PREFER_ONLINE_MODE;
#endif // ANJAY_WITH_LWM2M11

#ifdef WITH_AVS_COAP_TCP
#    if defined(ANJAY_WITH_LWM2M11) || defined(ANJAY_WITH_COAP_DOWNLOAD)
    // completely arbitrary default value
    static const size_t ANJAY_DEFAULT_COAP_TCP_MAX_OPTIONS_SIZE = 128;
    if (config->coap_tcp_max_options_size == 0) {
        anjay->coap_tcp_max_options_size =
                ANJAY_DEFAULT_COAP_TCP_MAX_OPTIONS_SIZE;
    } else {
        anjay->coap_tcp_max_options_size = config->coap_tcp_max_options_size;
    }

    static const avs_time_duration_t ANJAY_DEFAULT_COAP_TCP_REQUEST_TIMEOUT = {
        .seconds = 30
    };
    if (avs_time_duration_valid(config->coap_tcp_request_timeout)
            && !avs_time_duration_equal(config->coap_tcp_request_timeout,
                                        AVS_TIME_DURATION_ZERO)) {
        anjay->coap_tcp_request_timeout = config->coap_tcp_request_timeout;
    } else {
        anjay->coap_tcp_request_timeout =
                ANJAY_DEFAULT_COAP_TCP_REQUEST_TIMEOUT;
    }
    anjay->tcp_exchange_timeout = AVS_COAP_DEFAULT_EXCHANGE_MAX_TIME;
#    endif // defined(ANJAY_WITH_LWM2M11) || defined(ANJAY_WITH_COAP_DOWNLOAD)
#endif     // WITH_AVS_COAP_TCP

    anjay->in_shared_buffer = avs_shared_buffer_new(config->in_buffer_size);
    if (!anjay->in_shared_buffer) {
        _anjay_log_oom();
        return -1;
    }
    anjay->out_shared_buffer = avs_shared_buffer_new(config->out_buffer_size);
    if (!anjay->out_shared_buffer) {
        _anjay_log_oom();
        return -1;
    }

    _anjay_observe_init(&anjay->observe,
                        config->confirmable_notifications,
                        config->stored_notification_limit);

    anjay->online_transports =
            _anjay_transport_set_remove_unavailable(anjay,
                                                    ANJAY_TRANSPORT_SET_ALL);

#ifdef ANJAY_WITH_DOWNLOADER
    if (_anjay_downloader_init(&anjay->downloader, anjay)) {
        return -1;
    }
#endif // ANJAY_WITH_DOWNLOADER

    anjay->prefer_hierarchical_formats = config->prefer_hierarchical_formats;
    anjay->update_immediately_on_dm_change =
            config->update_immediately_on_dm_change;
    anjay->connection_error_is_registration_failure =
            config->connection_error_is_registration_failure;
    anjay->enable_self_notify = config->enable_self_notify;
    anjay->use_connection_id = config->use_connection_id;
    anjay->additional_tls_config_clb = config->additional_tls_config_clb;

#ifdef ANJAY_WITH_COAP_DOWNLOAD
    anjay->coap_downloader_retry_count = config->coap_downloader_retry_count;
    anjay->coap_downloader_retry_delay = config->coap_downloader_retry_delay;
#endif // ANJAY_WITH_COAP_DOWNLOAD

    if (config->prng_ctx) {
        anjay->prng_ctx.allocated_by_user = true;
        anjay->prng_ctx.ctx = config->prng_ctx;
    } else {
        anjay->prng_ctx.ctx = avs_crypto_prng_new(NULL, NULL);
        if (!anjay->prng_ctx.ctx) {
            anjay_log(ERROR, _("failed to create PRNG context"));
            return -1;
        }
    }

#ifdef ANJAY_WITH_ATTR_STORAGE
    if (_anjay_attr_storage_init(&anjay->attr_storage, &anjay->dm)) {
        return -1;
    }
#endif // ANJAY_WITH_ATTR_STORAGE

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    if ((!!config->persistence_open_cb != !!config->persistence_close_cb)
            || (!!config->persistence_open_cb
                != !!config->persistence_failure_cb)) {
        anjay_log(ERROR,
                  _("Persistence callbacks must be configured together"));
        return -1;
    }
    if (!config->persistence_open_cb) {
        anjay_log(WARNING, _("Persistence callbacks are not configured; "
                             "automatic persistence is disabled"));
    }
    anjay->persistence_open_cb = config->persistence_open_cb;
    anjay->persistence_close_cb = config->persistence_close_cb;
    anjay->persistence_cb_arg = config->persistence_cb_arg;
    anjay->persistence_failure_cb = config->persistence_failure_cb;
    anjay->persistence_failure_cb_arg = config->persistence_failure_cb_arg;
    anjay->persistence_location =
            ANJAY_PERSISTENCE_LOCATION_B; // We will use location A for
                                          // generation 1 of persistence
    anjay->persistence_generation = 0;
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE

    return 0;
}

#ifdef ANJAY_WITH_THREAD_SAFETY
static void coap_sched_job(avs_sched_t *sched, const void *dummy) {
    (void) dummy;
    anjay_t *anjay_locked = _anjay_get_from_sched(sched);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    if (anjay->coap_sched) {
        avs_sched_run(anjay->coap_sched);
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

void _anjay_reschedule_coap_sched_job(anjay_unlocked_t *anjay) {
    // NOTE: This function is implicitly called at every ANJAY_MUTEX_UNLOCK()
    // This is necessary because the CoAP jobs need to be run with the Anjay
    // mutex locked, and the main scheduler is run without that lock
    if (anjay->coap_sched) {
        avs_time_monotonic_t next_job_time =
                avs_sched_time_of_next(anjay->coap_sched);
        if (avs_time_monotonic_valid(next_job_time)) {
            if ((!anjay->coap_sched_job_handle
                 || AVS_RESCHED_AT(&anjay->coap_sched_job_handle,
                                   next_job_time))
                    && AVS_SCHED_AT(anjay->sched, &anjay->coap_sched_job_handle,
                                    next_job_time, coap_sched_job, NULL, 0)) {
                anjay_log(ERROR, _("Could not reschedule coap_sched_job"));
            }
        } else {
            avs_sched_del(&anjay->coap_sched_job_handle);
        }
    }
}
#endif // ANJAY_WITH_THREAD_SAFETY

const char *anjay_get_version(void) {
    return ANJAY_VERSION;
}

static anjay_t *alloc_anjay(void) {
    anjay_log(INFO, _("Initializing Anjay ") ANJAY_VERSION);
    _anjay_log_feature_list();
    size_t alloc_size = sizeof(anjay_unlocked_t);
#ifdef ANJAY_WITH_THREAD_SAFETY
    alloc_size += offsetof(anjay_t, anjay_unlocked_placeholder);
#endif // ANJAY_WITH_THREAD_SAFETY
    anjay_t *out = (anjay_t *) avs_calloc(1, alloc_size);
    if (!out) {
        _anjay_log_oom();
        return NULL;
    }
#ifdef ANJAY_WITH_THREAD_SAFETY
    if (avs_mutex_create(&out->mutex)) {
        anjay_log(ERROR, _("Could not create mutex"));
        avs_free(out);
        return NULL;
    }
    anjay_unlocked_t *anjay =
            (anjay_unlocked_t *) &out->anjay_unlocked_placeholder;
#else  // ANJAY_WITH_THREAD_SAFETY
    anjay_unlocked_t *anjay = out;
#endif // ANJAY_WITH_THREAD_SAFETY
    if (!(anjay->sched = avs_sched_new("Anjay", out))) {
        _anjay_log_oom();
#ifdef ANJAY_WITH_THREAD_SAFETY
        avs_mutex_cleanup(&out->mutex);
#endif // ANJAY_WITH_THREAD_SAFETY
        avs_free(out);
        return NULL;
    }
    return out;
}

#ifdef ANJAY_WITH_LWM2M11
void _anjay_trust_store_cleanup(anjay_trust_store_t *trust_store) {
    AVS_LIST_CLEAR(&trust_store->certs);
    AVS_LIST_CLEAR(&trust_store->crls);
}
#endif // ANJAY_WITH_LWM2M11

static void anjay_cleanup_impl(anjay_unlocked_t *anjay, bool deregister) {
    anjay_log(TRACE, _("deleting anjay object"));

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    // Do not run a pending store after its object modules have been destroyed.
    avs_sched_del(&anjay->persistence_job_handle);
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE

#ifdef ANJAY_WITH_DOWNLOADER
    _anjay_downloader_cleanup(&anjay->downloader);
#endif // ANJAY_WITH_DOWNLOADER

    if (deregister) {
        _anjay_servers_deregister(anjay);
    }

    // Make sure to deregister from all servers *before* cleaning up the
    // scheduler. That prevents us from updating a registration even though
    // we're about to deregister anyway.
    _anjay_servers_cleanup(anjay);

    _anjay_bootstrap_cleanup(anjay);

    // we want to clear this now so that notifications won't be sent during
    // avs_sched_cleanup()
    _anjay_observe_cleanup(&anjay->observe);

#ifdef ANJAY_WITH_ATTR_STORAGE
    _anjay_attr_storage_cleanup(&anjay->attr_storage);
#endif // ANJAY_WITH_ATTR_STORAGE
    _anjay_dm_cleanup(&anjay->dm);
    _anjay_notify_clear_queue(&anjay->scheduled_notify.queue);

#ifdef ANJAY_WITH_SEND
    _anjay_send_cleanup(&anjay->sender);
#endif // ANJAY_WITH_SEND

    avs_free(anjay->default_tls_ciphersuites.ids);
    avs_free(anjay->endpoint_name);

#ifdef WITH_AVS_COAP_UDP
    avs_coap_udp_response_cache_release(&anjay->udp_response_cache);
#endif // WITH_AVS_COAP_UDP

    avs_sched_del(&anjay->reload_servers_sched_job_handle);
    avs_sched_del(&anjay->scheduled_notify.handle);

    ANJAY_MUTEX_UNLOCK_FOR_CALLBACK(anjay_locked, anjay);
    avs_sched_cleanup(&anjay->sched);
    ANJAY_MUTEX_LOCK_AFTER_CALLBACK(anjay_locked);
#ifdef ANJAY_WITH_THREAD_SAFETY
    avs_sched_cleanup(&anjay->coap_sched);
#endif // ANJAY_WITH_THREAD_SAFETY

    if (!anjay->prng_ctx.allocated_by_user) {
        avs_crypto_prng_free(&anjay->prng_ctx.ctx);
    }

    avs_free(anjay->in_shared_buffer);
    avs_free(anjay->out_shared_buffer);
    _anjay_security_config_cache_cleanup(&anjay->security_config_from_dm_cache);

#ifdef ANJAY_WITH_LWM2M11
    _anjay_trust_store_cleanup(&anjay->initial_trust_store);
#endif // ANJAY_WITH_LWM2M11
}

anjay_t *anjay_new(const anjay_configuration_t *config) {
    anjay_t *out = alloc_anjay();
    if (!out) {
        return NULL;
    }

    int result = -1;
    ANJAY_MUTEX_LOCK(anjay, out);
    result = init_anjay(anjay, config);
    if (result) {
        anjay_cleanup_impl(anjay, true);
    }
    ANJAY_MUTEX_UNLOCK(out);

    if (result) {
#ifdef ANJAY_WITH_THREAD_SAFETY
        avs_mutex_cleanup(&out->mutex);
        anjay_unlocked_t *anjay_unlocked =
                (anjay_unlocked_t *) &out->anjay_unlocked_placeholder;
        avs_sched_t **sched_ptr = &anjay_unlocked->sched;
        if (*sched_ptr) {
            avs_sched_cleanup(sched_ptr);
        }
#endif // ANJAY_WITH_THREAD_SAFETY
        avs_free(out);
        out = NULL;
    }
    return out;
}

void anjay_delete(anjay_t *anjay) {
#ifdef ANJAY_WITH_THREAD_SAFETY
    int lock_result = avs_mutex_lock(anjay->mutex);
    if (lock_result) {
        anjay_log(WARNING, _("Could not lock mutex"));
    }
    anjay_cleanup_impl((anjay_unlocked_t *) &anjay->anjay_unlocked_placeholder,
                       true);
    if (!lock_result) {
        avs_mutex_unlock(anjay->mutex);
    }
    avs_mutex_cleanup(&anjay->mutex);
#else  // ANJAY_WITH_THREAD_SAFETY
    anjay_cleanup_impl(anjay, true);
#endif // ANJAY_WITH_THREAD_SAFETY
    avs_free(anjay);
}

static void
split_query_string(char *query, const char **out_key, const char **out_value) {
    char *eq = strchr(query, '=');

    *out_key = query;

    if (eq) {
        *eq = '\0';
        *out_value = eq + 1;
    } else {
        *out_value = NULL;
    }
}

static int parse_nullable_integer(const char *key_str,
                                  const char *integer_str,
                                  bool *out_present,
                                  int32_t *out_value) {
    long long num;
    if (*out_present) {
        anjay_log(WARNING, _("Duplicated attribute in query string: ") "%s",
                  key_str);
        return -1;
    } else if (!integer_str) {
        *out_present = true;
        *out_value = ANJAY_ATTRIB_INTEGER_NONE;
        return 0;
    } else if (_anjay_safe_strtoll(integer_str, &num) || num < 0) {
        return -1;
    } else {
        *out_present = true;
        *out_value = (int32_t) num;
        return 0;
    }
}

static int parse_nullable_double(const char *key_str,
                                 const char *double_str,
                                 bool *out_present,
                                 double *out_value) {
    if (*out_present) {
        anjay_log(WARNING, _("Duplicated attribute in query string: ") "%s",
                  key_str);
        return -1;
    } else if (!double_str) {
        *out_present = true;
        *out_value = ANJAY_ATTRIB_DOUBLE_NONE;
        return 0;
    } else if (_anjay_safe_strtod(double_str, out_value) || isnan(*out_value)) {
        return -1;
    } else {
        *out_present = true;
        return 0;
    }
}

#ifdef ANJAY_WITH_CON_ATTR
static int parse_con(const char *value,
                     bool *out_present,
                     anjay_dm_con_attr_t *out_value) {
    if (*out_present) {
        anjay_log(WARNING, _("Duplicated attribute in query string: con"));
        return -1;
    } else if (!value) {
        *out_present = true;
        *out_value = ANJAY_DM_CON_ATTR_NONE;
        return 0;
    } else if (strcmp(value, "0") == 0) {
        *out_present = true;
        *out_value = ANJAY_DM_CON_ATTR_NON;
        return 0;
    } else if (strcmp(value, "1") == 0) {
        *out_present = true;
        *out_value = ANJAY_DM_CON_ATTR_CON;
        return 0;
    } else {
        anjay_log(WARNING, _("Invalid con attribute value: ") "%s", value);
        return -1;
    }
}
#endif // ANJAY_WITH_CON_ATTR

#ifdef ANJAY_WITH_LWM2M12
static int parse_edge(const char *value,
                      bool *out_present,
                      anjay_dm_edge_attr_t *out_value) {
    if (*out_present) {
        anjay_log(WARNING, _("Duplicated attribute in query string: edge"));
        return -1;
    } else if (!value) {
        *out_present = true;
        *out_value = ANJAY_DM_EDGE_ATTR_NONE;
        return 0;
    } else if (strcmp(value, "0") == 0) {
        *out_present = true;
        *out_value = ANJAY_DM_EDGE_ATTR_FALLING;
        return 0;
    } else if (strcmp(value, "1") == 0) {
        *out_present = true;
        *out_value = ANJAY_DM_EDGE_ATTR_RISING;
        return 0;
    } else {
        anjay_log(WARNING, _("Invalid edge attribute value: ") "%s", value);
        return -1;
    }
}

static int parse_depth(const char *value, int8_t *out_depth) {
    long long llvalue;
    if (*out_depth >= 0) {
        anjay_log(WARNING, _("Duplicated query string entry: depth"));
        return -1;
    } else if (_anjay_safe_strtoll(value, &llvalue) || llvalue < 0
               || llvalue > 3) {
        return -1;
    } else {
        *out_depth = (int8_t) llvalue;
        return 0;
    }
}
#endif // ANJAY_WITH_LWM2M12

static int parse_query(anjay_request_attributes_t *out_attrs,
#ifdef ANJAY_WITH_LWM2M12
                       int8_t *out_depth,
#endif // ANJAY_WITH_LWM2M12
                       const char *key,
                       const char *value) {
    if (!strcmp(key, ANJAY_ATTR_PMIN)) {
        return parse_nullable_integer(key, value, &out_attrs->has_min_period,
                                      &out_attrs->values.common.min_period);
    } else if (!strcmp(key, ANJAY_ATTR_PMAX)) {
        return parse_nullable_integer(key, value, &out_attrs->has_max_period,
                                      &out_attrs->values.common.max_period);
    } else if (!strcmp(key, ANJAY_ATTR_EPMIN)) {
        return parse_nullable_integer(
                key, value, &out_attrs->has_min_eval_period,
                &out_attrs->values.common.min_eval_period);
    } else if (!strcmp(key, ANJAY_ATTR_EPMAX)) {
        return parse_nullable_integer(
                key, value, &out_attrs->has_max_eval_period,
                &out_attrs->values.common.max_eval_period);
#ifdef ANJAY_WITH_LWM2M12
    } else if (!strcmp(key, ANJAY_ATTR_HQMAX)) {
        return parse_nullable_integer(key, value, &out_attrs->has_hqmax,
                                      &out_attrs->values.common.hqmax);
#endif // ANJAY_WITH_LWM2M12
    } else if (!strcmp(key, ANJAY_ATTR_GT)) {
        return parse_nullable_double(key, value, &out_attrs->has_greater_than,
                                     &out_attrs->values.greater_than);
    } else if (!strcmp(key, ANJAY_ATTR_LT)) {
        return parse_nullable_double(key, value, &out_attrs->has_less_than,
                                     &out_attrs->values.less_than);
    } else if (!strcmp(key, ANJAY_ATTR_ST)) {
        return parse_nullable_double(key, value, &out_attrs->has_step,
                                     &out_attrs->values.step);
#ifdef ANJAY_WITH_LWM2M12
    } else if (!strcmp(key, ANJAY_ATTR_EDGE)) {
        return parse_edge(value, &out_attrs->has_edge, &out_attrs->values.edge);
#endif // ANJAY_WITH_LWM2M12
#ifdef ANJAY_WITH_CON_ATTR
    } else if (!strcmp(key, ANJAY_CUSTOM_ATTR_CON)) {
        return parse_con(value, &out_attrs->has_con,
                         &out_attrs->values.common.con);
#endif // ANJAY_WITH_CON_ATTR
#ifdef ANJAY_WITH_LWM2M12
    } else if (!strcmp(key, "depth")) {
        return parse_depth(value, out_depth);
#endif // ANJAY_WITH_LWM2M12
    } else {
        anjay_log(DEBUG, _("unrecognized query string: ") "%s" _(" = ") "%s",
                  key, value ? value : "(null)");
        return -1;
    }
}

static int parse_queries(const avs_coap_request_header_t *hdr,
                         anjay_request_attributes_t *out_attrs
#ifdef ANJAY_WITH_LWM2M12
                         ,
                         int8_t *out_depth
#endif // ANJAY_WITH_LWM2M12
) {
    memset(out_attrs, 0, sizeof(*out_attrs));
    out_attrs->values = ANJAY_DM_R_ATTRIBUTES_EMPTY;

#ifdef ANJAY_WITH_LWM2M12
    *out_depth = -1;
#endif // ANJAY_WITH_LWM2M12

    char buffer[ANJAY_MAX_URI_QUERY_SEGMENT_SIZE];
    size_t attr_size;

    int result;
    avs_coap_option_iterator_t it = AVS_COAP_OPTION_ITERATOR_EMPTY;
    while ((result = avs_coap_options_get_string_it(
                    &hdr->options, AVS_COAP_OPTION_URI_QUERY, &it, &attr_size,
                    buffer, sizeof(buffer) - 1))
           == 0) {
        const char *key;
        const char *value;

        buffer[attr_size] = '\0';
        split_query_string(buffer, &key, &value);
        assert(key != NULL);

        if (parse_query(out_attrs,
#ifdef ANJAY_WITH_LWM2M12
                        out_depth,
#endif // ANJAY_WITH_LWM2M12
                        key, value)) {
            anjay_log(DEBUG, _("invalid query string: ") "%s" _(" = ") "%s",
                      key, value ? value : "(null)");
            return -1;
        }
    }

    if (result < 0) {
        anjay_log(DEBUG, _("could not read Request-Query"));
        return -1;
    }

    return 0;
}

static const char *action_to_string(anjay_request_action_t action) {
    switch (action) {
    case ANJAY_ACTION_READ:
        return "Read";
    case ANJAY_ACTION_READ_COMPOSITE:
        return "Read Composite";
    case ANJAY_ACTION_DISCOVER:
        return "Discover";
    case ANJAY_ACTION_WRITE:
        return "Write";
    case ANJAY_ACTION_WRITE_UPDATE:
        return "Write (Update)";
    case ANJAY_ACTION_WRITE_ATTRIBUTES:
        return "Write Attributes";
    case ANJAY_ACTION_WRITE_COMPOSITE:
        return "Write Composite";
    case ANJAY_ACTION_EXECUTE:
        return "Execute";
    case ANJAY_ACTION_CREATE:
        return "Create";
    case ANJAY_ACTION_DELETE:
        return "Delete";
    case ANJAY_ACTION_BOOTSTRAP_FINISH:
        return "Bootstrap Finish";
    }
    AVS_UNREACHABLE("invalid enum value");
    return "<invalid action>";
}

static int code_to_action(uint8_t code,
                          uint16_t requested_format,
                          bool is_bs_uri,
                          const anjay_uri_path_t *path,
                          bool has_content_format,
                          anjay_request_action_t *out_action) {
    switch (code) {
    case AVS_COAP_CODE_GET:
        if (requested_format == AVS_COAP_FORMAT_LINK_FORMAT) {
            *out_action = ANJAY_ACTION_DISCOVER;
        } else {
            *out_action = ANJAY_ACTION_READ;
        }
        return 0;
    case AVS_COAP_CODE_POST:
        if (is_bs_uri) {
            *out_action = ANJAY_ACTION_BOOTSTRAP_FINISH;
        } else if (_anjay_uri_path_leaf_is(path, ANJAY_ID_IID)) {
            *out_action = ANJAY_ACTION_WRITE_UPDATE;
        } else if (_anjay_uri_path_leaf_is(path, ANJAY_ID_RID)) {
            *out_action = ANJAY_ACTION_EXECUTE;
        } else if (_anjay_uri_path_leaf_is(path, ANJAY_ID_RIID)) {
            *out_action = ANJAY_ACTION_WRITE;
        } else {
            // root or object path
            *out_action = ANJAY_ACTION_CREATE;
        }
        return 0;
    case AVS_COAP_CODE_PUT:
        if (has_content_format) {
            *out_action = ANJAY_ACTION_WRITE;
        } else {
            *out_action = ANJAY_ACTION_WRITE_ATTRIBUTES;
        }
        return 0;
    case AVS_COAP_CODE_DELETE:
        *out_action = ANJAY_ACTION_DELETE;
        return 0;
    case AVS_COAP_CODE_FETCH:
        *out_action = ANJAY_ACTION_READ_COMPOSITE;
        return 0;
    case AVS_COAP_CODE_IPATCH:
        *out_action = ANJAY_ACTION_WRITE_COMPOSITE;
        return 0;
    default:
        anjay_log(DEBUG, _("unrecognized CoAP method: ") "%s",
                  AVS_COAP_CODE_STRING(code));
        return -1;
    }
}

static int parse_action(const avs_coap_request_header_t *hdr,
                        anjay_request_t *inout_request) {
    if (avs_coap_options_get_u16(&hdr->options, AVS_COAP_OPTION_ACCEPT,
                                 &inout_request->requested_format)) {
        inout_request->requested_format = AVS_COAP_FORMAT_NONE;
    }

    bool has_content_format =
            (inout_request->content_format != AVS_COAP_FORMAT_NONE);
    int result = code_to_action(inout_request->request_code,
                                inout_request->requested_format,
                                inout_request->is_bs_uri, &inout_request->uri,
                                has_content_format, &inout_request->action);
    if (!result) {
        anjay_log(DEBUG, _("LwM2M action: ") "%s",
                  action_to_string(inout_request->action));
    }
    return result;
}

static int parse_request_uri_segment(const char *uri, uint16_t *out_id) {
    long long num;
    if (_anjay_safe_strtoll(uri, &num) || num < 0 || num >= UINT16_MAX) {
        anjay_log(DEBUG, _("invalid Uri-Path segment: ") "%s", uri);
        return -1;
    }

    *out_id = (uint16_t) num;
    return 0;
}

static int parse_bs_uri(const avs_coap_request_header_t *hdr, bool *out_is_bs) {
    char uri[ANJAY_MAX_URI_SEGMENT_SIZE] = "";
    size_t uri_size;

    *out_is_bs = false;

    avs_coap_option_iterator_t it = AVS_COAP_OPTION_ITERATOR_EMPTY;
    int result =
            avs_coap_options_get_string_it(&hdr->options,
                                           AVS_COAP_OPTION_URI_PATH, &it,
                                           &uri_size, uri, sizeof(uri) - 1);

    if (result) {
        return (result == AVS_COAP_OPTION_MISSING) ? 0 : result;
    }

    if (strcmp(uri, "bs") == 0) {
        result =
                avs_coap_options_get_string_it(&hdr->options,
                                               AVS_COAP_OPTION_URI_PATH, &it,
                                               &uri_size, uri, sizeof(uri) - 1);
        if (result == AVS_COAP_OPTION_MISSING) {
            *out_is_bs = true;
            return 0;
        }
    }

    return result;
}

static int parse_dm_uri(const avs_coap_request_header_t *hdr,
                        anjay_uri_path_t *out_uri) {
    char uri[ANJAY_MAX_URI_SEGMENT_SIZE] = "";
    size_t uri_size;

    *out_uri = MAKE_ROOT_PATH();

    avs_coap_option_iterator_t it = AVS_COAP_OPTION_ITERATOR_EMPTY;

    size_t segment_index = 0;
    bool expect_no_more_options = false;
    int result = 0;
#ifdef ANJAY_WITH_LWM2M_GATEWAY
    bool prefix_found = false;
#endif // ANJAY_WITH_LWM2M_GATEWAY

    while (!(result = avs_coap_options_get_string_it(
                     &hdr->options, AVS_COAP_OPTION_URI_PATH, &it, &uri_size,
                     uri, sizeof(uri) - 1))) {
        if (segment_index == 0 && uri[0] == '\0') {
            // Empty URI segment is only allowed as the first and only segment
            // as an alternative representation of an empty path.
            expect_no_more_options = true;
        } else if (expect_no_more_options || uri[0] == '\0') {
            anjay_log(DEBUG, _("superfluous empty Uri-Path segment"));
            return -1;
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        } else if (segment_index
                   >= _ANJAY_URI_PATH_MAX_LENGTH + (prefix_found ? 1 : 0)) {
            // too many segments
            anjay_log(DEBUG, _("too many Uri-Path options"));
            return -1;
        } else if (segment_index == 0 && isalpha(uri[0])) {
            // first segment starts with a letter
            if (uri_size > ANJAY_GATEWAY_MAX_PREFIX_LEN) {
                anjay_log(DEBUG, _("prefix too long"));
                return -1;
            }
            strcpy(out_uri->prefix, uri);
            prefix_found = true;
        } else {
            size_t path_depth =
                    prefix_found ? segment_index - 1 : segment_index;
            if (parse_request_uri_segment(uri, &out_uri->ids[path_depth])) {
                return -1;
            }
        }
#else  // ANJAY_WITH_LWM2M_GATEWAY
        } else if (segment_index >= _ANJAY_URI_PATH_MAX_LENGTH) {
            // 5 or more segments...
            anjay_log(DEBUG, _("prefixed Uri-Path are not supported"));
            return -1;
        } else if (parse_request_uri_segment(uri,
                                             &out_uri->ids[segment_index])) {
            return -1;
        }
#endif // ANJAY_WITH_LWM2M_GATEWAY
        ++segment_index;
    }

    return result == AVS_COAP_OPTION_MISSING ? 0 : result;
}

static int parse_request_uri(const avs_coap_request_header_t *hdr,
                             bool *out_is_bs,
                             anjay_uri_path_t *out_uri) {
    int result = parse_bs_uri(hdr, out_is_bs);
    if (result) {
        return result;
    }
    if (*out_is_bs) {
        *out_uri = MAKE_ROOT_PATH();
        return 0;
    } else {
        return parse_dm_uri(hdr, out_uri);
    }
}

static int parse_request(const avs_coap_request_header_t *hdr,
                         anjay_request_t *out_request,
                         const avs_coap_observe_id_t *observe_id) {
    memset(out_request, 0, sizeof(*out_request));
    out_request->request_code = hdr->code;
    if (parse_request_uri(hdr, &out_request->is_bs_uri, &out_request->uri)
            || parse_queries(hdr, &out_request->attributes
#ifdef ANJAY_WITH_LWM2M12
                             ,
                             &out_request->depth
#endif // ANJAY_WITH_LWM2M12
                             )
            || avs_coap_options_get_content_format(&hdr->options,
                                                   &out_request->content_format)
            || parse_action(hdr, out_request)) {
        return -1;
    }
    if (out_request->action != ANJAY_ACTION_WRITE_ATTRIBUTES
#ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
            && !(out_request->action == ANJAY_ACTION_READ && observe_id != NULL)
            && !(out_request->action == ANJAY_ACTION_READ_COMPOSITE
                 && observe_id != NULL)
#endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
            && !_anjay_dm_request_attrs_empty(&out_request->attributes)) {
#ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
        anjay_log(DEBUG,
                  _("NOTIFICATION-class attributes present in request "
                    "other than Write-Attributes, Observe or "
                    "Observe-Composite"));
#else  // ANJAY_WITH_OBSERVATION_ATTRIBUTES
        (void) observe_id;
        anjay_log(DEBUG,
                  _("NOTIFICATION-class attributes present in request "
                    "other than Write-Attributes"));
#endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
        return -1;
    }
#ifdef ANJAY_WITH_LWM2M12
    if (out_request->action != ANJAY_ACTION_DISCOVER
            && out_request->depth >= 0) {
        anjay_log(
                DEBUG,
                _("depth query string present in request other than Discover"));
        return -1;
    }
#endif // ANJAY_WITH_LWM2M12
    return 0;
}

uint8_t _anjay_make_error_response_code(int handler_result) {
    uint8_t handler_code = (uint8_t) (-handler_result);
    int cls = avs_coap_code_get_class(handler_code);
    if (cls == 4 || cls == 5) {
        return handler_code;
    } else {
        switch (handler_result) {
        case ANJAY_OUTCTXERR_FORMAT_MISMATCH:
        case ANJAY_OUTCTXERR_METHOD_NOT_IMPLEMENTED:
            return AVS_COAP_CODE_NOT_ACCEPTABLE;
        default:
            return -ANJAY_ERR_INTERNAL;
        }
    }
}

static bool critical_option_validator(uint8_t msg_code, uint32_t optnum) {
    if (optnum == AVS_COAP_OPTION_ACCEPT) {
        return true;
    }
    /* Note: BLOCK Options are handled inside stream.c */
    switch (msg_code) {
    case AVS_COAP_CODE_GET:
    case AVS_COAP_CODE_PUT:
    case AVS_COAP_CODE_POST:
        return optnum == AVS_COAP_OPTION_URI_PATH
               || optnum == AVS_COAP_OPTION_URI_QUERY;
    case AVS_COAP_CODE_DELETE:
        return optnum == AVS_COAP_OPTION_URI_PATH;
    default:
        return false;
    }
}

static int handle_request(anjay_connection_ref_t connection,
                          const anjay_request_t *request) {
    int result = -1;

    if (_anjay_server_ssid(connection.server) == ANJAY_SSID_BOOTSTRAP) {
        result = _anjay_bootstrap_perform_action(connection, request);
    } else {
        result = _anjay_dm_perform_action(connection, request);
        (void) _anjay_observe_sched_flush(connection);
    }
    return result;
}

typedef struct {
    anjay_connection_ref_t connection;
    int serve_result;
} handle_incoming_message_args_t;

static int
handle_incoming_message(avs_coap_streaming_request_ctx_t *ctx,
                        const avs_coap_request_header_t *request_header,
                        avs_stream_t *payload_stream,
                        const avs_coap_observe_id_t *observe_id,
                        void *args_) {
    handle_incoming_message_args_t *args =
            (handle_incoming_message_args_t *) args_;

    const anjay_ssid_t ssid = _anjay_server_ssid(args->connection.server);
    if (ssid == ANJAY_SSID_BOOTSTRAP) {
        anjay_log(DEBUG, _("Received request from Bootstrap Server"));
    } else {
        anjay_log(DEBUG, _("Received request from server, SSID: ") "%u", ssid);
    }

    anjay_request_t request;
    if (avs_coap_options_validate_critical(request_header,
                                           critical_option_validator)) {
        anjay_log(WARNING,
                  _("request rejected during critical option validation") _(
                          ": ") "%s" _(", SSID: ") "%u" _(", response: ") "%s",
                  AVS_COAP_CODE_STRING(request_header->code), ssid,
                  AVS_COAP_CODE_STRING(AVS_COAP_CODE_BAD_OPTION));
        return AVS_COAP_CODE_BAD_OPTION;
    }
    if (parse_request(request_header, &request, observe_id)) {
        anjay_log(WARNING,
                  _("request rejected during request parsing: ") "%s" _(
                          ", SSID: ") "%u" _(", response: ") "%s",
                  AVS_COAP_CODE_STRING(request_header->code), ssid,
                  AVS_COAP_CODE_STRING(AVS_COAP_CODE_BAD_OPTION));
        return AVS_COAP_CODE_BAD_OPTION;
    }
    request.ctx = ctx;
    request.payload_stream = payload_stream;
    request.observe = observe_id;

    int result = handle_request(args->connection, &request);
    if (result) {
        const uint8_t error_code = _anjay_make_error_response_code(result);
        if (error_code != -result) {
            anjay_log(WARNING, _("invalid error code: ") "%d", result);
        }

        anjay_uri_path_t log_path = request.uri;
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        // The request may have been rejected before checking its prefix.
        log_path.prefix[0] = '\0';
#endif // ANJAY_WITH_LWM2M_GATEWAY
        anjay_log(LAZY_WARNING,
                  _("request failed: ") "%s %s" _(", SSID: ") "%u" _(
                          ", response: ") "%s",
                  action_to_string(request.action),
                  request.is_bs_uri ? "/bs" : ANJAY_DEBUG_MAKE_PATH(&log_path),
                  ssid, AVS_COAP_CODE_STRING(error_code));
        args->serve_result =
                avs_coap_code_is_client_error(error_code) ? 0 : result;
        return error_code;
    }
    return 0;
}

avs_time_duration_t
_anjay_max_transmit_wait_for_transport(anjay_unlocked_t *anjay,
                                       anjay_socket_transport_t transport) {
    switch (transport) {
    case ANJAY_SOCKET_TRANSPORT_INVALID:
        return AVS_TIME_DURATION_INVALID;
#ifdef WITH_AVS_COAP_UDP
    case ANJAY_SOCKET_TRANSPORT_UDP:
        return avs_coap_udp_max_transmit_wait(&anjay->udp_tx_params);
#endif // WITH_AVS_COAP_UDP
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
    case ANJAY_SOCKET_TRANSPORT_TCP:
        return anjay->coap_tcp_request_timeout;
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
    default:
        AVS_UNREACHABLE("Should never happen");
        return AVS_TIME_DURATION_INVALID;
    }
}

avs_time_duration_t
_anjay_exchange_lifetime_for_transport(anjay_unlocked_t *anjay,
                                       anjay_socket_transport_t transport) {
    switch (transport) {
#ifdef WITH_AVS_COAP_UDP
    case ANJAY_SOCKET_TRANSPORT_UDP:
        return avs_coap_udp_exchange_lifetime(&anjay->udp_tx_params);
#endif // WITH_AVS_COAP_UDP
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
    case ANJAY_SOCKET_TRANSPORT_TCP:
        // By transforming the formulas from RFC 7252, we can get:
        //
        //   EXCHANGE_LIFETIME =
        //     (MAX_TRANSMIT_WAIT + ACK_TIMEOUT * (2 - ACK_RANDOM_FACTOR)) / 2
        //     + 2 * MAX_LATENCY
        //
        // Which, when using default values of ACK_TIMEOUT, ACK_RANDOM_FACTOR
        // and MAX_LATENCY, degenerates to:
        //
        //   EXCHANGE_LIFETIME = (MAX_TRANSMIT_WAIT + 1) / 2 + 200
        //
        // ...and this is exactly what we're calculating here.
        return avs_time_duration_div(
                avs_time_duration_add(
                        anjay->coap_tcp_request_timeout,
                        avs_time_duration_from_scalar(401, AVS_TIME_S)),
                2);
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
    case ANJAY_SOCKET_TRANSPORT_INVALID:
    default:
        AVS_UNREACHABLE("Should never happen");
        return AVS_TIME_DURATION_INVALID;
    }
}

static int serve_connection(anjay_connection_ref_t connection) {
    if (!_anjay_connection_get_online_socket(connection)) {
        anjay_log(ERROR, _("server connection is not online"));
        return -1;
    }

    avs_coap_ctx_t *coap = _anjay_connection_get_coap(connection);
    assert(coap);

    handle_incoming_message_args_t args = {
        .connection = connection,
        .serve_result = 0
    };
    avs_error_t err = avs_coap_streaming_handle_incoming_packet(
            coap, handle_incoming_message, &args);
    _anjay_connection_schedule_queue_mode_close(connection);

    avs_coap_error_recovery_action_t recovery_action =
            avs_coap_error_recovery_action(err);
    if (recovery_action == AVS_COAP_ERR_RECOVERY_RECREATE_CONTEXT) {
        _anjay_server_on_fatal_coap_error(connection, err);
    } else if (err.category == AVS_ERRNO_CATEGORY && err.code == AVS_ENODEV) {
        anjay_log(WARNING,
                  _("ENODEV returned from the networking layer, ignoring"));
    } else if (recovery_action == AVS_COAP_ERR_RECOVERY_UNKNOWN
               && (err.category != AVS_COAP_ERR_CATEGORY
                   || avs_coap_error_class(err) != AVS_COAP_ERR_CLASS_OTHER)) {
        _anjay_server_on_server_communication_error(connection.server, err);
    }

#ifdef ANJAY_WITH_COMMUNICATION_TIMESTAMP_API
    if (avs_is_ok(err) && !args.serve_result) {
        _anjay_server_set_last_communication_time(connection.server);
    }
#endif // ANJAY_WITH_COMMUNICATION_TIMESTAMP_API

    return avs_is_ok(err) ? args.serve_result : -1;
}

int _anjay_serve_unlocked(anjay_unlocked_t *anjay,
                          avs_net_socket_t *ready_socket) {
    _anjay_security_config_cache_cleanup(&anjay->security_config_from_dm_cache);

#ifdef ANJAY_WITH_DOWNLOADER
    if (!_anjay_downloader_handle_packet(&anjay->downloader, ready_socket)) {
        return 0;
    }
#endif // ANJAY_WITH_DOWNLOADER

    anjay_connection_ref_t connection = {
        .server = _anjay_servers_find_by_primary_socket(anjay, ready_socket),
        .conn_type = ANJAY_CONNECTION_PRIMARY
    };
    if (!connection.server) {
        return -1;
    }
    return serve_connection(connection);
}

int anjay_serve(anjay_t *anjay_locked, avs_net_socket_t *ready_socket) {
    int result = -1;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    result = _anjay_serve_unlocked(anjay, ready_socket);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    return result;
}

avs_sched_t *_anjay_get_scheduler_unlocked(anjay_unlocked_t *anjay) {
    return anjay->sched;
}

avs_sched_t *anjay_get_scheduler(anjay_t *anjay) {
    if (!anjay) {
        return NULL;
    }
#ifdef ANJAY_WITH_THREAD_SAFETY
    anjay_unlocked_t *anjay_unlocked =
            (anjay_unlocked_t *) &anjay->anjay_unlocked_placeholder;
    return anjay_unlocked->sched;
#else  // ANJAY_WITH_THREAD_SAFETY
    return anjay->sched;
#endif // ANJAY_WITH_THREAD_SAFETY
}

int anjay_sched_time_to_next(anjay_t *anjay, avs_time_duration_t *out_delay) {
    *out_delay = AVS_TIME_DURATION_INVALID;
    avs_sched_t *sched = anjay_get_scheduler(anjay);
    if (sched) {
        *out_delay = avs_sched_time_to_next(sched);
    }
    return avs_time_duration_valid(*out_delay) ? 0 : -1;
}

int anjay_sched_time_to_next_ms(anjay_t *anjay, int *out_delay_ms) {
    avs_time_duration_t delay;
    int result = anjay_sched_time_to_next(anjay, &delay);
    if (!result) {
        int64_t delay_ms;
        result = avs_time_duration_to_scalar(&delay_ms, AVS_TIME_MS, delay);
        if (!result) {
            assert(delay_ms >= 0); // guaranteed by _anjay_sched_time_to_next()
            *out_delay_ms = (int) AVS_MIN(delay_ms, INT_MAX);
        }
    }
    return result;
}

int anjay_sched_calculate_wait_time_ms(anjay_t *anjay, int limit_ms) {
    int time_to_next_ms;
    if (!anjay_sched_time_to_next_ms(anjay, &time_to_next_ms)
            && time_to_next_ms < limit_ms) {
        return time_to_next_ms;
    }
    return limit_ms;
}

void anjay_sched_run(anjay_t *anjay) {
    avs_sched_t *sched = anjay_get_scheduler(anjay);
    if (sched) {
        avs_sched_run(sched);
    }
}

anjay_etag_t *anjay_etag_new(uint8_t etag_size) {
    anjay_etag_t *result = (anjay_etag_t *) avs_calloc(
            offsetof(anjay_etag_t, value) + etag_size, sizeof(char));

    if (result) {
        result->size = (uint8_t) etag_size;
    }

    return result;
}

anjay_etag_t *anjay_etag_clone(const anjay_etag_t *old_etag) {
    if (old_etag == NULL) {
        return NULL;
    }

    anjay_etag_t *result = anjay_etag_new(old_etag->size);

    if (result) {
        memcpy(result->value, old_etag->value, result->size);
    }

    return result;
}

#ifdef ANJAY_WITH_DOWNLOADER
avs_error_t _anjay_download_unlocked(anjay_unlocked_t *anjay,
                                     const anjay_download_config_t *config,
                                     anjay_download_handle_t *out_handle) {
    avs_coap_ctx_t *forced_coap_ctx = NULL;
    avs_net_socket_t *forced_coap_socket = NULL;
    if (config->prefer_same_socket_downloads) {
        _anjay_find_matching_coap_context_and_socket(
                anjay, config->url, &forced_coap_ctx, &forced_coap_socket);
    }
    return _anjay_downloader_download(&anjay->downloader, out_handle, config,
                                      forced_coap_ctx, forced_coap_socket);
}
#endif // ANJAY_WITH_DOWNLOADER

avs_error_t anjay_download(anjay_t *anjay_locked,
                           const anjay_download_config_t *config,
                           anjay_download_handle_t *out_handle) {
#ifdef ANJAY_WITH_DOWNLOADER
    avs_error_t err = avs_errno(AVS_EINVAL);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    err = _anjay_download_unlocked(anjay, config, out_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    return err;
#else  // ANJAY_WITH_DOWNLOADER
    (void) anjay_locked;
    (void) config;
    (void) out_handle;
    anjay_log(ERROR, _("Download support disabled"));
    return avs_errno(AVS_ENOTSUP);
#endif // ANJAY_WITH_DOWNLOADER
}

avs_error_t
anjay_download_set_next_block_offset(anjay_t *anjay_locked,
                                     anjay_download_handle_t dl_handle,
                                     size_t next_block_offset) {
#ifdef ANJAY_WITH_DOWNLOADER
    avs_error_t err = avs_errno(AVS_EINVAL);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    err = _anjay_downloader_set_next_block_offset(&anjay->downloader, dl_handle,
                                                  next_block_offset);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    return err;
#else  // ANJAY_WITH_DOWNLOADER
    (void) anjay_locked;
    (void) dl_handle;
    (void) next_block_offset;
    anjay_log(ERROR, _("Download support disabled"));
    return avs_errno(AVS_ENOTSUP);
#endif // ANJAY_WITH_DOWNLOADER
}

#ifdef ANJAY_WITH_DOWNLOADER
void _anjay_download_abort_unlocked(anjay_unlocked_t *anjay,
                                    anjay_download_handle_t handle) {
    _anjay_downloader_abort(&anjay->downloader, handle);
}

void _anjay_download_suspend_unlocked(anjay_unlocked_t *anjay,
                                      anjay_download_handle_t handle) {
    _anjay_downloader_suspend(&anjay->downloader, handle);
}

int _anjay_download_reconnect_unlocked(anjay_unlocked_t *anjay,
                                       anjay_download_handle_t handle) {
    return _anjay_downloader_sched_reconnect_by_handle(&anjay->downloader,
                                                       handle);
}
#endif // ANJAY_WITH_DOWNLOADER

void anjay_download_abort(anjay_t *anjay_locked,
                          anjay_download_handle_t handle) {
#ifdef ANJAY_WITH_DOWNLOADER
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    _anjay_downloader_abort(&anjay->downloader, handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
#else  // ANJAY_WITH_DOWNLOADER
    (void) anjay_locked;
    (void) handle;
    anjay_log(ERROR, _("Download support disabled"));
#endif // ANJAY_WITH_DOWNLOADER
}

void anjay_download_suspend(anjay_t *anjay_locked,
                            anjay_download_handle_t handle) {
#ifdef ANJAY_WITH_DOWNLOADER
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    _anjay_downloader_suspend(&anjay->downloader, handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
#else  // ANJAY_WITH_DOWNLOADER
    (void) anjay_locked;
    (void) handle;
    anjay_log(ERROR, _("Download support disabled"));
#endif // ANJAY_WITH_DOWNLOADER
}

int anjay_download_reconnect(anjay_t *anjay_locked,
                             anjay_download_handle_t handle) {
    int result = -1;
#ifdef ANJAY_WITH_DOWNLOADER
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    result = _anjay_downloader_sched_reconnect_by_handle(&anjay->downloader,
                                                         handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
#else  // ANJAY_WITH_DOWNLOADER
    (void) anjay_locked;
    (void) handle;
    anjay_log(ERROR, _("Download support disabled"));
#endif // ANJAY_WITH_DOWNLOADER
    return result;
}

#ifdef ANJAY_WITH_LWM2M11
int anjay_set_queue_mode_preference(anjay_t *anjay_locked,
                                    anjay_queue_mode_preference_t preference) {
    int result = -1;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    switch (preference) {
    case ANJAY_FORCE_QUEUE_MODE:
    case ANJAY_PREFER_QUEUE_MODE:
    case ANJAY_PREFER_ONLINE_MODE:
    case ANJAY_FORCE_ONLINE_MODE:
        anjay->queue_mode_preference = preference;
        result = 0;
    }
    if (result) {
        anjay_log(WARNING, _("Invalid Queue Mode preference: ") "%d",
                  (int) preference);
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    return result;
}
#endif // ANJAY_WITH_LWM2M11

#if defined(ANJAY_WITH_ATTR_STORAGE)
static avs_error_t persistence_dm_oi_attributes(avs_persistence_context_t *ctx,
                                                anjay_dm_oi_attributes_t *attrs,
                                                int32_t bitmask) {
    avs_error_t err;
    if (avs_is_err((err = avs_persistence_u32(ctx,
                                              (uint32_t *) &attrs->min_period)))
            || avs_is_err((err = avs_persistence_u32(
                                   ctx, (uint32_t *) &attrs->max_period)))) {
        return err;
    }
    if (bitmask & ANJAY_PERSIST_EVAL_PERIODS_ATTR) {
        (void) (avs_is_err((err = avs_persistence_u32(
                                    ctx, (uint32_t *) &attrs->min_eval_period)))
                || avs_is_err((err = avs_persistence_u32(
                                       ctx,
                                       (uint32_t *) &attrs->max_eval_period))));
    } else if (avs_persistence_direction(ctx) == AVS_PERSISTENCE_RESTORE) {
        attrs->min_eval_period = ANJAY_ATTRIB_INTEGER_NONE;
        attrs->max_eval_period = ANJAY_ATTRIB_INTEGER_NONE;
    }
#    ifdef ANJAY_WITH_LWM2M12
    if (bitmask & ANJAY_PERSIST_HQMAX_ATTR) {
        err = avs_persistence_i32(ctx, &attrs->hqmax);
    } else if (avs_persistence_direction(ctx) == AVS_PERSISTENCE_RESTORE) {
        attrs->hqmax = ANJAY_ATTRIB_INTEGER_NONE;
    }
#    else  // ANJAY_WITH_LWM2M12
    if (bitmask & ANJAY_PERSIST_HQMAX_ATTR) {
        err = avs_persistence_i32(ctx, &(int32_t) { -1 });
    }
#    endif // ANJAY_WITH_LWM2M12
    return err;
}

static avs_error_t persistence_dm_r_attributes(avs_persistence_context_t *ctx,
                                               anjay_dm_r_attributes_t *attrs,
                                               int32_t bitmask) {
    avs_error_t err;
    if (avs_is_err((err = persistence_dm_oi_attributes(ctx, &attrs->common,
                                                       bitmask)))
            || avs_is_err((
                       err = avs_persistence_double(ctx, &attrs->greater_than)))
            || avs_is_err(
                       (err = avs_persistence_double(ctx, &attrs->less_than)))
            || avs_is_err((err = avs_persistence_double(ctx, &attrs->step)))) {
        return err;
    }
#    ifdef ANJAY_WITH_LWM2M12
    if (bitmask & ANJAY_PERSIST_EDGE_ATTR) {
        int8_t edge = (int8_t) attrs->edge;
        err = avs_persistence_bytes(ctx, (uint8_t *) &edge, 1);
        attrs->edge = (anjay_dm_edge_attr_t) edge;
    } else if (avs_persistence_direction(ctx) == AVS_PERSISTENCE_RESTORE) {
        attrs->edge = ANJAY_DM_EDGE_ATTR_NONE;
    }
#    else  // ANJAY_WITH_LWM2M12
    if (bitmask & ANJAY_PERSIST_EDGE_ATTR) {
        err = avs_persistence_bytes(ctx, &(int8_t) { -1 }, 1);
    }
#    endif // ANJAY_WITH_LWM2M12
    return err;
}

static avs_error_t persistence_con_attr(avs_persistence_context_t *ctx,
                                        anjay_dm_oi_attributes_t *attrs,
                                        int32_t bitmask) {
    avs_error_t err = AVS_OK;
    int8_t con = ANJAY_DM_CON_ATTR_NONE;
    if (bitmask & ANJAY_PERSIST_CON_ATTR) {
        (void) attrs;
#    ifdef ANJAY_WITH_CON_ATTR
        con = (int8_t) attrs->con;
#    endif // ANJAY_WITH_CON_ATTR
        err = avs_persistence_bytes(ctx, (uint8_t *) &con, 1);
    }
#    ifdef ANJAY_WITH_CON_ATTR
    if (avs_is_ok(err)) {
        switch (con) {
        case ANJAY_DM_CON_ATTR_NONE:
        case ANJAY_DM_CON_ATTR_NON:
        case ANJAY_DM_CON_ATTR_CON:
            attrs->con = (anjay_dm_con_attr_t) con;
            break;
        default:
            err = avs_errno(AVS_EBADMSG);
        }
    }
#    endif // ANJAY_WITH_CON_ATTR
    return err;
}

avs_error_t _anjay_persistence_dm_oi_attributes(avs_persistence_context_t *ctx,
                                                anjay_dm_oi_attributes_t *attrs,
                                                int32_t bitmask) {
    avs_error_t err;
    (void) (avs_is_err(
                    (err = persistence_dm_oi_attributes(ctx, attrs, bitmask)))
            || avs_is_err((err = persistence_con_attr(ctx, attrs, bitmask))));
    return err;
}

avs_error_t _anjay_persistence_dm_r_attributes(avs_persistence_context_t *ctx,
                                               anjay_dm_r_attributes_t *attrs,
                                               int32_t bitmask) {
    avs_error_t err;
    (void) (avs_is_err((err = persistence_dm_r_attributes(ctx, attrs, bitmask)))
            || avs_is_err((err = persistence_con_attr(ctx, &attrs->common,
                                                      bitmask))));
    return err;
}
#endif /* (defined(ANJAY_WITH_CORE_PERSISTENCE) &&       \
          defined(ANJAY_WITH_OBSERVATION_ATTRIBUTES)) || \
          defined(ANJAY_WITH_ATTR_STORAGE) */

avs_error_t anjay_update_dtls_handshake_timeouts(
        anjay_t *anjay_locked,
        avs_net_dtls_handshake_timeouts_t dtls_handshake_timeouts) {
    avs_error_t err = avs_errno(AVS_EINVAL);

    ANJAY_MUTEX_LOCK(anjay, anjay_locked);

    anjay->udp_dtls_hs_tx_params = dtls_handshake_timeouts;

    AVS_LIST(const anjay_socket_entry_t) socket_entries =
            _anjay_collect_socket_entries(anjay, /* include_offline = */ true);

    avs_net_socket_opt_value_t value;
    value.dtls_handshake_timeouts = dtls_handshake_timeouts;

    AVS_LIST_CLEAR(&socket_entries) {
        if (socket_entries->transport == ANJAY_SOCKET_TRANSPORT_UDP) {
            avs_net_socket_set_opt(socket_entries->socket,
                                   AVS_NET_SOCKET_OPT_DTLS_HANDSHAKE_TIMEOUTS,
                                   value);
        }
    }

    err = AVS_OK;

    ANJAY_MUTEX_UNLOCK(anjay_locked);

    return err;
}

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
// Version 0x00 - Initial version
static const char GENERATION_MAGIC[] = { 'G', 'E', 'N', 0x0 };

static avs_error_t generation_number_persist(avs_persistence_context_t *ctx,
                                             uint64_t *generation) {
    assert(ctx);
    assert(generation);
    assert(avs_persistence_direction(ctx) == AVS_PERSISTENCE_STORE);
    avs_error_t err;

    (void) (avs_is_err((err = avs_persistence_bytes(
                                ctx, (void *) (intptr_t) GENERATION_MAGIC,
                                sizeof(GENERATION_MAGIC))))
            || avs_is_err((err = avs_persistence_u64(ctx, generation))));

    return err;
}

static avs_error_t generation_number_restore(avs_persistence_context_t *ctx,
                                             uint64_t *generation) {
    assert(ctx);
    assert(generation);
    assert(avs_persistence_direction(ctx) == AVS_PERSISTENCE_RESTORE);
    avs_error_t err;

    *generation = 0;

    char magic[sizeof(GENERATION_MAGIC)];
    if (avs_is_err((err = avs_persistence_bytes(ctx, magic, sizeof(magic))))) {
        return err;
    }

    if (memcmp(magic, GENERATION_MAGIC, sizeof(magic)) != 0) {
        anjay_log(ERROR, _("Unknown header type/version"));
        return avs_errno(AVS_EINVAL);
    }
    return avs_persistence_u64(ctx, generation);
}

// Version 0x00 - Initial version
static const char CHECKSUM_MAGIC[] = { 'C', 'H', 'K', 0x0 };

static avs_error_t checksum_persist(avs_persistence_context_t *ctx) {
    assert(ctx);
    assert(avs_persistence_direction(ctx) == AVS_PERSISTENCE_STORE);
    avs_error_t err;

    if (avs_is_err((err = avs_persistence_bytes(
                            ctx, (void *) (intptr_t) CHECKSUM_MAGIC,
                            sizeof(CHECKSUM_MAGIC))))) {
        return err;
    }

    uint32_t checksum = avs_persistence_get_checksum(ctx);
    return avs_persistence_u32(ctx, &checksum);
}

static avs_error_t checksum_validate(avs_persistence_context_t *ctx) {
    assert(ctx);
    assert(avs_persistence_direction(ctx) == AVS_PERSISTENCE_RESTORE);
    avs_error_t err;

    char magic[sizeof(CHECKSUM_MAGIC)];
    if (avs_is_err(err = avs_persistence_bytes(ctx, magic, sizeof(magic)))) {
        return err;
    }

    if (memcmp(magic, CHECKSUM_MAGIC, sizeof(magic)) != 0) {
        anjay_log(ERROR, _("Unknown header type/version"));
        return avs_errno(AVS_EINVAL);
    }
    uint32_t checksum_expected = avs_persistence_get_checksum(ctx);
    uint32_t checksum_stored;
    if (avs_is_err(err = avs_persistence_u32(ctx, &checksum_stored))) {
        return err;
    }

    if (checksum_stored != checksum_expected) {
        anjay_log(ERROR, _("Invalid persistence checksum"));
        return avs_errno(AVS_EINVAL);
    }

    return AVS_OK;
}

static bool persistence_needed(anjay_unlocked_t *anjay) {
    return _anjay_security_object_is_modified(anjay)
           || _anjay_server_object_is_modified(anjay)
#    ifdef ANJAY_WITH_ATTR_STORAGE
           || _anjay_attr_storage_is_modified(anjay)
#    endif // ANJAY_WITH_ATTR_STORAGE
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
           || _anjay_access_control_is_modified(anjay)
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
            ;
}

static anjay_persistence_location_t
get_oposite_persistence_location(anjay_persistence_location_t current_loc) {
    return current_loc == ANJAY_PERSISTENCE_LOCATION_A
                   ? ANJAY_PERSISTENCE_LOCATION_B
                   : ANJAY_PERSISTENCE_LOCATION_A;
}

// Every module is stored in a separate frame (see anjay_persistence_frame.h)
// that starts with its tag. This allows restoring a state persisted by a build
// with a different set of enabled modules: frames of modules that are not
// known to the current build are skipped, and modules without a frame keep
// their current state.
typedef enum {
    PERSISTENCE_TAG_END = 0, // not a module; terminates the list of frames
    PERSISTENCE_TAG_SECURITY = 1,
    PERSISTENCE_TAG_SERVER = 2,
#    ifdef ANJAY_WITH_ATTR_STORAGE
    PERSISTENCE_TAG_ATTR_STORAGE = 3,
#    endif // ANJAY_WITH_ATTR_STORAGE
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    PERSISTENCE_TAG_ACCESS_CONTROL = 6
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
} persistence_tag_t;

typedef struct {
    persistence_tag_t tag;
    const char *name;
    avs_error_t (*persist)(anjay_unlocked_t *anjay,
                           avs_persistence_context_t *persist_ctx);
    avs_error_t (*restore)(anjay_unlocked_t *anjay,
                           avs_persistence_context_t *restore_ctx);
    bool (*include_in_persistence)(anjay_unlocked_t *anjay);
} persistence_module_t;

static bool security_object_is_installed(anjay_unlocked_t *anjay) {
    return _anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                        ANJAY_DM_OID_SECURITY)
           != NULL;
}

static bool server_object_is_installed(anjay_unlocked_t *anjay) {
    return _anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                        ANJAY_DM_OID_SERVER)
           != NULL;
}

#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
static bool access_control_is_installed(anjay_unlocked_t *anjay) {
    return _anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                        ANJAY_DM_OID_ACCESS_CONTROL)
           != NULL;
}
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

#    if defined(ANJAY_WITH_ATTR_STORAGE)
static bool always_include_in_persistence(anjay_unlocked_t *anjay) {
    (void) anjay;
    return true;
}
#    endif // ANJAY_WITH_ATTR_STORAGE || ANJAY_WITH_EST

static const persistence_module_t PERSISTENCE_MODULES[] = {
    { PERSISTENCE_TAG_SECURITY, "Security", _anjay_security_object_persist,
      _anjay_security_object_restore, security_object_is_installed },
    { PERSISTENCE_TAG_SERVER, "Server", _anjay_server_object_persist,
      _anjay_server_object_restore, server_object_is_installed },
#    ifdef ANJAY_WITH_ATTR_STORAGE
    { PERSISTENCE_TAG_ATTR_STORAGE, "Attribute Storage",
      _anjay_attr_storage_persist, _anjay_attr_storage_restore,
      always_include_in_persistence },
#    endif // ANJAY_WITH_ATTR_STORAGE
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    { PERSISTENCE_TAG_ACCESS_CONTROL, "Access Control",
      _anjay_access_control_persist, _anjay_access_control_restore,
      access_control_is_installed }
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
};

// Serialize only. Test snapshots must neither clear flags nor write storage.
static avs_error_t persistence_store_impl(anjay_unlocked_t *anjay,
                                          avs_stream_t *stream) {
    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_writer(&frame, stream);
    avs_persistence_context_t persist_ctx =
            avs_persistence_store_context_create(
                    _anjay_persistence_frame_stream(&frame));
    avs_error_t err;
    uint64_t next_gen = anjay->persistence_generation + 1;
    // Serialize every module before clearing flags; close commits the stream.
    if (avs_is_err(err = generation_number_persist(&persist_ctx, &next_gen))
            || avs_is_err(err = _anjay_persistence_frame_end(&frame))) {
        return err;
    }
    for (size_t i = 0; i < AVS_ARRAY_SIZE(PERSISTENCE_MODULES); ++i) {
        if (PERSISTENCE_MODULES[i].include_in_persistence(anjay)) {
            uint8_t tag = (uint8_t) PERSISTENCE_MODULES[i].tag;
            if (avs_is_err(err = avs_persistence_u8(&persist_ctx, &tag))
                    || avs_is_err(err = PERSISTENCE_MODULES[i].persist(
                                          anjay, &persist_ctx))
                    || avs_is_err(err = _anjay_persistence_frame_end(&frame))) {
                return err;
            }
        }
    }
    uint8_t end_tag = (uint8_t) PERSISTENCE_TAG_END;
    if (avs_is_err(err = avs_persistence_u8(&persist_ctx, &end_tag))
            || avs_is_err(err = checksum_persist(&persist_ctx))
            || avs_is_err(err = _anjay_persistence_frame_end(&frame))) {
        return err;
    }

    return AVS_OK;
}

static void persistence_mark_persisted(anjay_unlocked_t *anjay) {
    _anjay_security_object_mark_persisted(anjay);
    _anjay_server_object_mark_persisted(anjay);
#    ifdef ANJAY_WITH_ATTR_STORAGE
    _anjay_attr_storage_mark_persisted(anjay);
#    endif //  ANJAY_WITH_ATTR_STORAGE
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    _anjay_access_control_mark_persisted(anjay);
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
}

static void persistence_report_failure(anjay_unlocked_t *anjay) {
    if (anjay->persistence_failure_cb) {
        anjay->persistence_failure_cb(anjay->persistence_failure_cb_arg);
    }
}

static bool persistence_enabled_unlocked(anjay_unlocked_t *anjay) {
    return anjay->persistence_open_cb && anjay->persistence_close_cb
           && anjay->persistence_failure_cb;
}

static avs_error_t persistence_store(anjay_unlocked_t *anjay) {
    assert(anjay->persistence_open_cb);
    assert(anjay->persistence_close_cb);
    assert(anjay->persistence_failure_cb);

    anjay_log(DEBUG, "Persisting Anjay state");
    avs_stream_t *stream = NULL;
    anjay_persistence_location_t curr_location = anjay->persistence_location;
    avs_error_t err = anjay->persistence_open_cb(
            anjay->persistence_cb_arg,
            get_oposite_persistence_location(curr_location),
            ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE, &stream);
    if (avs_is_err(err) || !stream) {
        anjay_log(ERROR, _("Could not open persistence stream for writing"));
        persistence_report_failure(anjay);
        return avs_is_err(err) ? err : avs_errno(AVS_EIO);
    }
    err = persistence_store_impl(anjay, stream);
    avs_error_t close_err =
            anjay->persistence_close_cb(anjay->persistence_cb_arg, stream);
    if (avs_is_ok(err) && avs_is_ok(close_err)) {
        // Clear all module flags only after the complete stream is committed.
        persistence_mark_persisted(anjay);
        anjay->persistence_generation++;
        anjay->persistence_location =
                get_oposite_persistence_location(curr_location);
        anjay_log(INFO,
                  _("Anjay state persisted, generation: ") "%s" _(
                          ", location: ") "%s",
                  AVS_UINT64_AS_STRING(anjay->persistence_generation),
                  anjay->persistence_location == ANJAY_PERSISTENCE_LOCATION_A
                          ? "A"
                          : "B");
    } else {
        anjay_log(ERROR, _("Failed to persist Anjay state"));
        persistence_report_failure(anjay);
    }
    return avs_is_err(err) ? err : close_err;
}

avs_error_t _anjay_persistence_store_state(anjay_unlocked_t *anjay) {
    if (!persistence_enabled_unlocked(anjay)) {
        return AVS_OK;
    }
    if (!persistence_needed(anjay)) {
        anjay_log(DEBUG, "Persistence not needed");
        return AVS_OK;
    }
    return persistence_store(anjay);
}

static void persistence_store_job(avs_sched_t *sched, const void *arg) {
    (void) arg;
    anjay_t *anjay_locked = _anjay_get_from_sched(sched);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    // The job is scheduled for "now", but in the event loop sockets handling is
    // done before running the scheduler, and in this incoming messages handling
    // a transaction can be opened. We can't persist the state right away.
    // Delaying the persistence will allow the Data Model synchronization and
    // in case of a success (commit) the change done by public API will also be
    // persisted, and in case of a failure (rollback) the transaction will close
    // and this job will save the state from before the transaction, but
    // including the change done by API prior to the transaction.
    if (_anjay_dm_transaction_in_progress(anjay)) {
        // A positive delay keeps the job beyond this scheduler pass's fixed
        // deadline, even if another job takes longer than the delay.
        if (AVS_SCHED_DELAYED(anjay->sched, &anjay->persistence_job_handle,
                              avs_time_duration_from_scalar(5, AVS_TIME_MS),
                              persistence_store_job, NULL, 0)) {
            anjay_log(ERROR,
                      _("Could not defer persistence during transaction"));
            persistence_report_failure(anjay);
        }
    } else if (avs_is_err(_anjay_persistence_store_state(anjay))) {
        anjay_log(ERROR, _("Scheduled state store failed"));
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

int _anjay_persistence_schedule_store_state(anjay_unlocked_t *anjay) {
    if (!persistence_enabled_unlocked(anjay)) {
        return 0;
    }

    if (anjay->persistence_job_handle) {
        // job already scheduled
        return 0;
    }
    if (AVS_SCHED_NOW(anjay->sched, &anjay->persistence_job_handle,
                      persistence_store_job, NULL, 0)) {
        anjay_log(ERROR, _("Could not schedule state store"));
        persistence_report_failure(anjay);
        return -1;
    }
    return 0;
}

// Frames for unknown, disabled, or uninstalled modules are skipped through the
// context so that they're still covered by the checksum. Modules that have no
// frame in the stream are left untouched.
static avs_error_t restore_modules(anjay_unlocked_t *anjay,
                                   anjay_persistence_frame_t *frame,
                                   avs_persistence_context_t *restore_ctx) {
    bool restored[AVS_ARRAY_SIZE(PERSISTENCE_MODULES)] = { false };
    while (true) {
        uint8_t tag;
        avs_error_t err = avs_persistence_u8(restore_ctx, &tag);
        if (avs_is_err(err)) {
            return err;
        }
        if (tag == PERSISTENCE_TAG_END) {
            break;
        }
        size_t module_idx = 0;
        while (module_idx < AVS_ARRAY_SIZE(PERSISTENCE_MODULES)
               && PERSISTENCE_MODULES[module_idx].tag != tag) {
            ++module_idx;
        }
        if (module_idx == AVS_ARRAY_SIZE(PERSISTENCE_MODULES)
                || !PERSISTENCE_MODULES[module_idx].include_in_persistence(
                           anjay)) {
            anjay_log(DEBUG, _("Skipping persisted data with tag ") "%u",
                      (unsigned) tag);
            err = _anjay_persistence_frame_skip(frame, restore_ctx);
        } else if (restored[module_idx]) {
            anjay_log(ERROR, _("Duplicated ") "%s" _(" persistence frame"),
                      PERSISTENCE_MODULES[module_idx].name);
            err = avs_errno(AVS_EBADMSG);
        } else {
            restored[module_idx] = true;
            err = PERSISTENCE_MODULES[module_idx].restore(anjay, restore_ctx);
            if (avs_is_ok(err)) {
                err = _anjay_persistence_frame_finish(frame);
            }
        }
        if (avs_is_err(err)) {
            return err;
        }
    }
    for (size_t i = 0; i < AVS_ARRAY_SIZE(PERSISTENCE_MODULES); ++i) {
        if (!restored[i]) {
            anjay_log(WARNING, _("State of ") "%s" _(" wasn't restored"),
                      PERSISTENCE_MODULES[i].name);
        }
    }
    return AVS_OK;
}

typedef struct {
    anjay_persistence_frame_t frame;
    avs_persistence_context_t ctx;
} persistence_reader_t;

// The context refers to the frame, so the reader must not be moved or copied
// after initialization.
static void persistence_reader_init(persistence_reader_t *reader,
                                    avs_stream_t *stream) {
    _anjay_persistence_frame_init_reader(&reader->frame, stream);
    reader->ctx = avs_persistence_restore_context_create(
            _anjay_persistence_frame_stream(&reader->frame));
}

static avs_error_t open_persistence_stream_and_read_generation(
        const anjay_unlocked_t *anjay,
        anjay_persistence_location_t location,
        persistence_reader_t *reader,
        uint64_t *generation) {
    assert(anjay->persistence_open_cb);
    assert(anjay->persistence_close_cb);
    assert(reader);
    assert(generation);

    avs_stream_t *read_stream = NULL;
    avs_error_t err =
            anjay->persistence_open_cb(anjay->persistence_cb_arg, location,
                                       ANJAY_PERSISTENCE_OPEN_READ,
                                       &read_stream);
    if (avs_is_ok(err) && read_stream) {
        persistence_reader_init(reader, read_stream);
        if (avs_is_err(generation_number_restore(&reader->ctx, generation))
                || avs_is_err(_anjay_persistence_frame_finish(&reader->frame))
                || *generation == 0) {
            /* Close the stream and report a error */
            anjay_log(ERROR, _("Failed to read generation from location %s"),
                      location == ANJAY_PERSISTENCE_LOCATION_A ? "A" : "B");
            (void) anjay->persistence_close_cb(anjay->persistence_cb_arg,
                                               read_stream);
            // Clear the frame's stream pointer so it is not closed again.
            *reader = (persistence_reader_t) { 0 };
            err = avs_errno(AVS_EIO);
        } else {
            anjay_log(INFO,
                      _("Persistence file in location ") "%s" _(
                              " has generation: ") "%s",
                      location == ANJAY_PERSISTENCE_LOCATION_A ? "A" : "B",
                      AVS_UINT64_AS_STRING(*generation));
        }
    } else if (avs_is_err(err) && err.code == AVS_ENOENT) {
        anjay_log(WARNING,
                  _("Persistence file in location ") "%s" _(" missing"),
                  location == ANJAY_PERSISTENCE_LOCATION_A ? "A" : "B");
    } else {
        anjay_log(ERROR, _("Failed to open persistence file in location ") "%s",
                  location == ANJAY_PERSISTENCE_LOCATION_A ? "A" : "B");
    }

    if (avs_is_err(err)) {
        /**
         * An error could have happened after restoring the generation number
         * in _anjay_persistence_frame_finish(). In that case we need to make
         * sure that the generation returned from this function is inline
         * with the error code.
         */
        *generation = 0;
    }

    return err;
}

typedef struct anjay_persistence_restore_ctx {
    /* Information for primary persistence restore ctx */
    persistence_reader_t primary_reader;
    anjay_persistence_location_t primary_loc;
    avs_error_t primary_err;
    uint64_t primary_gen;

    /* Information for backup persistence restore ctx */
    persistence_reader_t backup_reader;
    anjay_persistence_location_t backup_loc;
    avs_error_t backup_err;
    uint64_t backup_gen;
} anjay_persistence_restore_ctx_t;

static avs_error_t
create_persistence_restore_ctx(const anjay_unlocked_t *anjay,
                               anjay_persistence_restore_ctx_t *restore_ctx) {
    assert(anjay->persistence_open_cb);
    assert(anjay->persistence_close_cb);
    assert(restore_ctx);

    avs_error_t err_A;
    avs_error_t err_B;
    uint64_t gen_A = 0;
    uint64_t gen_B = 0;

    memset(&restore_ctx->primary_reader, 0,
           sizeof(restore_ctx->primary_reader));
    memset(&restore_ctx->backup_reader, 0, sizeof(restore_ctx->backup_reader));

    persistence_reader_t reader_ctx_A = (persistence_reader_t) { 0 };
    persistence_reader_t reader_ctx_B = (persistence_reader_t) { 0 };

    err_A = open_persistence_stream_and_read_generation(
            anjay, ANJAY_PERSISTENCE_LOCATION_A, &reader_ctx_A, &gen_A);
    err_B = open_persistence_stream_and_read_generation(
            anjay, ANJAY_PERSISTENCE_LOCATION_B, &reader_ctx_B, &gen_B);
    if (gen_A == 0 && gen_B == 0) {
        /* We don't have a persistence file from which to restore the state */
        restore_ctx->primary_err = err_A;
        restore_ctx->backup_err = err_B;
        return avs_is_err(err_A) ? err_A : err_B;
    } else {
        if (gen_A >= gen_B) {
            restore_ctx->primary_loc = ANJAY_PERSISTENCE_LOCATION_A;
            restore_ctx->backup_loc = ANJAY_PERSISTENCE_LOCATION_B;

            restore_ctx->primary_reader = reader_ctx_A;
            restore_ctx->backup_reader = reader_ctx_B;

            restore_ctx->primary_err = err_A;
            restore_ctx->backup_err = err_B;

            restore_ctx->primary_gen = gen_A;
            restore_ctx->backup_gen = gen_B;
        } else if (gen_B > gen_A) {
            restore_ctx->primary_loc = ANJAY_PERSISTENCE_LOCATION_B;
            restore_ctx->backup_loc = ANJAY_PERSISTENCE_LOCATION_A;

            restore_ctx->primary_reader = reader_ctx_B;
            restore_ctx->backup_reader = reader_ctx_A;

            restore_ctx->primary_err = err_B;
            restore_ctx->backup_err = err_A;

            restore_ctx->primary_gen = gen_B;
            restore_ctx->backup_gen = gen_A;
        }
        restore_ctx->primary_reader.ctx.stream =
                _anjay_persistence_frame_stream(
                        &restore_ctx->primary_reader.frame);
        restore_ctx->backup_reader.ctx.stream = _anjay_persistence_frame_stream(
                &restore_ctx->backup_reader.frame);
        return restore_ctx->primary_err;
    }
}

static avs_error_t
persistence_restore_state_impl(anjay_unlocked_t *anjay,
                               persistence_reader_t *reader) {
    assert(reader);
    avs_persistence_context_t *restore_ctx = &reader->ctx;
    avs_error_t err;

    // Attribute Storage joins the DM transaction. EST handles its state
    // separately.
    const anjay_oid_t transaction_oids[] = {
        ANJAY_DM_OID_SECURITY,
        ANJAY_DM_OID_SERVER,
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
        ANJAY_DM_OID_ACCESS_CONTROL,
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    };

    // Restoration must own the outermost transaction and its snapshots.
    if (_anjay_dm_transaction_in_progress(anjay)) {
        err = avs_errno(AVS_EBUSY);
        goto finish;
    }
    if (avs_is_err((err = _anjay_dm_transaction_begin(anjay)))) {
        goto finish;
    }
    for (size_t i = 0; i < AVS_ARRAY_SIZE(transaction_oids); ++i) {
        const anjay_dm_installed_object_t *obj =
                _anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                             transaction_oids[i]);
        if (!obj) {
            anjay_log(WARNING,
                      _("Object /%") PRIu16 _(" is not registered, skipping"),
                      transaction_oids[i]);
        } else if (_anjay_dm_transaction_include_object(anjay, obj)) {
            err = avs_errno(AVS_ENOMEM);
            goto finish_transaction;
        }
    }

    if (avs_is_ok(err = restore_modules(anjay, &reader->frame, restore_ctx))
            && avs_is_ok(err = checksum_validate(restore_ctx))
            && avs_is_ok(
                       err = _anjay_persistence_frame_finish(&reader->frame))) {
        if (_anjay_dm_transaction_validate(anjay)
#    ifdef ANJAY_WITH_ATTR_STORAGE
                // attr storage is always persisted and restored
                || _anjay_attr_storage_transaction_validate(
                           &anjay->attr_storage)
#    endif // ANJAY_WITH_ATTR_STORAGE
        ) {
            err = avs_errno(AVS_EPROTO); // set error to enforce rollback
        }
    }
finish_transaction:
    // The regular finish helper would persist the restored state again.
    // Finish even after a read/include failure to release all snapshots.
    if (_anjay_dm_transaction_finish_without_validation(
                anjay, avs_is_ok(err) ? 0 : -1)) {
        err = avs_errno(AVS_EPROTO);
    }
finish:
    return err;
}

static avs_error_t
anjay_persistence_restore_state_unlocked(anjay_unlocked_t *anjay) {
    if (!persistence_enabled_unlocked(anjay)) {
        anjay_log(ERROR, _("All persistence callbacks must be configured"));
        return avs_errno(AVS_EINVAL);
    }

    avs_error_t cleanup_err = avs_errno(AVS_EINVAL);
    avs_error_t err;

    anjay_persistence_restore_ctx_t restore_ctx = { 0 };
    err = create_persistence_restore_ctx(anjay, &restore_ctx);
    if (avs_is_ok(err)) {
        if (avs_is_ok(err = persistence_restore_state_impl(
                              anjay, &restore_ctx.primary_reader))) {
            anjay->persistence_location = restore_ctx.primary_loc;
            anjay->persistence_generation = restore_ctx.primary_gen;
        } else if (avs_is_ok(restore_ctx.backup_err)) {
            anjay_log(WARNING,
                      _("Failed to restore Anjay state from primary "
                        "persistence, fallback to backup persistence file"));
            if (avs_is_ok(err = persistence_restore_state_impl(
                                  anjay, &restore_ctx.backup_reader))) {
                anjay->persistence_location = restore_ctx.backup_loc;
                anjay->persistence_generation = restore_ctx.backup_gen;
            }
        }

        if (avs_is_ok(err)) {
            anjay_log(INFO,
                      _("Anjay state restored from persistence, "
                        "generation ") "%s",
                      AVS_UINT64_AS_STRING(anjay->persistence_generation));
        } else {
            anjay_log(ERROR,
                      _("Failed to restore Anjay state from persistence"));
        }

#    ifdef ANJAY_WITH_ATTR_STORAGE
        // Schedule removal of nonexistent Attribute Storage entries after all
        // objects have been installed.
        if (avs_is_ok(err)) {
            err = _anjay_attr_storage_schedule_clear_nonexistent_entries(anjay);
        }
#    endif // ANJAY_WITH_ATTR_STORAGE

        cleanup_err = anjay->persistence_close_cb(
                anjay->persistence_cb_arg,
                restore_ctx.primary_reader.frame.raw);

        if (restore_ctx.backup_reader.frame.raw) {
            avs_error_t tmp_err = anjay->persistence_close_cb(
                    anjay->persistence_cb_arg,
                    restore_ctx.backup_reader.frame.raw);
            if (avs_is_ok(cleanup_err)) {
                cleanup_err = tmp_err;
            }
        }
    }
    return avs_is_err(err) ? err : cleanup_err;
}

avs_error_t anjay_persistence_restore_state(anjay_t *anjay_locked) {
    avs_error_t err = avs_errno(AVS_EINVAL);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    err = anjay_persistence_restore_state_unlocked(anjay);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    return err;
}

#    ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
static bool persistence_enabled(anjay_t *anjay) {
    bool enabled = false;
    ANJAY_MUTEX_LOCK(anjay_unlocked, anjay);
    enabled = persistence_enabled_unlocked(anjay_unlocked);
    ANJAY_MUTEX_UNLOCK(anjay);
    return enabled;
}

avs_error_t anjay_persistence_restore_legacy_state(
        anjay_t *anjay, anjay_restore_legacy_state_cb_t restore_cb, void *arg) {
    assert(restore_cb);
    assert(anjay);
    if (!persistence_enabled(anjay)) {
        anjay_log(ERROR, _("All persistence callbacks must be configured"));
        return avs_errno(AVS_EINVAL);
    }

    avs_error_t err = restore_cb(anjay, arg);
    if (avs_is_err(err)) {
        anjay_log(ERROR,
                  _("Failed to restore Anjay state from legacy persistence"));
        return err;
    }
    ANJAY_MUTEX_LOCK(anjay_unlocked, anjay);
    // Legacy restore functions clear "is_modified" flags in Anjay modules, so
    // we dont call persistence_needed() here.
    err = persistence_store(anjay_unlocked);
    ANJAY_MUTEX_UNLOCK(anjay);
    if (avs_is_err(err)) {
        anjay_log(ERROR, _("Failed to store Anjay state in new format"));
        return err;
    }
    anjay_log(INFO, _("Successfully restored Anjay state using legacy method"));

    return err;
}
#    endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
#endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE

#ifdef ANJAY_TEST
#    include "tests/core/anjay.c"
#endif // ANJAY_TEST
