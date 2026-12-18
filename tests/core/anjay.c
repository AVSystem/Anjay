/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <anjay_init.h>

#include <avsystem/commons/avs_stream_inbuf.h>
#include <avsystem/commons/avs_stream_membuf.h>

#define AVS_UNIT_ENABLE_SHORT_ASSERTS
#include <avsystem/commons/avs_unit_test.h>

#include <stdarg.h>
#include <stdio.h>

#include <avsystem/coap/ctx.h>

#include <anjay_modules/anjay_dm_utils.h>

#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)  \
        && defined(ANJAY_WITH_MODULE_SECURITY) \
        && defined(ANJAY_WITH_MODULE_SERVER)
#    include <anjay/security.h>
#    include <anjay/server.h>
#    ifdef ANJAY_WITH_ATTR_STORAGE
#        include <anjay/attr_storage.h>
#    endif // ANJAY_WITH_ATTR_STORAGE
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
#        include <anjay/access_control.h>
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
#endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE && ANJAY_WITH_MODULE_SECURITY &&
           // ANJAY_WITH_MODULE_SERVER

#include "src/core/anjay_servers_inactive.h"
#include "src/core/anjay_servers_reload.h"
#include "src/core/servers/anjay_server_connections.h"
#include "tests/core/coap/utils.h"
#include "tests/core/socket_mock.h"
#include "tests/utils/dm.h"
#include "tests/utils/utils.h"

AVS_UNIT_GLOBAL_INIT(verbose) {
#if defined(AVS_COMMONS_WITH_AVS_LOG) && defined(ANJAY_WITH_LOGS)
    if (verbose < 2) {
        avs_log_set_default_level(AVS_LOG_QUIET);
    }
#endif
}

#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)  \
        && defined(ANJAY_WITH_MODULE_SECURITY) \
        && defined(ANJAY_WITH_MODULE_SERVER)
#    include <avsystem/commons/avs_stream_inbuf.h>
#    include <avsystem/commons/avs_stream_outbuf.h>
#    include <avsystem/commons/avs_stream_v_table.h>

typedef struct {
    unsigned open_count;
    unsigned close_count;
    anjay_persistence_location_t last_location;
    anjay_persistence_open_mode_t last_mode;
    uint64_t last_generation;
    bool retain_storage;
    void *stored_data[2];
    size_t stored_size[2];
    unsigned read_open_count[2];
    // Zero disables failure injection for the given location.
    unsigned fail_read_open_on_attempt[2];
    // Zero disables write failure injection.
    size_t fail_write_after_bytes;
    bool fail_write_open;
    bool fail_write_close;
    unsigned failure_count;
} persistence_test_ctx_t;

typedef struct {
    const avs_stream_v_table_t *vtable;
    avs_stream_t *buffer;
    persistence_test_ctx_t *ctx;
    size_t written;
} persistence_test_stream_t;

static avs_error_t persistence_test_stream_write_some(avs_stream_t *stream,
                                                      const void *buffer,
                                                      size_t *inout_length) {
    persistence_test_stream_t *self = (persistence_test_stream_t *) stream;
    size_t requested = *inout_length;
    if (self->ctx->fail_write_after_bytes) {
        *inout_length =
                AVS_MIN(requested,
                        self->ctx->fail_write_after_bytes - self->written);
    }
    avs_error_t err = avs_stream_write_some(self->buffer, buffer, inout_length);
    self->written += *inout_length;
    if (avs_is_ok(err) && *inout_length < requested) {
        // Keep the successfully written prefix even though this call fails.
        return avs_errno(AVS_EIO);
    }
    return err;
}

static avs_error_t persistence_test_stream_close(avs_stream_t *stream) {
    persistence_test_stream_t *self = (persistence_test_stream_t *) stream;
    return avs_stream_cleanup(&self->buffer);
}

static avs_error_t persistence_test_stream_read(avs_stream_t *stream,
                                                size_t *out_bytes_read,
                                                bool *out_message_finished,
                                                void *buffer,
                                                size_t buffer_length) {
    persistence_test_stream_t *self = (persistence_test_stream_t *) stream;
    return avs_stream_read(self->buffer, out_bytes_read, out_message_finished,
                           buffer, buffer_length);
}

static const avs_stream_v_table_t PERSISTENCE_TEST_STREAM_VTABLE = {
    .write_some = persistence_test_stream_write_some,
    .read = persistence_test_stream_read,
    .close = persistence_test_stream_close
};

#    ifdef ANJAY_WITH_ATTR_STORAGE
static avs_error_t open_persistance_fail(void *arg,
                                         anjay_persistence_location_t location,
                                         anjay_persistence_open_mode_t mode,
                                         avs_stream_t **out_stream) {
    persistence_test_ctx_t *ctx = (persistence_test_ctx_t *) arg;
    ++ctx->open_count;
    ctx->last_location = location;
    ctx->last_mode = mode;
    *out_stream = NULL;
    return avs_errno(AVS_EIO);
}
#    endif // ANJAY_WITH_ATTR_STORAGE

static avs_error_t
open_persistence_membuf(void *arg,
                        anjay_persistence_location_t location,
                        anjay_persistence_open_mode_t mode,
                        avs_stream_t **out_stream) {
    persistence_test_ctx_t *ctx = (persistence_test_ctx_t *) arg;
    ++ctx->open_count;
    ctx->last_location = location;
    ctx->last_mode = mode;
    *out_stream = NULL;
    if (mode == ANJAY_PERSISTENCE_OPEN_READ) {
        ++ctx->read_open_count[location];
        if (ctx->fail_read_open_on_attempt[location]
                == ctx->read_open_count[location]) {
            return avs_errno(AVS_EIO);
        }
        if (!ctx->stored_data[location]) {
            return avs_errno(AVS_ENOENT);
        }
    } else if (ctx->fail_write_open) {
        return avs_errno(AVS_EACCES);
    }
    *out_stream = avs_stream_membuf_create();
    if (!*out_stream) {
        return avs_errno(AVS_ENOMEM);
    }
    if (mode == ANJAY_PERSISTENCE_OPEN_READ) {
        avs_error_t err = avs_stream_write(*out_stream,
                                           ctx->stored_data[location],
                                           ctx->stored_size[location]);
        if (avs_is_err(err)) {
            avs_stream_cleanup(out_stream);
            return err;
        }
    }
    persistence_test_stream_t *test_stream =
            (persistence_test_stream_t *) avs_calloc(1, sizeof(*test_stream));
    if (!test_stream) {
        avs_stream_cleanup(out_stream);
        return avs_errno(AVS_ENOMEM);
    }
    test_stream->vtable = &PERSISTENCE_TEST_STREAM_VTABLE;
    test_stream->buffer = *out_stream;
    test_stream->ctx = ctx;
    *out_stream = (avs_stream_t *) test_stream;
    return AVS_OK;
}

static avs_error_t close_persistence_stream(void *arg, avs_stream_t *stream) {
    persistence_test_stream_t *test_stream =
            (persistence_test_stream_t *) stream;
    // Verify the callback argument before dereferencing it, including when
    // production closes a stream whose generation header could not be read.
    ASSERT_TRUE(arg == test_stream->ctx);
    persistence_test_ctx_t *ctx = (persistence_test_ctx_t *) arg;
    ++ctx->close_count;
    if (ctx->last_mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE) {
        avs_stream_inbuf_t inbuf = AVS_STREAM_INBUF_STATIC_INITIALIZER;
        avs_stream_t *snapshot = test_stream->buffer;
        if (ctx->retain_storage) {
            /**
             * Move the persisted data to a seperate buffer so it will be
             * accesible after closing the stream
             */
            avs_free(ctx->stored_data[ctx->last_location]);
            ctx->stored_data[ctx->last_location] = NULL;
            ASSERT_OK(avs_stream_membuf_take_ownership(
                    test_stream->buffer, &ctx->stored_data[ctx->last_location],
                    &ctx->stored_size[ctx->last_location]));
            avs_stream_inbuf_set_buffer(&inbuf,
                                        ctx->stored_data[ctx->last_location],
                                        ctx->stored_size[ctx->last_location]);
            snapshot = (avs_stream_t *) &inbuf;
        }
        persistence_reader_t reader;
        persistence_reader_init(&reader, snapshot);
        ASSERT_OK(
                generation_number_restore(&reader.ctx, &ctx->last_generation));
    }
    avs_error_t err = avs_stream_cleanup(&stream);
    if (avs_is_ok(err) && ctx->fail_write_close
            && ctx->last_mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE) {
        return avs_errno(AVS_EIO);
    }
    return err;
}

static void count_persistence_failure(void *arg) {
    ++*(unsigned *) arg;
}

#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            || defined(ANJAY_WITH_MODULE_ACCESS_CONTROL)
static int
persistence_test_list_instances(anjay_t *anjay,
                                const anjay_dm_object_def_t *const *obj_ptr,
                                anjay_dm_list_ctx_t *ctx) {
    (void) anjay;
    (void) obj_ptr;
    anjay_dm_emit(ctx, 0);
    return 0;
}

#        ifdef ANJAY_WITH_ATTR_STORAGE
static int
persistence_test_list_resources(anjay_t *anjay,
                                const anjay_dm_object_def_t *const *obj_ptr,
                                anjay_iid_t iid,
                                anjay_dm_resource_list_ctx_t *ctx) {
    (void) anjay;
    (void) obj_ptr;
    (void) iid;
    anjay_dm_emit_res(ctx, 0, ANJAY_DM_RES_RM, ANJAY_DM_RES_PRESENT);
    return 0;
}

#            ifdef ANJAY_WITH_LWM2M11
static int persistence_test_list_resource_instances(
        anjay_t *anjay,
        const anjay_dm_object_def_t *const *obj_ptr,
        anjay_iid_t iid,
        anjay_rid_t rid,
        anjay_dm_list_ctx_t *ctx) {
    (void) anjay;
    (void) obj_ptr;
    (void) iid;
    (void) rid;
    anjay_dm_emit(ctx, 0);
    return 0;
}
#            endif // ANJAY_WITH_LWM2M11
#        endif     // ANJAY_WITH_ATTR_STORAGE

// This object provides an ACL target and an attribute path when enabled.
static const anjay_dm_object_def_t *const PERSISTENCE_TEST_OBJECT = &(
        const anjay_dm_object_def_t) {
    .oid = 2048,
    .handlers = {
        .list_instances = persistence_test_list_instances,
#        ifdef ANJAY_WITH_ATTR_STORAGE
        .list_resources = persistence_test_list_resources,
#            ifdef ANJAY_WITH_LWM2M11
        .list_resource_instances = persistence_test_list_resource_instances
#            endif // ANJAY_WITH_LWM2M11
#        endif     // ANJAY_WITH_ATTR_STORAGE
    }
};
#    endif // ANJAY_WITH_ATTR_STORAGE || ANJAY_WITH_MODULE_ACCESS_CONTROL

static const anjay_security_instance_t PERSISTENCE_TEST_SECURITY = {
    .ssid = 1,
    .server_uri = "coap://127.0.0.1:5683",
    .security_mode = ANJAY_SECURITY_NOSEC,
    .client_holdoff_s = -1,
    .bootstrap_timeout_s = -1
};

static const anjay_server_instance_t PERSISTENCE_TEST_SERVER = {
    .ssid = 1,
    .lifetime = 60,
    .default_min_period = -1,
    .default_max_period = -1,
    .disable_timeout = -1,
    .binding = "U"
};

static anjay_t *new_persistence_test_anjay(const anjay_configuration_t *config,
                                           bool install_access_control) {
    anjay_t *anjay_locked = anjay_new(config);
    ASSERT_NOT_NULL(anjay_locked);
    ASSERT_OK(anjay_security_object_install(anjay_locked));
    ASSERT_OK(anjay_server_object_install(anjay_locked));
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    if (install_access_control) {
        ASSERT_OK(anjay_access_control_install(anjay_locked));
    }
#    else  // ANJAY_WITH_MODULE_ACCESS_CONTROL
    (void) install_access_control;
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            || defined(ANJAY_WITH_MODULE_ACCESS_CONTROL)
    ASSERT_OK(anjay_register_object(anjay_locked, &PERSISTENCE_TEST_OBJECT));
#    endif // ANJAY_WITH_ATTR_STORAGE || ANJAY_WITH_MODULE_ACCESS_CONTROL
    return anjay_locked;
}

static anjay_t *new_persistence_api_test_anjay(persistence_test_ctx_t *ctx) {
    return new_persistence_test_anjay(
            &(const anjay_configuration_t) {
                .endpoint_name = "test",
                .persistence_open_cb = open_persistence_membuf,
                .persistence_close_cb = close_persistence_stream,
                .persistence_cb_arg = ctx,
                .persistence_failure_cb = count_persistence_failure,
                .persistence_failure_cb_arg = &ctx->failure_count
            },
            true);
}

static void assert_persistence_job_runs(anjay_t *anjay_locked,
                                        const persistence_test_ctx_t *ctx,
                                        unsigned expected_open_count) {
    ASSERT_EQ(ctx->open_count, expected_open_count);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NOT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // One scheduler pass must run the job and delete it's handle
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx->open_count, expected_open_count + 1);
}

static void assert_no_persistence_job(anjay_t *anjay_locked) {
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

AVS_UNIT_TEST(persistence, restore_returns_enoent_when_both_locations_missing) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);

    ASSERT_NULL(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    ASSERT_NULL(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    avs_error_t err = anjay_persistence_restore_state(anjay_locked);
    avs_error_t expected_err = avs_errno(AVS_ENOENT);
    ASSERT_EQ(err.category, expected_err.category);
    ASSERT_EQ(err.code, expected_err.code);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_A], 1);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_B], 1);
    ASSERT_EQ(ctx.open_count, 2);
    ASSERT_EQ(ctx.close_count, 0);

    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
}

AVS_UNIT_TEST(persistence, alternates_locations_and_advances_generation) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    const anjay_persistence_location_t expected_locations[] = {
        ANJAY_PERSISTENCE_LOCATION_A, ANJAY_PERSISTENCE_LOCATION_B,
        ANJAY_PERSISTENCE_LOCATION_A
    };
    for (unsigned i = 0; i < AVS_ARRAY_SIZE(expected_locations); ++i) {
        if (i) {
            ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid,
                                                       60 + (int32_t) i));
        }
        ANJAY_MUTEX_LOCK(anjay, anjay_locked);
        ASSERT_EQ(anjay->persistence_generation, i);
        ASSERT_OK(_anjay_persistence_store_state(anjay));
        ASSERT_EQ(ctx.last_mode, ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE);
        ASSERT_EQ(ctx.last_location, expected_locations[i]);
        ASSERT_EQ(ctx.last_generation, i + 1);
        ASSERT_EQ(ctx.open_count, i + 1);
        ASSERT_EQ(ctx.close_count, i + 1);
        ASSERT_EQ(anjay->persistence_location, expected_locations[i]);
        ASSERT_EQ(anjay->persistence_generation, i + 1);
        ANJAY_MUTEX_UNLOCK(anjay_locked);
    }
    anjay_delete(anjay_locked);
}

static void prepare_two_persistence_snapshots(persistence_test_ctx_t *ctx) {
    anjay_t *anjay_locked = new_persistence_api_test_anjay(ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));

    // Serialize complete snapshots: A has generation 1 and Lifetime 60,
    // B has generation 2 and Lifetime 90.
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(ctx->last_generation, 1);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid, 90));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_B);
    ASSERT_EQ(ctx->last_generation, 2);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_NOT_NULL(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    ASSERT_NOT_NULL(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    anjay_delete(anjay_locked);
}

static void prepare_three_persistence_snapshots(persistence_test_ctx_t *ctx) {
    anjay_t *anjay_locked = new_persistence_api_test_anjay(ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));

    // Serialize three snapshots, overwriting A with generation 3 and Lifetime
    // 120 while retaining generation 2 and Lifetime 90 in B.
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(ctx->last_generation, 1);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid, 90));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_B);
    ASSERT_EQ(ctx->last_generation, 2);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid, 120));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(ctx->last_generation, 3);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_NOT_NULL(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    ASSERT_NOT_NULL(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    anjay_delete(anjay_locked);
}

static void
assert_restores_persistence_snapshot(persistence_test_ctx_t *ctx,
                                     anjay_persistence_location_t location,
                                     uint64_t generation,
                                     int64_t expected_lifetime,
                                     bool install_access_control) {
    anjay_t *anjay_locked = new_persistence_test_anjay(
            &(const anjay_configuration_t) {
                .endpoint_name = "test",
                .persistence_open_cb = open_persistence_membuf,
                .persistence_close_cb = close_persistence_stream,
                .persistence_cb_arg = ctx,
                .persistence_failure_cb = count_persistence_failure,
                .persistence_failure_cb_arg = &ctx->failure_count
            },
            install_access_control);
    ASSERT_OK(anjay_persistence_restore_state(anjay_locked));
    ASSERT_TRUE(ctx->read_open_count[ANJAY_PERSISTENCE_LOCATION_A] > 0);
    ASSERT_TRUE(ctx->read_open_count[ANJAY_PERSISTENCE_LOCATION_B] > 0);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    if (!install_access_control) {
        ASSERT_NULL(_anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                                 ANJAY_DM_OID_ACCESS_CONTROL));
    }
    ASSERT_EQ(anjay->persistence_location, location);
    ASSERT_EQ(anjay->persistence_generation, generation);
    int64_t lifetime;
    ASSERT_OK(_anjay_dm_read_resource_i64(
            anjay, &MAKE_RESOURCE_PATH(ANJAY_DM_OID_SERVER, 0, 1), &lifetime));
    ASSERT_EQ(lifetime, expected_lifetime);
    char uri[64];
    ASSERT_OK(_anjay_dm_read_resource_string(
            anjay, &MAKE_RESOURCE_PATH(ANJAY_DM_OID_SECURITY, 0, 0), uri,
            sizeof(uri)));
    ASSERT_EQ_STR(uri, PERSISTENCE_TEST_SECURITY.server_uri);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
}

#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
AVS_UNIT_TEST(persistence, stores_state_without_access_control_installed) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    anjay_t *anjay_locked = new_persistence_test_anjay(
            &(const anjay_configuration_t) {
                .endpoint_name = "test",
                .persistence_open_cb = open_persistence_membuf,
                .persistence_close_cb = close_persistence_stream,
                .persistence_cb_arg = &ctx,
                .persistence_failure_cb = count_persistence_failure,
                .persistence_failure_cb_arg = &ctx.failure_count
            },
            false);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));

    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(_anjay_dm_find_object_by_oid(_anjay_get_dm(anjay),
                                             ANJAY_DM_OID_ACCESS_CONTROL));
    // Store persistence should still work even if AC object isn't installed in
    // the DM.
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.last_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(ctx.last_generation, 1);
    anjay_delete(anjay_locked);

    // Now we will make sure that AC module wasn't persisted (isn't part of the
    // persistence snapshot).
    void *snapshot = ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A];
    ASSERT_NOT_NULL(snapshot);
    avs_stream_inbuf_t inbuf = AVS_STREAM_INBUF_STATIC_INITIALIZER;
    avs_stream_inbuf_set_buffer(&inbuf, snapshot,
                                ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A]);
    persistence_reader_t reader;
    persistence_reader_init(&reader, (avs_stream_t *) &inbuf);
    uint64_t generation;
    ASSERT_OK(generation_number_restore(&reader.ctx, &generation));
    ASSERT_OK(_anjay_persistence_frame_finish(&reader.frame));

    uint8_t tag;
    ASSERT_OK(avs_persistence_u8(&reader.ctx, &tag));
    while (tag != PERSISTENCE_TAG_END) {
        ASSERT_NE(tag, PERSISTENCE_TAG_ACCESS_CONTROL);
        ASSERT_OK(_anjay_persistence_frame_skip(&reader.frame, &reader.ctx));
        ASSERT_OK(avs_persistence_u8(&reader.ctx, &tag));
    }

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         false);
    avs_free(snapshot);
}
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

// Fail the generation-2 write to B. Keep the incomplete file in B and the
// committed generation-1 file in A.
static void
assert_partial_persistence_write_fails(anjay_t *anjay_locked,
                                       persistence_test_ctx_t *ctx) {
    size_t committed_size = ctx->stored_size[ANJAY_PERSISTENCE_LOCATION_A];
    void *committed_data = avs_malloc(committed_size);
    ASSERT_NOT_NULL(committed_data);
    memcpy(committed_data, ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_A],
           committed_size);

    ctx->fail_write_after_bytes = committed_size / 2;
    // Keep the complete generation header in the incomplete file.
    ASSERT_TRUE(ctx->fail_write_after_bytes
                > sizeof(GENERATION_MAGIC) + sizeof(uint64_t));
    avs_error_t err;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    err = _anjay_persistence_store_state(anjay);
    ASSERT_EQ(anjay->persistence_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(anjay->persistence_generation, 1);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(err.category, avs_errno(AVS_EIO).category);
    ASSERT_EQ(err.code, AVS_EIO);
    ASSERT_EQ(ctx->last_location, ANJAY_PERSISTENCE_LOCATION_B);
    ASSERT_EQ(ctx->last_generation, 2);
    ASSERT_NOT_NULL(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    ASSERT_EQ(ctx->stored_size[ANJAY_PERSISTENCE_LOCATION_B],
              ctx->fail_write_after_bytes);
    ASSERT_EQ(ctx->stored_size[ANJAY_PERSISTENCE_LOCATION_A], committed_size);
    ASSERT_EQ_BYTES_SIZED(ctx->stored_data[ANJAY_PERSISTENCE_LOCATION_A],
                          committed_data, committed_size);
    ASSERT_EQ(ctx->close_count, 2);
    ASSERT_EQ(ctx->failure_count, 1);
    avs_free(committed_data);
}

/*
 * Commit generation 1 in A, then attempt to write a changed configuration to B.
 * The write stream retains a prefix before returning AVS_EIO, leaving a
 * readable generation-2 header but incomplete state. Discard the original
 * client and verify that a fresh client rejects B and restores A's committed
 * configuration.
 */
AVS_UNIT_TEST(persistence,
              restores_intact_location_after_partial_write_failure) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.last_location, ANJAY_PERSISTENCE_LOCATION_A);
    ASSERT_EQ(ctx.last_generation, 1);
    ASSERT_EQ(ctx.failure_count, 0);

    ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid, 90));
    assert_partial_persistence_write_fails(anjay_locked, &ctx);
    anjay_delete(anjay_locked);

    // The retained locations outlive the failed client's stream and RAM state.
    ctx.fail_write_after_bytes = 0;
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence, reports_failure_when_write_open_fails) {
    persistence_test_ctx_t ctx = {
        .fail_write_open = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));

    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    avs_error_t err = _anjay_persistence_store_state(anjay);
    ASSERT_EQ(err.category, avs_errno(AVS_EACCES).category);
    ASSERT_EQ(err.code, AVS_EACCES);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ASSERT_TRUE(_anjay_security_object_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.open_count, 1);
    ASSERT_EQ(ctx.close_count, 0);
    ASSERT_EQ(ctx.failure_count, 1);
    anjay_delete(anjay_locked);
}

static void schedule_store_during_cleanup(avs_sched_t *sched, const void *arg) {
    (void) arg;
    anjay_t *anjay_locked = _anjay_get_from_sched(sched);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    avs_sched_t *original_sched = anjay->sched;
    anjay->sched = sched;
    // avs_sched_cleanup() runs due jobs after marking the scheduler as
    // shutting down. By design, the scheduler rejects new jobs at that point,
    // so the store request returns -1. This test relies on running the callback
    // during cleanup. Under normal scheduler operation, scheduling can succeed.
    ASSERT_EQ(_anjay_persistence_schedule_store_state(anjay), -1);
    ASSERT_NULL(anjay->persistence_job_handle);
    anjay->sched = original_sched;
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

AVS_UNIT_TEST(persistence, reports_failure_when_store_scheduling_fails) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    avs_sched_t *sched = avs_sched_new("persistence test", anjay_locked);
    ASSERT_NOT_NULL(sched);
    ASSERT_OK(
            AVS_SCHED_NOW(sched, NULL, schedule_store_during_cleanup, NULL, 0));
    // Run the queued callback during cleanup to force a scheduling failure.
    avs_sched_cleanup(&sched);

    ASSERT_EQ(ctx.open_count, 0);
    ASSERT_EQ(ctx.close_count, 0);
    ASSERT_EQ(ctx.failure_count, 1);
    anjay_delete(anjay_locked);
}

AVS_UNIT_TEST(persistence, reports_failure_when_write_close_fails) {
    persistence_test_ctx_t ctx = {
        .fail_write_close = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));

    // Run one store directly. Processing the pending instance-change
    // notification can also persist state when Access Control is enabled.
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    avs_error_t err = _anjay_persistence_store_state(anjay);
    ASSERT_EQ(err.category, avs_errno(AVS_EIO).category);
    ASSERT_EQ(err.code, AVS_EIO);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ASSERT_TRUE(_anjay_security_object_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.open_count, 1);
    ASSERT_EQ(ctx.close_count, 1);
    ASSERT_EQ(ctx.failure_count, 1);
    anjay_delete(anjay_locked);
}

AVS_UNIT_TEST(persistence, scheduled_save_reports_each_write_close_failure) {
    _anjay_mock_clock_start(avs_time_monotonic_from_scalar(1000, AVS_TIME_S));
    persistence_test_ctx_t ctx = {
        .fail_write_close = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));

    avs_sched_run(anjay_get_scheduler(anjay_locked));

#    if defined(ANJAY_WITH_ACCESS_CONTROL) \
            && defined(ANJAY_WITH_MODULE_ACCESS_CONTROL)
    // anjay_security_object_add_instance() queues an instance-change
    // notification and a separate persistence_store_job(). The notification
    // is scheduled by reschedule_notify() and processed by notify_clb(),
    // which flushes the notification queue. Processing the queue calls
    // _anjay_sync_access_control(), which finishes its transaction through
    // _anjay_dm_transaction_finish(). That calls
    // _anjay_persistence_store_state() directly. The failed close leaves
    // Security modified, so persistence_store_job() calls
    // _anjay_persistence_store_state() and attempts a second save.
    const unsigned expected_attempts = 2;
#    else
    const unsigned expected_attempts = 1;
#    endif // ANJAY_WITH_ACCESS_CONTROL && ANJAY_WITH_MODULE_ACCESS_CONTROL
    ASSERT_EQ(ctx.open_count, expected_attempts);
    ASSERT_EQ(ctx.close_count, expected_attempts);
    ASSERT_EQ(ctx.failure_count, expected_attempts);
    assert_no_persistence_job(anjay_locked);
    anjay_delete(anjay_locked);
    _anjay_mock_clock_finish();
}

AVS_UNIT_TEST(persistence, restores_newer_generation_from_loc_b) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_B, 2,
                                         90, true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence, restores_older_generation_when_newer_loc_b_missing) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);

    // A remains intact; opening the newer B snapshot will return AVS_ENOENT.
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B] = NULL;
    ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] = 0;

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    // ANJAY_PERSISTENCE_LOCATION_B alread was free
}

AVS_UNIT_TEST(persistence,
              restores_older_generation_when_newer_loc_b_checksum_corrupt) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);

    // Preserve B's generation and payload, but invalidate its final checksum.
    size_t size = ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B];
    ASSERT_TRUE(size > 0);
    ((uint8_t *) ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B])[size - 1] ^=
            UINT8_MAX;

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence, restores_newer_generation_from_loc_a) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_three_persistence_snapshots(&ctx);
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 3,
                                         120, true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence, restores_older_generation_when_newer_loc_a_missing) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_three_persistence_snapshots(&ctx);

    // B remains intact; opening the newer A snapshot will return AVS_ENOENT.
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A] = NULL;
    ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A] = 0;

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_B, 2,
                                         90, true);

    // ANJAY_PERSISTENCE_LOCATION_A alread was free
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence,
              restores_older_generation_when_newer_loc_a_checksum_corrupt) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_three_persistence_snapshots(&ctx);

    // Preserve A's generation and payload, but invalidate its final checksum.
    size_t size = ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A];
    ASSERT_TRUE(size > 0);
    ((uint8_t *) ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A])[size - 1] ^=
            UINT8_MAX;

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_B, 2,
                                         90, true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

/*
 * Each location is opened once and its stream is retained for restoration.
 * B contains the newer snapshot (generation 2), but its initial read-open
 * fails with AVS_EIO before its generation can be read. Restore must use the
 * intact A snapshot (generation 1, Lifetime 60), without reopening either
 * location, and close only the successfully opened stream.
 */
AVS_UNIT_TEST(persistence,
              restores_older_snapshot_when_newer_location_open_fails) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);
    ctx.fail_read_open_on_attempt[ANJAY_PERSISTENCE_LOCATION_B] = 1;
    unsigned previous_close_count = ctx.close_count;

    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    avs_error_t err = anjay_persistence_restore_state(anjay_locked);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_B], 1);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_A], 1);
    ASSERT_EQ(ctx.close_count, previous_close_count + 1);
    if (avs_is_ok(err)) {
        ANJAY_MUTEX_LOCK(anjay, anjay_locked);
        ASSERT_EQ(anjay->persistence_location, ANJAY_PERSISTENCE_LOCATION_A);
        ASSERT_EQ(anjay->persistence_generation, 1);
        int64_t lifetime;
        ASSERT_OK(_anjay_dm_read_resource_i64(
                anjay, &MAKE_RESOURCE_PATH(ANJAY_DM_OID_SERVER, 0, 1),
                &lifetime));
        ASSERT_EQ(lifetime, PERSISTENCE_TEST_SERVER.lifetime);
        char uri[64];
        ASSERT_OK(_anjay_dm_read_resource_string(
                anjay, &MAKE_RESOURCE_PATH(ANJAY_DM_OID_SECURITY, 0, 0), uri,
                sizeof(uri)));
        ASSERT_EQ_STR(uri, PERSISTENCE_TEST_SECURITY.server_uri);
        ANJAY_MUTEX_UNLOCK(anjay_locked);
    }
    anjay_delete(anjay_locked);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    ASSERT_OK(err);
}

static void prepare_equal_generation_snapshots(persistence_test_ctx_t *ctx) {
    const anjay_persistence_location_t locations[] = {
        ANJAY_PERSISTENCE_LOCATION_A, ANJAY_PERSISTENCE_LOCATION_B
    };
    for (size_t i = 0; i < AVS_ARRAY_SIZE(locations); ++i) {
        // Independent clients each produce a generation-1 snapshot with a
        // valid checksum. Different Lifetimes identify the restored snapshot.
        persistence_test_ctx_t source_ctx = {
            .retain_storage = true
        };
        anjay_t *anjay_locked = new_persistence_api_test_anjay(&source_ctx);
        anjay_iid_t security_iid = 0;
        anjay_iid_t server_iid = 0;
        anjay_server_instance_t server = PERSISTENCE_TEST_SERVER;
        server.lifetime = i ? 90 : 60;
        ASSERT_OK(anjay_security_object_add_instance(
                anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
        ASSERT_OK(anjay_server_object_add_instance(anjay_locked, &server,
                                                   &server_iid));
        ANJAY_MUTEX_LOCK(anjay, anjay_locked);
        ASSERT_OK(_anjay_persistence_store_state(anjay));
        ASSERT_EQ(source_ctx.last_location, ANJAY_PERSISTENCE_LOCATION_A);
        ASSERT_EQ(source_ctx.last_generation, 1);
        ANJAY_MUTEX_UNLOCK(anjay_locked);
        anjay_delete(anjay_locked);

        // Transfer ownership to the requested location without changing bytes.
        ASSERT_NULL(ctx->stored_data[locations[i]]);
        ctx->stored_data[locations[i]] =
                source_ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A];
        ctx->stored_size[locations[i]] =
                source_ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A];
        ASSERT_NOT_NULL(ctx->stored_data[locations[i]]);
    }
}

AVS_UNIT_TEST(persistence,
              restores_loc_a_when_equal_generations_and_valid_checksums) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_equal_generation_snapshots(&ctx);

    // Normal alternating saves give A odd generations and B even generations.
    // These independently generated snapshots simulate externally supplied
    // equal generations. Both are valid, so the tie is resolved in favor of A.
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         60, true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence,
              restores_loc_b_when_equal_generations_and_loc_a_corrupt) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_equal_generation_snapshots(&ctx);

    // Keep A's generation intact, but invalidate its final checksum byte.
    // A is tried first on a tie; its failed restore must fall back to B.
    size_t size = ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A];
    ASSERT_TRUE(size > 0);
    ((uint8_t *) ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A])[size - 1] ^=
            UINT8_MAX;
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_B, 1,
                                         90, true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

static void snapshot_persistence_state(anjay_unlocked_t *anjay,
                                       void **out_data,
                                       size_t *out_size) {
    avs_stream_t *stream = avs_stream_membuf_create();
    ASSERT_NOT_NULL(stream);
    // Serialize without committing storage or clearing modified flags.
    ASSERT_OK(persistence_store_impl(anjay, stream));
    ASSERT_OK(avs_stream_membuf_take_ownership(stream, out_data, out_size));
    ASSERT_OK(avs_stream_cleanup(&stream));
}

AVS_UNIT_TEST(persistence,
              restores_backup_when_newer_generation_header_truncated) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);

    // B exists and starts with valid GEN magic, but its generation number is
    // missing the final byte. The intact A snapshot must remain usable.
    size_t truncated_size = sizeof(GENERATION_MAGIC) + sizeof(uint64_t) - 1;
    ASSERT_TRUE(ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] > truncated_size);
    ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] = truncated_size;
    unsigned previous_close_count = ctx.close_count;
    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         true);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_A], 1);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_B], 1);
    // Both streams were opened successfully; even the invalid one is closed
    // exactly once, using the configured callback context.
    ASSERT_EQ(ctx.close_count, previous_close_count + 2);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence,
              restores_backup_when_newer_generation_frame_unterminated) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);

    // Locate the end of B's generation value. Truncating there lets the
    // generation decode successfully, then makes frame finalization fail.
    avs_stream_inbuf_t inbuf = AVS_STREAM_INBUF_STATIC_INITIALIZER;
    avs_stream_inbuf_set_buffer(&inbuf,
                                ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B],
                                ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B]);
    persistence_reader_t reader;
    persistence_reader_init(&reader, (avs_stream_t *) &inbuf);
    uint64_t generation;
    ASSERT_OK(generation_number_restore(&reader.ctx, &generation));
    ASSERT_EQ(generation, 2);
    ASSERT_TRUE(inbuf.buffer_offset
                < ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B]);
    ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] = inbuf.buffer_offset;

    assert_restores_persistence_snapshot(&ctx, ANJAY_PERSISTENCE_LOCATION_A, 1,
                                         PERSISTENCE_TEST_SERVER.lifetime,
                                         true);

    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

AVS_UNIT_TEST(persistence, preserves_state_when_both_snapshots_invalid) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    prepare_two_persistence_snapshots(&ctx);

    // Both generation headers remain valid, so restoration attempts newer B
    // and then older A. Each attempt fails only at final checksum validation.
    ASSERT_TRUE(ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A] > 0);
    ASSERT_TRUE(ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] > 0);
    ((uint8_t *) ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A])
            [ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A] - 1] ^= UINT8_MAX;
    ((uint8_t *) ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B])
            [ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_B] - 1] ^= UINT8_MAX;

    // Make any leaked changes from either failed restoration observable.
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_security_instance_t security = PERSISTENCE_TEST_SECURITY;
    security.ssid = 2;
    security.server_uri = "coap://127.0.0.1:7777";
    anjay_server_instance_t server = PERSISTENCE_TEST_SERVER;
    server.ssid = 2;
    server.lifetime = 300;
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(anjay_locked, &security,
                                                 &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(anjay_locked, &server,
                                               &server_iid));
    void *before = NULL;
    size_t before_size = 0;
    anjay_persistence_location_t previous_location;
    unsigned previous_close_count = ctx.close_count;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    snapshot_persistence_state(anjay, &before, &before_size);
    previous_location = anjay->persistence_location;
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    ASSERT_TRUE(avs_is_err(anjay_persistence_restore_state(anjay_locked)));

    void *after = NULL;
    size_t after_size = 0;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    snapshot_persistence_state(anjay, &after, &after_size);
    ASSERT_EQ(after_size, before_size);
    ASSERT_EQ_BYTES_SIZED(after, before, before_size);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ASSERT_EQ(anjay->persistence_location, previous_location);
    ASSERT_EQ(anjay->transaction_state.depth, 0);
    ASSERT_TRUE(_anjay_security_object_is_modified(anjay));
    ASSERT_TRUE(_anjay_server_object_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_A], 1);
    ASSERT_EQ(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_B], 1);
    ASSERT_EQ(ctx.close_count, previous_close_count + 2);
    anjay_delete(anjay_locked);

    avs_free(before);
    avs_free(after);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}

/*
 * Verify that a failed restore rolls back changes made to earlier objects as
 * well as to the object whose restoration fails. Security is restored before
 * Server, so a failure partway through Server restoration must also undo the
 * already completed Security restoration.
 *
 * 1. Create a client with Security and Server instances using SSID 1 and Server
 *    Lifetime 60. Persist it once with retain_storage enabled, leaving a valid
 *    generation-1 snapshot in A and no snapshot in B.
 * 2. Parse A's generation and complete Security data, then the Server header,
 *    instance count, IID, presence flags, SSID and Lifetime. This locates the
 *    truncation boundary without assuming the serialized Security data size.
 *    Parsing uses the source client, which is discarded before the restore
 *    under test.
 * 3. Shorten A's exposed buffer to end immediately after Lifetime. During the
 *    actual restore, Security can be fully replaced and Server can read its
 *    Lifetime, but reading the following Default Minimum Period must fail.
 *    Keep B absent so fallback cannot hide a missing or incomplete rollback.
 * 4. Create a second client with different live state: SSID 2, a different
 *    Security URI and Server Lifetime 300. Serialize its complete persistable
 *    state as the reference, without writing storage or clearing modified
 *    flags. This ensures that retaining data from A would be observable.
 * 5. Call anjay_persistence_restore_state() and require an error. Serialize the
 *    second client's state again and compare it byte for byte with the
 *    reference. Also verify that generation and active location are unchanged,
 *    Security and Server remain marked modified, and the transaction is closed.
 *    Together these checks show that the failed restore preserves the previous
 *    live state, including Security data replaced before the Server failure.
 * 6. Delete the client and explicitly free both reference buffers and retained
 *    storage.
 */
AVS_UNIT_TEST(persistence,
              rolls_back_state_when_server_restore_fails_after_lifetime) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_persistence_store_state(anjay));
    ASSERT_EQ(ctx.last_location, ANJAY_PERSISTENCE_LOCATION_A);

    // Parse the valid prefix to locate the end of Server Lifetime without
    // hardcoding the size of the preceding Security Object data.
    avs_stream_inbuf_t inbuf = AVS_STREAM_INBUF_STATIC_INITIALIZER;
    avs_stream_inbuf_set_buffer(&inbuf,
                                ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A],
                                ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A]);
    persistence_reader_t reader;
    persistence_reader_init(&reader, (avs_stream_t *) &inbuf);
    avs_persistence_context_t *parse_ctx = &reader.ctx;
    uint64_t generation;
    ASSERT_OK(generation_number_restore(parse_ctx, &generation));
    ASSERT_EQ(generation, 1);
    ASSERT_OK(_anjay_persistence_frame_finish(&reader.frame));

    uint8_t tag;
    ASSERT_OK(avs_persistence_u8(parse_ctx, &tag));
    ASSERT_EQ(tag, PERSISTENCE_TAG_SECURITY);
    ASSERT_OK(_anjay_security_object_restore(anjay, parse_ctx));
    ASSERT_OK(_anjay_persistence_frame_finish(&reader.frame));

    ASSERT_OK(avs_persistence_u8(parse_ctx, &tag));
    ASSERT_EQ(tag, PERSISTENCE_TAG_SERVER);
    char server_magic[4];
    const char expected_magic[] = { 'S', 'R', 'V', 4 };
    ASSERT_OK(avs_persistence_bytes(parse_ctx, server_magic,
                                    sizeof(server_magic)));
    ASSERT_EQ_BYTES(server_magic, expected_magic);
    uint32_t instance_count;
    ASSERT_OK(avs_persistence_u32(parse_ctx, &instance_count));
    ASSERT_EQ(instance_count, 1);
    uint16_t iid;
    ASSERT_OK(avs_persistence_u16(parse_ctx, &iid));
    ASSERT_EQ(iid, server_iid);
    // Presence flags: SSID, Binding, Lifetime, Min/Max Period, Disable Timeout,
    // and Notification Storing.
    for (size_t i = 0; i < 7; ++i) {
        bool present;
        ASSERT_OK(avs_persistence_bool(parse_ctx, &present));
    }
    uint16_t ssid;
    uint32_t lifetime;
    ASSERT_OK(avs_persistence_u16(parse_ctx, &ssid));
    ASSERT_EQ(ssid, PERSISTENCE_TEST_SERVER.ssid);
    ASSERT_OK(avs_persistence_u32(parse_ctx, &lifetime));
    ASSERT_EQ(lifetime, PERSISTENCE_TEST_SERVER.lifetime);

    // Truncate immediately after Lifetime. Security restores successfully,
    // but Server restoration fails while reading Default Minimum Period.
    ASSERT_TRUE(inbuf.buffer_offset
                < ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A]);
    ctx.stored_size[ANJAY_PERSISTENCE_LOCATION_A] = inbuf.buffer_offset;
    ASSERT_NULL(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);

    // The live configuration differs from the snapshot in both objects.
    anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_security_instance_t live_security = PERSISTENCE_TEST_SECURITY;
    live_security.ssid = 2;
    live_security.server_uri = "coap://127.0.0.1:7777";
    anjay_server_instance_t live_server = PERSISTENCE_TEST_SERVER;
    live_server.ssid = 2;
    live_server.lifetime = 300;
    ASSERT_OK(anjay_security_object_add_instance(anjay_locked, &live_security,
                                                 &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(anjay_locked, &live_server,
                                               &server_iid));
    void *before = NULL;
    size_t before_size = 0;
    anjay_persistence_location_t previous_location;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    snapshot_persistence_state(anjay, &before, &before_size);
    previous_location = anjay->persistence_location;
    ASSERT_TRUE(_anjay_security_object_is_modified(anjay));
    ASSERT_TRUE(_anjay_server_object_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // restore should fail because we damaged the persistence file
    ASSERT_TRUE(avs_is_err(anjay_persistence_restore_state(anjay_locked)));

    // Check if we rolled back any changed that might have happend during
    // restore process
    void *after = NULL;
    size_t after_size = 0;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    snapshot_persistence_state(anjay, &after, &after_size);
    ASSERT_EQ(after_size, before_size);
    ASSERT_EQ_BYTES_SIZED(after, before, before_size);
    ASSERT_EQ(anjay->persistence_generation, 0);
    ASSERT_EQ(anjay->persistence_location, previous_location);
    ASSERT_EQ(anjay->transaction_state.depth, 0);
    ASSERT_TRUE(_anjay_security_object_is_modified(anjay));
    ASSERT_TRUE(_anjay_server_object_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_TRUE(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_A] > 0);
    ASSERT_TRUE(ctx.read_open_count[ANJAY_PERSISTENCE_LOCATION_B] > 0);
    anjay_delete(anjay_locked);
    avs_free(before);
    avs_free(after);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
}

#    ifdef ANJAY_WITH_ATTR_STORAGE
AVS_UNIT_TEST(persistence, schedules_attribute_cleanup) {
    persistence_test_ctx_t ctx = {
        .retain_storage = true
    };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));

    anjay_dm_object_def_t other_object = *PERSISTENCE_TEST_OBJECT;
    other_object.oid = 2049;
    const anjay_dm_object_def_t *other_object_ptr = &other_object;
    ASSERT_OK(anjay_register_object(anjay_locked, &other_object_ptr));

    anjay_dm_oi_attributes_t attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    attrs.min_period = 7;
    ASSERT_OK(anjay_attr_storage_set_object_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, &attrs));
    ASSERT_OK(anjay_attr_storage_set_object_attrs(anjay_locked, 1,
                                                  other_object.oid, &attrs));
    assert_persistence_job_runs(anjay_locked, &ctx, 0);
    anjay_delete(anjay_locked);

    anjay_locked = new_persistence_api_test_anjay(&ctx);
    ASSERT_OK(anjay_persistence_restore_state(anjay_locked));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_EQ(AVS_LIST_SIZE(anjay->attr_storage.objects), 2);
    ASSERT_NOT_NULL(anjay->attr_storage.clear_nonexistent_entries_job);
    ASSERT_FALSE(anjay->attr_storage.modified_since_persist);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // The new client registers only the first test object.
    _anjay_test_dm_unsched_notify_clb(anjay_locked);
    _anjay_test_dm_unsched_reload_sockets(anjay_locked);
    anjay_sched_run(anjay_locked);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(anjay->attr_storage.clear_nonexistent_entries_job);
    ASSERT_EQ(AVS_LIST_SIZE(anjay->attr_storage.objects), 1);
    attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    ASSERT_OK(_anjay_dm_call_object_read_default_attrs(
            anjay,
            _anjay_dm_find_object_by_oid(&anjay->dm,
                                         PERSISTENCE_TEST_OBJECT->oid),
            1, &attrs));
    ASSERT_EQ(attrs.min_period, 7);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_A]);
    avs_free(ctx.stored_data[ANJAY_PERSISTENCE_LOCATION_B]);
}
#    endif // ANJAY_WITH_ATTR_STORAGE

AVS_UNIT_TEST(persistence_job, rejects_public_api_during_transaction) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    assert_persistence_job_runs(anjay_locked, &ctx, 0);

    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_OK(_anjay_dm_transaction_begin(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_iid_t new_iid = ANJAY_ID_INVALID;
    anjay_security_instance_t second_security = PERSISTENCE_TEST_SECURITY;
    second_security.ssid = 2;
    anjay_server_instance_t second_server = PERSISTENCE_TEST_SERVER;
    second_server.ssid = 2;
#    ifdef ANJAY_WITH_ATTR_STORAGE
    anjay_dm_oi_attributes_t oi_attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    oi_attrs.min_period = 5;
    anjay_dm_r_attributes_t r_attrs = ANJAY_DM_R_ATTRIBUTES_EMPTY;
    r_attrs.common.min_period = 5;
#    endif // ANJAY_WITH_ATTR_STORAGE

    // Security
    ASSERT_FAIL(anjay_security_object_add_instance(anjay_locked,
                                                   &second_security, &new_iid));
    anjay_security_object_purge(anjay_locked);
    assert_no_persistence_job(anjay_locked);

    // Server
    ASSERT_FAIL(anjay_server_object_add_instance(anjay_locked, &second_server,
                                                 &new_iid));
    ASSERT_FAIL(anjay_server_object_set_lifetime(anjay_locked, server_iid, 90));
    anjay_server_object_purge(anjay_locked);
    assert_no_persistence_job(anjay_locked);

#    ifdef ANJAY_WITH_ATTR_STORAGE
    // Attribute Storage
    ASSERT_FAIL(anjay_attr_storage_set_object_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, &oi_attrs));
    ASSERT_FAIL(anjay_attr_storage_set_instance_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, &oi_attrs));
    ASSERT_FAIL(anjay_attr_storage_set_resource_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, 0, &r_attrs));
#        ifdef ANJAY_WITH_LWM2M11
    ASSERT_FAIL(anjay_attr_storage_set_resource_instance_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, 0, 0, &r_attrs));
#        endif // ANJAY_WITH_LWM2M11
    anjay_attr_storage_purge(anjay_locked);
    assert_no_persistence_job(anjay_locked);
#    endif // ANJAY_WITH_ATTR_STORAGE

#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    // Access Control
    ASSERT_FAIL(anjay_access_control_set_owner(
            anjay_locked, PERSISTENCE_TEST_OBJECT->oid, 0, 1, NULL));
    ASSERT_FAIL(anjay_access_control_set_acl(anjay_locked,
                                             PERSISTENCE_TEST_OBJECT->oid, 0, 1,
                                             ANJAY_ACCESS_MASK_READ));
    anjay_access_control_purge(anjay_locked);
    assert_no_persistence_job(anjay_locked);
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

    assert_no_persistence_job(anjay_locked);

    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_FAIL(_anjay_dm_transaction_finish(anjay, -1));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
    ASSERT_EQ(ctx.open_count, 1);
}

AVS_UNIT_TEST(persistence_job, schedules_each_public_api_change) {
    persistence_test_ctx_t ctx = { 0 };
    unsigned expected_open_count = 0;
    anjay_t *anjay_locked = new_persistence_api_test_anjay(&ctx);

    // Security: add a usable account, then let its job complete.
    anjay_iid_t security_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);

    // Server: add an instance and change its Lifetime in separate passes.
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    ASSERT_OK(anjay_server_object_set_lifetime(anjay_locked, server_iid, 90));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);

#    ifdef ANJAY_WITH_ATTR_STORAGE
    // Attribute Storage: set attributes at each supported path level.
    anjay_dm_oi_attributes_t oi_attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    oi_attrs.min_period = 5;
    anjay_dm_r_attributes_t r_attrs = ANJAY_DM_R_ATTRIBUTES_EMPTY;
    r_attrs.common.min_period = 5;
    ASSERT_OK(anjay_attr_storage_set_object_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, &oi_attrs));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    ASSERT_OK(anjay_attr_storage_set_instance_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, &oi_attrs));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    ASSERT_OK(anjay_attr_storage_set_resource_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, 0, &r_attrs));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
#        ifdef ANJAY_WITH_LWM2M11
    ASSERT_OK(anjay_attr_storage_set_resource_instance_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, 0, 0, 0, &r_attrs));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
#        endif // ANJAY_WITH_LWM2M11
#    endif     // ANJAY_WITH_ATTR_STORAGE

#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    // Access Control: owner and ACL changes each queue an independent job.
    ASSERT_OK(anjay_access_control_set_owner(
            anjay_locked, PERSISTENCE_TEST_OBJECT->oid, 0, 1, NULL));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    ASSERT_OK(anjay_access_control_set_acl(anjay_locked,
                                           PERSISTENCE_TEST_OBJECT->oid, 0, 1,
                                           ANJAY_ACCESS_MASK_READ));
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL

#    ifdef ANJAY_WITH_ATTR_STORAGE
    // Attribute Storage: purge queues a job after the preceding writes.
    anjay_attr_storage_purge(anjay_locked);
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
#    endif // ANJAY_WITH_ATTR_STORAGE

    // Purge APIs: each remaining module clears its pending job after one pass.
#    ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    anjay_access_control_purge(anjay_locked);
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
#    endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    anjay_security_object_purge(anjay_locked);
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    anjay_server_object_purge(anjay_locked);
    assert_persistence_job_runs(anjay_locked, &ctx, expected_open_count++);
    anjay_delete(anjay_locked);
}

#    ifdef ANJAY_WITH_ATTR_STORAGE
static void prepare_attr_storage_purge_test(anjay_t *anjay_locked,
                                            persistence_test_ctx_t *ctx) {
    anjay_iid_t security_iid = 0;
    anjay_iid_t server_iid = 0;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &security_iid));
    ASSERT_OK(anjay_server_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SERVER, &server_iid));
    ASSERT_OK(anjay_register_object(anjay_locked, &PERSISTENCE_TEST_OBJECT));

    anjay_dm_oi_attributes_t attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    attrs.min_period = 5;
    ASSERT_OK(anjay_attr_storage_set_object_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, &attrs));

    // Finish setup persistence before testing the first purge job.
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    assert_no_persistence_job(anjay_locked);
    ctx->open_count = 0;
}

AVS_UNIT_TEST(persistence_job, coalesces_public_api_changes) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = anjay_new(&(const anjay_configuration_t) {
        .endpoint_name = "test",
        .persistence_open_cb = open_persistance_fail,
        .persistence_close_cb = close_persistence_stream,
        .persistence_cb_arg = &ctx,
        .persistence_failure_cb = count_persistence_failure,
        .persistence_failure_cb_arg = &ctx.failure_count
    });
    ASSERT_NOT_NULL(anjay_locked);
    ASSERT_OK(anjay_security_object_install(anjay_locked));
    ASSERT_OK(anjay_server_object_install(anjay_locked));
    prepare_attr_storage_purge_test(anjay_locked, &ctx);

    anjay_attr_storage_purge(anjay_locked);
    avs_sched_handle_t first_job = NULL;
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    first_job = anjay->persistence_job_handle;
    ASSERT_NOT_NULL(first_job);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // A second change before the scheduler runs must share the first job.
    anjay_dm_oi_attributes_t attrs = ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    attrs.min_period = 6;
    ASSERT_OK(anjay_attr_storage_set_object_attrs(
            anjay_locked, 1, PERSISTENCE_TEST_OBJECT->oid, &attrs));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_TRUE(anjay->persistence_job_handle == first_job);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    ASSERT_EQ(ctx.open_count, 0);

    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // Once the previous job has run, purging the new attributes queues a job.
    anjay_attr_storage_purge(anjay_locked);
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 2);
    anjay_delete(anjay_locked);
}

AVS_UNIT_TEST(persistence_job, persists_api_change_after_rollback) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = anjay_new(&(const anjay_configuration_t) {
        .endpoint_name = "test",
        .persistence_open_cb = open_persistence_membuf,
        .persistence_close_cb = close_persistence_stream,
        .persistence_cb_arg = &ctx,
        .persistence_failure_cb = count_persistence_failure,
        .persistence_failure_cb_arg = &ctx.failure_count
    });
    ASSERT_NOT_NULL(anjay_locked);
    ASSERT_OK(anjay_security_object_install(anjay_locked));
    ASSERT_OK(anjay_server_object_install(anjay_locked));
#        ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    ASSERT_OK(anjay_access_control_install(anjay_locked));
#        endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    prepare_attr_storage_purge_test(anjay_locked, &ctx);
    _anjay_mock_clock_start(avs_time_monotonic_from_scalar(1000, AVS_TIME_S));

    anjay_attr_storage_purge(anjay_locked);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_TRUE(_anjay_attr_storage_is_modified(anjay));
    ASSERT_OK(_anjay_dm_transaction_begin(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // Run the scheduler job while the outer transaction is still open.
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 0);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_TRUE(_anjay_attr_storage_is_modified(anjay));
    ASSERT_NOT_NULL(anjay->persistence_job_handle);
    ASSERT_FAIL(_anjay_dm_transaction_finish(anjay, -1));
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // Rollback leaves the deferred job pending until its five-millisecond
    // delay.
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 0);
    _anjay_mock_clock_advance(avs_time_duration_from_scalar(5, AVS_TIME_MS));

    // Rollback leaves the earlier API change for the delayed store.
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_FALSE(_anjay_attr_storage_is_modified(anjay));
    ASSERT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
    _anjay_mock_clock_finish();
}

AVS_UNIT_TEST(persistence_job, commit_stores_api_change_once) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = anjay_new(&(const anjay_configuration_t) {
        .endpoint_name = "test",
        .persistence_open_cb = open_persistence_membuf,
        .persistence_close_cb = close_persistence_stream,
        .persistence_cb_arg = &ctx,
        .persistence_failure_cb = count_persistence_failure,
        .persistence_failure_cb_arg = &ctx.failure_count
    });
    ASSERT_NOT_NULL(anjay_locked);
    ASSERT_OK(anjay_security_object_install(anjay_locked));
    ASSERT_OK(anjay_server_object_install(anjay_locked));
#        ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
    ASSERT_OK(anjay_access_control_install(anjay_locked));
#        endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
    prepare_attr_storage_purge_test(anjay_locked, &ctx);
    _anjay_mock_clock_start(avs_time_monotonic_from_scalar(1000, AVS_TIME_S));

    anjay_attr_storage_purge(anjay_locked);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_TRUE(_anjay_attr_storage_is_modified(anjay));
    ASSERT_OK(_anjay_dm_transaction_begin(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // The scheduled job must wait until the outer transaction commits.
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 0);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NOT_NULL(anjay->persistence_job_handle);
    ASSERT_OK(_anjay_dm_transaction_finish(anjay, 0));
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // Commit stores the API change before the delayed job becomes due.
    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_FALSE(_anjay_attr_storage_is_modified(anjay));
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NOT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // After five milliseconds, the pending job skips the already clean state.
    _anjay_mock_clock_advance(avs_time_duration_from_scalar(5, AVS_TIME_MS));
    avs_sched_run(anjay_get_scheduler(anjay_locked));
    ASSERT_EQ(ctx.open_count, 1);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    anjay_delete(anjay_locked);
    _anjay_mock_clock_finish();
}

AVS_UNIT_TEST(persistence_job, cancels_pending_change_on_delete) {
    persistence_test_ctx_t ctx = { 0 };
    anjay_t *anjay_locked = anjay_new(&(const anjay_configuration_t) {
        .endpoint_name = "test",
        .persistence_open_cb = open_persistance_fail,
        .persistence_close_cb = close_persistence_stream,
        .persistence_cb_arg = &ctx,
        .persistence_failure_cb = count_persistence_failure,
        .persistence_failure_cb_arg = &ctx.failure_count
    });
    ASSERT_NOT_NULL(anjay_locked);
    ASSERT_OK(anjay_security_object_install(anjay_locked));
    ASSERT_OK(anjay_server_object_install(anjay_locked));
    prepare_attr_storage_purge_test(anjay_locked, &ctx);

    anjay_attr_storage_purge(anjay_locked);
    ASSERT_EQ(ctx.open_count, 0);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    ASSERT_NOT_NULL(anjay->persistence_job_handle);
    ANJAY_MUTEX_UNLOCK(anjay_locked);

    // Deleting Anjay cancels the pending store before its modules are torn
    // down.
    anjay_delete(anjay_locked);
    ASSERT_EQ(ctx.open_count, 0);
}
#    endif // ANJAY_WITH_ATTR_STORAGE

// In-memory A/B persistence storage.
typedef struct {
    uint8_t data[4096];
    size_t size;
    bool present;
} persistence_blob_t;

typedef struct {
    persistence_blob_t blob_a;
    persistence_blob_t blob_b;
    avs_stream_inbuf_t in_stream_a;
    avs_stream_inbuf_t in_stream_b;
    avs_stream_outbuf_t out_stream;
    persistence_blob_t *write_blob;
    unsigned failure_count;
} ab_storage_t;

#    define AB_STORAGE_INITIALIZER                              \
        {                                                       \
            .in_stream_a = AVS_STREAM_INBUF_STATIC_INITIALIZER, \
            .in_stream_b = AVS_STREAM_INBUF_STATIC_INITIALIZER, \
            .out_stream = AVS_STREAM_OUTBUF_STATIC_INITIALIZER  \
        }

static persistence_blob_t *blob_at(ab_storage_t *storage,
                                   anjay_persistence_location_t location) {
    return location == ANJAY_PERSISTENCE_LOCATION_A ? &storage->blob_a
                                                    : &storage->blob_b;
}

static avs_stream_inbuf_t *
in_stream_for(ab_storage_t *storage, anjay_persistence_location_t location) {
    return location == ANJAY_PERSISTENCE_LOCATION_A ? &storage->in_stream_a
                                                    : &storage->in_stream_b;
}

static void start_writing(avs_stream_outbuf_t *stream,
                          persistence_blob_t *blob) {
    avs_stream_outbuf_set_buffer(stream, blob->data, sizeof(blob->data));
}

static void finish_writing(avs_stream_outbuf_t *stream,
                           persistence_blob_t *blob) {
    blob->size = avs_stream_outbuf_offset(stream);
    blob->present = true;
}

static avs_error_t ab_open(void *arg,
                           anjay_persistence_location_t location,
                           anjay_persistence_open_mode_t mode,
                           avs_stream_t **out_stream) {
    ab_storage_t *storage = (ab_storage_t *) arg;
    persistence_blob_t *blob = blob_at(storage, location);
    if (mode == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE) {
        storage->write_blob = blob;
        start_writing(&storage->out_stream, blob);
        *out_stream = (avs_stream_t *) &storage->out_stream;
    } else {
        if (!blob->present) {
            return avs_errno(AVS_ENOENT);
        }
        avs_stream_inbuf_t *in = in_stream_for(storage, location);
        avs_stream_inbuf_set_buffer(in, blob->data, blob->size);
        *out_stream = (avs_stream_t *) in;
    }
    return AVS_OK;
}

static avs_error_t ab_close(void *arg, avs_stream_t *stream) {
    ab_storage_t *storage = (ab_storage_t *) arg;
    if (stream == (avs_stream_t *) &storage->out_stream) {
        finish_writing(&storage->out_stream, storage->write_blob);
    }
    return AVS_OK;
}

static anjay_t *new_ab_test_anjay(ab_storage_t *storage,
                                  int32_t server_lifetime) {
    anjay_t *anjay_locked = new_persistence_test_anjay(
            &(const anjay_configuration_t) {
                .endpoint_name = "test",
                .persistence_open_cb = ab_open,
                .persistence_close_cb = ab_close,
                .persistence_cb_arg = storage,
                .persistence_failure_cb = count_persistence_failure,
                .persistence_failure_cb_arg = &storage->failure_count
            },
            true);
    anjay_iid_t iid = ANJAY_ID_INVALID;
    ASSERT_OK(anjay_security_object_add_instance(
            anjay_locked, &PERSISTENCE_TEST_SECURITY, &iid));
    anjay_server_instance_t server = PERSISTENCE_TEST_SERVER;
    server.lifetime = server_lifetime;
    iid = ANJAY_ID_INVALID;
    ASSERT_OK(anjay_server_object_add_instance(anjay_locked, &server, &iid));
    return anjay_locked;
}

// Serializes the current state in a form that can be compared byte by byte.
static void snapshot_state(anjay_t *anjay_locked, persistence_blob_t *out) {
    avs_stream_outbuf_t stream = AVS_STREAM_OUTBUF_STATIC_INITIALIZER;
    start_writing(&stream, out);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    const uint64_t generation = anjay->persistence_generation;
    anjay->persistence_generation = 0;
    ASSERT_OK(persistence_store_impl(anjay, (avs_stream_t *) &stream));
    anjay->persistence_generation = generation;
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    finish_writing(&stream, out);
}

static void assert_same_state(anjay_t *actual, anjay_t *expected) {
    persistence_blob_t actual_blob;
    persistence_blob_t expected_blob;
    snapshot_state(actual, &actual_blob);
    snapshot_state(expected, &expected_blob);
    ASSERT_EQ(actual_blob.size, expected_blob.size);
    ASSERT_EQ_BYTES_SIZED(actual_blob.data, expected_blob.data,
                          expected_blob.size);
}

typedef struct {
    // frame of the module with this tag is not written, if non-zero
    persistence_tag_t omit_tag;
    // an extra frame with this tag is written before the Server frame
    persistence_tag_t unknown_tag;
    // the contents of the unknown frame are not covered by the checksum
    bool unknown_bypasses_checksum;
    // the Security frame is written twice
    bool duplicate_security;
    // an extra byte is written at the end of the Security frame
    bool trailing_byte_in_security;
} test_file_options_t;

static void write_test_file(anjay_t *anjay_locked,
                            const test_file_options_t *opts,
                            persistence_blob_t *out) {
    avs_stream_outbuf_t stream = AVS_STREAM_OUTBUF_STATIC_INITIALIZER;
    start_writing(&stream, out);
    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_writer(&frame, (avs_stream_t *) &stream);
    avs_persistence_context_t ctx = avs_persistence_store_context_create(
            _anjay_persistence_frame_stream(&frame));

    uint64_t gen = 1;
    ASSERT_OK(generation_number_persist(&ctx, &gen));
    ASSERT_OK(_anjay_persistence_frame_end(&frame));
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    for (size_t i = 0; i < AVS_ARRAY_SIZE(PERSISTENCE_MODULES); ++i) {
        const persistence_module_t *module = &PERSISTENCE_MODULES[i];
        if (opts->unknown_tag && module->tag == PERSISTENCE_TAG_SERVER) {
            // lots of 0xFF and 0x00 bytes, to exercise escaping
            uint8_t payload[100];
            for (size_t j = 0; j < sizeof(payload); ++j) {
                payload[j] =
                        (j % 4 == 0) ? 0xFF : (j % 7 == 0) ? 0x00 : (uint8_t) j;
            }
            uint8_t tag = (uint8_t) opts->unknown_tag;
            ASSERT_OK(avs_persistence_u8(&ctx, &tag));
            if (opts->unknown_bypasses_checksum) {
                ASSERT_OK(avs_stream_write(_anjay_persistence_frame_stream(
                                                   &frame),
                                           payload, sizeof(payload)));
            } else {
                ASSERT_OK(
                        avs_persistence_bytes(&ctx, payload, sizeof(payload)));
            }
            ASSERT_OK(_anjay_persistence_frame_end(&frame));
        }
        if (module->tag == opts->omit_tag) {
            continue;
        }
        const bool duplicate = opts->duplicate_security
                               && module->tag == PERSISTENCE_TAG_SECURITY;
        for (int repeat = 0; repeat < (duplicate ? 2 : 1); ++repeat) {
            uint8_t tag = (uint8_t) module->tag;
            ASSERT_OK(avs_persistence_u8(&ctx, &tag));
            ASSERT_OK(module->persist(anjay, &ctx));
            if (opts->trailing_byte_in_security
                    && module->tag == PERSISTENCE_TAG_SECURITY) {
                uint8_t extra = 0x42;
                ASSERT_OK(avs_persistence_u8(&ctx, &extra));
            }
            ASSERT_OK(_anjay_persistence_frame_end(&frame));
        }
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
    uint8_t end_tag = PERSISTENCE_TAG_END;
    ASSERT_OK(avs_persistence_u8(&ctx, &end_tag));
    ASSERT_OK(checksum_persist(&ctx));
    ASSERT_OK(_anjay_persistence_frame_end(&frame));
    finish_writing(&stream, out);
}

#    define WRITER_LIFETIME 60
#    define RESTORER_LIFETIME 120

// Restores a file crafted from the state of a "writer" Anjay into a fresh one,
// whose Server lifetime is different, so that it's visible whether it has
// been overwritten.
static avs_error_t restore_crafted_file(ab_storage_t *storage,
                                        const test_file_options_t *opts,
                                        anjay_t **out_restored,
                                        anjay_t **out_writer) {
    anjay_t *writer = new_ab_test_anjay(storage, WRITER_LIFETIME);
    write_test_file(writer, opts,
                    blob_at(storage, ANJAY_PERSISTENCE_LOCATION_A));
    *out_restored = new_ab_test_anjay(storage, RESTORER_LIFETIME);
    *out_writer = writer;
    return anjay_persistence_restore_state(*out_restored);
}

AVS_UNIT_TEST(persistence_restore, unknown_frame_is_skipped) {
    ab_storage_t storage = AB_STORAGE_INITIALIZER;
    // 0x7F is not a known module tag
    anjay_t *restored;
    anjay_t *writer;
    ASSERT_OK(restore_crafted_file(&storage,
                                   &(const test_file_options_t) {
                                       .unknown_tag = (persistence_tag_t) 0x7F
                                   },
                                   &restored, &writer));
    assert_same_state(restored, writer);
    anjay_delete(restored);
    anjay_delete(writer);
}

AVS_UNIT_TEST(persistence_restore, skipped_frame_is_covered_by_checksum) {
    ab_storage_t storage = AB_STORAGE_INITIALIZER;
    anjay_t *restored;
    anjay_t *writer;
    ASSERT_FAIL(
            restore_crafted_file(&storage,
                                 &(const test_file_options_t) {
                                     .unknown_tag = (persistence_tag_t) 0x7F,
                                     .unknown_bypasses_checksum = true
                                 },
                                 &restored, &writer));
    anjay_delete(restored);
    anjay_delete(writer);
}

AVS_UNIT_TEST(persistence_restore, module_without_frame_is_left_unchanged) {
    ab_storage_t storage = AB_STORAGE_INITIALIZER;
    anjay_t *restored;
    anjay_t *writer;
    ASSERT_OK(restore_crafted_file(&storage,
                                   &(const test_file_options_t) {
                                       .omit_tag = PERSISTENCE_TAG_SERVER
                                   },
                                   &restored, &writer));

    // Security comes from the file, Server is the original one
    ab_storage_t unused = AB_STORAGE_INITIALIZER;
    anjay_t *expected = new_ab_test_anjay(&unused, RESTORER_LIFETIME);
    assert_same_state(restored, expected);
    anjay_delete(expected);
    anjay_delete(restored);
    anjay_delete(writer);
}

AVS_UNIT_TEST(persistence_restore, duplicated_frame_is_rejected) {
    ab_storage_t storage = AB_STORAGE_INITIALIZER;
    anjay_t *restored;
    anjay_t *writer;
    ASSERT_FAIL(restore_crafted_file(&storage,
                                     &(const test_file_options_t) {
                                         .duplicate_security = true
                                     },
                                     &restored, &writer));
    anjay_delete(restored);
    anjay_delete(writer);
}

AVS_UNIT_TEST(persistence_restore, unconsumed_data_in_known_frame_is_rejected) {
    ab_storage_t storage = AB_STORAGE_INITIALIZER;
    anjay_t *restored;
    anjay_t *writer;
    ASSERT_FAIL(restore_crafted_file(&storage,
                                     &(const test_file_options_t) {
                                         .trailing_byte_in_security = true
                                     },
                                     &restored, &writer));
    anjay_delete(restored);
    anjay_delete(writer);
}
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE && ANJAY_WITH_MODULE_SECURITY &&
       // ANJAY_WITH_MODULE_SERVER

#define TEST_NULLABLE_STRING_EQUAL(Actual, Expected) \
    do {                                             \
        if (Expected != NULL) {                      \
            ASSERT_NOT_NULL((Actual));               \
            ASSERT_EQ_STR((Actual), (Expected));     \
        } else {                                     \
            ASSERT_NULL((Actual));                   \
        }                                            \
    } while (0)

#define TEST_SPLIT_QUERY_STRING(QueryString, ExpectedKey, ExpectedValue) \
    do {                                                                 \
        char buf[] = QueryString;                                        \
        const char *key;                                                 \
        const char *value;                                               \
        split_query_string(buf, &key, &value);                           \
        TEST_NULLABLE_STRING_EQUAL(key, ExpectedKey);                    \
        TEST_NULLABLE_STRING_EQUAL(value, ExpectedValue);                \
    } while (0)

AVS_UNIT_TEST(parse_headers, split_query_string) {
    TEST_SPLIT_QUERY_STRING("", "", NULL);
    TEST_SPLIT_QUERY_STRING("key", "key", NULL);
    TEST_SPLIT_QUERY_STRING("key=", "key", "");
    TEST_SPLIT_QUERY_STRING("=value", "", "value");
    TEST_SPLIT_QUERY_STRING("key=value", "key", "value");
}

#undef TEST_SPLIT_QUERY_STRING
#undef TEST_NULLABLE_STRING_EQUAL

#ifdef ANJAY_WITH_LWM2M12
#    define PARSE_QUERY_WRAPPED parse_query
#    define PARSE_QUERIES_WRAPPED parse_queries
// NOTE: Additional parameter for code compatibility with the version including
// LwM2M 1.2 commercial feature
#else // ANJAY_WITH_LWM2M12
#    define PARSE_QUERY_WRAPPED(OutAttrs, OutDepth, Key, Value)               \
        ({                                                                    \
            int parse_query_result = parse_query((OutAttrs), (Key), (Value)); \
            *(OutDepth) = -1;                                                 \
            parse_query_result;                                               \
        })
#    define PARSE_QUERIES_WRAPPED(Header, OutAttrs, OutDepth)               \
        ({                                                                  \
            int parse_queries_result = parse_queries((Header), (OutAttrs)); \
            *(OutDepth) = -1;                                               \
            parse_queries_result;                                           \
        })
#endif // ANJAY_WITH_LWM2M12

#define TEST_PARSE_ATTRIBUTE_SUCCESS(Key, Value, ExpectedField,         \
                                     ExpectedHasField, ExpectedValue)   \
    do {                                                                \
        anjay_request_attributes_t attrs = { 0 };                       \
        int8_t depth = -1;                                              \
        ASSERT_OK(PARSE_QUERY_WRAPPED(&attrs, &depth, (Key), (Value))); \
        ASSERT_EQ(depth, -1);                                           \
        ASSERT_EQ(attrs.values.ExpectedField, (ExpectedValue));         \
        anjay_request_attributes_t expected;                            \
        memset(&expected, 0, sizeof(expected));                         \
        expected.ExpectedHasField = true;                               \
        expected.values.ExpectedField = (ExpectedValue);                \
        ASSERT_EQ_BYTES_SIZED(&attrs, &expected,                        \
                              sizeof(anjay_request_attributes_t));      \
    } while (0)

#define TEST_PARSE_ATTRIBUTE_FAIL(Key, Value)                             \
    do {                                                                  \
        anjay_request_attributes_t attrs = { 0 };                         \
        int8_t depth = -1;                                                \
        ASSERT_FAIL(PARSE_QUERY_WRAPPED(&attrs, &depth, (Key), (Value))); \
    } while (0);

AVS_UNIT_TEST(parse_headers, parse_attribute) {
    TEST_PARSE_ATTRIBUTE_SUCCESS("pmin", "123", common.min_period,
                                 has_min_period, 123);
    TEST_PARSE_ATTRIBUTE_SUCCESS("pmin", NULL, common.min_period,
                                 has_min_period, -1);
    TEST_PARSE_ATTRIBUTE_FAIL("pmin", "123.4");
    TEST_PARSE_ATTRIBUTE_FAIL("pmin", "woof");
    TEST_PARSE_ATTRIBUTE_FAIL("pmin", "");

    TEST_PARSE_ATTRIBUTE_SUCCESS("pmax", "234", common.max_period,
                                 has_max_period, 234);
    TEST_PARSE_ATTRIBUTE_SUCCESS("pmax", NULL, common.max_period,
                                 has_max_period, -1);
    TEST_PARSE_ATTRIBUTE_FAIL("pmax", "234.5");
    TEST_PARSE_ATTRIBUTE_FAIL("pmax", "meow");
    TEST_PARSE_ATTRIBUTE_FAIL("pmax", "");

    TEST_PARSE_ATTRIBUTE_SUCCESS("gt", "345", greater_than, has_greater_than,
                                 345.0);
    TEST_PARSE_ATTRIBUTE_SUCCESS("gt", "345.6", greater_than, has_greater_than,
                                 345.6);
    TEST_PARSE_ATTRIBUTE_SUCCESS("gt", NULL, greater_than, has_greater_than,
                                 NAN);
    TEST_PARSE_ATTRIBUTE_FAIL("gt", "tweet");
    TEST_PARSE_ATTRIBUTE_FAIL("gt", "");

    TEST_PARSE_ATTRIBUTE_SUCCESS("lt", "456", less_than, has_less_than, 456.0);
    TEST_PARSE_ATTRIBUTE_SUCCESS("lt", "456.7", less_than, has_less_than,
                                 456.7);
    TEST_PARSE_ATTRIBUTE_SUCCESS("lt", NULL, less_than, has_less_than, NAN);
    TEST_PARSE_ATTRIBUTE_FAIL("lt", "squeak");
    TEST_PARSE_ATTRIBUTE_FAIL("lt", "");

    TEST_PARSE_ATTRIBUTE_SUCCESS("st", "567", step, has_step, 567.0);
    TEST_PARSE_ATTRIBUTE_SUCCESS("st", "567.8", step, has_step, 567.8);
    TEST_PARSE_ATTRIBUTE_SUCCESS("st", NULL, step, has_step, NAN);
    TEST_PARSE_ATTRIBUTE_FAIL("st", "moo");
    TEST_PARSE_ATTRIBUTE_FAIL("st", "");

    TEST_PARSE_ATTRIBUTE_FAIL("unknown", "wa-pa-pa-pa-pa-pa-pow");
    TEST_PARSE_ATTRIBUTE_FAIL("unknown", NULL);
    TEST_PARSE_ATTRIBUTE_FAIL("unknown", "");
}

#undef TEST_PARSE_ATTRIBUTE_SUCCESS
#undef TEST_PARSE_ATTRIBUTE_FAILED

#ifdef ANJAY_WITH_CON_ATTR
#    define ASSERT_CON_ATTRIBUTE_VALUES_EQUAL(actual, expected) \
        ASSERT_EQ(actual.common.con, expected.common.con)
#else // ANJAY_WITH_CON_ATTR
#    define ASSERT_CON_ATTRIBUTE_VALUES_EQUAL(actual, expected) ((void) 0)
#endif // ANJAY_WITH_CON_ATTR

#ifdef ANJAY_WITH_LWM2M12
#    define ASSERT_LWM2M12_ATTRIBUTE_VALUES_EQUAL(actual, expected) \
        do {                                                        \
            ASSERT_EQ(actual.common.hqmax, expected.common.hqmax);  \
            ASSERT_EQ(actual.edge, expected.edge);                  \
        } while (0)
#else // ANJAY_WITH_LWM2M12
#    define ASSERT_LWM2M12_ATTRIBUTE_VALUES_EQUAL(actual, expected) ((void) 0)
#endif // ANJAY_WITH_LWM2M12

#define ASSERT_ATTRIBUTE_VALUES_EQUAL(actual, expected)                  \
    do {                                                                 \
        ASSERT_EQ(actual.common.min_period, expected.common.min_period); \
        ASSERT_EQ(actual.common.max_period, expected.common.max_period); \
        ASSERT_EQ(actual.common.min_eval_period,                         \
                  expected.common.min_eval_period);                      \
        ASSERT_EQ(actual.common.max_eval_period,                         \
                  expected.common.max_eval_period);                      \
        ASSERT_EQ(actual.greater_than, expected.greater_than);           \
        ASSERT_EQ(actual.less_than, expected.less_than);                 \
        ASSERT_EQ(actual.step, expected.step);                           \
        ASSERT_CON_ATTRIBUTE_VALUES_EQUAL(actual, expected);             \
        ASSERT_LWM2M12_ATTRIBUTE_VALUES_EQUAL(actual, expected);         \
    } while (0)

#ifdef ANJAY_WITH_CON_ATTR
#    define ASSERT_CON_ATTRIBUTE_FLAGS_EQUAL(actual, expected) \
        ASSERT_EQ(actual.has_con, expected.has_con)
#else // ANJAY_WITH_CON_ATTR
#    define ASSERT_CON_ATTRIBUTE_FLAGS_EQUAL(actual, expected) ((void) 0)
#endif // ANJAY_WITH_CON_ATTR

#ifdef ANJAY_WITH_LWM2M12
#    define ASSERT_LWM2M12_ATTRIBUTE_FLAGS_EQUAL(actual, expected) \
        do {                                                       \
            ASSERT_EQ(actual.has_hqmax, expected.has_hqmax);       \
            ASSERT_EQ(actual.has_edge, expected.has_edge);         \
        } while (0)
#else // ANJAY_WITH_LWM2M12
#    define ASSERT_LWM2M12_ATTRIBUTE_FLAGS_EQUAL(actual, expected) ((void) 0)
#endif // ANJAY_WITH_LWM2M12

#define ASSERT_ATTRIBUTES_EQUAL(actual, expected)                            \
    do {                                                                     \
        ASSERT_EQ(actual.has_min_period, expected.has_min_period);           \
        ASSERT_EQ(actual.has_max_period, expected.has_max_period);           \
        ASSERT_EQ(actual.has_min_eval_period, expected.has_min_eval_period); \
        ASSERT_EQ(actual.has_max_eval_period, expected.has_max_eval_period); \
        ASSERT_EQ(actual.has_greater_than, expected.has_greater_than);       \
        ASSERT_EQ(actual.has_less_than, expected.has_less_than);             \
        ASSERT_EQ(actual.has_step, expected.has_step);                       \
        ASSERT_CON_ATTRIBUTE_FLAGS_EQUAL(actual, expected);                  \
        ASSERT_LWM2M12_ATTRIBUTE_FLAGS_EQUAL(actual, expected);              \
        ASSERT_ATTRIBUTE_VALUES_EQUAL(actual.values, expected.values);       \
    } while (0)

typedef struct {
    uint8_t buffer[1024];
    avs_coap_request_header_t header;
} header_with_opts_storage_t;

static avs_coap_request_header_t *header_with_string_opts(
        header_with_opts_storage_t *storage, uint16_t string_option, ...) {
    memset(storage, 0, sizeof(*storage));
    storage->header.options =
            avs_coap_options_create_empty(storage->buffer,
                                          sizeof(storage->buffer));
    va_list query;
    va_start(query, string_option);
    const char *arg = NULL;
    while ((arg = va_arg(query, const char *))) {
        ASSERT_OK(avs_coap_options_add_string(&storage->header.options,
                                              string_option, arg));
    }
    va_end(query);
    return &storage->header;
}

AVS_UNIT_TEST(parse_headers, parse_attributes) {
    anjay_request_attributes_t attrs;
    int8_t depth;
    anjay_request_attributes_t empty_attrs = { 0 };
    empty_attrs.values = ANJAY_DM_R_ATTRIBUTES_EMPTY;
    anjay_request_attributes_t expected_attrs;
    header_with_opts_storage_t header_storage;

    // no query-strings
    ASSERT_OK(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    NULL),
            &attrs, &depth));
    ASSERT_EQ_BYTES_SIZED(&attrs, &empty_attrs, sizeof(attrs));
    ASSERT_EQ(depth, -1);

    // single query-string
    memcpy(&expected_attrs, &empty_attrs, sizeof(expected_attrs));
    expected_attrs.has_min_period = true;
    expected_attrs.values.common.min_period = 10;
    ASSERT_OK(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "pmin=10", NULL),
            &attrs, &depth));
    ASSERT_ATTRIBUTES_EQUAL(attrs, expected_attrs);
    ASSERT_EQ(depth, -1);

    // multiple query-strings
    memcpy(&expected_attrs, &empty_attrs, sizeof(expected_attrs));
    expected_attrs.has_min_period = true;
    expected_attrs.values.common.min_period = 10;
    expected_attrs.has_max_period = true;
    expected_attrs.values.common.max_period = 20;
    ASSERT_OK(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "pmin=10", "pmax=20", NULL),
            &attrs, &depth));
    ASSERT_ATTRIBUTES_EQUAL(attrs, expected_attrs);
    ASSERT_EQ(depth, -1);

    // duplicate options
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "pmin=10", "pmin=20", NULL),
            &attrs, &depth));

    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "lt=4", "lt=6", NULL),
            &attrs, &depth));

    // unrecognized query-string only
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "WhatsTheMeaningOf=Stonehenge", NULL),
            &attrs, &depth));

    // unrecognized query-string first
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "WhyDidTheyBuildThe=Stonehenge", "pmax=20",
                                    NULL),
            &attrs, &depth));

    // unrecognized query-string last
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "gt=30.5", "AllICanThinkOfIsStonehenge",
                                    NULL),
            &attrs, &depth));

    // multiple unrecognized query-strings
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "Stonehenge", "Stonehenge",
                                    "LotsOfStonesInARow", NULL),
            &attrs, &depth));

    // single query-string among multiple unrecognized ones
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "TheyWere=25Tons", "EachStoneMyFriend",
                                    "lt=40.5", "ButAmazinglyThey",
                                    "GotThemAllDownInTheSand", NULL),
            &attrs, &depth));

    // invalid query-string value
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "st=What'sTheDealWithStonehenge", NULL),
            &attrs, &depth));

    // unexpected value
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "YouShouldHaveLeftATinyHint", NULL),
            &attrs, &depth));
}

#ifdef ANJAY_WITH_LWM2M12
AVS_UNIT_TEST(parse_headers, parse_depth) {
    anjay_request_attributes_t attrs;
    anjay_request_attributes_t empty_attrs = { 0 };
    empty_attrs.values = ANJAY_DM_R_ATTRIBUTES_EMPTY;
    int8_t depth;
    header_with_opts_storage_t header_storage;

    // valid depth values
    for (int expected_depth = 0; expected_depth <= 3; ++expected_depth) {
        char opt[16];
        snprintf(opt, sizeof(opt), "depth=%d", expected_depth);
        ASSERT_OK(PARSE_QUERIES_WRAPPED(
                header_with_string_opts(&header_storage,
                                        AVS_COAP_OPTION_URI_QUERY, opt, NULL),
                &attrs, &depth));
        ASSERT_ATTRIBUTES_EQUAL(attrs, empty_attrs);
        ASSERT_EQ(depth, expected_depth);
    }

    // depth out of range
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "depth=-1", NULL),
            &attrs, &depth));
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "depth=4", NULL),
            &attrs, &depth));

    // duplicate depth
    ASSERT_FAIL(PARSE_QUERIES_WRAPPED(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_QUERY,
                                    "depth=1", "depth=2", NULL),
            &attrs, &depth));
}
#endif // ANJAY_WITH_LWM2M12

#undef ASSERT_ATTRIBUTES_EQUAL
#undef ASSERT_ATTRIBUTE_VALUES_EQUAL

static void parse_headers_parse_uri_standard() {
    bool is_bs;
    anjay_uri_path_t uri;
    header_with_opts_storage_t header_storage;

    // OID only
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "1", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_OBJECT_PATH(1)));

    // OID+IID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "2", "3", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_INSTANCE_PATH(2, 3)));

    // OID+IID+RID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "4", "5", "6", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_RESOURCE_PATH(4, 5, 6)));

    // OID+IID+RID+RIID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "7", "8", "9", "10", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(
            &uri, &MAKE_RESOURCE_INSTANCE_PATH(7, 8, 9, 10)));

    // max valid OID/IID/RID/RIID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "65534", "65534", "65534", "65534", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(
            &uri, &MAKE_RESOURCE_INSTANCE_PATH(65534, 65534, 65534, 65534)));

    // Bootstrap URI
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "bs", NULL),
            &is_bs, &uri));
    ASSERT_TRUE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_ROOT_PATH()));

    // no Request-Uri
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_ROOT_PATH()));

    // empty Request-Uri - permitted alternate form
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &MAKE_ROOT_PATH()));

    // superfluous empty segments
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "", "1", NULL),
            &is_bs, &uri));
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "1", "", "2", NULL),
            &is_bs, &uri));

    // prefix
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "they're taking the hobbits", "to isengard",
                                    "7", "8", "9", NULL),
            &is_bs, &uri));

    // prefix that looks like OID + OID+IID+RID+RIID
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "100", "10", "11", "12", "13", NULL),
            &is_bs, &uri));

    // prefix that looks like OID/IID/RID + string + OID only
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "100", "101", "102", "wololo", "13", NULL),
            &is_bs, &uri));

    // trailing non-numeric segment
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "14", "NopeChuckTesta", NULL),
            &is_bs, &uri));

    // invalid OID
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "65535", NULL),
            &is_bs, &uri));

    // invalid IID
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "15", "65535", NULL),
            &is_bs, &uri));

    // invalid RID
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "16", "17", "65535", NULL),
            &is_bs, &uri));

    // invalid RIID
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "16", "17", "18", "65535", NULL),
            &is_bs, &uri));
}

#ifndef ANJAY_WITH_LWM2M_GATEWAY
AVS_UNIT_TEST(parse_headers, parse_uri) {
    parse_headers_parse_uri_standard();

    bool is_bs;
    anjay_uri_path_t uri;
    header_with_opts_storage_t header_storage;

    // normal, single prefix
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev", "10", "11", "12", "13", NULL),
            &is_bs, &uri));

    // "bs" and something more
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "bs", "1", "2", NULL),
            &is_bs, &uri));
}

#else  // ANJAY_WITH_LWM2M_GATEWAY
AVS_UNIT_TEST(parse_headers, parse_uri_with_lwm2m_gateway_support) {
    parse_headers_parse_uri_standard();

    bool is_bs;
    anjay_uri_path_t uri;
    header_with_opts_storage_t header_storage;

    // alphanumeric valid prefix ---------------------------------------------
    // prefix + OID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev1", "1", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    anjay_uri_path_t expected_path = MAKE_OBJECT_PATH_WITH_PREFIX("dev1", 1);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    // prefix + OID + IID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev1", "1", "2", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    expected_path = MAKE_INSTANCE_PATH_WITH_PREFIX("dev1", 1, 2);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    // prefix + OID + IID + RID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev1", "1", "2", "3", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    expected_path = MAKE_RESOURCE_PATH_WITH_PREFIX("dev1", 1, 2, 3);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    // prefix + OID + IID + RID + RIID
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev1", "1", "2", "3", "4", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    expected_path = MAKE_RESOURCE_INSTANCE_PATH_WITH_PREFIX("dev1", 1, 2, 3, 4);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    // invalid prefixes ------------------------------------------------
    // invalid prefix starting with a number
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "1dev", "1", "2", NULL),
            &is_bs, &uri));

    // 2 prefixes
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "dev1", "prefix", "1", "2", NULL),
            &is_bs, &uri));

    // valid prefix + invalid options number --------------------------
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "1dev", "1", "2", "3", "4", "5", NULL),
            &is_bs, &uri));

    // valid prefix max length -----------------------------------
    char prefix[ANJAY_GATEWAY_MAX_PREFIX_LEN];
    for (size_t i = 0; i < sizeof(prefix) - 1; i++) {
        prefix[i] = 'a';
    }
    prefix[sizeof(prefix) - 1] = '\0';
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    prefix, "1", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    expected_path = MAKE_OBJECT_PATH(1);
    strcpy(expected_path.prefix, prefix);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    // prefix too long -----------------------------------
    char prefix_too_long[ANJAY_GATEWAY_MAX_PREFIX_LEN + 1];
    for (size_t i = 0; i < sizeof(prefix_too_long) - 1; i++) {
        prefix_too_long[i] = 'a';
    }
    prefix_too_long[sizeof(prefix_too_long) - 1] = '\0';
    ASSERT_FAIL(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    prefix_too_long, "1", NULL),
            &is_bs, &uri));

    // reserved "bs" prefix -----------------------------------
    // allowed at this point, but assume it's prefix, not a BS request
    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "bs", "1", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    expected_path = MAKE_OBJECT_PATH_WITH_PREFIX("bs", 1);
    ASSERT_TRUE(_anjay_uri_path_equal(&uri, &expected_path));

    ASSERT_OK(parse_request_uri(
            header_with_string_opts(&header_storage, AVS_COAP_OPTION_URI_PATH,
                                    "bsprefix", "1", NULL),
            &is_bs, &uri));
    ASSERT_FALSE(is_bs);
    ASSERT_TRUE(_anjay_uri_path_prefix_is(&uri, "bsprefix"));
}
#endif // ANJAY_WITH_LWM2M_GATEWAY

AVS_UNIT_TEST(parse_headers, parse_action) {
    anjay_request_t request = { 0 };
    request.content_format = AVS_COAP_FORMAT_NONE;
    request.request_code = AVS_COAP_CODE_GET;

    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_READ);

    request.request_code = AVS_COAP_CODE_GET;
    char option_buffer[128];
    avs_coap_request_header_t header_with_accept = {
        .code = AVS_COAP_CODE_GET,
        .options = avs_coap_options_create_empty(option_buffer,
                                                 sizeof(option_buffer))
    };
    ASSERT_OK(avs_coap_options_add_u16(&header_with_accept.options,
                                       AVS_COAP_OPTION_ACCEPT,
                                       AVS_COAP_FORMAT_LINK_FORMAT));
    ASSERT_OK(parse_action(&header_with_accept, &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_DISCOVER);

    request.request_code = AVS_COAP_CODE_POST;
    request.uri = MAKE_RESOURCE_PATH(0, 0, 0);
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_EXECUTE);

    request.request_code = AVS_COAP_CODE_POST;
    request.uri = MAKE_OBJECT_PATH(0);
    request.content_format = AVS_COAP_FORMAT_PLAINTEXT;
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_CREATE);

    request.request_code = AVS_COAP_CODE_POST;
    request.uri = MAKE_INSTANCE_PATH(0, 0);
    request.content_format = AVS_COAP_FORMAT_OMA_LWM2M_TLV;
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_WRITE_UPDATE);

    request.request_code = AVS_COAP_CODE_PUT;
    request.content_format = AVS_COAP_FORMAT_NONE;
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_WRITE_ATTRIBUTES);

    request.request_code = AVS_COAP_CODE_PUT;
    request.content_format = AVS_COAP_FORMAT_PLAINTEXT;
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_WRITE);

    request.request_code = AVS_COAP_CODE_DELETE;
    ASSERT_OK(parse_action(&(const avs_coap_request_header_t) {
                               .code = AVS_COAP_CODE_GET
                           },
                           &request));
    ASSERT_EQ(request.action, ANJAY_ACTION_DELETE);

    request.request_code = AVS_COAP_CODE_NOT_FOUND;
    ASSERT_FAIL(parse_action(&(const avs_coap_request_header_t) {
                                 .code = AVS_COAP_CODE_GET
                             },
                             &request));
}

