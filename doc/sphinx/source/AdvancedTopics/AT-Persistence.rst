..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Persistence support
===================

.. highlight:: c

Persistence of built-in objects and modules
-------------------------------------------

Before Anjay 4.0, applications called separate save and restore functions for
each built-in object or module and decided when and where to store its state.
Starting with Anjay 4.0, configuring the persistence callbacks lets Anjay save
state automatically and coordinate saves and restores so that built-in
objects and modules stay consistent. Each save writes a complete snapshot of
the objects and modules that participate in persistence, including
:doc:`Attribute Storage <AT-AttributeStorage>`, to one storage location. To
make snapshot updates atomic, Anjay alternates between two locations. The
previous snapshot remains available if a write fails or is interrupted.

A full persistence snapshot contains the state of these objects and modules:

- Security Object
- Server Object
- Access Control Object
- Attribute Storage
- EST (commercial feature)
- OSCORE Object (commercial feature)

Each snapshot also contains a generation number and a checksum. Anjay uses
the generation number to find the newest snapshot and the checksum to check
its integrity.

.. note::

   To save or restore state, enable the corresponding features in the Anjay
   build and configure the persistence callbacks. For each of the Security,
   Server, Access Control, and OSCORE Objects, the application must install
   the object before Anjay can save or restore its state.

Persistence streams
-------------------

Anjay reads and writes snapshots through the ``avs_stream_t`` interface.
``avs_commons`` provides file streams, memory buffer streams and others.
You can use one of them or implement the same interface for other types of
storage. The persistence format uses a fixed byte order so that devices with
different byte orders can read the same data.

Configuring persistence
^^^^^^^^^^^^^^^^^^^^^^^

Set `persistence_open_cb
<../api/api_generated/structanjay__configuration.html
#_CPPv4N19anjay_configuration19persistence_open_cbE>`_,
`persistence_close_cb
<../api/api_generated/structanjay__configuration.html
#_CPPv4N19anjay_configuration20persistence_close_cbE>`_,
and `persistence_failure_cb
<../api/api_generated/structanjay__configuration.html
#_CPPv4N19anjay_configuration22persistence_failure_cbE>`_
in ``anjay_configuration_t`` to enable automatic persistence.
Set all three callbacks to ``NULL`` to disable it.

These fields require AVSystem Commons persistence support
(``AVS_COMMONS_WITH_AVS_PERSISTENCE``).

The example in ``examples/tutorial/AT-Persistence`` uses
``avs_stream_file_create()`` on a POSIX system. It shows how to set up the
callbacks and restore current state. For custom storage, use a stream
that meets the requirements below. See the
`documentation of the avs_stream interface
<https://github.com/AVSystem/avs_commons/blob/master/include_public/
avsystem/commons/avs_stream.h>`_.

.. note::

   For an example implementation on embedded hardware, see
   `persistence.c in the Anjay FreeRTOS client
   <https://github.com/AVSystem/Anjay-freertos-client/blob/master/
   Application/Src/persistence.c>`_.

Open callback
"""""""""""""

``persistence_open_cb`` opens the requested storage location in the
requested mode. Set ``*out_stream`` to a valid ``avs_stream_t`` and return
``AVS_OK`` only when the stream is ready for that mode. Keep it valid until
Anjay calls the ``persistence_close_cb`` for that stream. On failure,
release any resources acquired by the open callback, set ``*out_stream``
to ``NULL``, and return an error.

See `anjay_persistence_open_cb_t
<../api/api_generated/
typedef_core_8h_1a52c64a2cf1df2e0ac4ada10b2eb7e396.html>`_
for the callback signature.

- In ``ANJAY_PERSISTENCE_OPEN_READ`` mode, open the existing snapshot at
  its first byte. Return ``avs_errno(AVS_ENOENT)`` if the location is
  missing. Return the applicable error for other open failures.
- In ``ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE`` mode, open a stream
  for writing. Create the location if it does not exist and discard its
  previous contents if it does.

.. note::

    Map ``ANJAY_PERSISTENCE_LOCATION_A`` and
    ``ANJAY_PERSISTENCE_LOCATION_B`` to distinct storage areas. Creating,
    erasing, or writing to one area must leave the other snapshot intact,
    even if a power loss interrupts the operation. For example, use
    separate erase blocks if erasing one flash block would affect both
    snapshots.

    Anjay can keep both streams open in read mode during restore. Each
    stream must keep its own read position so Anjay can continue reading
    either snapshot.

