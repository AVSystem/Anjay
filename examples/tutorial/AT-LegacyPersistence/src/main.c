#define _POSIX_C_SOURCE 200809L
#include <anjay/access_control.h>
#include <anjay/anjay.h>
#include <anjay/attr_storage.h>
#include <anjay/core.h>
#include <anjay/security.h>
#include <anjay/server.h>
#include <avsystem/commons/avs_log.h>
#include <avsystem/commons/avs_stream_file.h>

#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <avsystem/commons/avs_errno_map.h>

typedef struct persistence_cb_ctx {
    char magic_marker[8];
} persistence_cb_ctx_t;

static anjay_t *g_anjay;

void signal_handler(int signum) {
    if (signum == SIGINT && g_anjay) {
        anjay_event_loop_interrupt(g_anjay);
    }
}

#define PERSISTENCE_FILENAME_LOC_A "persistence_state_A.dat"
#define PERSISTENCE_FILENAME_LOC_B "persistence_state_B.dat"

static bool persistence_exists(void) {
    struct stat info;
    bool file_A_exists = lstat(PERSISTENCE_FILENAME_LOC_A, &info) == 0;
    bool file_B_exists = lstat(PERSISTENCE_FILENAME_LOC_B, &info) == 0;

    return file_A_exists || file_B_exists;
}

#define LEGACY_PERSISTENCE_DIR \
    "tests/integration/data/legacy_persistence/saved_persistence/base/"
#define LEGACY_DM_FILENAME LEGACY_PERSISTENCE_DIR "nosec.dm"
#define LEGACY_ATTRS_FILENAME LEGACY_PERSISTENCE_DIR "nosec.attrs"

static bool legacy_persistence_exists(void) {
    struct stat info;
    bool dm_exists = lstat(LEGACY_DM_FILENAME, &info) == 0;
    bool attrs_exists = lstat(LEGACY_ATTRS_FILENAME, &info) == 0;

    return dm_exists && attrs_exists;
}

avs_error_t persistence_open(void *arg,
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

avs_error_t persistence_close(void *arg, avs_stream_t *stream) {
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

static void persistence_failure(void *arg) {
    (void) arg;
    avs_log(tutorial, ERROR, "Persistence failed. Shutting down the client.");
    exit(EXIT_FAILURE);
}

avs_error_t restore_legacy_persisted_objects_if_possible(anjay_t *anjay,
                                                         void *arg) {
    const persistence_cb_ctx_t *ctx = (const persistence_cb_ctx_t *) arg;
    avs_log(tutorial, INFO,
            "Attempting to restore objects from OLD persistence format %s",
            ctx ? ctx->magic_marker : "");

    if (faccessat(AT_FDCWD, LEGACY_DM_FILENAME, F_OK, AT_EACCESS)
            || faccessat(AT_FDCWD, LEGACY_ATTRS_FILENAME, F_OK, AT_EACCESS)) {
        return avs_errno(avs_map_errno(errno));
    }

    avs_stream_t *dm_stream =
            avs_stream_file_create(LEGACY_DM_FILENAME, AVS_STREAM_FILE_READ);
    avs_stream_t *attrs_stream =
            avs_stream_file_create(LEGACY_ATTRS_FILENAME, AVS_STREAM_FILE_READ);
    avs_error_t result = avs_errno(AVS_EIO);
    avs_error_t dm_cleanup;
    avs_error_t attrs_cleanup;
    if (!dm_stream || !attrs_stream) {
        goto finish;
    }

    result = anjay_security_object_restore_legacy(anjay, dm_stream);
    if (avs_is_err(result)) {
        avs_log(tutorial, ERROR, "Could not restore Security Object");
        goto finish;
    }

    result = anjay_server_object_restore_legacy(anjay, dm_stream);
    if (avs_is_err(result)) {
        avs_log(tutorial, ERROR, "Could not restore Server Object");
        goto finish;
    }

    result = anjay_access_control_restore_legacy(anjay, dm_stream);
    if (avs_is_err(result)) {
        avs_log(tutorial, ERROR, "Could not restore Access Control Object");
        goto finish;
    }

    result = anjay_attr_storage_restore_legacy(anjay, attrs_stream);
    if (avs_is_err(result)) {
        avs_log(tutorial, ERROR, "Could not restore LwM2M attribute storage");
        goto finish;
    }

finish:
    dm_cleanup = avs_stream_cleanup(&dm_stream);
    attrs_cleanup = avs_stream_cleanup(&attrs_stream);
    if (avs_is_err(result)) {
        return result;
    }
    return avs_is_err(dm_cleanup) ? dm_cleanup : attrs_cleanup;
}

void initialize_objects_with_default_settings(anjay_t *anjay) {
    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coap://eu.iot.avsystem.cloud:5683",
        .security_mode = ANJAY_SECURITY_NOSEC
    };

    const anjay_server_instance_t server_instance = {
        .ssid = 1,
        .lifetime = 86400,
        .default_min_period = -1,
        .default_max_period = -1,
        .disable_timeout = -1,
        .binding = "U"
    };

    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    anjay_iid_t server_instance_id = ANJAY_ID_INVALID;
    anjay_security_object_add_instance(anjay, &security_instance,
                                       &security_instance_id);
    anjay_server_object_add_instance(anjay, &server_instance,
                                     &server_instance_id);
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
        .persistence_cb_arg = (void *) &ctx
    };

    g_anjay = anjay_new(&CONFIG);
    if (!g_anjay) {
        avs_log(tutorial, ERROR, "Could not create Anjay object");
        return -1;
    }

    int result = -1;

    // Setup necessary objects
    if (anjay_security_object_install(g_anjay)
            || anjay_server_object_install(g_anjay)
            || anjay_access_control_install(g_anjay)) {
        goto cleanup;
    }

    if (persistence_exists()) {
        if (avs_is_err(anjay_persistence_restore_state(g_anjay))) {
            avs_log(tutorial, ERROR, "Could not restore Anjay state.");
            goto cleanup;
        }
    } else if (legacy_persistence_exists()) {
        if (avs_is_err(anjay_persistence_restore_legacy_state(
                    g_anjay, restore_legacy_persisted_objects_if_possible,
                    (void *) &ctx))) {
            avs_log(tutorial, ERROR, "Could not restore legacy Anjay state.");
            goto cleanup;
        }
    } else {
        avs_log(tutorial, INFO,
                "No persistence files. Using default settings.");
        initialize_objects_with_default_settings(g_anjay);
    }

    result = anjay_event_loop_run(g_anjay,
                                  avs_time_duration_from_scalar(1, AVS_TIME_S));
cleanup:
    anjay_delete(g_anjay);
    return result;
}