AVS_UNIT_TEST(queue_mode, change) {
    DM_TEST_INIT_WITH_OBJECTS(&OBJ, &FAKE_SECURITY2, &FAKE_SERVER);
    anjay_server_connection_t *connection = NULL;
    ANJAY_MUTEX_LOCK(anjay_unlocked, anjay);
    connection = _anjay_get_server_connection((const anjay_connection_ref_t) {
        .server = anjay_unlocked->servers,
        .conn_type = ANJAY_CONNECTION_PRIMARY
    });
    ANJAY_MUTEX_UNLOCK(anjay);
    ASSERT_NOT_NULL(connection);
    ////// WRITE NEW BINDING //////
    // Write to Binding - dummy data to assert it is actually queried via Read
    DM_TEST_REQUEST(mocksocks[0], CON, PUT, ID(0xFA3E), PATH("1", "1", "7"),
                    CONTENT_FORMAT(PLAINTEXT), PAYLOAD("dummy"));
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SERVER, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_write(anjay, &FAKE_SERVER, 1,
                                         ANJAY_DM_RID_SERVER_BINDING,
                                         ANJAY_ID_INVALID,
                                         ANJAY_MOCK_DM_STRING(0, "dummy"), 0);
    // SSID will be read afterwards, twice (second time for attr_storage)
    for (size_t i = 0; i < 2; ++i) {
        if (i == 1) {
            _anjay_mock_dm_expect_list_instances(
                    anjay, &FAKE_SERVER, 0,
                    (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
        }
        _anjay_mock_dm_expect_list_resources(
                anjay, &FAKE_SERVER, 1, 0,
                (const anjay_mock_dm_res_entry_t[]) {
                        { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                          ANJAY_DM_RES_PRESENT },
                        { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                          ANJAY_DM_RES_ABSENT },
                        { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                          ANJAY_DM_RES_ABSENT },
                        { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                          ANJAY_DM_RES_ABSENT },
                        { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING,
                          ANJAY_DM_RES_RW, ANJAY_DM_RES_ABSENT },
                        { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                          ANJAY_DM_RES_ABSENT },
                        ANJAY_MOCK_DM_RES_END });
        _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                            ANJAY_DM_RID_SERVER_SSID,
                                            ANJAY_ID_INVALID, 0,
                                            ANJAY_MOCK_DM_INT(0, 1));
    }
    DM_TEST_EXPECT_RESPONSE(mocksocks[0], ACK, CHANGED, ID(0xFA3E), NO_PAYLOAD);
    expect_has_buffered_data_check(mocksocks[0], false);
    ASSERT_OK(anjay_serve(anjay, mocksocks[0]));

    {
        AVS_LIST(avs_net_socket_t *const) sockets = anjay_get_sockets(anjay);
        ASSERT_NOT_NULL(sockets);
        ASSERT_EQ(AVS_LIST_SIZE(sockets), 1);
        avs_net_socket_t *socket = *sockets;

        AVS_LIST(const anjay_socket_entry_t) entries =
                anjay_get_socket_entries(anjay);
        ASSERT_NOT_NULL(entries);
        ASSERT_EQ(AVS_LIST_SIZE(entries), 1);
        ASSERT_TRUE(entries->socket == socket);
        ASSERT_EQ(entries->transport, ANJAY_SOCKET_TRANSPORT_UDP);
        ASSERT_EQ(entries->ssid, 1);
        ASSERT_FALSE(entries->queue_mode);
    }
#ifndef ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE
    ASSERT_NULL(connection->queue_mode_close_socket_clb);
#endif // ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE

    ////// REFRESH BINDING MODE //////
    // query SSID in Server
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SERVER, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                        ANJAY_DM_RID_SERVER_SSID,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 1));
    // get Binding
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                        ANJAY_DM_RID_SERVER_BINDING,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_STRING(0, "UQ"));
#ifdef ANJAY_WITH_LWM2M11
    // attempt to read Preferred Transport
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
#endif // ANJAY_WITH_LWM2M11
    // query SSID in Security
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SECURITY2, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SECURITY2, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SECURITY_SERVER_URI, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_BOOTSTRAP, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_MODE, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SECURITY_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SECURITY2, 1,
                                        ANJAY_DM_RID_SECURITY_BOOTSTRAP,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_BOOL(0, false));

    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SECURITY2, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SECURITY_SERVER_URI, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_BOOTSTRAP, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_MODE, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SECURITY_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SECURITY2, 1,
                                        ANJAY_DM_RID_SECURITY_SSID,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 1));
    // get URI
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SECURITY2, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SECURITY_SERVER_URI, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_BOOTSTRAP, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SECURITY_MODE, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SECURITY_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(
            anjay, &FAKE_SECURITY2, 1, ANJAY_DM_RID_SECURITY_SERVER_URI,
            ANJAY_ID_INVALID, 0, ANJAY_MOCK_DM_STRING(0, "coap://127.0.0.1"));

    // data model for the Update message - just fake an empty one
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SERVER, 0, (const anjay_iid_t[]) { ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_instances(
            anjay, &OBJ, 0, (const anjay_iid_t[]) { ANJAY_ID_INVALID });
    // lifetime
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SERVER, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                        ANJAY_DM_RID_SERVER_SSID,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 1));
    _anjay_mock_dm_expect_list_resources(
            anjay, &FAKE_SERVER, 1, 0,
            (const anjay_mock_dm_res_entry_t[]) {
                    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMIN, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_DEFAULT_PMAX, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_NOTIFICATION_STORING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_ABSENT },
                    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW,
                      ANJAY_DM_RES_PRESENT },
                    ANJAY_MOCK_DM_RES_END });
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                        ANJAY_DM_RID_SERVER_LIFETIME,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 9001));
    const coap_test_msg_t *update =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0000, nth_token(0)),
                     CONTENT_FORMAT(LINK_FORMAT), QUERY("lt=9001", "b=UQ"),
                     PAYLOAD("</1>,</42>"));
    avs_unit_mocksock_expect_output(mocksocks[0], update->content,
                                    update->length);
    anjay_sched_run(anjay);

    const coap_test_msg_t *update_response =
            COAP_MSG(ACK, CHANGED, ID_TOKEN_RAW(0x0000, nth_token(0)),
                     NO_PAYLOAD);
    avs_unit_mocksock_input(mocksocks[0], update_response->content,
                            update_response->length);
    expect_has_buffered_data_check(mocksocks[0], false);
    ASSERT_OK(anjay_serve(anjay, mocksocks[0]));

#ifndef ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE
    ASSERT_NOT_NULL(connection->queue_mode_close_socket_clb);
    // After 93s from now, the socket should be closed. We first wait for 92s,
    // ensure that the socket is still not closed, then wait one more second,
    // and ensure that the socket got closed.
    _anjay_mock_clock_advance(avs_time_duration_from_scalar(92, AVS_TIME_S));
    anjay_sched_run(anjay);
    ASSERT_NOT_NULL(connection->queue_mode_close_socket_clb);

    _anjay_mock_clock_advance(avs_time_duration_from_scalar(1, AVS_TIME_S));
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    anjay_sched_run(anjay);

    ASSERT_NULL(anjay_get_sockets(anjay));
    ASSERT_NULL(anjay_get_socket_entries(anjay));
    ASSERT_NULL(connection->queue_mode_close_socket_clb);
#endif // ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE

    DM_TEST_FINISH;
}

AVS_UNIT_TEST(anjay_new, no_endpoint_name) {
    const anjay_configuration_t configuration = {
        .endpoint_name = NULL,
        .in_buffer_size = 4096,
        .out_buffer_size = 4096
    };
    ASSERT_NULL(anjay_new(&configuration));
}

static const anjay_mock_dm_res_entry_t FAKE_SECURITY_RESOURCES[] = {
    { ANJAY_DM_RID_SECURITY_SERVER_URI, ANJAY_DM_RES_R, ANJAY_DM_RES_PRESENT },
    { ANJAY_DM_RID_SECURITY_MODE, ANJAY_DM_RES_R, ANJAY_DM_RES_PRESENT },
    { ANJAY_DM_RID_SECURITY_SSID, ANJAY_DM_RES_R, ANJAY_DM_RES_PRESENT },
    ANJAY_MOCK_DM_RES_END
};

static const anjay_mock_dm_res_entry_t FAKE_SERVER_RESOURCES[] = {
    { ANJAY_DM_RID_SERVER_SSID, ANJAY_DM_RES_R, ANJAY_DM_RES_PRESENT },
    { ANJAY_DM_RID_SERVER_LIFETIME, ANJAY_DM_RES_RW, ANJAY_DM_RES_PRESENT },
    { ANJAY_DM_RID_SERVER_BINDING, ANJAY_DM_RES_RW, ANJAY_DM_RES_PRESENT },
    ANJAY_MOCK_DM_RES_END
};

typedef enum {
    RECONNECT_VERIFY = 0,
    RECONNECT_SUSPENDED,
    RECONNECT_FULL,
    RECONNECT_NONE
} expect_refresh_server_reconnect_mode_t;

typedef struct {
    int dummy;
    expect_refresh_server_reconnect_mode_t with_reconnect;
    anjay_ssid_t ssid;
    size_t server_count;
} expect_refresh_server_additional_args_t;

static void
expect_refresh_server__(anjay_t *anjay,
                        const expect_refresh_server_additional_args_t *args) {
    anjay_ssid_t ssid = args->ssid ? args->ssid : 1;
    size_t server_count = args->server_count ? args->server_count : 1;
    AVS_UNIT_ASSERT_TRUE(ssid <= server_count);

    anjay_iid_t fake_server_instances[server_count + 1];
    for (size_t i = 0; i < server_count; ++i) {
        fake_server_instances[i] = (anjay_iid_t) (i + 1);
    }
    fake_server_instances[server_count] = ANJAY_ID_INVALID;

    _anjay_mock_dm_expect_list_instances(anjay, &FAKE_SERVER, 0,
                                         fake_server_instances);
    // Read SSID
    for (anjay_ssid_t i = 1; i <= ssid; ++i) {
        _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, i, 0,
                                             FAKE_SERVER_RESOURCES);
        _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, i,
                                            ANJAY_DM_RID_SERVER_SSID,
                                            ANJAY_ID_INVALID, 0,
                                            ANJAY_MOCK_DM_INT(0, i));
    }
    // Read Binding
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, ssid, 0,
                                         FAKE_SERVER_RESOURCES);
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, ssid,
                                        ANJAY_DM_RID_SERVER_BINDING,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_STRING(0, "U"));
#ifdef ANJAY_WITH_LWM2M11
    // attempt to read Preferred Transport
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, ssid, 0,
                                         FAKE_SERVER_RESOURCES);
#endif // ANJAY_WITH_LWM2M11
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SECURITY2, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    // attempt to read Bootstrap
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SECURITY2, 1, 0,
                                         FAKE_SECURITY_RESOURCES);
    // Read SSID
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SECURITY2, 1, 0,
                                         FAKE_SECURITY_RESOURCES);
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SECURITY2, 1,
                                        ANJAY_DM_RID_SECURITY_SSID,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, ssid));
    // Read Server URI
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SECURITY2, 1, 0,
                                         FAKE_SECURITY_RESOURCES);
    _anjay_mock_dm_expect_resource_read(
            anjay, &FAKE_SECURITY2, 1, ANJAY_DM_RID_SECURITY_SERVER_URI,
            ANJAY_ID_INVALID, 0, ANJAY_MOCK_DM_STRING(0, "coap://127.0.0.1"));
    if (args->with_reconnect == RECONNECT_NONE) {
        return;
    }
    if (args->with_reconnect >= RECONNECT_FULL) {
        _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SECURITY2, 1, 0,
                                             FAKE_SECURITY_RESOURCES);
        _anjay_mock_dm_expect_resource_read(
                anjay, &FAKE_SECURITY2, 1, ANJAY_DM_RID_SECURITY_MODE,
                ANJAY_ID_INVALID, 0,
                ANJAY_MOCK_DM_INT(0, ANJAY_SECURITY_NOSEC));
    }
    // Query the data model
    _anjay_mock_dm_expect_list_instances(anjay, &FAKE_SERVER, 0,
                                         fake_server_instances);
    // attempt to read Bootstrap
    _anjay_mock_dm_expect_list_instances(anjay, &FAKE_SERVER, 0,
                                         fake_server_instances);
    // Read SSID
    for (anjay_ssid_t i = 1; i <= ssid; ++i) {
        _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, i, 0,
                                             FAKE_SERVER_RESOURCES);
        _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, i,
                                            ANJAY_DM_RID_SERVER_SSID,
                                            ANJAY_ID_INVALID, 0,
                                            ANJAY_MOCK_DM_INT(0, i));
    }
    // Read Lifetime
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, ssid, 0,
                                         FAKE_SERVER_RESOURCES);
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, ssid,
                                        ANJAY_DM_RID_SERVER_LIFETIME,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 86400));
}

#define expect_refresh_server(...)                                             \
    expect_refresh_server__(AVS_VARARG0(__VA_ARGS__),                          \
                            &(const expect_refresh_server_additional_args_t) { \
                                .dummy = 0 AVS_VARARG_REST(__VA_ARGS__)        \
                            })

typedef struct {
    int dummy;
    anjay_ssid_t ssid;
    size_t server_count;
    uint64_t token_seed;
} force_update_additional_args_t;

static void force_update__(anjay_t *anjay,
                           avs_net_socket_t *mocksock,
                           const force_update_additional_args_t *args) {
    anjay_ssid_t ssid = args->ssid ? args->ssid : 1;
    size_t server_count = args->server_count ? args->server_count : 1;
    AVS_UNIT_ASSERT_TRUE(ssid <= server_count);

    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_registration_update(anjay, ssid));
    expect_refresh_server(anjay,
                          .ssid = ssid,
                          .server_count = server_count);
    avs_stream_t *payload_memstream = avs_stream_membuf_create();
    AVS_UNIT_ASSERT_NOT_NULL(payload_memstream);
    for (anjay_iid_t i = 1; i <= server_count; ++i) {
        AVS_UNIT_ASSERT_SUCCESS(avs_stream_write_f(
                payload_memstream, "%s</1/%" PRIu16 ">", i > 1 ? "," : "", i));
    }
    void *payload = NULL;
    size_t payload_size = 0;
    AVS_UNIT_ASSERT_SUCCESS(avs_stream_membuf_take_ownership(
            payload_memstream, &payload, &payload_size));
    avs_stream_cleanup(&payload_memstream);
    const coap_test_msg_t *update_request =
            COAP_MSG(CON, POST,
                     ID_TOKEN_RAW(0x0000, nth_token(args->token_seed)),
                     CONTENT_FORMAT(LINK_FORMAT), QUERY("lt=86400", "b=U"),
                     PAYLOAD_EXTERNAL(payload, payload_size));
    avs_unit_mocksock_expect_output(mocksock, update_request->content,
                                    update_request->length);
    anjay_sched_run(anjay);
    avs_free(payload);
    DM_TEST_REQUEST(mocksock, ACK, CHANGED,
                    ID_TOKEN_RAW(0x0000, nth_token(args->token_seed)),
                    NO_PAYLOAD);
    expect_has_buffered_data_check(mocksock, false);
    AVS_UNIT_ASSERT_SUCCESS(anjay_serve(anjay, mocksock));
    anjay_sched_run(anjay);
}

#define force_update(Anjay, ...)                               \
    force_update__((Anjay), AVS_VARARG0(__VA_ARGS__),          \
                   &(const force_update_additional_args_t) {   \
                       .dummy = 0 AVS_VARARG_REST(__VA_ARGS__) \
                   })

