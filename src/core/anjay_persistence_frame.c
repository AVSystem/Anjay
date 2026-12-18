/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <anjay_init.h>

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE

#    include <assert.h>

#    include "anjay_persistence_frame.h"
#    include "anjay_utils_private.h"

VISIBILITY_SOURCE_BEGIN

#    define frame_log(...) _anjay_log(anjay_persistence_frame, __VA_ARGS__)

#    define ESCAPE_BYTE 0xFF
#    define END_BYTE 0x00

//// WRITER ////////////////////////////////////////////////////////////////////

static avs_error_t frame_write_some(avs_stream_t *stream_,
                                    const void *buffer,
                                    size_t *inout_data_length) {
    anjay_persistence_frame_t *frame = (anjay_persistence_frame_t *) stream_;
    const uint8_t *data = (const uint8_t *) buffer;
    static const uint8_t escape = ESCAPE_BYTE;
    size_t start = 0;
    for (size_t i = 0; i < *inout_data_length; ++i) {
        if (data[i] == ESCAPE_BYTE) {
            // flush everything up to and including this byte, then write the
            // escape byte
            avs_error_t err =
                    avs_stream_write(frame->raw, &data[start], i + 1 - start);
            if (avs_is_err(err)
                    || avs_is_err((err = avs_stream_write(frame->raw, &escape,
                                                          1)))) {
                return err;
            }
            start = i + 1;
        }
    }
    // write unflushed remainder
    if (start < *inout_data_length) {
        return avs_stream_write(frame->raw, &data[start],
                                *inout_data_length - start);
    }
    return AVS_OK;
}

static const avs_stream_v_table_t WRITER_VTABLE = {
    .write_some = frame_write_some,
    .extension_list = AVS_STREAM_V_TABLE_NO_EXTENSIONS
};

avs_error_t _anjay_persistence_frame_end(anjay_persistence_frame_t *frame) {
    assert(frame->vtable == &WRITER_VTABLE);
    static const uint8_t terminator[] = { ESCAPE_BYTE, END_BYTE };
    return avs_stream_write(frame->raw, terminator, sizeof(terminator));
}

//// READER ////////////////////////////////////////////////////////////////////

// Decodes a single symbol. If it is a data byte, it is stored in *out;
// otherwise, it is the frame terminator and frame->end_seen is set.
static avs_error_t decode_symbol(anjay_persistence_frame_t *frame,
                                 uint8_t *out) {
    avs_error_t err = avs_stream_read_reliably(frame->raw, out, 1);
    if (avs_is_err(err) || *out != ESCAPE_BYTE) {
        return err;
    }
    if (avs_is_err((err = avs_stream_read_reliably(frame->raw, out, 1)))) {
        return err;
    }
    if (*out == END_BYTE) {
        frame->end_seen = true;
    } else if (*out != ESCAPE_BYTE) {
        frame_log(ERROR, _("Invalid escape sequence in persistence frame"));
        return avs_errno(AVS_EBADMSG);
    }
    return AVS_OK;
}

static avs_error_t frame_read(avs_stream_t *stream_,
                              size_t *out_bytes_read,
                              bool *out_message_finished,
                              void *buffer,
                              size_t buffer_length) {
    anjay_persistence_frame_t *frame = (anjay_persistence_frame_t *) stream_;
    if (buffer_length && !buffer) {
        return avs_errno(AVS_EINVAL);
    }
    size_t bytes_read = 0;
    while (bytes_read < buffer_length && !frame->end_seen) {
        avs_error_t err =
                decode_symbol(frame, &((uint8_t *) buffer)[bytes_read]);
        if (avs_is_err(err)) {
            return err;
        }
        if (!frame->end_seen) {
            ++bytes_read;
        }
    }
    if (out_bytes_read) {
        *out_bytes_read = bytes_read;
    }
    if (out_message_finished) {
        *out_message_finished = frame->end_seen;
    }
    return AVS_OK;
}

static const avs_stream_v_table_t READER_VTABLE = {
    .read = frame_read,
    .extension_list = AVS_STREAM_V_TABLE_NO_EXTENSIONS
};

avs_error_t _anjay_persistence_frame_finish(anjay_persistence_frame_t *frame) {
    assert(frame->vtable == &READER_VTABLE);
    if (!frame->end_seen) {
        uint8_t byte;
        avs_error_t err = decode_symbol(frame, &byte);
        if (avs_is_err(err)) {
            return err;
        }
        if (!frame->end_seen) {
            frame_log(ERROR, _("Unconsumed data left in persistence frame"));
            return avs_errno(AVS_EBADMSG);
        }
    }
    frame->end_seen = false;
    return AVS_OK;
}

avs_error_t _anjay_persistence_frame_skip(anjay_persistence_frame_t *frame,
                                          avs_persistence_context_t *ctx) {
    assert(frame->vtable == &READER_VTABLE);
    assert(ctx->stream == _anjay_persistence_frame_stream(frame));
    // Skipped bytes need to go through the persistence context, so that they
    // are covered by the checksum of the whole persistence data. Reading them
    // one by one, until the frame ends, is the simplest way to do that.
    uint8_t byte;
    avs_error_t err;
    while (avs_is_ok(err = avs_persistence_u8(ctx, &byte))) {
    }
    if (!avs_is_eof(err) || !frame->end_seen) {
        return err;
    }
    return _anjay_persistence_frame_finish(frame);
}

//// INITIALIZATION ////////////////////////////////////////////////////////////

void _anjay_persistence_frame_init_writer(anjay_persistence_frame_t *frame,
                                          avs_stream_t *raw) {
    *frame = (anjay_persistence_frame_t) {
        .vtable = &WRITER_VTABLE,
        .raw = raw
    };
}

void _anjay_persistence_frame_init_reader(anjay_persistence_frame_t *frame,
                                          avs_stream_t *raw) {
    *frame = (anjay_persistence_frame_t) {
        .vtable = &READER_VTABLE,
        .raw = raw
    };
}

#    ifdef ANJAY_TEST
#        include "tests/core/persistence_frame.c"
#    endif // ANJAY_TEST

#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE
