/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    define _WIN32_WINNT \
        0x600 // minimum requirement: Windows NT 6.0 a.k.a. Vista
#    include <ws2tcpip.h>
#    undef ERROR
#else // _WIN32
#    include <netinet/in.h>
#endif // _WIN32

#include "demo.h"
#include "demo_args.h"
#include "demo_cmds.h"
#include "demo_utils.h"
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
#    include "firmware_update.h"
#endif // ANJAY_WITH_MODULE_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#    include "advanced_firmware_update.h"
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE

#include "objects.h"
#include <avsystem/commons/avs_url.h>

#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include <avsystem/coap/code.h>
#include <avsystem/commons/avs_base64.h>
#include <avsystem/commons/avs_errno.h>
#include <avsystem/commons/avs_memory.h>
#include <avsystem/commons/avs_stream_file.h>

#include <anjay/access_control.h>
#include <anjay/attr_storage.h>
#include <anjay/fw_update.h>

#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
#    include "../standalone/security/standalone_security.h"
#    include "../standalone/server/standalone_server.h"
#else // WITH_DEMO_USE_STANDALONE_OBJECTS
#    include <anjay/security.h>
#    include <anjay/server.h>
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS

#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
#    include <anjay/factory_provisioning.h>
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING

#ifdef ANJAY_WITH_LWM2M_GATEWAY
#    include "lwm2m_gateway.h"
#endif // ANJAY_WITH_LWM2M_GATEWAY

#include "net_traffic_interceptor.h"

#define MAX_PATH_STRING_SIZE_WO_PREFIX sizeof("/65535/65535/65535/65535")
#ifdef ANJAY_WITH_LWM2M_GATEWAY
// ANJAY_GATEWAY_MAX_PREFIX_LEN contains space for null-terminator, but since
// sizeof(...) already includes null-terminator, we use that one additional byte
// for the new leading '/' in path
#    define MAX_PATH_STRING_SIZE \
        MAX_PATH_STRING_SIZE_WO_PREFIX + ANJAY_GATEWAY_MAX_PREFIX_LEN
#else // ANJAY_WITH_LWM2M_GATEWAY
#    define MAX_PATH_STRING_SIZE MAX_PATH_STRING_SIZE_WO_PREFIX
#endif // ANJAY_WITH_LWM2M_GATEWAY

#ifdef AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG
#    define SSLKEYLOGFILE "/tmp/sslkey.log"
#endif // AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG

#ifdef AVS_COMMONS_WITH_MBEDTLS
#    include <mbedtls/ssl.h>
#    include <mbedtls/version.h>
#endif // AVS_COMMONS_WITH_MBEDTLS

#ifdef AVS_COMMONS_WITH_OPENSSL
#    include <openssl/opensslconf.h>
#    include <openssl/opensslv.h>
#endif // AVS_COMMONS_WITH_OPENSSL

static int security_object_reload(anjay_demo_t *demo) {
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
    standalone_security_object_purge(demo->security_obj_ptr);
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
    anjay_security_object_purge(demo->anjay);
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
    const server_connection_args_t *args = demo->connection_args;
    const server_entry_t *server;
    DEMO_FOREACH_SERVER_ENTRY(server, args) {
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
        standalone_security_instance_t instance;
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
        anjay_security_instance_t instance;
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
        memset(&instance, 0, sizeof(instance));
        instance.ssid = ANJAY_SSID_ANY;
        if ((instance.bootstrap_server = server->is_bootstrap)) {
#ifdef ANJAY_WITH_BOOTSTRAP
            instance.client_holdoff_s = args->bootstrap_holdoff_s;
            instance.bootstrap_timeout_s = args->bootstrap_timeout_s;
#endif // ANJAY_WITH_BOOTSTRAP
        } else {
            instance.client_holdoff_s = -1;
            instance.bootstrap_timeout_s = -1;
            instance.ssid = server->id;
        }
        static const char SECURE_PREFIX[] = "coaps";
        if (server->uri
                && strncmp(server->uri, SECURE_PREFIX, strlen(SECURE_PREFIX))
                               == 0) {
            instance.security_mode = args->security_mode;
        } else {
            instance.security_mode = ANJAY_SECURITY_NOSEC;
        }

        /**
         * Note: we can assign pointers by value, as @ref
         * anjay_security_object_add_instance will make a deep copy by itself.
         */
        instance.server_uri = server->uri;
        if (instance.security_mode != ANJAY_SECURITY_EST
                || server->is_bootstrap) {
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
            if (args->public_cert.desc.source != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                instance.public_cert = args->public_cert;
            } else if (args->psk_identity.desc.source
                       != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                instance.psk_identity = args->psk_identity;
            } else
#endif // ANJAY_WITH_SECURITY_STRUCTURED
            {
                instance.public_cert_or_psk_identity =
                        args->public_cert_or_psk_identity;
                instance.public_cert_or_psk_identity_size =
                        args->public_cert_or_psk_identity_size;
            }
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
            if (args->private_key.desc.source != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                instance.private_key = args->private_key;
            } else if (args->psk_key.desc.source
                       != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                instance.psk_key = args->psk_key;
            } else
#endif // ANJAY_WITH_SECURITY_STRUCTURED
            {
                instance.private_cert_or_psk_key =
                        args->private_cert_or_psk_key;
                instance.private_cert_or_psk_key_size =
                        args->private_cert_or_psk_key_size;
            }
        }
        instance.server_public_key = args->server_public_key;
        instance.server_public_key_size = args->server_public_key_size;
#ifdef ANJAY_WITH_LWM2M11
        instance.server_name_indication = server->sni;
        instance.certificate_usage =
                (const uint8_t *) &server->certificate_usage;
#endif // ANJAY_WITH_LWM2M11

        anjay_iid_t iid = server->security_iid;
        if (
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
                    standalone_security_object_add_instance(
                            demo->security_obj_ptr, &instance, &iid)
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
                    anjay_security_object_add_instance(demo->anjay, &instance,
                                                       &iid)
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
        ) {
            demo_log(ERROR, "Cannot add Security Instance");
            return -1;
        }
    }
    return 0;
}

