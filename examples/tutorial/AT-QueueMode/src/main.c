#include <assert.h>
#include <inttypes.h>
#include <string.h>
#include <unistd.h>

#include <anjay/anjay.h>
#include <anjay/security.h>
#include <anjay/server.h>
#include <avsystem/commons/avs_log.h>

#define SERVER_SSID 1

static int setup_security_object(anjay_t *anjay) {
    if (anjay_security_object_install(anjay)) {
        return -1;
    }

    static const char PSK_IDENTITY[] = "identity";
    static const char PSK_KEY[] = "P4s$w0rd";

    anjay_security_instance_t security_instance = {
        .ssid = SERVER_SSID,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5684",
        .security_mode = ANJAY_SECURITY_PSK,
        .public_cert_or_psk_identity = (const uint8_t *) PSK_IDENTITY,
        .public_cert_or_psk_identity_size = strlen(PSK_IDENTITY),
        .private_cert_or_psk_key = (const uint8_t *) PSK_KEY,
        .private_cert_or_psk_key_size = strlen(PSK_KEY)
    };

    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    if (anjay_security_object_add_instance(anjay, &security_instance,
                                           &security_instance_id)) {
        return -1;
    }

    return 0;
}

static int setup_server_object(anjay_t *anjay) {
    if (anjay_server_object_install(anjay)) {
        return -1;
    }

    const anjay_server_instance_t server_instance = {
        .ssid = SERVER_SSID,
        .lifetime = 60,
        .default_min_period = -1,
        .default_max_period = -1,
        .disable_timeout = -1,
        .binding = "U"
    };

    anjay_iid_t server_instance_id = ANJAY_ID_INVALID;
    if (anjay_server_object_add_instance(anjay, &server_instance,
                                         &server_instance_id)) {
        return -1;
    }

    return 0;
}

static void server_connection_status_cb(void *arg,
                                        anjay_t *anjay,
                                        anjay_ssid_t ssid,
                                        anjay_server_conn_status_t status) {
    (void) anjay;
    (void) ssid;

    assert(ssid == SERVER_SSID);
    anjay_server_conn_status_t *server_status =
            (anjay_server_conn_status_t *) arg;
    *server_status = status;
    avs_log(tutorial, INFO, "Server connection status changed: %d", status);
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        avs_log(tutorial, ERROR, "usage: %s ENDPOINT_NAME", argv[0]);
        return -1;
    }

    anjay_server_conn_status_t server_status = ANJAY_SERV_CONN_STATUS_INITIAL;

    const avs_coap_udp_tx_params_t udp_tx_params = {
        .ack_timeout = { 2, 0 },
        .ack_random_factor = 1.5,
        .max_retransmit = 1,
        .nstart = 1
    };

    const anjay_configuration_t CONFIG = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .server_connection_status_cb = server_connection_status_cb,
        .server_connection_status_cb_arg = &server_status,
        .udp_tx_params = &udp_tx_params
    };

    anjay_t *anjay = anjay_new(&CONFIG);
    if (!anjay) {
        avs_log(tutorial, ERROR, "Could not create Anjay object");
        return -1;
    }

    if (setup_security_object(anjay) || setup_server_object(anjay)) {
        anjay_delete(anjay);
        return -1;
    }

    if (anjay_set_queue_mode_preference(anjay, ANJAY_FORCE_QUEUE_MODE)) {
        anjay_delete(anjay);
        return -1;
    }

    while (true) {
        if (anjay_serve_any(anjay,
                            avs_time_duration_from_scalar(1, AVS_TIME_S))) {
            break;
        }

        anjay_sched_run(anjay);

        bool has_socket = (anjay_get_sockets(anjay) != NULL);

        if (server_status == ANJAY_SERV_CONN_STATUS_REGISTERED && !has_socket) {
            avs_time_duration_t delay;
            if (!anjay_sched_time_to_next(anjay, &delay) && delay.seconds > 0) {
                avs_log(tutorial, INFO,
                        "Queue Mode: server registered, no active socket");

                int64_t time_to_sleep = 0;
                avs_time_duration_to_scalar(&time_to_sleep, AVS_TIME_S, delay);
                avs_log(tutorial, INFO, "Sleeping for %" PRId64 " seconds",
                        time_to_sleep);
                sleep(time_to_sleep);
            }
        }
    }

    anjay_delete(anjay);
    return -1;
}
