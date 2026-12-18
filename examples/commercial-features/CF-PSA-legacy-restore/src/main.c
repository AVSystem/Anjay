#define _POSIX_C_SOURCE 200809L

#include <anjay/anjay.h>
#include <anjay/attr_storage.h>
#include <anjay/security.h>
#include <anjay/server.h>

#include <errno.h>

#include <avsystem/commons/avs_errno_map.h>
#include <avsystem/commons/avs_log.h>
#include <avsystem/commons/avs_stream_file.h>

#include <psa/crypto.h>

#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// These are Anjay snapshot locations, separate from PSA credential storage.
#define PERSISTENCE_FILENAME_LOC_A "psk_persistence_state_A.dat"
#define PERSISTENCE_FILENAME_LOC_B "psk_persistence_state_B.dat"
#define LEGACY_PERSISTENCE_FILENAME \
    "tests/integration/data/legacy_persistence/saved_persistence/hsm/psk.dat"
#define HSM_MAX_LOGICAL_SLOTS 8

static anjay_t *volatile g_anjay;
static volatile sig_atomic_t g_persistence_failed;

static void signal_handler(int signum) {
    if (signum == SIGINT && g_anjay) {
        anjay_event_loop_interrupt(g_anjay);
    }
}

static const char *state_path(anjay_persistence_location_t location) {
    return location == ANJAY_PERSISTENCE_LOCATION_A
                   ? PERSISTENCE_FILENAME_LOC_A
                   : PERSISTENCE_FILENAME_LOC_B;
}

static avs_error_t persistence_open(void *arg,
                                    anjay_persistence_location_t location,
                                    anjay_persistence_open_mode_t mode,
                                    avs_stream_t **out_stream) {
    (void) arg;
    *out_stream = NULL;
    const char *path = state_path(location);
    bool newly_created = false;
    if (access(path, F_OK)) {
        if (errno != ENOENT || mode == ANJAY_PERSISTENCE_OPEN_READ) {
            return avs_errno(avs_map_errno(errno));
        }
        newly_created = true;
    }
    *out_stream = avs_stream_file_create(path,
                                         mode == ANJAY_PERSISTENCE_OPEN_READ
                                                 ? AVS_STREAM_FILE_READ
                                                 : AVS_STREAM_FILE_WRITE);
    if (!*out_stream) {
        return avs_errno(AVS_EIO);
    }
    if (newly_created) {
        // Make the directory entry durable independently of the file data.
        int dirfd = open(".", O_RDONLY);
        if (dirfd < 0) {
            avs_error_t err = avs_errno(avs_map_errno(errno));
            avs_stream_cleanup(out_stream);
            return err;
        }
        int sync_result = fsync(dirfd);
        int saved_errno = errno;
        int close_result = close(dirfd);
        if (sync_result || close_result) {
            avs_error_t err =
                    avs_errno(avs_map_errno(sync_result ? saved_errno : errno));
            avs_stream_cleanup(out_stream);
            return err;
        }
    }
    return AVS_OK;
}

static avs_error_t persistence_close(void *arg, avs_stream_t *stream) {
    (void) arg;
    FILE *file = NULL;
    avs_error_t err = avs_stream_file_get_file_pointer(stream, &file);
    if (avs_is_ok(err)) {
        int flags = fcntl(fileno(file), F_GETFL);
        if (flags < 0) {
            err = avs_errno(avs_map_errno(errno));
        } else if ((flags & O_ACCMODE) != O_RDONLY
                   && (fflush(file) || fsync(fileno(file)))) {
            err = avs_errno(avs_map_errno(errno));
        }
    }
    avs_error_t cleanup_err = avs_stream_cleanup(&stream);
    return avs_is_err(err) ? err : cleanup_err;
}

static void persistence_failure(void *arg) {
    (void) arg;
    g_persistence_failed = 1;
    if (g_anjay) {
        anjay_event_loop_interrupt(g_anjay);
    }
}

static bool current_state_exists(void) {
    // Never reimport legacy data just because a current snapshot is damaged.
    return (!access(PERSISTENCE_FILENAME_LOC_A, F_OK) || errno != ENOENT)
           || (!access(PERSISTENCE_FILENAME_LOC_B, F_OK) || errno != ENOENT);
}

static bool psa_object_missing(psa_status_t status) {
    return status == PSA_ERROR_INVALID_HANDLE
           || status == PSA_ERROR_DOES_NOT_EXIST;
}

