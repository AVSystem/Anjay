#define _POSIX_C_SOURCE 200809L

#include <anjay/anjay.h>
#include <anjay/attr_storage.h>
#include <anjay/security.h>
#include <anjay/server.h>

#include <errno.h>

#include <avsystem/commons/avs_crypto_pki.h>
#include <avsystem/commons/avs_errno_map.h>
#include <avsystem/commons/avs_log.h>
#include <avsystem/commons/avs_prng.h>
#include <avsystem/commons/avs_stream_file.h>

#include <psa/crypto.h>

#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// These are Anjay snapshot locations, separate from PSA credential storage.
#define PERSISTENCE_FILENAME_LOC_A "est_persistence_state_A.dat"
#define PERSISTENCE_FILENAME_LOC_B "est_persistence_state_B.dat"
#define LEGACY_PERSISTENCE_DIR \
    "tests/integration/data/legacy_persistence/saved_persistence/hsm/"
#define LEGACY_SECURITY_FILENAME LEGACY_PERSISTENCE_DIR "est-security.dat"
#define LEGACY_OTHER_FILENAME LEGACY_PERSISTENCE_DIR "est-other.dat"
#define TEST_CERT_DIR \
    "tests/integration/data/legacy_persistence/saved_certs/est/"
#define TEST_CERT_FILENAME TEST_CERT_DIR "server.crt"
#define TEST_KEY_FILENAME TEST_CERT_DIR "server.key"
#define TEST_CA_FILENAME TEST_CERT_DIR "root.crt"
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
    static const psa_key_id_t ids[] = { UINT32_C(0x10000003),
                                        UINT32_C(0x10000004),
                                        UINT32_C(0x10000005) };
    const char *files[] = { LEGACY_SECURITY_FILENAME, LEGACY_OTHER_FILENAME,
                            TEST_CERT_FILENAME, TEST_KEY_FILENAME,
                            TEST_CA_FILENAME };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i) {
        if (access(files[i], R_OK)) {
            avs_log(tutorial, ERROR,
                    "Cannot read %s; run from the repository root", files[i]);
            return -1;
        }
    }
    if (psa_crypto_init() != PSA_SUCCESS) {
        avs_log(tutorial, ERROR, "Could not initialize PSA Crypto");
        return -1;
    }
    size_t existing = 0;
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
        psa_status_t status = psa_get_key_attributes(ids[i], &attrs);
        psa_reset_key_attributes(&attrs);
        if (status == PSA_SUCCESS) {
            ++existing;
        } else if (!psa_object_missing(status)) {
            avs_log(tutorial, ERROR, "Could not check PSA storage: %ld",
                    (long) status);
            return -1;
        }
    }
    if (existing == sizeof(ids) / sizeof(ids[0])) {
        avs_log(tutorial, INFO, "Using existing PSA objects at legacy IDs");
        return 0;
    }
    if (existing) {
        avs_log(tutorial, ERROR, "Legacy PSA IDs are partially occupied");
        return -1;
    }

    // Test setup assumes no concurrent writer to these reserved PSA IDs.
    // The engine store functions can replace objects, hence the check above.
    avs_crypto_certificate_chain_info_t cert =
            avs_crypto_certificate_chain_info_from_file(TEST_CERT_FILENAME);
    avs_crypto_certificate_chain_info_t ca =
            avs_crypto_certificate_chain_info_from_file(TEST_CA_FILENAME);
    avs_crypto_private_key_info_t key =
            avs_crypto_private_key_info_from_file(TEST_KEY_FILENAME, NULL);
    avs_crypto_prng_ctx_t *prng = avs_crypto_prng_new(NULL, NULL);
    if (!prng) {
        avs_log(tutorial, ERROR, "Could not initialize PRNG");
        return -1;
    }
    size_t created = 0;
    avs_error_t err =
            avs_crypto_pki_engine_certificate_store("kid=0x10000003", &cert);
    if (avs_is_ok(err)) {
        ++created;
        err = avs_crypto_pki_engine_key_store("kid=0x10000004", &key, prng);
    }
    if (avs_is_ok(err)) {
        ++created;
        err = avs_crypto_pki_engine_certificate_store("kid=0x10000005", &ca);
    }
    avs_crypto_prng_free(&prng);
    if (avs_is_err(err)) {
        while (created) {
            (void) psa_destroy_key(ids[--created]);
        }
        avs_log(tutorial, ERROR, "Could not import test PSA objects");
        return -1;
    }
    avs_log(tutorial, INFO,
            "Initialized test certificate, key and CA in PSA storage");
    return 0;
}