static int server_object_reload(anjay_demo_t *demo) {
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
    standalone_server_object_purge(demo->server_obj_ptr);
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
    anjay_server_object_purge(demo->anjay);
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
    const server_entry_t *server;
    DEMO_FOREACH_SERVER_ENTRY(server, demo->connection_args) {
        if (server->is_bootstrap) {
            continue;
        }

#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
        const standalone_server_instance_t instance =
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
        const anjay_server_instance_t instance =
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
                {
                    .ssid = server->id,
                    .lifetime = demo->connection_args->lifetime,
                    .default_min_period = -1,
                    .default_max_period = -1,
                    .disable_timeout = -1,
                    .binding = server->binding_mode,
                    .notification_storing = true,
#ifdef ANJAY_WITH_LWM2M11
                    .initial_registration_delay_timer =
                            (server->initial_registration_delay_timer > 0
                                     ? &server->initial_registration_delay_timer
                                     : NULL),
                    .communication_retry_count =
                            (server->retry_count > 0 ? &server->retry_count
                                                     : NULL),
                    .communication_retry_timer =
                            (server->retry_timer > 0 ? &server->retry_timer
                                                     : NULL),
                    .communication_sequence_retry_count =
                            (server->sequence_retry_count > 0
                                     ? &server->sequence_retry_count
                                     : NULL),
                    .communication_sequence_delay_timer =
                            (server->sequence_delay_timer > 0
                                     ? &server->sequence_delay_timer
                                     : NULL),
                    .preferred_transport = '\0',
#endif // ANJAY_WITH_LWM2M11
                };
        anjay_iid_t iid = server->server_iid;
        if (
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
                    standalone_server_object_add_instance(demo->server_obj_ptr,
                                                          &instance, &iid)
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
                    anjay_server_object_add_instance(demo->anjay, &instance,
                                                     &iid)
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
        ) {
            demo_log(ERROR, "Cannot add Server Instance");
            return -1;
        }
    }
    return 0;
}

const anjay_dm_object_def_t **demo_find_object(anjay_demo_t *demo,
                                               anjay_oid_t oid) {
    AVS_LIST(anjay_demo_object_t) object;
    AVS_LIST_FOREACH(object, demo->objects) {
        if ((*object->obj_ptr)->oid == oid) {
            return object->obj_ptr;
        }
    }
    return NULL;
}

void demo_reload_servers(anjay_demo_t *demo) {
    if (security_object_reload(demo) || server_object_reload(demo)) {
        demo_log(ERROR, "Error while adding new server objects");
        exit(-1);
    }
}

#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)    \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)
static avs_error_t demo_persistence_open(void *arg,
                                         anjay_persistence_location_t location,
                                         anjay_persistence_open_mode_t mode,
                                         avs_stream_t **out_stream) {
    *out_stream = NULL;
    if (location != ANJAY_PERSISTENCE_LOCATION_A
            && location != ANJAY_PERSISTENCE_LOCATION_B) {
        return avs_errno(AVS_EINVAL);
    }
    if (mode != ANJAY_PERSISTENCE_OPEN_READ
            && mode != ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE) {
        return avs_errno(AVS_EINVAL);
    }
    anjay_demo_t *demo = (anjay_demo_t *) arg;
    const char *filename =
            location == ANJAY_PERSISTENCE_LOCATION_A ? "state-a" : "state-b";
    size_t base_size = strlen(demo->persistence_dir);
    bool needs_separator =
            !base_size || demo->persistence_dir[base_size - 1] != '/';
    if (base_size > SIZE_MAX - sizeof("/state-a")) {
        return avs_errno(AVS_ENOMEM);
    }
    size_t path_size = base_size + sizeof("/state-a");
    char *path = (char *) avs_malloc(path_size);
    if (!path) {
        return avs_errno(AVS_ENOMEM);
    }
    snprintf(path, path_size, "%s%s%s", demo->persistence_dir,
             needs_separator ? "/" : "", filename);
    errno = 0;
    *out_stream =
            avs_stream_file_create(path, mode == ANJAY_PERSISTENCE_OPEN_READ
                                                 ? AVS_STREAM_FILE_READ
                                                 : AVS_STREAM_FILE_WRITE);
    avs_error_t err =
            *out_stream ? AVS_OK
                        : avs_errno(errno == ENOENT ? AVS_ENOENT : AVS_EIO);
    avs_free(path);
    return err;
}

static avs_error_t demo_persistence_close(void *arg, avs_stream_t *stream) {
    (void) arg;
    // The stream owns the storage resource, so closing it completes the store.
    return avs_stream_cleanup(&stream);
}

static void demo_persistence_failure(void *arg) {
    (void) arg;
    demo_log(ERROR, "Persistence failed. Shutting down the demo.");
    exit(EXIT_FAILURE);
}
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)

static void demo_delete(anjay_demo_t *demo) {
    avs_sched_del(&demo->notify_time_dependent_job);

    if (demo->schedule_update_on_exit) {
        demo_log(INFO, "forced registration update on exit");
        if (demo->anjay) {
            anjay_schedule_registration_update(demo->anjay, ANJAY_SSID_ANY);
        } else {
            demo_log(INFO, "Anjay object not created, skipping");
        }
    }

#ifdef ANJAY_WITH_LWM2M_GATEWAY
    lwm2m_gateway_cleanup(demo->anjay);
#endif // ANJAY_WITH_LWM2M_GATEWAY
    if (demo->anjay) {
        anjay_delete(demo->anjay);
    }
    AVS_LIST_CLEAR(&demo->objects) {
        demo->objects->release_func(demo->objects->obj_ptr);
    }
    AVS_LIST_CLEAR(&demo->installed_objects_update_handlers);
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    firmware_update_destroy(&demo->fw_update);
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    advanced_firmware_update_uninstall(demo->advanced_fw_update_logic_table);
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
    sw_mgmt_update_destroy(demo->sw_mgmt_table);
#endif // ANJAY_WITH_MODULE_SW_MGMT
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
    standalone_server_object_cleanup(demo->server_obj_ptr);
    standalone_security_object_cleanup(demo->security_obj_ptr);
    demo->server_obj_ptr = NULL;
    demo->security_obj_ptr = NULL;
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS

    AVS_LIST_CLEAR(&demo->allocated_buffers);

#ifdef WITH_DEMO_TRAFFIC_INTERCEPTOR
    (void) interceptor_deinit();
#endif // WITH_DEMO_TRAFFIC_INTERCEPTOR
    avs_free(demo);
}

#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
static bool has_bootstrap_server(anjay_demo_t *demo) {
    const server_entry_t *server;
    DEMO_FOREACH_SERVER_ENTRY(server, demo->connection_args) {
        if (server->is_bootstrap) {
            return true;
        }
    }
    return false;
}

