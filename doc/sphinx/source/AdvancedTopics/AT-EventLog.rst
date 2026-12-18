..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Event Log Object Implementation
===============================

The example in ``examples/tutorial/AT-EventLog`` forwards application logs in
real time to one LwM2M Server. It registers a single
instance of `Event Log version 3.1 <https://github.com/OpenMobileAlliance/lwm2m-registry/blob/prod/20.xml>`_.

Event Log object
----------------

The object `LwM2M EventLog <https://www.openmobilealliance.org/tech/profiles/LWM2M_EventLog-v1_0.xml>`_ (``/20``)
is meant to provide solution for exposing device logs to LwM2M Server.

.. list-table::
   :header-rows: 1

   * - Resource
     - Path
     - Operations
     - Description
   * - LogStatus
     - ``/20/0/4013``
     - Read
     - Bit 0 indicates that the regular log collection is stopped. Bit 3
       indicates that incremental collection is active.
   * - LogData
     - ``/20/0/4014``
     - Read
     - This is an mandatory resource, but in this example it remains empty.
   * - LogDataIncremental
     - ``/20/0/4016``
     - Send only
     - Contains the buffered log lines as opaque bytes.
   * - LogDataIncrementalMinimumSendInterval
     - ``/20/0/4017``
     - Read, Write
     - Minimum interval between Send operations, in seconds. Defaults to ``5``.
       Set to ``0`` to disable incremental collection and discard queued entries.
   * - AppID
     - ``/20/0/4050``
     - Read, Write
     - Application identifier. The example initializes it to ``0``.

Configure the log handler
-------------------------

The example registers a custom log handler and sets the default log level to
``INFO``. See :ref:`logger-custom-output`.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/main.c

    avs_log_set_handler(log_handler);
    avs_log_set_default_level(AVS_LOG_INFO);

Log handler implementation
--------------------------

The handler writes every message to ``stderr``. Once the Event Log object is
ready, the handler also passes each message to ``event_log_append()``.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/main.c

    static void
    log_handler(avs_log_level_t level, const char *module, const char *message) {
        (void) module;
        fprintf(stderr, "%s\n", message);

        if (g_event_log && event_log_append(g_event_log, level, message)) {
            fputs("Could not queue Event Log entry for Send\n", stderr);
        }
    }

While incremental collection is active, the ``event_log_append()`` function queues
messages at level ``INFO`` or higher in an ``AVS_LIST``.
The ``MAX_LOG_ENTRIES`` constant limits the queue to 100 entries. When the queue
is full, a new entry replaces the oldest one.

.. warning::

    The linked list allocates each entry separately. A fixed-size circular
    buffer can avoid per-entry allocations on devices with limited memory.
    See the `AVS_LIST API <https://github.com/AVSystem/avs_commons/blob/master/include_public/avsystem/commons/avs_list.h>`_.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/event_log.c

    AVS_LIST(log_entry_t) entry = AVS_LIST_NEW_ELEMENT(log_entry_t);
    if (!entry) {
        return -1;
    }

    if (AVS_LIST_SIZE(obj->pending_logs) == MAX_LOG_ENTRIES) {
        AVS_LIST_DELETE(&obj->pending_logs);
        // The outstanding batch owns its payload. Track the entries that
        // still need to be removed from the queue upon confirmation.
        if (obj->in_flight_count) {
            --obj->in_flight_count;
        }
    }

    const size_t message_size =
            AVS_MIN(strlen(message), sizeof(entry->message) - 1);
    memcpy(entry->message, message, message_size);
    entry->message[message_size] = '\n';
    entry->size = message_size + 1;
    AVS_LIST_APPEND(&obj->pending_logs, entry);

    return 0;

Reporting logs with LwM2M Send
------------------------------

After registering the object, ``main()`` calls ``event_log_object_start()``.
While incremental collection is active, ``flush_logs_job()`` checks the queue
once per second. It sends queued messages when the minimum interval
(``/20/0/4017``) has elapsed and the previous Send has finished.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/event_log.c

    static void flush_logs_job(avs_sched_t *sched, const void *args) {
        (void) sched;
        event_log_t *obj = *(event_log_t *const *) args;
        const avs_time_monotonic_t now = avs_time_monotonic_now();
        if (obj->pending_logs && !obj->send_in_progress
                && send_interval_elapsed(obj, now)) {
            obj->send_interval_start = now;
            send_pending_logs(obj);
        }

        if (schedule_flush_logs(obj)) {
            avs_log(event_log, ERROR, "Could not schedule the Event Log job");
        }
    }

``send_pending_logs()`` concatenates the queued messages into one opaque
value for ``LogDataIncremental`` (``/20/0/4016``). The Send batch is constructed using
`anjay_send_batch_add_bytes() <../api/api_generated/function_lwm2m__send_8h_1ad209e2207692e06182979138f8b25b15.html>`_ API.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/event_log.c

    size_t send_size = 0;
    size_t send_count = 0;
    AVS_LIST(log_entry_t) entry;
    AVS_LIST_FOREACH(entry, obj->pending_logs) {
        send_size += entry->size;
        ++send_count;
    }

    char *payload = (char *) avs_malloc(send_size);
    if (!payload) {
        anjay_send_batch_builder_cleanup(&builder);
        avs_log(event_log, WARNING,
                "Could not allocate Event Log Send payload");
        return;
    }

    size_t offset = 0;
    AVS_LIST_FOREACH(entry, obj->pending_logs) {
        memcpy(payload + offset, entry->message, entry->size);
        offset += entry->size;
    }

    int add_result =
            anjay_send_batch_add_bytes(builder, obj->def->oid, 0,
                                       RID_LOGDATAINCREMENTAL, ANJAY_ID_INVALID,
                                       avs_time_real_now(), payload, send_size);
    avs_free(payload);

The object records how many queued entries the batch covers and starts the Send, keeping
track its status with ``send_finished()`` callback. If the Send fails to start, the
entries stay queued for the next attempt after the minimum interval.
See :doc:`/BasicClient/BC-Send` and the
`anjay_send() API reference <../api/api_generated/function_lwm2m__send_8h_1a9324575f205710a31986c9c37fb36104.html>`_.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/event_log.c

    obj->in_flight_count = send_count;
    obj->send_in_progress = true;
    anjay_send_result_t result =
            anjay_send(obj->anjay, obj->ssid, batch, send_finished, obj);
    anjay_send_batch_release(&batch);

    if (result != ANJAY_SEND_OK) {
        obj->in_flight_count = 0;
        obj->send_in_progress = false;
        avs_log(event_log, DEBUG, "Could not start LogDataIncremental Send: %d",
                result);
    }

After the server confirms delivery, ``send_finished()`` removes the entries
from the queue. After a failed Send, the entries
still in the queue are available for retry.

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-EventLog/src/event_log.c

    if (result == ANJAY_SEND_SUCCESS) {
        // Preserve the entries appended while this batch was in flight
        for (size_t i = 0; i < obj->in_flight_count; ++i) {
            AVS_LIST_DELETE(&obj->pending_logs);
        }
    } else {
        avs_log(event_log, WARNING,
                "LogDataIncremental Send to SSID %u failed: %d", ssid, result);
    }

    obj->in_flight_count = 0;
    obj->send_in_progress = false;
