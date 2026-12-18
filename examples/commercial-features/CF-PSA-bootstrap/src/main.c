#include <anjay/anjay.h>
#include <anjay/security.h>
#include <anjay/server.h>
#include <avsystem/commons/avs_errno.h>
#include <avsystem/commons/avs_log.h>

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#define HSM_MAX_LOGICAL_SLOTS 8

static anjay_t *volatile g_anjay;

void signal_handler(int signum) {
    if (signum == SIGINT && g_anjay) {
        anjay_event_loop_interrupt(g_anjay);
    }
}

static avs_error_t hsm_query_mapper(const char **out_address,
                                    const anjay_hsm_query_t *query,
                                    void *arg) {
    (void) arg;
    unsigned kind_offset;
    switch (query->kind) {
    case ANJAY_HSM_QUERY_KIND_SECURITY_PSK:
        kind_offset = 0;
        break;
    case ANJAY_HSM_QUERY_KIND_SECURITY_PSK_IDENTITY:
        kind_offset = 2;
        break;
    default:
        return ANJAY_ERR_HSM_NO_OFFLOAD;
    }

    // Both partitions are available for slots 0 through 7, for each kind.
    if (query->args.security.slot >= HSM_MAX_LOGICAL_SLOTS) {
        return avs_errno(AVS_ENOSPC);
    }

    // Reserve four consecutive IDs per zero-based slot above the old random
    // ID range. Each slot starts at 0x10000 + 4 * slot:
    // ID        Credential             Partition
    // 0x10000   PSK, slot 0            A
    // 0x10001   PSK, slot 0            B
    // 0x10002   PSK identity, slot 0   A
    // 0x10003   PSK identity, slot 0   B
    // 0x10004   PSK, slot 1            A
    // 0x10005   PSK, slot 1            B
    // 0x10006   PSK identity, slot 1   A
    // 0x10007   PSK identity, slot 1   B
    // Calculate in 32 bits so the highest uint16_t slot cannot wrap on a
    // target with 16-bit unsigned int.
    uint32_t key_id =
            UINT32_C(0x10000) + 4u * (uint32_t) query->args.security.slot
            + kind_offset
            + (query->partition == ANJAY_HSM_QUERY_PARTITION_B ? 1u : 0u);
    static char buffer[sizeof("kid=0x00000000")];
    snprintf(buffer, sizeof(buffer), "kid=0x%08" PRIx32, key_id);
    *out_address = buffer;
    return AVS_OK;
}

// Installs Security Object and adds its instance for the bootstrap server.
static int
setup_security_object(anjay_t *anjay, const char *identity, const char *key) {
    if (anjay_security_object_install(anjay)) {
        return -1;
    }

    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5694",
        .bootstrap_server = true,
        .security_mode = ANJAY_SECURITY_PSK,
        .public_cert_or_psk_identity = identity,
        .public_cert_or_psk_identity_size = strlen(identity),
        .private_cert_or_psk_key = key,
        .private_cert_or_psk_key_size = strlen(key)
    };

    // Anjay will assign Instance ID automatically
    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    if (anjay_security_object_add_instance(anjay, &security_instance,
                                           &security_instance_id)) {
        return -1;
    }

    return 0;
}

int main(int argc, char *argv[]) {
    int result = 0;

    if (argc != 3) {
        avs_log(tutorial, ERROR, "usage: %s PSK_IDENTITY PSK_KEY", argv[0]);
        avs_log(tutorial, INFO,
                "note: PSK_IDENTITY is used also as an endpoint name");
        return -1;
    }

    signal(SIGINT, signal_handler);

    const anjay_configuration_t config = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .hsm_query_mapper = hsm_query_mapper,
    };

    g_anjay = anjay_new(&config);
    if (!g_anjay) {
        avs_log(tutorial, ERROR, "Could not create Anjay object");
        return -1;
    }

    if (setup_security_object(g_anjay, argv[1], argv[2])
            || anjay_server_object_install(g_anjay)) {
        result = -1;
    }

    if (!result) {
        result = anjay_event_loop_run(
                g_anjay, avs_time_duration_from_scalar(1, AVS_TIME_S));
    }

    anjay_delete(g_anjay);

    return result;
}