static size_t count_non_bootstrap_servers(anjay_demo_t *demo) {
    size_t result = 0;
    const server_entry_t *server;
    DEMO_FOREACH_SERVER_ENTRY(server, demo->connection_args) {
        if (!server->is_bootstrap) {
            ++result;
        }
    }
    return result;
}

static int add_default_access_entries(anjay_demo_t *demo) {
    if (has_bootstrap_server(demo) || count_non_bootstrap_servers(demo) <= 1) {
        // ACLs are not necessary
        return 0;
    }

    const server_entry_t *server;
    DEMO_FOREACH_SERVER_ENTRY(server, demo->connection_args) {
        if (anjay_access_control_set_acl(demo->anjay, DEMO_OID_SERVER,
                                         server->server_iid, server->id,
                                         ANJAY_ACCESS_MASK_READ
                                                 | ANJAY_ACCESS_MASK_WRITE
                                                 | ANJAY_ACCESS_MASK_EXECUTE)) {
            return -1;
        }
    }

    int result = 0;
    AVS_LIST(anjay_demo_object_t) object;
    AVS_LIST_FOREACH(object, demo->objects) {
        if ((*object->obj_ptr)->oid == DEMO_OID_SECURITY
                || (*object->obj_ptr)->oid == DEMO_OID_SERVER) {
            continue;
        }
        AVS_LIST(anjay_iid_t) iids = NULL;
        result = object->get_instances_func(object->obj_ptr, &iids);
        AVS_LIST_CLEAR(&iids) {
            if (!result) {
                result = anjay_access_control_set_acl(
                        demo->anjay,
                        (*object->obj_ptr)->oid,
                        *iids,
                        ANJAY_SSID_ANY,
                        ANJAY_ACCESS_MASK_READ | ANJAY_ACCESS_MASK_WRITE
                                | ANJAY_ACCESS_MASK_EXECUTE);
            }
        }
    }

    return result;
}

static int add_access_entries(anjay_demo_t *demo,
                              const cmdline_args_t *cmdline_args) {
    const AVS_LIST(access_entry_t) it;
    AVS_LIST_FOREACH(it, cmdline_args->access_entries) {
        if (anjay_access_control_set_acl(demo->anjay, it->oid, it->iid,
                                         it->ssid, it->mask)) {
            return -1;
        }
    }
    return 0;
}
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

static const char *derive_binding_mode_from_uri(const char *uri) {
    static const struct {
        const char *prefix;
        const char *mode;
    } mode_dict[] = {
        { "coap+tcp://", "T" },
        { "coaps+tcp://", "T" },
        { "coap://", "U" },
        { "coaps://", "U" },
    };

    for (size_t i = 0; i < AVS_ARRAY_SIZE(mode_dict); i++) {
        if (strncmp(mode_dict[i].prefix, uri, strlen(mode_dict[i].prefix))
                == 0) {
            return mode_dict[i].mode;
        }
    }

    return "U";
}

// ANJAY_WITH_EST_ENGINE_SUPPORT

static int get_single_instance(const anjay_dm_object_def_t **obj_ptr,
                               AVS_LIST(anjay_iid_t) *out) {
    (void) obj_ptr;
    assert(!*out);
    if (!(*out = AVS_LIST_NEW_ELEMENT(anjay_iid_t))) {
        demo_log(ERROR, "out of memory");
        return -1;
    }
    **out = 0;
    return 0;
}

static int
install_object(anjay_demo_t *demo,
               const anjay_dm_object_def_t **obj_ptr,
               anjay_demo_object_get_instances_t *get_instances_func,
               anjay_demo_object_notify_t *time_dependent_notify_func,
               anjay_demo_object_deleter_t *release_func) {
    if (!obj_ptr) {
        return -1;
    }

    AVS_LIST(anjay_demo_object_t) *object_entry =
            AVS_LIST_APPEND_PTR(&demo->objects);
    assert(object_entry && !*object_entry);
    *object_entry = AVS_LIST_NEW_ELEMENT(anjay_demo_object_t);
    if (!*object_entry) {
        release_func(obj_ptr);
        return -1;
    }

    if (anjay_register_object(demo->anjay, obj_ptr)) {
        release_func(obj_ptr);
        AVS_LIST_DELETE(object_entry);
        return -1;
    }

    (*object_entry)->obj_ptr = obj_ptr;
    (*object_entry)->get_instances_func =
            (get_instances_func ? get_instances_func : get_single_instance);
    (*object_entry)->time_dependent_notify_func = time_dependent_notify_func;
    (*object_entry)->release_func = release_func;
    return 0;
}

static int
add_installed_object_update_handler(anjay_demo_t *demo,
                                    anjay_update_handler_t *handler) {
    assert(demo);

    AVS_LIST(anjay_update_handler_t *) *handler_entry =
            AVS_LIST_APPEND_PTR(&demo->installed_objects_update_handlers);
    assert(handler_entry && !*handler_entry);
    *handler_entry = AVS_LIST_NEW_ELEMENT(anjay_update_handler_t *);
    **handler_entry = handler;

    return 0;
}

static void reschedule_notify_time_dependent(anjay_demo_t *demo);

static void notify_time_dependent_job(avs_sched_t *sched,
                                      const void *demo_ptr) {
    (void) sched;
    anjay_demo_t *demo = *(anjay_demo_t *const *) demo_ptr;
    anjay_demo_object_t *object;
    AVS_LIST_FOREACH(object, demo->objects) {
        if (object->time_dependent_notify_func) {
            object->time_dependent_notify_func(demo->anjay, object->obj_ptr);
        }
    }
    anjay_update_handler_t **update_handler;
    AVS_LIST_FOREACH(update_handler, demo->installed_objects_update_handlers) {
        (*update_handler)(demo->anjay);
    }
    reschedule_notify_time_dependent(demo);
}

static void reschedule_notify_time_dependent(anjay_demo_t *demo) {
    avs_time_real_t now = avs_time_real_now();
    avs_time_real_t next_full_second = {
        .since_real_epoch = {
            .seconds = now.since_real_epoch.seconds + 1,
            .nanoseconds = 0
        }
    };
    if (AVS_SCHED_DELAYED(anjay_get_scheduler(demo->anjay),
                          &demo->notify_time_dependent_job,
                          avs_time_real_diff(next_full_second, now),
                          notify_time_dependent_job, &demo, sizeof(demo))) {
        demo_log(ERROR, "Could not reschedule notify_time_dependent_job");
    }
}

// !defined(ANJAY_WITH_CONN_STATUS_API)

