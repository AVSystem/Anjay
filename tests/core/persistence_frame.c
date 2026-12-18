/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <avsystem/commons/avs_stream_membuf.h>

#define AVS_UNIT_ENABLE_SHORT_ASSERTS
#include <avsystem/commons/avs_unit_test.h>

static void make_test_payload(uint8_t *out, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        // plenty of 0x00 and 0xFF bytes to test if escaping works correctly
        out[i] = (uint8_t) ((i % 3 == 0) ? 0xFF : (i % 5 == 0) ? 0x00 : i);
    }
}

static void write_raw(avs_stream_t *stream, const void *data, size_t size) {
    ASSERT_OK(avs_stream_write(stream, data, size));
}

AVS_UNIT_TEST(persistence_frame, writer_escapes_and_terminates) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_writer(&frame, raw);
    avs_stream_t *stream = _anjay_persistence_frame_stream(&frame);

    const uint8_t first[] = { 0x01, 0xFF, 0x02 };
    const uint8_t second[] = { 0xFF, 0xFF };
    write_raw(stream, first, sizeof(first));
    write_raw(stream, second, sizeof(second));
    ASSERT_OK(_anjay_persistence_frame_end(&frame));
    ASSERT_OK(_anjay_persistence_frame_end(&frame));

    const uint8_t expected[] = { 0x01, 0xFF, 0xFF, 0x02, 0xFF, 0xFF,
                                 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0x00 };
    uint8_t actual[sizeof(expected) + 1];
    size_t bytes_read;
    bool finished;
    ASSERT_OK(avs_stream_read(raw, &bytes_read, &finished, actual,
                              sizeof(actual)));
    ASSERT_TRUE(finished);
    ASSERT_EQ(bytes_read, sizeof(expected));
    ASSERT_EQ_BYTES_SIZED(actual, expected, sizeof(expected));
    avs_stream_cleanup(&raw);
}

static void write_test_frames(avs_stream_t *raw, size_t *sizes, size_t count) {
    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_writer(&frame, raw);
    for (size_t i = 0; i < count; ++i) {
        uint8_t payload[200];
        make_test_payload(payload, sizes[i]);
        write_raw(_anjay_persistence_frame_stream(&frame), payload, sizes[i]);
        ASSERT_OK(_anjay_persistence_frame_end(&frame));
    }
}

/**
 * Tests encoding and decoding of persistence frames by writing mock payloads
 * into a stream, and then decoding it. Tests various sizes of payloads and
 * sizes of chunks used to read the frames.
 */
static void test_roundtrip_with_chunk_size(size_t chunk) {
    size_t sizes[] = { 0, 1, 2, 31, 32, 33, 64, 200, 5 };
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    write_test_frames(raw, sizes, AVS_ARRAY_SIZE(sizes));

    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_reader(&frame, raw);
    avs_stream_t *stream = _anjay_persistence_frame_stream(&frame);
    for (size_t i = 0; i < AVS_ARRAY_SIZE(sizes); ++i) {
        uint8_t expected[200];
        uint8_t actual[200];
        make_test_payload(expected, sizes[i]);
        for (size_t offset = 0; offset < sizes[i]; offset += chunk) {
            size_t to_read =
                    sizes[i] - offset < chunk ? sizes[i] - offset : chunk;
            ASSERT_OK(
                    avs_stream_read_reliably(stream, actual + offset, to_read));
        }
        ASSERT_EQ_BYTES_SIZED(actual, expected, sizes[i]);
        // the reader must not cross the frame boundary
        uint8_t extra;
        ASSERT_TRUE(avs_is_eof(avs_stream_read_reliably(stream, &extra, 1)));
        ASSERT_TRUE(avs_is_eof(avs_stream_read_reliably(stream, &extra, 1)));
        ASSERT_OK(_anjay_persistence_frame_finish(&frame));
    }
    avs_stream_cleanup(&raw);
}

AVS_UNIT_TEST(persistence_frame, roundtrip) {
    test_roundtrip_with_chunk_size(1);
    test_roundtrip_with_chunk_size(3);
    test_roundtrip_with_chunk_size(7);
    test_roundtrip_with_chunk_size(32);
    test_roundtrip_with_chunk_size(200);
}

AVS_UNIT_TEST(persistence_frame, finish_requires_frame_to_be_consumed) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    const uint8_t encoded[] = { 0x01, 0x02, 0xFF, 0x00 };
    write_raw(raw, encoded, sizeof(encoded));

    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_reader(&frame, raw);
    uint8_t byte;
    ASSERT_OK(avs_stream_read_reliably(_anjay_persistence_frame_stream(&frame),
                                       &byte, 1));
    ASSERT_EQ(byte, 0x01);
    ASSERT_FAIL(_anjay_persistence_frame_finish(&frame));
    avs_stream_cleanup(&raw);
}