typedef struct {
    const char *security_path;
    const char *other_path;
} legacy_paths_t;

static avs_error_t hsm_query_mapper(const char **out_address,
                                    const anjay_hsm_query_t *query,
                                    void *arg) {
    (void) arg;
    uint32_t base;
    uint32_t slot = 0;
    switch (query->kind) {
    case ANJAY_HSM_QUERY_KIND_SECURITY_KEY:
        base = UINT32_C(0x21000000);
        slot = query->args.security.slot;
        break;
    case ANJAY_HSM_QUERY_KIND_SECURITY_CLIENT_CERT:
        base = UINT32_C(0x21100000);
        slot = query->args.security.slot;
        break;
    case ANJAY_HSM_QUERY_KIND_EST_KEY:
        base = UINT32_C(0x21200000);
        break;
    case ANJAY_HSM_QUERY_KIND_EST_CLIENT_CERT:
        base = UINT32_C(0x21300000);
        break;
    case ANJAY_HSM_QUERY_KIND_EST_CA_CERT:
        base = UINT32_C(0x21400000);
        slot = query->args.est_ca_cert.slot;
        break;
    default:
        return ANJAY_ERR_HSM_NO_OFFLOAD;
    }
    // Limit numbered slots per kind; singleton EST credentials use slot 0.
    if (slot >= HSM_MAX_LOGICAL_SLOTS) {
        return avs_errno(AVS_ENOSPC);
    }

    // Each credential kind has its own range; each slot has two IDs.
    // None intersects the legacy 0x10000000 range.
    uint32_t key_id = base + 2u * slot
                      + (query->partition == ANJAY_HSM_QUERY_PARTITION_B);
    static char buffer[sizeof("kid=0x00000000")];
    snprintf(buffer, sizeof(buffer), "kid=0x%08" PRIx32, key_id);
    *out_address = buffer;
    return AVS_OK;
}

static avs_error_t open_legacy(const char *path, avs_stream_t **out) {
    if (access(path, F_OK)) {
        return avs_errno(avs_map_errno(errno));
    }
    *out = avs_stream_file_create(path, AVS_STREAM_FILE_READ);
    return *out ? AVS_OK : avs_errno(AVS_EIO);
}

static avs_error_t restore_legacy_state(anjay_t *anjay, void *arg) {
    const legacy_paths_t *paths = (const legacy_paths_t *) arg;
    avs_stream_t *security = NULL;
    avs_stream_t *other = NULL;
    avs_error_t err = open_legacy(paths->security_path, &security);
    if (avs_is_ok(err)) {
        err = open_legacy(paths->other_path, &other);
    }
    // A real device may read the Security Object from an HSM-backed stream.
    // This POSIX example uses a file while the credentials remain in PSA.
    if (avs_is_ok(err)) {
        err = anjay_security_object_restore_legacy(anjay, security);
    }
    if (avs_is_ok(err)) {
        err = anjay_server_object_restore_legacy(anjay, other);
    }
    if (avs_is_ok(err)) {
        err = anjay_attr_storage_restore_legacy(anjay, other);
    }
    if (avs_is_ok(err)) {
        err = anjay_est_state_restore_legacy(anjay, other);
    }
    avs_error_t security_err = avs_stream_cleanup(&security);
    avs_error_t other_err = avs_stream_cleanup(&other);
    if (avs_is_err(err)) {
        return err;
    }
    return avs_is_err(security_err) ? security_err : other_err;
}

int main(int argc, char *argv[]) {
    if ((argc != 2 && argc != 3)
            || (argc == 3 && strcmp(argv[2], "--restore-only"))) {
        avs_log(tutorial, ERROR, "usage: %s ENDPOINT_NAME [--restore-only]",
                argv[0]);
        return -1;
    }
    bool restore_only = argc == 3;
    const legacy_paths_t paths = { LEGACY_SECURITY_FILENAME,
                                   LEGACY_OTHER_FILENAME };
    // Automatic provisioning is only for the bundled demonstration data.
    if (!current_state_exists() && prepare_test_psa_objects()) {
        return -1;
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
    // Synchronize the real-time clock before restoring EST on embedded devices.
    avs_error_t err;
    if (current_state_exists()) {
        avs_log(tutorial, INFO, "Restoring the current persistence snapshot");
        err = anjay_persistence_restore_state(anjay);
    } else {
        avs_log(tutorial, INFO, "Importing legacy persistence");
        err = anjay_persistence_restore_legacy_state(
                anjay, restore_legacy_state, (void *) &paths);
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