#ifdef ANJAY_WITH_CONN_STATUS_API
static void
server_connection_status_change_callback(void *demo_,
                                         anjay_t *anjay,
                                         anjay_ssid_t ssid,
                                         anjay_server_conn_status_t status) {
    (void) demo_;
    (void) anjay;
    demo_log(INFO, "Current status of the server with SSID %d is: %s", ssid,
             translate_server_connection_status_enum_to_str(status));
}
#endif // ANJAY_WITH_CONN_STATUS_API

#ifdef ANJAY_WITH_SSL_ERROR_API
static void ssl_error_callback(void *demo_,
                               anjay_t *anjay,
                               anjay_ssid_t ssid,
                               avs_error_t err) {
    (void) demo_;
    (void) anjay;
    demo_log(ERROR,
             "SSL error from server with SSID=%" PRIu16 ": category=%" PRIu16
             ", code=%" PRIu16,
             ssid, err.category, err.code);
}
#endif // ANJAY_WITH_SSL_ERROR_API

static void server_communication_error_callback(void *demo_,
                                                anjay_t *anjay,
                                                anjay_ssid_t ssid,
                                                uint8_t code) {
    (void) demo_;
    (void) anjay;
    demo_log(ERROR,
             "Server Communication error from server with SSID=%" PRIu16
             ": code=%s",
             ssid, AVS_COAP_CODE_STRING(code));
}

static void confirmable_notification_status_callback(
        anjay_t *anjay,
        anjay_ssid_t ssid,
        const anjay_uri_path_t *observation_paths,
        const size_t paths_count,
        avs_error_t err) {
    (void) anjay;

    if (avs_is_err(err)) {
        demo_log(WARNING,
                 "confirmable_notification_status_callback: There was some "
                 "error during receiving acknowledgement/sending notification "
                 "for server SSID %" PRIu16 ", paths count %zu:",
                 ssid, paths_count);
    } else {
        demo_log(INFO,
                 "confirmable_notification_status_callback: Acknowledgement "
                 "for notification was received for server SSID %" PRIu16
                 ", paths count %zu:",
                 ssid, paths_count);
    }

    char path[MAX_PATH_STRING_SIZE];
    char *path_ptr = path;
    int result;
    for (size_t i = 0; i < paths_count; i++) {
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        if (observation_paths[i].prefix[0] != '\0') {
            result = avs_simple_snprintf(path, ANJAY_GATEWAY_MAX_PREFIX_LEN + 1,
                                         "/%s", observation_paths[i].prefix);
            assert(result >= 0);
            path_ptr += result;
        }
#endif // ANJAY_WITH_LWM2M_GATEWAY
        if (observation_paths[i].ids[0] == ANJAY_ID_INVALID) {
            result = avs_simple_snprintf(path_ptr,
                                         MAX_PATH_STRING_SIZE_WO_PREFIX, "/");
        } else if (observation_paths[i].ids[1] == ANJAY_ID_INVALID) {
            result = avs_simple_snprintf(path_ptr,
                                         MAX_PATH_STRING_SIZE_WO_PREFIX, "/%d",
                                         observation_paths[i].ids[0]);
        } else if (observation_paths[i].ids[2] == ANJAY_ID_INVALID) {
            result = avs_simple_snprintf(path_ptr,
                                         MAX_PATH_STRING_SIZE_WO_PREFIX,
                                         "/%d/%d", observation_paths[i].ids[0],
                                         observation_paths[i].ids[1]);
        } else if (observation_paths[i].ids[3] == ANJAY_ID_INVALID) {
            result = avs_simple_snprintf(
                    path_ptr, MAX_PATH_STRING_SIZE_WO_PREFIX, "/%d/%d/%d",
                    observation_paths[i].ids[0], observation_paths[i].ids[1],
                    observation_paths[i].ids[2]);
        } else {
            result = avs_simple_snprintf(
                    path_ptr, MAX_PATH_STRING_SIZE, "/%d/%d/%d/%d",
                    observation_paths[i].ids[0], observation_paths[i].ids[1],
                    observation_paths[i].ids[2], observation_paths[i].ids[3]);
        }
        assert(result >= 0);
        demo_log(INFO, "confirmable_notification_status_callback: %s", path);
    }
}

#if defined(AVS_COMMONS_STREAM_WITH_FILE)               \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) \
        && !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)
static avs_error_t restore_legacy_persistence_files(anjay_t *anjay, void *arg) {
    const anjay_demo_t *demo = (const anjay_demo_t *) arg;
    const char *path = demo->legacy_dm_persistence_file;
    avs_stream_t *data = avs_stream_file_create(path, AVS_STREAM_FILE_READ);
    avs_error_t err = avs_errno(AVS_EIO);
    if (!data) {
        demo_log(ERROR, "Cannot open legacy data model file %s", path);
        goto finish;
    }
    if (avs_is_err((err = anjay_security_object_restore_legacy(anjay, data)))) {
        demo_log(ERROR, "Cannot restore Security Object from %s", path);
        goto finish;
    }
    if (avs_is_err((err = anjay_server_object_restore_legacy(anjay, data)))) {
        demo_log(ERROR, "Cannot restore Server Object from %s", path);
        goto finish;
    }
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    if (avs_is_err((err = anjay_access_control_restore_legacy(anjay, data)))) {
        demo_log(ERROR, "Cannot restore Access Control Object from %s", path);
        goto finish;
    }
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    if (avs_is_err((err = avs_stream_cleanup(&data)))) {
        demo_log(ERROR, "Cannot close legacy data model file %s", path);
        goto finish;
    }
    demo_log(DEBUG, "Restored legacy data model from %s", path);
#    ifdef ANJAY_WITH_ATTR_STORAGE
    if (demo->legacy_attr_storage_file) {
        path = demo->legacy_attr_storage_file;
        data = avs_stream_file_create(path, AVS_STREAM_FILE_READ);
        if (!data) {
            demo_log(ERROR, "Cannot open legacy attribute storage file %s",
                     path);
            err = avs_errno(AVS_EIO);
            goto finish;
        }
        if (avs_is_err(
                    (err = anjay_attr_storage_restore_legacy(anjay, data)))) {
            demo_log(ERROR, "Cannot restore attribute storage from %s", path);
            goto finish;
        }
    }
#    endif // ANJAY_WITH_ATTR_STORAGE
finish:
    if (data) {
        err = avs_stream_cleanup(&data);
        if (avs_is_err(err)) {
            demo_log(ERROR, "Cannot close legacy persistence file %s", path);
        }
    }

    if (avs_is_ok(err)) {
        demo_log(DEBUG, "Restored legacy persistence files");
    }
    return err;
}
#endif // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) &&
       // !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)

