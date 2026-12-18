#define _POSIX_C_SOURCE 200809L
#include <anjay/anjay.h>
#include <anjay/security.h>
#include <anjay/server.h>
#include <avsystem/commons/avs_log.h>
#include <avsystem/commons/avs_stream_file.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <avsystem/commons/avs_errno_map.h>

typedef struct persistence_cb_ctx {
    char magic_marker[8];
} persistence_cb_ctx_t;

static anjay_t *volatile g_anjay;

void signal_handler(int signum) {
    if (signum == SIGINT && g_anjay) {
        anjay_event_loop_interrupt(g_anjay);
    }
}

#define PERSISTENCE_FILENAME_LOC_A "anjay-est-persistence-a.dat"
#define PERSISTENCE_FILENAME_LOC_B "anjay-est-persistence-b.dat"

static bool persistence_exists(void) {
    struct stat info;
    bool file_A_exists = lstat(PERSISTENCE_FILENAME_LOC_A, &info) == 0;
    bool file_B_exists = lstat(PERSISTENCE_FILENAME_LOC_B, &info) == 0;

    return file_A_exists || file_B_exists;
}

static avs_error_t persistence_open(void *arg,
                                    anjay_persistence_location_t location,
                                    anjay_persistence_open_mode_t mode,
                                    avs_stream_t **out_stream) {
    assert(mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE
           || mode == ANJAY_PERSISTENCE_OPEN_READ);
    assert(location == ANJAY_PERSISTENCE_LOCATION_A
           || location == ANJAY_PERSISTENCE_LOCATION_B);

    bool sync_required = false;

    // We assume that:
    // - the file is not removed or renamed between the call to faccessat() and
    //   the call to fopen(),
    // - path doesn't contain any symlinks
    if (faccessat(AT_FDCWD,
                  location == ANJAY_PERSISTENCE_LOCATION_A
                          ? PERSISTENCE_FILENAME_LOC_A
                          : PERSISTENCE_FILENAME_LOC_B,
                  F_OK, AT_EACCESS)) {
        if (mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE) {
            // The file will have to be created so a directory sync is required
            sync_required = true;
        } else {
            return avs_errno(avs_map_errno(errno));
        }
    }

    persistence_cb_ctx_t *ctx = (persistence_cb_ctx_t *) arg;
    avs_log(tutorial, INFO, "Persistence open called %s",
            ctx ? ctx->magic_marker : "");
    *out_stream =
            avs_stream_file_create(location == ANJAY_PERSISTENCE_LOCATION_A
                                           ? PERSISTENCE_FILENAME_LOC_A
                                           : PERSISTENCE_FILENAME_LOC_B,
                                   mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE
                                           ? AVS_STREAM_FILE_WRITE
                                           : AVS_STREAM_FILE_READ);
    avs_error_t err = *out_stream ? AVS_OK : avs_errno(AVS_EIO);

    if (avs_is_err(err)) {
        avs_log(tutorial, ERROR, "Failed to create file stream");
        return err;
    }

    avs_log(tutorial, INFO, "out_stream created %p", (void *) *out_stream);

    if (!sync_required) {
        return AVS_OK;
    }

    // We assume that the path doesn't contain any symlinks, so syncing the
    // parent directory is sufficient to ensure the file's creation is durable
    char path_copy[sizeof(PERSISTENCE_FILENAME_LOC_A)];
    strcpy(path_copy,
           (location == ANJAY_PERSISTENCE_LOCATION_A)
                   ? PERSISTENCE_FILENAME_LOC_A
                   : PERSISTENCE_FILENAME_LOC_B);

    int dirfd = open(dirname(path_copy), O_RDONLY);

    if (dirfd < 0) {
        goto fail;
    }

    if (fsync(dirfd)) {
        int save_errno = errno;
        close(dirfd);
        errno = save_errno;
        goto fail;
    }

    if (close(dirfd)) {
        goto fail;
    }
    return AVS_OK;
fail:
    err = avs_errno(avs_map_errno(errno));
    avs_log(tutorial, ERROR, "Error during file directory synchronization");
    avs_stream_cleanup(out_stream);
    return err;
}

static avs_error_t persistence_close(void *arg, avs_stream_t *stream) {
    assert(stream);
    FILE *file;
    avs_error_t err = AVS_OK;

    persistence_cb_ctx_t *ctx = (persistence_cb_ctx_t *) arg;
    avs_log(tutorial, INFO, "Persistence close called, stream %p %s",
            (void *) stream, ctx ? ctx->magic_marker : "");

    err = avs_stream_file_get_file_pointer(stream, &file);

    if (avs_is_ok(err)) {
        if (fflush(file)) {
            err = avs_errno(avs_map_errno(errno));
        }

        if (fsync(fileno(file))) {
            err = avs_errno(avs_map_errno(errno));
        }
    }

    avs_error_t cleanup_err = avs_stream_cleanup(&stream);

    return avs_is_err(cleanup_err) ? cleanup_err : err;
}

