#include <stdio.h>
#include <string.h>

#include <anjay/anjay.h>
#include <anjay/security.h>
#include <anjay/server.h>
#include <avsystem/commons/avs_log.h>
#include <avsystem/commons/avs_time.h>

#include "event_log.h"

static const anjay_ssid_t g_server_ssid = 1;
static const char PSK_IDENTITY[] = "identity";
static const char PSK_KEY[] = "P4s$w0rd";
static const anjay_dm_object_def_t **g_event_log;

static void
log_handler(avs_log_level_t level, const char *module, const char *message) {
    (void) module;
    fprintf(stderr, "%s\n", message);

    if (g_event_log && event_log_append(g_event_log, level, message)) {
        fputs("Could not queue Event Log entry for Send\n", stderr);
    }
}

// Installs Security Object and adds an instance of it.
// An instance of Security Object provides information needed to connect to
// LwM2M server.
static int setup_security_object(anjay_t *anjay) {
    if (anjay_security_object_install(anjay)) {
        return -1;
    }

    anjay_security_instance_t security_instance = {
        .ssid = g_server_ssid,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5684",
        .security_mode = ANJAY_SECURITY_PSK,
        .public_cert_or_psk_identity = (const uint8_t *) PSK_IDENTITY,
        .public_cert_or_psk_identity_size = strlen(PSK_IDENTITY),
        .private_cert_or_psk_key = (const uint8_t *) PSK_KEY,
        .private_cert_or_psk_key_size = strlen(PSK_KEY)
    };

    // Anjay will assign Instance ID automatically
    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    if (anjay_security_object_add_instance(anjay, &security_instance,
                                           &security_instance_id)) {
        return -1;
    }

    return 0;
}

// Installs Server Object and adds an instance of it.
// An instance of Server Object provides the data related to a LwM2M Server.
static int setup_server_object(anjay_t *anjay) {
    if (anjay_server_object_install(anjay)) {
        return -1;
    }

    const anjay_server_instance_t server_instance = {
        // Server Short ID
        .ssid = g_server_ssid,
        // Client will send Update message often than every 60 seconds
        .lifetime = 60,
        // Disable Default Minimum Period resource
        .default_min_period = -1,
        // Disable Default Maximum Period resource
        .default_max_period = -1,
        // Disable Disable Timeout resource
        .disable_timeout = -1,
        // Sets preferred transport to UDP
        .binding = "U"
    };

    // Anjay will assign Instance ID automatically
    anjay_iid_t server_instance_id = ANJAY_ID_INVALID;
    if (anjay_server_object_add_instance(anjay, &server_instance,
                                         &server_instance_id)) {
        return -1;
    }

    return 0;
}

int main(int argc, char *argv[]) {
    avs_log_set_handler(log_handler);
    avs_log_set_default_level(AVS_LOG_INFO);

    if (argc != 2) {
        avs_log(tutorial, ERROR, "usage: %s ENDPOINT_NAME", argv[0]);
        return -1;
    }

    const anjay_configuration_t CONFIG = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .lwm2m_version_config = &(const anjay_lwm2m_version_config_t) {
            .minimum_version = ANJAY_LWM2M_VERSION_1_1,
#ifdef ANJAY_WITH_LWM2M12
            .maximum_version = ANJAY_LWM2M_VERSION_1_2
#else
            .maximum_version = ANJAY_LWM2M_VERSION_1_1
#endif // ANJAY_WITH_LWM2M12
        }
    };

    int result = -1;
    anjay_t *anjay = anjay_new(&CONFIG);
    if (!anjay) {
        avs_log(tutorial, ERROR, "Could not create Anjay object");
        goto cleanup;
    }

    // Setup necessary objects
    if (setup_security_object(anjay) || setup_server_object(anjay)) {
        goto cleanup;
    }

    g_event_log = event_log_object_create(anjay, g_server_ssid);
    if (!g_event_log || anjay_register_object(anjay, g_event_log)) {
        avs_log(tutorial, ERROR, "Could not register the Event Log object");
        goto cleanup;
    }

    if (event_log_object_start(g_event_log)) {
        avs_log(tutorial, ERROR, "Could not schedule the Event Log job");
        goto cleanup;
    }

    result = anjay_event_loop_run(anjay,
                                  avs_time_duration_from_scalar(1, AVS_TIME_S));

cleanup:
    avs_log_set_handler(NULL);
    event_log_object_stop(g_event_log);
    if (anjay) {
        anjay_delete(anjay);
    }
    event_log_object_release(g_event_log);
    return result;
}