static int demo_init(anjay_demo_t *demo, cmdline_args_t *cmdline_args) {
    demo->allocated_buffers = cmdline_args->allocated_buffers;
    cmdline_args->allocated_buffers = NULL;

    for (size_t i = 0; i < MAX_SERVERS; ++i) {
        server_entry_t *entry = &cmdline_args->connection_args.servers[i];
        if (entry->uri == NULL) {
            break;
        }

        const char *derived_binding_mode =
                derive_binding_mode_from_uri(entry->uri);
        if (entry->binding_mode == NULL) {
            entry->binding_mode = derived_binding_mode;
        } else if (entry->binding_mode[0] != derived_binding_mode[0]
                   && (strcmp(derived_binding_mode, "U"))) {
            demo_log(ERROR,
                     "Provided binding mode is incompatible with the URI");
            return -1;
        }
    }

    anjay_configuration_t config = {
        .endpoint_name = cmdline_args->endpoint_name,
        .udp_listen_port = cmdline_args->udp_listen_port,
        .dtls_version = cmdline_args->dtls_version,
        .in_buffer_size = (size_t) cmdline_args->inbuf_size,
        .out_buffer_size = (size_t) cmdline_args->outbuf_size,
        .msg_cache_size = &cmdline_args->msg_cache_size,
#ifndef IP_MTU
        .socket_config = {
            .forced_mtu = 1492
        },
#endif
        .confirmable_notifications = cmdline_args->confirmable_notifications,
        .disable_legacy_server_initiated_bootstrap =
                cmdline_args->disable_legacy_server_initiated_bootstrap,
        .udp_tx_params = &cmdline_args->tx_params,
        .udp_dtls_hs_tx_params = &cmdline_args->dtls_hs_tx_params,
        .stored_notification_limit = cmdline_args->stored_notification_limit,
        .prefer_hierarchical_formats =
                cmdline_args->prefer_hierarchical_formats,
        .use_connection_id = cmdline_args->use_connection_id,
        .update_immediately_on_dm_change =
                cmdline_args->update_immediately_on_dm_change,
        .enable_self_notify = cmdline_args->enable_self_notify,
        .connection_error_is_registration_failure =
                cmdline_args->connection_error_is_registration_failure,
        .default_tls_ciphersuites = {
            .ids = cmdline_args->default_ciphersuites,
            .num_ids = cmdline_args->default_ciphersuites_count
        },
#ifdef ANJAY_WITH_LWM2M11
        .lwm2m_version_config = &cmdline_args->lwm2m_version_config,
        .rebuild_client_cert_chain = cmdline_args->rebuild_client_cert_chain,
#endif // ANJAY_WITH_LWM2M11
        .confirmable_notification_status_cb =
                confirmable_notification_status_callback,
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        .coap_tcp_request_timeout = cmdline_args->tcp_request_timeout,
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
#ifdef ANJAY_WITH_CONN_STATUS_API
        .server_connection_status_cb = server_connection_status_change_callback,
        .server_connection_status_cb_arg = demo,
#endif // ANJAY_WITH_CONN_STATUS_API
#ifdef ANJAY_WITH_SSL_ERROR_API
        .ssl_error_cb = ssl_error_callback,
        .ssl_error_cb_arg = demo,
#endif // ANJAY_WITH_SSL_ERROR_API
        .server_communication_error_cb = server_communication_error_callback,
        .server_communication_error_cb_arg = demo,
#ifdef ANJAY_WITH_COAP_DOWNLOAD
        .coap_downloader_retry_count =
                cmdline_args->coap_downloader_retry_count,
        .coap_downloader_retry_delay = cmdline_args->coap_downloader_retry_delay
#endif // ANJAY_WITH_COAP_DOWNLOAD
    };

    // ANJAY_WITH_EST_ENGINE_SUPPORT

#ifdef ANJAY_WITH_LWM2M11
    if (cmdline_args->pkix_trust_store) {
        struct stat st;
        if (!stat(cmdline_args->pkix_trust_store, &st) && S_ISDIR(st.st_mode)) {
            config.trust_store_certs =
                    avs_crypto_certificate_chain_info_from_path(
                            cmdline_args->pkix_trust_store);
        } else {
            config.trust_store_certs =
                    avs_crypto_certificate_chain_info_from_file(
                            cmdline_args->pkix_trust_store);
        }
    }
#endif // ANJAY_WITH_LWM2M11

#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    const avs_net_security_info_t *fw_security_info_ptr = NULL;
    if (cmdline_args->fw_security_info.mode != (avs_net_security_mode_t) -1) {
        fw_security_info_ptr = &cmdline_args->fw_security_info;
    }
#endif // ANJAY_WITH_MODULE_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    const avs_net_security_info_t *advanced_fw_security_info_ptr = NULL;
    if (cmdline_args->advanced_fw_security_info.mode
            != (avs_net_security_mode_t) -1) {
        advanced_fw_security_info_ptr =
                &cmdline_args->advanced_fw_security_info;
    }
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE

#if defined(ANJAY_WITH_MODULE_SW_MGMT) && defined(ANJAY_WITH_DOWNLOADER)
    avs_net_security_info_t *sw_mgmt_security_info_ptr = NULL;
    if (cmdline_args->sw_mgmt_security_info.mode
            != (avs_net_security_mode_t) -1) {
        sw_mgmt_security_info_ptr = &cmdline_args->sw_mgmt_security_info;
    }
#endif // defined(ANJAY_WITH_MODULE_SW_MGMT) && defined(ANJAY_WITH_DOWNLOADER)

    demo->connection_args = &cmdline_args->connection_args;
#ifdef AVS_COMMONS_STREAM_WITH_FILE
#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
    demo->legacy_attr_storage_file = cmdline_args->legacy_attr_storage_file;
#    endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
           // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#    ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    demo->persistence_dir = cmdline_args->persistence_dir;
#        ifndef WITH_DEMO_USE_STANDALONE_OBJECTS
    if (demo->persistence_dir) {
        config.persistence_open_cb = demo_persistence_open;
        config.persistence_close_cb = demo_persistence_close;
        config.persistence_cb_arg = demo;
        config.persistence_failure_cb = demo_persistence_failure;
    }
#        endif // WITH_DEMO_USE_STANDALONE_OBJECTS
#        ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
    demo->legacy_dm_persistence_file = cmdline_args->legacy_dm_persistence_file;
#        endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
#    endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE
               // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
#endif         // AVS_COMMONS_STREAM_WITH_FILE
    { demo->anjay = anjay_new(&config); }
    if (!demo->anjay
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
            || anjay_access_control_install(demo->anjay)
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    ) {
        return -1;
    }

    demo->event_loop_with_error_handling =
            cmdline_args->event_loop_with_error_handling;

    if (
#ifdef WITH_DEMO_USE_STANDALONE_OBJECTS
                !(demo->security_obj_ptr =
                          standalone_security_object_install(demo->anjay))
                    || !(demo->server_obj_ptr =
                                 standalone_server_object_install(demo->anjay))
#else  // WITH_DEMO_USE_STANDALONE_OBJECTS
                anjay_security_object_install(demo->anjay)
                    || anjay_server_object_install(demo->anjay)
#endif // WITH_DEMO_USE_STANDALONE_OBJECTS
#ifdef ANJAY_WITH_MODULE_IPSO_OBJECTS
                    || install_accelerometer_object(demo->anjay)
                    || add_installed_object_update_handler(
                               demo, accelerometer_update_handler)
                    || install_push_button_object(demo->anjay)
                    || install_temperature_object(demo->anjay)
                    || add_installed_object_update_handler(
                               demo, temperature_update_handler)
#endif // ANJAY_WITH_MODULE_IPSO_OBJECTS
                    || install_object(
                               demo,
                               location_object_create(
                                       cmdline_args->latitude,
                                       cmdline_args->longitude,
                                       cmdline_args->location_values_provided),
                               NULL, location_notify_time_dependent,
                               location_object_release)
                    || install_object(
                               demo,
                               cell_connectivity_diagnostics_object_create(
                                       &cmdline_args
                                                ->cell_connectivity_diagnostics_args),
                               NULL, NULL,
                               cell_connectivity_diagnostics_object_release)
                    || install_object(demo, apn_conn_profile_object_create(),
                                      apn_conn_profile_get_instances, NULL,
                                      apn_conn_profile_object_release)
                    || install_object(
                               demo, binary_app_data_container_object_create(),
                               binary_app_data_container_get_instances, NULL,
                               binary_app_data_container_object_release)
                    || install_object(
                               demo, cell_connectivity_object_create(demo),
                               NULL, NULL, cell_connectivity_object_release)
                    || install_object(
                               demo,
                               cm_object_create(
                                       cmdline_args->network_bearer,
                                       cmdline_args->location_area_code,
                                       cmdline_args
                                               ->cell_connectivity_diagnostics_args
                                               .mcc,
                                       cmdline_args
                                               ->cell_connectivity_diagnostics_args
                                               .mnc,
                                       cmdline_args
                                               ->cell_connectivity_diagnostics_args
                                               .serving_cell_id),
                               NULL, cm_notify_time_dependent,
                               cm_object_release)
                    || install_object(demo, cs_object_create(), NULL, NULL,
                                      cs_object_release)
                    || install_object(
                               demo, download_diagnostics_object_create(), NULL,
                               NULL, download_diagnostics_object_release)
                    || install_object(demo,
                                      device_object_create(
                                              cmdline_args->endpoint_name),
                                      NULL, device_notify_time_dependent,
                                      device_object_release)
                    || install_object(demo, ext_dev_info_object_create(), NULL,
                                      ext_dev_info_notify_time_dependent,
                                      ext_dev_info_object_release)
                    || install_object(demo, geopoints_object_create(demo),
                                      geopoints_get_instances,
                                      geopoints_notify_time_dependent,
                                      geopoints_object_release)
#ifndef _WIN32
                    || install_object(demo, ip_ping_object_create(), NULL, NULL,
                                      ip_ping_object_release)
#endif // _WIN32
                    || install_object(
                               demo, test_object_create(), test_get_instances,
                               test_notify_time_dependent, test_object_release)
                    || install_object(demo, portfolio_object_create(),
                                      portfolio_get_instances, NULL,
                                      portfolio_object_release)
                    || install_object(demo, event_log_object_create(), NULL,
                                      NULL, event_log_object_release)) {
        return -1;
    }
#ifdef ANJAY_WITH_LWM2M_GATEWAY
    if (cmdline_args->lwm2m_gateway_enabled) {
        if (lwm2m_gateway_setup(demo->anjay)) {
            return -1;
        }
    }
#endif // ANJAY_WITH_LWM2M_GATEWAY

    bool dm_persistence_restored = false;
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)    \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)

    avs_error_t err = avs_errno(AVS_ENOENT);
    if (cmdline_args->persistence_dir) {
        err = anjay_persistence_restore_state(demo->anjay);
#    ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
        if (avs_is_err(err) && demo->legacy_dm_persistence_file) {
            demo_log(WARNING,
                     "Cannot restore current persistence; trying legacy files");
            err = anjay_persistence_restore_legacy_state(
                    demo->anjay, restore_legacy_persistence_files, demo);
        }
#    endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
        if (avs_is_err(err)) {
            demo_log(ERROR, "Cannot restore data model from persistence");
        } else {
            dm_persistence_restored = true;
        }
    }
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // !defined(WITH_DEMO_USE_STANDALONE_OBJECTS)

    if (!dm_persistence_restored) {
        if (!cmdline_args->connection_args.servers[0].uri
#ifdef AVS_COMMONS_STREAM_WITH_FILE
#    ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
                && !cmdline_args->provisioning_file
#    endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
#endif     // AVS_COMMONS_STREAM_WITH_FILE
        ) {
            demo_log(ERROR,
                     "Cannot start without restored state, a server URI, "
                     "or a provisioning file");
            return -1;
        }
        demo_reload_servers(demo);

#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        if (cmdline_args->provisioning_file) {
            avs_stream_t *data =
                    avs_stream_file_create(cmdline_args->provisioning_file,
                                           AVS_STREAM_FILE_READ);
            avs_error_t provisioning_err = AVS_OK;
            if (!data) {
                provisioning_err = avs_errno(AVS_EIO);
            } else {
                provisioning_err = anjay_factory_provision(demo->anjay, data);
                avs_stream_cleanup(&data);
            }
            if (avs_is_err(provisioning_err)) {
                demo_log(ERROR, "Cannot provision client from file %s",
                         cmdline_args->provisioning_file);
                return -1;
            }
            demo_log(DEBUG, "Factory provisioning complete");
        }
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
    }