AVS_UNIT_TEST(persistence_frame, invalid_escape_sequence) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    const uint8_t encoded[] = { 0x01, 0xFF, 0x05, 0x02, 0xFF, 0x00 };
    write_raw(raw, encoded, sizeof(encoded));

    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_reader(&frame, raw);
    uint8_t bytes[3];
    ASSERT_FAIL(avs_stream_read_reliably(
            _anjay_persistence_frame_stream(&frame), bytes, sizeof(bytes)));
    ASSERT_FAIL(_anjay_persistence_frame_finish(&frame));
    avs_stream_cleanup(&raw);
}

AVS_UNIT_TEST(persistence_frame, truncated_frame) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    const uint8_t encoded[] = { 0x01, 0x02, 0x03 };
    write_raw(raw, encoded, sizeof(encoded));

    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_reader(&frame, raw);
    avs_stream_t *stream = _anjay_persistence_frame_stream(&frame);
    uint8_t bytes[3];
    // data that did arrive is still readable
    ASSERT_OK(avs_stream_read_reliably(stream, bytes, sizeof(bytes)));
    ASSERT_FAIL(avs_stream_read_reliably(stream, bytes, 1));
    ASSERT_FAIL(_anjay_persistence_frame_finish(&frame));
    avs_stream_cleanup(&raw);
}

AVS_UNIT_TEST(persistence_frame, truncated_in_the_middle_of_escape) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    const uint8_t encoded[] = { 0x01, 0xFF };
    write_raw(raw, encoded, sizeof(encoded));

    anjay_persistence_frame_t frame;
    _anjay_persistence_frame_init_reader(&frame, raw);
    uint8_t bytes[2];
    ASSERT_FAIL(avs_stream_read_reliably(
            _anjay_persistence_frame_stream(&frame), bytes, sizeof(bytes)));
    avs_stream_cleanup(&raw);
}

AVS_UNIT_TEST(persistence_frame, skipping_updates_checksum) {
    avs_stream_t *raw = avs_stream_membuf_create();
    ASSERT_NOT_NULL(raw);
    anjay_persistence_frame_t writer;
    _anjay_persistence_frame_init_writer(&writer, raw);
    avs_persistence_context_t store_ctx = avs_persistence_store_context_create(
            _anjay_persistence_frame_stream(&writer));
    uint8_t payload[100];
    make_test_payload(payload, sizeof(payload));
    uint32_t marker = 0xDEADBEEF;
    ASSERT_OK(avs_persistence_bytes(&store_ctx, payload, sizeof(payload)));
    ASSERT_OK(_anjay_persistence_frame_end(&writer));
    ASSERT_OK(avs_persistence_u32(&store_ctx, &marker));
    ASSERT_OK(_anjay_persistence_frame_end(&writer));
    const uint32_t expected_checksum = avs_persistence_get_checksum(&store_ctx);

    // We need to read the same data twice, so make a copy
    uint8_t encoded[512];
    size_t encoded_size = 0;
    bool finished = false;
    while (!finished) {
        size_t bytes_read;
        ASSERT_OK(avs_stream_read(raw, &bytes_read, &finished,
                                  encoded + encoded_size,
                                  sizeof(encoded) - encoded_size));
        encoded_size += bytes_read;
    }
    avs_stream_cleanup(&raw);

    for (int skip = 0; skip < 2; ++skip) {
        avs_stream_t *in = avs_stream_membuf_create();
        ASSERT_NOT_NULL(in);
        write_raw(in, encoded, encoded_size);
        anjay_persistence_frame_t reader;
        _anjay_persistence_frame_init_reader(&reader, in);
        avs_persistence_context_t restore_ctx =
                avs_persistence_restore_context_create(
                        _anjay_persistence_frame_stream(&reader));
        if (skip) {
            ASSERT_OK(_anjay_persistence_frame_skip(&reader, &restore_ctx));
        } else {
            uint8_t restored[sizeof(payload)];
            ASSERT_OK(avs_persistence_bytes(&restore_ctx, restored,
                                            sizeof(restored)));
            ASSERT_EQ_BYTES_SIZED(restored, payload, sizeof(payload));
            ASSERT_OK(_anjay_persistence_frame_finish(&reader));
        }
        uint32_t restored_marker;
        ASSERT_OK(avs_persistence_u32(&restore_ctx, &restored_marker));
        ASSERT_EQ(restored_marker, marker);
        ASSERT_OK(_anjay_persistence_frame_finish(&reader));
        ASSERT_EQ(avs_persistence_get_checksum(&restore_ctx),
                  expected_checksum);
        avs_stream_cleanup(&in);
    }
}
