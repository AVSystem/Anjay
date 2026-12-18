/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef ANJAY_PERSISTENCE_FRAME_H
#define ANJAY_PERSISTENCE_FRAME_H

#include <anjay_init.h>

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    include <avsystem/commons/avs_errno.h>
#    include <avsystem/commons/avs_persistence.h>
#    include <avsystem/commons/avs_stream.h>
#    include <avsystem/commons/avs_stream_v_table.h>

VISIBILITY_PRIVATE_HEADER_BEGIN

/**
 * A stream adapter that splits a byte stream into frames without needing to
 * know the frame length in advance.
 *
 * Wire format: every 0xFF byte of the payload is written as 0xFF 0xFF, and the
 * sequence 0xFF 0x00 terminates a frame.
 *
 * The adapter wraps a user-provided stream and is meant to be passed to
 * avs_persistence_{store,restore}_context_create(), so that the persistence
 * checksum is calculated over the payload only. It uses nothing but
 * avs_stream_write_some() / avs_stream_read() of the underlying stream, and
 * does not own it.
 *
 * Reading: the adapter's avs_stream_read() never crosses a frame boundary - at
 * the end of a frame it reports <c>message_finished</c> and returns no more
 * data until _anjay_persistence_frame_finish() or
 * _anjay_persistence_frame_skip() is called. The adapter does not do any
 * read-ahead and reads the underlying stream a byte at a time, so that stream
 * is expected to do its own buffering, if it is needed.
 *
 * Instances are plain structs without dynamic allocation; there's no need to
 * clean them up.
 */
typedef struct {
    // must be the first member, so that the struct is a valid avs_stream_t
    const avs_stream_v_table_t *vtable;
    avs_stream_t *raw;
    // the frame terminator has been read (reader only)
    bool end_seen;
} anjay_persistence_frame_t;

void _anjay_persistence_frame_init_writer(anjay_persistence_frame_t *frame,
                                          avs_stream_t *raw);

void _anjay_persistence_frame_init_reader(anjay_persistence_frame_t *frame,
                                          avs_stream_t *raw);

static inline avs_stream_t *
_anjay_persistence_frame_stream(anjay_persistence_frame_t *frame) {
    return (avs_stream_t *) frame;
}

/** Writer: terminates the current frame. */
avs_error_t _anjay_persistence_frame_end(anjay_persistence_frame_t *frame);

/**
 * Reader: verifies that the current frame has been consumed exactly (i.e. the
 * next thing in the stream is a frame terminator), and moves on to the next
 * frame. Returns @c AVS_EBADMSG if there is unread payload left in the frame.
 */
avs_error_t _anjay_persistence_frame_finish(anjay_persistence_frame_t *frame);

/**
 * Reader: consumes the rest of the current frame through @p ctx (which must
 * have been created on top of @p frame), so that the checksum covers it, and
 * moves on to the next frame.
 */
avs_error_t _anjay_persistence_frame_skip(anjay_persistence_frame_t *frame,
                                          avs_persistence_context_t *ctx);

VISIBILITY_PRIVATE_HEADER_END

#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE

#endif // ANJAY_PERSISTENCE_FRAME_H