#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    // Install Firmware Update Object at the end, because installed Device
    // Object and Server Object's instances may be needed.
    if (firmware_update_install(demo->anjay, &demo->fw_update,
                                cmdline_args->fw_updated_marker_path,
                                fw_security_info_ptr,
#    ifdef ANJAY_WITH_COAP_DOWNLOAD
                                cmdline_args->fwu_tx_params_modified
                                        ? &cmdline_args->fwu_tx_params
                                        : NULL,
#    endif // ANJAY_WITH_COAP_DOWNLOAD
                                cmdline_args->fwu_tcp_request_timeout,
                                cmdline_args->fw_update_delayed_result,
                                cmdline_args->prefer_same_socket_downloads,
#    ifdef ANJAY_WITH_SEND
                                cmdline_args->fw_update_use_send,
#    endif // ANJAY_WITH_SEND
                                cmdline_args->fw_update_auto_suspend)) {
        return -1;
    }
#endif // ANJAY_WITH_MODULE_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    // Install Advanced Firmware Update Object at the end, because installed
    // Device Object and Server Object's instances may be needed.
    if (advanced_firmware_update_install(
                demo->anjay,
                demo->advanced_fw_update_logic_table,
                cmdline_args->advanced_fw_updated_marker_path,
                advanced_fw_security_info_ptr,
#    ifdef ANJAY_WITH_COAP_DOWNLOAD
                cmdline_args->advanced_fwu_tx_params_modified
                        ? &cmdline_args->advanced_fwu_tx_params
                        : NULL,
#    endif // ANJAY_WITH_COAP_DOWNLOAD
                cmdline_args->advanced_fwu_tcp_request_timeout,
                cmdline_args->advanced_fw_update_delayed_result,
                cmdline_args->prefer_same_socket_downloads,
                cmdline_args->original_img_file_path,
#    ifdef ANJAY_WITH_SEND
                cmdline_args->advanced_fw_update_use_send,
#    endif // ANJAY_WITH_SEND
                cmdline_args->advanced_fw_update_auto_suspend)) {
        return -1;
    }
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_SW_MGMT
    if (sw_mgmt_install(
                demo->anjay, &demo->sw_mgmt_common, demo->sw_mgmt_table,
                cmdline_args->sw_mgmt_persistence_file,
                cmdline_args->prefer_same_socket_downloads,
                cmdline_args->sw_mgmt_delayed_first_instance_install_result,
                cmdline_args->sw_mgmt_terminate_after_downloading,
                cmdline_args->sw_mgmt_disable_repeated_activation_deactivation
#    ifdef ANJAY_WITH_DOWNLOADER
                ,
                sw_mgmt_security_info_ptr,
#        ifdef ANJAY_WITH_COAP_DOWNLOAD
                cmdline_args->sw_mgmt_tx_params_modified
                        ? &cmdline_args->sw_mgmt_tx_params
                        : NULL,
#        endif // ANJAY_WITH_COAP_DOWNLOAD
                &cmdline_args->sw_mgmt_tcp_request_timeout,
                cmdline_args->sw_mgmt_auto_suspend
#    endif // ANJAY_WITH_DOWNLOADER
                )) {
        return -1;
    }