static int
load_buffer_from_file(uint8_t **out, size_t *out_size, const char *filename) {
    FILE *f = fopen(filename, "rb");
    if (!f) {
        avs_log(tutorial, ERROR, "could not open %s", filename);
        return -1;
    }
    int result = -1;
    if (fseek(f, 0, SEEK_END)) {
        goto finish;
    }
    long size = ftell(f);
    if (size < 0 || (unsigned long) size > SIZE_MAX || fseek(f, 0, SEEK_SET)) {
        goto finish;
    }
    *out_size = (size_t) size;
    if (!(*out = (uint8_t *) avs_malloc(*out_size))) {
        goto finish;
    }
    if (fread(*out, *out_size, 1, f) != 1) {
        avs_free(*out);
        *out = NULL;
        goto finish;
    }
    result = 0;
finish:
    fclose(f);
    if (result) {
        avs_log(tutorial, ERROR, "could not read %s", filename);
    }
    return result;
}

static int initialize_objects_with_default_settings(anjay_t *anjay) {
    anjay_security_instance_t security_instance = {
        .bootstrap_server = true,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5694",
        .security_mode = ANJAY_SECURITY_EST
    };

    int result = 0;

    if (load_buffer_from_file(
                (uint8_t **) &security_instance.public_cert_or_psk_identity,
                &security_instance.public_cert_or_psk_identity_size,
                "client_cert.der")
            || load_buffer_from_file(
                       (uint8_t **) &security_instance.private_cert_or_psk_key,
                       &security_instance.private_cert_or_psk_key_size,
                       "client_key.der")
            || load_buffer_from_file(
                       (uint8_t **) &security_instance.server_public_key,
                       &security_instance.server_public_key_size,
                       "server_cert.der")) {
        result = -1;
        goto cleanup;
    }

    // Anjay will assign Instance ID automatically
    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    if (anjay_security_object_add_instance(anjay, &security_instance,
                                           &security_instance_id)) {
        result = -1;
    }

cleanup:
    avs_free((uint8_t *) security_instance.public_cert_or_psk_identity);
    avs_free((uint8_t *) security_instance.private_cert_or_psk_key);
    avs_free((uint8_t *) security_instance.server_public_key);

    return result;
}

static void persistence_failure(void *arg) {
    (void) arg;
    avs_log(tutorial, ERROR, "Persistence failed. Shutting down the client.");
    exit(EXIT_FAILURE);
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        avs_log(tutorial, ERROR, "usage: %s ENDPOINT_NAME", argv[0]);
        return -1;
    }

    signal(SIGINT, signal_handler);

    persistence_cb_ctx_t ctx = { "PER_CTX" };
    const anjay_configuration_t CONFIG = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .persistence_open_cb = persistence_open,
        .persistence_close_cb = persistence_close,
        .persistence_failure_cb = persistence_failure,
        .persistence_cb_arg = (void *) &ctx,

        .trust_store_certs = avs_crypto_certificate_chain_info_from_file(
                "/etc/ssl/certs/ca-certificates.crt"),
        .est_reenroll_config = &(const anjay_est_reenroll_config_t) {
            .enable = true,
            .nominal_usage = 0.8,
            .max_margin = avs_time_duration_from_scalar(7, AVS_TIME_DAY),
            .sren_attempts_count = 5
        },
        .est_cacerts_policy = ANJAY_EST_CACERTS_FOR_EST_SECURITY
    };

    g_anjay = anjay_new(&CONFIG);
    if (!g_anjay) {
        avs_log(tutorial, ERROR, "Could not create Anjay object");
        return -1;
    }

    int result = -1;
    // Setup necessary objects
    if (anjay_security_object_install(g_anjay)
            || anjay_server_object_install(g_anjay)) {
        goto cleanup;
    }

    if (persistence_exists()) {
        if (avs_is_err(anjay_persistence_restore_state(g_anjay))) {
            avs_log(tutorial, ERROR, "Could not restore Anjay state.");
            goto cleanup;
        }
    } else {
        avs_log(tutorial, INFO,
                "No persistence files. Using default settings.");
        if (initialize_objects_with_default_settings(g_anjay)) {
            goto cleanup;
        }
    }

    result = anjay_event_loop_run(g_anjay,
                                  avs_time_duration_from_scalar(1, AVS_TIME_S));

cleanup:
    anjay_delete(g_anjay);
    return result;
}