static int prepare_test_psa_objects(void) {
    const psa_key_id_t identity_id = UINT32_C(0x10000001);
    const psa_key_id_t key_id = UINT32_C(0x10000002);
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    if (psa_crypto_init() != PSA_SUCCESS) {
        avs_log(tutorial, ERROR, "Could not initialize PSA Crypto");
        return -1;
    }

    // Never replace an existing object: these IDs may contain user data.
    psa_status_t identity_status = psa_get_key_attributes(identity_id, &attrs);
    psa_reset_key_attributes(&attrs);
    psa_status_t key_status = psa_get_key_attributes(key_id, &attrs);
    psa_reset_key_attributes(&attrs);
    if (identity_status == PSA_SUCCESS && key_status == PSA_SUCCESS) {
        avs_log(tutorial, INFO, "Using existing PSA objects at legacy IDs");
        return 0;
    }
    if (!psa_object_missing(identity_status)
            || !psa_object_missing(key_status)) {
        avs_log(tutorial, ERROR,
                "Cannot initialize test PSA objects: IDs are partially "
                "occupied or PSA storage is unavailable");
        return -1;
    }

    // Import test-only credentials into the empty PSA storage. psa_import_key
    // fails if an ID was occupied in the meantime, instead of replacing it.
    psa_set_key_lifetime(&attrs, PSA_KEY_LIFETIME_PERSISTENT);
    psa_set_key_id(&attrs, identity_id);
    psa_set_key_type(&attrs, PSA_KEY_TYPE_RAW_DATA);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_EXPORT);
    psa_key_id_t imported_id = 0;
    psa_status_t status =
            psa_import_key(&attrs, (const uint8_t *) "sesame", 6, &imported_id);
    psa_reset_key_attributes(&attrs);
    if (status != PSA_SUCCESS) {
        avs_log(tutorial, ERROR, "Could not import test PSK identity: %ld",
                (long) status);
        return -1;
    }

    psa_set_key_lifetime(&attrs, PSA_KEY_LIFETIME_PERSISTENT);
    psa_set_key_id(&attrs, key_id);
    psa_set_key_type(&attrs, PSA_KEY_TYPE_DERIVE);
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&attrs, PSA_ALG_TLS12_PSK_TO_MS(PSA_ALG_SHA_256));
    status = psa_import_key(&attrs, (const uint8_t *) "password", 8,
                            &imported_id);
    psa_reset_key_attributes(&attrs);
    if (status != PSA_SUCCESS) {
        (void) psa_destroy_key(identity_id);
        avs_log(tutorial, ERROR, "Could not import test PSK: %ld",
                (long) status);
        return -1;
    }
    avs_log(tutorial, INFO, "Initialized test PSK and identity in PSA storage");
    return 0;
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

    // Reserve four IDs per slot number: separate PSK and identity IDs, each
    // with A/B partitions, away from legacy IDs 0x10000001 and 0x10000002.
    uint32_t key_id = UINT32_C(0x20000000)
                      + 4u * (uint32_t) query->args.security.slot + kind_offset
                      + (query->partition == ANJAY_HSM_QUERY_PARTITION_B);
    static char buffer[sizeof("kid=0x00000000")];
    snprintf(buffer, sizeof(buffer), "kid=0x%08" PRIx32, key_id);
    *out_address = buffer;
    return AVS_OK;
}

static avs_error_t restore_legacy_state(anjay_t *anjay, void *arg) {
    const char *path = (const char *) arg;
    if (access(path, F_OK)) {
        return avs_errno(avs_map_errno(errno));
    }
    avs_stream_t *stream = avs_stream_file_create(path, AVS_STREAM_FILE_READ);
    if (!stream) {
        return avs_errno(AVS_EIO);
    }

    // Read the modules in the order used by the old application.
    avs_error_t err = anjay_security_object_restore_legacy(anjay, stream);
    if (avs_is_ok(err)) {
        err = anjay_server_object_restore_legacy(anjay, stream);
    }
    if (avs_is_ok(err)) {
        err = anjay_attr_storage_restore_legacy(anjay, stream);
    }
    avs_error_t cleanup_err = avs_stream_cleanup(&stream);
    return avs_is_err(err) ? err : cleanup_err;
}

int main(int argc, char *argv[]) {
    if ((argc != 2 && argc != 3)
            || (argc == 3 && strcmp(argv[2], "--restore-only"))) {
        avs_log(tutorial, ERROR, "usage: %s ENDPOINT_NAME [--restore-only]",
                argv[0]);
        return -1;
    }
    bool restore_only = argc == 3;
    // The bundled legacy file and PSA objects are for this example only.
    if (!current_state_exists()) {
        if (access(LEGACY_PERSISTENCE_FILENAME, R_OK)) {
            avs_log(tutorial, ERROR,
                    "Cannot read %s; run from the repository root",
                    LEGACY_PERSISTENCE_FILENAME);
            return -1;
        }
        if (prepare_test_psa_objects()) {
            return -1;
        }
    }
    const anjay_configuration_t config = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .hsm_query_mapper = hsm_query_mapper,
        .persistence_open_cb = persistence_open,
        .persistence_close_cb = persistence_close,
        .persistence_failure_cb = persistence_failure
    };
    anjay_t *anjay = anjay_new(&config);
    if (!anjay) {
        return -1;
    }
    g_anjay = anjay;
    signal(SIGINT, signal_handler);
    int result = -1;
    if (anjay_security_object_install(anjay)
            || anjay_server_object_install(anjay)) {
        goto finish;
    }
    avs_error_t err;
    if (current_state_exists()) {
        avs_log(tutorial, INFO, "Restoring the current persistence snapshot");
        err = anjay_persistence_restore_state(anjay);
    } else {
        avs_log(tutorial, INFO, "Importing legacy persistence");
        err = anjay_persistence_restore_legacy_state(
                anjay, restore_legacy_state,
                (void *) LEGACY_PERSISTENCE_FILENAME);
    }
    if (avs_is_err(err)) {
        avs_log(tutorial, ERROR, "Could not restore Anjay state");
        goto finish;
    }
    if (restore_only) {
        result = 0;
    } else {
        result = anjay_event_loop_run(
                anjay, avs_time_duration_from_scalar(1, AVS_TIME_S));
    }
    if (g_persistence_failed) {
        result = -1;
    }
finish:
    g_anjay = NULL;
    anjay_delete(anjay);
    return result;
}