#endif // ANJAY_WITH_MODULE_SW_MGMT

#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    if (!dm_persistence_restored
            && (add_default_access_entries(demo)
                || add_access_entries(demo, cmdline_args))) {
        return -1;
    }
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

    reschedule_notify_time_dependent(demo);

    if (cmdline_args->start_offline
            && anjay_transport_enter_offline(demo->anjay,
                                             ANJAY_TRANSPORT_SET_ALL)) {
        return -1;
    }

#ifdef WITH_DEMO_TRAFFIC_INTERCEPTOR
    if (cmdline_args->traffic_intercept_path
            && interceptor_init(cmdline_args->traffic_intercept_path,
                                cmdline_args->endpoint_name)) {
        return -1;
    }
#endif // WITH_DEMO_TRAFFIC_INTERCEPTOR

    return 0;
}

static anjay_demo_t *demo_new(cmdline_args_t *cmdline_args) {
    anjay_demo_t *demo = (anjay_demo_t *) avs_calloc(1, sizeof(anjay_demo_t));
    if (!demo) {
        return NULL;
    }

    bool cid_available = false, tls13_available = false;

#if defined(AVS_COMMONS_WITH_MBEDTLS) && defined(MBEDTLS_SSL_DTLS_CONNECTION_ID)
    cid_available = true;
#endif // AVS_COMMONS_WITH_MBEDTLS && MBEDTLS_SSL_DTLS_CONNECTION_ID

#if defined(AVS_COMMONS_WITH_MBEDTLS) && defined(MBEDTLS_SSL_PROTO_TLS1_3)
    tls13_available = true;
#endif // AVS_COMMONS_WITH_MBEDTLS && MBEDTLS_SSL_PROTO_TLS1_3

#if defined(AVS_COMMONS_WITH_OPENSSL) && OPENSSL_VERSION_NUMBER >= 0x1010100fL \
        && !defined(OPENSSL_NO_TLS1_3)
    tls13_available = true;
#endif // AVS_COMMONS_WITH_OPENSSL && !OPENSSL_NO_TLS1_3 &&
       // OPENSSL_VERSION_NUMBER >= 1.1.1

    demo_log(INFO, "TLS 1.3 is %s",
             tls13_available ? "available" : "unavailable");
    demo_log(INFO, "Connection ID is %s",
             cid_available ? "available" : "unavailable");

    if (demo_init(demo, cmdline_args)) {
        demo_delete(demo);
        return NULL;
    }

    return demo;
}

static void *event_loop_func(void *demo) {
    // NOTE: This log is expected by our test suite (see Lwm2mTest.start_demo())
    // Please don't remove.
    demo_log(INFO, "*** ANJAY DEMO STARTUP FINISHED ***");

    int result = 0;
    if (((anjay_demo_t *) demo)->event_loop_with_error_handling) {
        result = anjay_event_loop_run_with_error_handling(
                ((anjay_demo_t *) demo)->anjay,
                avs_time_duration_from_scalar(100, AVS_TIME_MS));
    } else {
        result = anjay_event_loop_run(
                ((anjay_demo_t *) demo)->anjay,
                avs_time_duration_from_scalar(100, AVS_TIME_MS));
    }
    // force the stdin reading loop to finish
    close(STDIN_FILENO);
    return (void *) (intptr_t) result;
}

static void interrupt_event_loop_job(avs_sched_t *sched, const void *demo_ptr) {
    (void) sched;
    anjay_demo_t *demo = *(anjay_demo_t *const *) demo_ptr;
    anjay_event_loop_interrupt(demo->anjay);
}