.. snippet-source:: examples/tutorial/AT-Persistence/src/main.c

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
                                       mode
                                       == ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE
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

.. note::

    When the callback creates a file, it calls ``fsync()`` on the parent
    directory. This makes the new directory entry durable so the file can be
    found after a crash. The close callback handles the file data separately.

    The example assumes that the path stays unchanged between the
    ``faccessat()`` check and the call that opens the file. If another process
    removes the file in that interval, the open can recreate it without
    syncing the directory. It also assumes that the path does not involve
    symbolic links that could redirect the synchronization to a different
    directory than intended.

Close callback
""""""""""""""

Anjay calls ``persistence_close_cb`` for each stream it opens successfully,
even if a read or write fails. The callback must close the storage handle,
destroy the stream, and release its resources even if an operation in the
callback fails. Return an error if closing fails.

See `anjay_persistence_close_cb_t
<../api/api_generated/
typedef_core_8h_1a936fca2b9f37f35654950852e4e18752.html>`_
for the callback signature.

.. note::

    For a stream opened in write mode, ``AVS_OK`` means that the bytes
    written and any metadata needed to find and read them are in
    persistent storage.
    They must survive a restart or power loss. Flush any buffers and wait
    for the storage operation to complete before returning success. If
    Anjay wrote no bytes, a successful close must leave the location
    empty. For a stream opened in read mode, success means that the
    callback closed the stream and released its resources.

    Anjay makes the new snapshot active only if writing and closing
    both succeed.

.. warning::

    ``avs_stream_cleanup()`` destroys the stream. Whether it also closes
    the storage handle depends on the stream implementation. For example,
    in case of ``avs_stream_simple_io``, the application must release the
    context and its resources.

    If the stream implementation leaves the storage handles open, close them
    in the close callback before calling ``avs_stream_cleanup()``. In case of
    ``avs_stream_simple_io``, you can use ``avs_stream_simple_get_context()``,
    to access the context and close any open handles.

.. snippet-source:: examples/tutorial/AT-Persistence/src/main.c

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

In this example, ``fflush()`` passes buffered data to the operating system
before ``fsync()`` commits it to storage. The callback then closes the stream
and returns an error if flushing, syncing, or closing fails.

Callback argument
"""""""""""""""""

Set ``persistence_cb_arg`` to pass application context to the open and close
callbacks. Anjay passes the same pointer as ``arg`` each time. The context
can hold the paths for both storage locations or a handle to the storage
backend. Keep the context valid for the lifetime of the Anjay instance, or
set the argument to ``NULL`` if the callbacks need no context.

Failure callback
""""""""""""""""

Anjay calls ``persistence_failure_cb`` once per failed save attempt. This
includes a failure to schedule the save, open a stream for writing, write the
snapshot, or commit it to storage. If Anjay opened a stream, it calls the
failure callback after the close callback returns. Set
``persistence_failure_cb_arg`` to pass context to the failure callback.

See `anjay_persistence_failure_cb_t
<../api/api_generated/
typedef_core_8h_1a8951eca5733a888826c7609b33c4a898.html>`_
for the callback signature.

The callback runs before the Anjay operation returns. It can call
``anjay_event_loop_interrupt()`` if event loop support is enabled. Defer
other Anjay API calls until the operation returns. The tutorial logs the error
and exits.

.. warning::

    Continuing after a failed save can cause data loss. It is recommended
    to shut down Anjay and restart the device to avoid it.

.. snippet-source:: examples/tutorial/AT-Persistence/src/main.c

    static void persistence_failure(void *arg) {
        (void) arg;
        avs_log(tutorial, ERROR,
                "Persistence failed. Shutting down the client.");
        exit(EXIT_FAILURE);
    }

    // ... initialization code ...

    .persistence_open_cb = persistence_open,
    .persistence_close_cb = persistence_close,
    .persistence_failure_cb = persistence_failure,
    .persistence_cb_arg = (void *) &ctx

Migration from the old persistence API
--------------------------------------

For an example of how to migrate from the old persistence API, see
**Restoring from legacy persistence files** in
:doc:`/Migrating/MigratingFromAnjay315`.

Persistence API
---------------

Please refer to the `documentation of the avs_persistence component
<https://github.com/AVSystem/avs_commons/blob/master/include_public/
avsystem/commons/avs_persistence.h>`_.