AVS_UNIT_TEST(reconnect_after_update, test) {
    DM_TEST_INIT_WITH_OBJECTS(&FAKE_SECURITY2, &FAKE_SERVER);
    // Do an initial Update first, to update the registration expire time
    force_update(anjay, mocksocks[0]);

    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_registration_update(anjay, 1));
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(
            anjay_transport_schedule_reconnect(anjay, ANJAY_TRANSPORT_SET_ALL));

    // ANJAY_SERVER_NEXT_ACTION_SEND_UPDATE
    expect_refresh_server(anjay);
    avs_unit_mocksock_expect_connect(mocksocks[0], "", "");
    avs_unit_mocksock_expect_local_port(mocksocks[0], "5683");
    avs_unit_mocksock_expect_get_opt(mocksocks[0],
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = true
                                     });
    // reload_servers_sched_job
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SERVER, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SERVER, 1, 0,
                                         FAKE_SERVER_RESOURCES);
    _anjay_mock_dm_expect_resource_read(anjay, &FAKE_SERVER, 1,
                                        ANJAY_DM_RID_SERVER_SSID,
                                        ANJAY_ID_INVALID, 0,
                                        ANJAY_MOCK_DM_INT(0, 1));
    _anjay_mock_dm_expect_list_instances(
            anjay, &FAKE_SECURITY2, 0,
            (const anjay_iid_t[]) { 1, ANJAY_ID_INVALID });
    _anjay_mock_dm_expect_list_resources(anjay, &FAKE_SECURITY2, 1, 0,
                                         (const anjay_mock_dm_res_entry_t[]) {
                                                 ANJAY_MOCK_DM_RES_END });

    // retry_or_request_expired_job
    const coap_test_msg_t *update_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(1)), NO_PAYLOAD);
    avs_unit_mocksock_expect_output(mocksocks[0], update_request->content,
                                    update_request->length);
    // ANJAY_SERVER_NEXT_ACTION_REFRESH
    expect_refresh_server(anjay);
    anjay_sched_run(anjay);

    DM_TEST_REQUEST(mocksocks[0], ACK, CHANGED,
                    ID_TOKEN_RAW(0x0001, nth_token(1)), NO_PAYLOAD);
    expect_has_buffered_data_check(mocksocks[0], false);
    AVS_UNIT_ASSERT_SUCCESS(anjay_serve(anjay, mocksocks[0]));
    anjay_sched_run(anjay);

    // Assert that second update is NOT scheduled
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);

    DM_TEST_FINISH;
}

#ifdef ANJAY_WITH_LWM2M11
#    define DM_REGISTER_TEST_CONFIGURATION                                    \
        DM_TEST_CONFIGURATION(.lwm2m_version_config = &(                      \
                                      const anjay_lwm2m_version_config_t) {   \
                                  .minimum_version = ANJAY_LWM2M_VERSION_1_0, \
                                  .maximum_version = ANJAY_LWM2M_VERSION_1_0  \
                              })
#else // ANJAY_WITH_LWM2M11
#    define DM_REGISTER_TEST_CONFIGURATION DM_TEST_CONFIGURATION()
#endif // ANJAY_WITH_LWM2M11

#define DM_REGISTER_TEST_INIT_WITH_SSIDS(...)                                  \
    const anjay_dm_object_def_t *const *obj_defs[] = { &FAKE_SECURITY2,        \
                                                       &FAKE_SERVER };         \
    anjay_ssid_t ssids[] = { __VA_ARGS__ };                                    \
    DM_TEST_INIT_GENERIC(obj_defs, ssids, DM_REGISTER_TEST_CONFIGURATION);     \
    do {                                                                       \
        /* Do initial Updates first to update the registration expire times */ \
        for (size_t _i = 0; _i < AVS_ARRAY_SIZE(ssids); ++_i) {                \
            force_update(anjay, mocksocks[_i],                                 \
                         .ssid = (anjay_ssid_t) (_i + 1),                      \
                         .server_count = AVS_ARRAY_SIZE(ssids),                \
                         .token_seed = _i);                                    \
        }                                                                      \
    } while (false)

static void make_server_inactive(anjay_t *anjay,
                                 anjay_ssid_t ssid,
                                 avs_net_socket_t *mocksock) {
    // Schedule server refresh and make it fail
    ANJAY_MUTEX_LOCK(anjay_unlocked, anjay);
    anjay_server_info_t *server = _anjay_servers_find(anjay_unlocked, ssid);
    AVS_UNIT_ASSERT_NOT_NULL(server);
    _anjay_schedule_refresh_server(server, AVS_TIME_DURATION_ZERO);
    ANJAY_MUTEX_UNLOCK(anjay);
    _anjay_mock_dm_expect_list_instances(anjay, &FAKE_SERVER, -1,
                                         (const anjay_iid_t[]) {
                                                 ANJAY_ID_INVALID });
#ifdef ANJAY_WITH_NET_STATS
    avs_unit_mocksock_expect_get_opt(mocksock, AVS_NET_SOCKET_OPT_BYTES_SENT,
                                     (avs_net_socket_opt_value_t) {
                                         .bytes_sent = 0
                                     });
    avs_unit_mocksock_expect_get_opt(mocksock,
                                     AVS_NET_SOCKET_OPT_BYTES_RECEIVED,
                                     (avs_net_socket_opt_value_t) {
                                         .bytes_received = 0
                                     });
#endif // ANJAY_WITH_NET_STATS
#ifdef ANJAY_WITH_LWM2M11
    _anjay_mock_dm_expect_list_instances(anjay, &FAKE_SERVER, -1,
                                         (const anjay_iid_t[]) {
                                                 ANJAY_ID_INVALID });
#endif // ANJAY_WITH_LWM2M11
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
}

#ifdef ANJAY_WITH_EVENT_LOOP
typedef struct {
    anjay_t *anjay;
    bool reactivation_was_scheduled;
} event_loop_test_state_t;

static void check_and_interrupt_event_loop_job(avs_sched_t *sched,
                                               const void *state_ptr) {
    (void) sched;
    event_loop_test_state_t *state =
            *(event_loop_test_state_t *const *) state_ptr;
    ANJAY_MUTEX_LOCK(anjay_unlocked, state->anjay);
    anjay_server_info_t *server = _anjay_servers_find(anjay_unlocked, 1);
    AVS_UNIT_ASSERT_NOT_NULL(server);
    state->reactivation_was_scheduled = !!server->next_action_handle;
    if (state->reactivation_was_scheduled) {
        AVS_UNIT_ASSERT_EQUAL(server->next_action,
                              ANJAY_SERVER_NEXT_ACTION_REFRESH);
    }
    // The test observes the scheduled action without running another refresh.
    avs_sched_del(&server->next_action_handle);
    ANJAY_MUTEX_UNLOCK(state->anjay);
    AVS_UNIT_ASSERT_SUCCESS(anjay_event_loop_interrupt(state->anjay));
}

static void advance_mock_clock_job(avs_sched_t *sched, const void *unused) {
    (void) sched;
    (void) unused;
    _anjay_mock_clock_advance(avs_time_duration_from_scalar(1, AVS_TIME_MS));
}

static void test_event_loop_with_failed_server(bool handle_errors) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    make_server_inactive(anjay, 1, mocksocks[0]);
    AVS_UNIT_ASSERT_TRUE(anjay_all_connections_failed(anjay));

    event_loop_test_state_t state = {
        .anjay = anjay
    };
    event_loop_test_state_t *state_ptr = &state;
    // The first scheduler run only advances the mock clock; the delayed job
    // can then inspect recovery and interrupt during the next loop pass.
    // - First scheduler run advances time
    // - Event loop then schedules error handling for "now" but based on the
    //   advanced time
    // - Second scheduler run executes check_and_interrupt_event_loop_job()
    //   as it was already scheduled by the call below and is first in queue,
    //   before error handling job
    AVS_UNIT_ASSERT_SUCCESS(AVS_SCHED_NOW(anjay_get_scheduler(anjay), NULL,
                                          advance_mock_clock_job, NULL, 0));
    AVS_UNIT_ASSERT_SUCCESS(AVS_SCHED_DELAYED(
            anjay_get_scheduler(anjay), NULL,
            avs_time_duration_from_scalar(1, AVS_TIME_MS),
            check_and_interrupt_event_loop_job, &state_ptr, sizeof(state_ptr)));
    if (handle_errors) {
        AVS_UNIT_ASSERT_SUCCESS(anjay_event_loop_run_with_error_handling(
                anjay, AVS_TIME_DURATION_ZERO));
    } else {
        AVS_UNIT_ASSERT_SUCCESS(
                anjay_event_loop_run(anjay, AVS_TIME_DURATION_ZERO));
    }

    // The interrupt job runs in the second pass, after recovery has had a
    // chance to schedule activation in the first pass.
    AVS_UNIT_ASSERT_EQUAL(state.reactivation_was_scheduled, handle_errors);
    AVS_UNIT_ASSERT_EQUAL(anjay_all_connections_failed(anjay), !handle_errors);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(event_loop, failed_server_without_error_handling) {
    test_event_loop_with_failed_server(false);
}

AVS_UNIT_TEST(event_loop, failed_server_with_error_handling) {
    test_event_loop_with_failed_server(true);
}
#endif // ANJAY_WITH_EVENT_LOOP

AVS_UNIT_TEST(reconnect_server, failures) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    // ANJAY_SSID_ANY
    AVS_UNIT_ASSERT_FAILED(
            anjay_server_schedule_reconnect(anjay, ANJAY_SSID_ANY));
    // Nonexistent server
    AVS_UNIT_ASSERT_FAILED(anjay_server_schedule_reconnect(anjay, 42));
    // Inactive server
    make_server_inactive(anjay, 1, mocksocks[0]);
    AVS_UNIT_ASSERT_FAILED(anjay_server_schedule_reconnect(anjay, 1));
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(reconnect_server, fresh_session) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_schedule_reconnect(anjay, 1));
    expect_refresh_server(anjay,
                          .with_reconnect = RECONNECT_SUSPENDED);
    avs_unit_mocksock_expect_connect(mocksocks[0], "", "");
    avs_unit_mocksock_expect_local_port(mocksocks[0], "5683");
    avs_unit_mocksock_expect_get_opt(mocksocks[0],
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = false
                                     });
    const coap_test_msg_t *register_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0000, nth_token(1)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>"));
    avs_unit_mocksock_expect_output(mocksocks[0], register_request->content,
                                    register_request->length);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(reconnect_server, resumed_session) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_schedule_reconnect(anjay, 1));
    expect_refresh_server(anjay);
    avs_unit_mocksock_expect_connect(mocksocks[0], "", "");
    avs_unit_mocksock_expect_local_port(mocksocks[0], "5683");
    avs_unit_mocksock_expect_get_opt(mocksocks[0],
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = true
                                     });
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, nonexistent) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    AVS_UNIT_ASSERT_FAILED(anjay_schedule_register(anjay, 42));
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, active_server) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, 1));
    expect_refresh_server(anjay);
    const coap_test_msg_t *register_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(1)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>"));
    avs_unit_mocksock_expect_output(mocksocks[0], register_request->content,
                                    register_request->length);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, reconnect_and_register) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_schedule_reconnect(anjay, 1));
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, 1));
    expect_refresh_server(anjay);
    avs_unit_mocksock_expect_connect(mocksocks[0], "", "");
    avs_unit_mocksock_expect_local_port(mocksocks[0], "5683");
    avs_unit_mocksock_expect_get_opt(mocksocks[0],
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = true
                                     });
    const coap_test_msg_t *register_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(1)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>"));
    avs_unit_mocksock_expect_output(mocksocks[0], register_request->content,
                                    register_request->length);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, register_and_reconnect) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, 1));
    avs_unit_mocksock_expect_mid_close(mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_server_schedule_reconnect(anjay, 1));
    expect_refresh_server(anjay);
    avs_unit_mocksock_expect_connect(mocksocks[0], "", "");
    avs_unit_mocksock_expect_local_port(mocksocks[0], "5683");
    avs_unit_mocksock_expect_get_opt(mocksocks[0],
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = true
                                     });
    const coap_test_msg_t *register_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(1)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>"));
    avs_unit_mocksock_expect_output(mocksocks[0], register_request->content,
                                    register_request->length);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

static avs_net_socket_t **recreate_mocksock_once_ptr;

static avs_error_t
recreate_udp_mocksock_once(avs_net_socket_t **socket,
                           const avs_net_socket_configuration_t *config) {
    (void) config;
    AVS_UNIT_ASSERT_NULL(*socket);
    *recreate_mocksock_once_ptr = _anjay_test_dm_create_socket(false);
    *socket = *recreate_mocksock_once_ptr;
    AVS_UNIT_MOCK(avs_net_udp_socket_create) = NULL;
    recreate_mocksock_once_ptr = NULL;
    avs_unit_mocksock_expect_connect(*socket, "127.0.0.1", "5683");
    avs_unit_mocksock_expect_local_port(*socket, "5683");
    avs_unit_mocksock_expect_get_opt(*socket,
                                     AVS_NET_SOCKET_OPT_SESSION_RESUMED,
                                     (avs_net_socket_opt_value_t) {
                                         .flag = true
                                     });
    return AVS_OK;
}

AVS_UNIT_TEST(schedule_register,
              inactive_server_doesnt_automatically_reregister) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    make_server_inactive(anjay, 1, mocksocks[0]);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    AVS_UNIT_ASSERT_SUCCESS(anjay_enable_server(anjay, 1));
    expect_refresh_server(anjay,
                          .with_reconnect = RECONNECT_FULL);
    recreate_mocksock_once_ptr = &mocksocks[0];
    AVS_UNIT_MOCK(avs_net_udp_socket_create) = recreate_udp_mocksock_once;
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_EQUAL(AVS_UNIT_MOCK_INVOCATIONS(avs_net_udp_socket_create),
                          1);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}

static avs_error_t recreate_udp_mocksock_once_and_expect_register(
        avs_net_socket_t **socket,
        const avs_net_socket_configuration_t *config) {
    AVS_UNIT_ASSERT_SUCCESS(recreate_udp_mocksock_once(socket, config));
    const coap_test_msg_t *register_request =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0000, nth_token(1)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>"));
    avs_unit_mocksock_expect_output(*socket, register_request->content,
                                    register_request->length);
    return AVS_OK;
}

AVS_UNIT_TEST(schedule_register, inactive_server) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    make_server_inactive(anjay, 1, mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, 1));
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    AVS_UNIT_ASSERT_SUCCESS(anjay_enable_server(anjay, 1));
    expect_refresh_server(anjay,
                          .with_reconnect = RECONNECT_FULL);
    recreate_mocksock_once_ptr = &mocksocks[0];
    AVS_UNIT_MOCK(avs_net_udp_socket_create) =
            recreate_udp_mocksock_once_and_expect_register;
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    AVS_UNIT_ASSERT_EQUAL(AVS_UNIT_MOCK_INVOCATIONS(avs_net_udp_socket_create),
                          1);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, inactive_server_enable_first) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1);
    make_server_inactive(anjay, 1, mocksocks[0]);
    AVS_UNIT_ASSERT_SUCCESS(anjay_enable_server(anjay, 1));
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, 1));
    expect_refresh_server(anjay,
                          .with_reconnect = RECONNECT_FULL);
    recreate_mocksock_once_ptr = &mocksocks[0];
    AVS_UNIT_MOCK(avs_net_udp_socket_create) =
            recreate_udp_mocksock_once_and_expect_register;
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    AVS_UNIT_ASSERT_EQUAL(AVS_UNIT_MOCK_INVOCATIONS(avs_net_udp_socket_create),
                          1);
    DM_TEST_FINISH;
}

AVS_UNIT_TEST(schedule_register, all_servers) {
    DM_REGISTER_TEST_INIT_WITH_SSIDS(1, 2);
    AVS_UNIT_ASSERT_SUCCESS(anjay_schedule_register(anjay, ANJAY_SSID_ANY));
    expect_refresh_server(anjay,
                          .ssid = 1,
                          .server_count = 2);
    expect_refresh_server(anjay,
                          .ssid = 2,
                          .server_count = 2);
    const coap_test_msg_t *register_request1 =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(2)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>,</1/2>"));
    avs_unit_mocksock_expect_output(mocksocks[0], register_request1->content,
                                    register_request1->length);
    const coap_test_msg_t *register_request2 =
            COAP_MSG(CON, POST, ID_TOKEN_RAW(0x0001, nth_token(3)),
                     CONTENT_FORMAT(LINK_FORMAT), PATH("rd"),
                     QUERY("lwm2m=1.0", "ep=urn:dev:os:anjay-test", "lt=86400"),
                     PAYLOAD("</1/1>,</1/2>"));
    avs_unit_mocksock_expect_output(mocksocks[1], register_request2->content,
                                    register_request2->length);
    anjay_sched_run(anjay);
    AVS_UNIT_ASSERT_TRUE(anjay_sched_calculate_wait_time_ms(anjay, INT_MAX)
                         >= 1000);
    DM_TEST_FINISH;
}