static void log_extended_handler(avs_log_level_t level,
                                 const char *module,
                                 const char *file,
                                 unsigned line,
                                 const char *message) {
    static const char *log_levels[] = { "TRC", "DBG", "INF", "WRN", "ERR", "" };
    char *name = strrchr(file, '/');

    if (name) {
        char file_name[30];
        snprintf(file_name, sizeof(file_name), "%s:%d", name + 1, line);
        fprintf(stderr, "%s: |%-15s| %-30s| %s\n", log_levels[level], module,
                file_name, message);
    } else {
        fprintf(stderr, "%s: |%-15s| %s:%d| %s\n", log_levels[level], module,
                file, line, message);
    }
}

static void
log_handler(avs_log_level_t level, const char *module, const char *message) {
    (void) level;
    (void) module;

    char timebuf[128];
    avs_time_real_t now = avs_time_real_now();
    time_t seconds = now.since_real_epoch.seconds;

    struct tm *now_tm = localtime(&seconds);
    assert(now_tm);
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", now_tm);

    fprintf(stderr, "%s.%06d %s\n", timebuf,
            (int) now.since_real_epoch.nanoseconds / 1000, message);
}

static void cmdline_args_cleanup(cmdline_args_t *cmdline_args) {
    // ANJAY_WITH_EST_ENGINE_SUPPORT
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    AVS_LIST_CLEAR(&cmdline_args->access_entries);
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    avs_free(cmdline_args->default_ciphersuites);
    AVS_LIST_CLEAR(&cmdline_args->allocated_buffers);
}

int main(int argc, char *argv[]) {
#ifndef _WIN32
    /*
     * The demo application implements mock firmware update with execv() call
     * on the new LwM2M client application. As a direct consequence, all file
     * descriptors from the original process are inherited, even though we will
     * never use most of them. To free resources associated with these
     * descriptors and avoid weird behavior caused by multiple sockets bound to
     * the same local port (*), we close all unknown descriptors before
     * continuing. Only 0 (stdin), 1 (stdout) and 2 (stderr) are left open.
     *
     * (*) For example, Linux does load-balancing between UDP sockets that
     * reuse the same local address and port. See `man 7 socket` or
     * http://man7.org/linux/man-pages/man7/socket.7.html .
     * https://stackoverflow.com/a/14388707/2339636 contains more detailed
     * info on SO_REUSEADDR/SO_REUSEPORT behavior on various systems.
     */
    for (int fd = 3, maxfd = (int) sysconf(_SC_OPEN_MAX); fd < maxfd; ++fd) {
        close(fd);
    }
#endif // WIN32
#ifdef AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG
    avs_stream_t *ssl_key_log_file =
            avs_stream_file_create(SSLKEYLOGFILE, AVS_STREAM_FILE_WRITE);
    avs_mbedtls_set_sslkeylog_stream(ssl_key_log_file);
#endif // AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG
    /*
     * If, as a result of a single poll() more than a single line is read into
     * stdin buffer, we will end up handling just a single command and then
     * wait for another poll() trigger which may never happen - because all the
     * data from fd 0 was already read, and it's just waiting to be read from
     * the buffer.
     *
     * This problematic behavior can be reproduced by sending a "\ncommand\n"
     * string to the demo application with a single write() syscall.
     *
     * Disabling stdin buffering prevents Python tests from hanging randomly.
     * While generally that is not a good idea performance-wise, demo commands
     * do not require passing large amounts of data, so it is fine in our use
     * case.
     */
    setbuf(stdin, NULL);
    setbuf(stdout, NULL);
    setbuf(stderr, NULL);

    avs_log_set_handler(log_handler);
    avs_log_set_default_level(AVS_LOG_TRACE);
    avs_log_set_level(demo, AVS_LOG_DEBUG);
    avs_log_set_level(avs_sched, AVS_LOG_DEBUG);
    avs_log_set_level(anjay_dm, AVS_LOG_DEBUG);

    if (argv_store(argc, argv)) {
        return -1;
    }

    cmdline_args_t cmdline_args;
    if (demo_parse_argv(&cmdline_args, argc, argv)) {
        return -1;
    }

    if (cmdline_args.alternative_logger) {
        avs_log_set_extended_handler(log_extended_handler);
    }

#ifdef SIGXFSZ
    // do not terminate after exceeding file size
    signal(SIGXFSZ, SIG_IGN);
#endif // SIGXFSZ

    anjay_demo_t *demo = demo_new(&cmdline_args);
    if (!demo) {
        cmdline_args_cleanup(&cmdline_args);
        return -1;
    }

    pthread_t event_loop_thread;
    if (!pthread_create(&event_loop_thread, NULL, event_loop_func, demo)) {
        if (!cmdline_args.disable_stdin) {
            union {
                demo_command_invocation_t invocation;
                char buf[offsetof(demo_command_invocation_t, cmd) + 500];
            } invocation = {
                .invocation.demo = demo
            };
            while (!feof(stdin) && !ferror(stdin)) {
                if (fgets(invocation.invocation.cmd,
                          sizeof(invocation)
                                  - offsetof(demo_command_invocation_t, cmd),
                          stdin)) {
                    while (true) {
                        size_t buf_len = strlen(invocation.invocation.cmd);
                        if (!buf_len) {
                            break;
                        }
                        char *last_char =
                                &invocation.invocation.cmd[buf_len - 1];
                        if (*last_char == '\r' || *last_char == '\n') {
                            *last_char = '\0';
                        } else {
                            break;
                        }
                    }
                    demo_command_dispatch(&invocation.invocation);
                }
            }
            // NOTE: anjay_event_loop_interrupt() intentionally does not work if
            // called before the event loop actually starts; it means that we
            // can't call it directly here, as it would lead to a race condition
            // if stdin is closed immediately (e.g. is /dev/null).
            if (AVS_SCHED_NOW(anjay_get_scheduler(demo->anjay), NULL,
                              interrupt_event_loop_job, &demo, sizeof(demo))) {
                demo_log(ERROR, "Could not schedule interrupt_event_loop_job");
            }
        }

        pthread_join(event_loop_thread, NULL);
    }

    demo_delete(demo);
    cmdline_args_cleanup(&cmdline_args);
    avs_log_reset();
#ifdef AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG
    avs_stream_cleanup(&ssl_key_log_file);
#endif // AVS_COMMONS_NET_WITH_MBEDTLS_SSLKEYLOG
    return 0;
}
