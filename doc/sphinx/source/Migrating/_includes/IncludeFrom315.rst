..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Migrating HSM credentials to managed slots
------------------------------------------

If the old application persisted explicit HSM references, legacy restoration
keeps those references at their original addresses. Anjay does not
automatically assign them a slot or move them to a new HSM address. Reserve a
separate address range for newly managed credentials and keep the old HSM
objects accessible while they are still referenced. See
:ref:`Migrating an application with HSM credentials <cf-hsm-legacy-migration>`
for the restore sequence and a PSA example.

Changes in object and module persistence
----------------------------------------

Before Anjay 4.0, applications called separate save and restore functions for
each built-in object or module and decided when and where to store its state.
Starting with Anjay 4.0, configuring the persistence callbacks lets Anjay save
state automatically and coordinate saves and restores so that built-in
objects and modules stay consistent. Each save writes a complete snapshot of
the objects and modules that participate in persistence, including
:doc:`Attribute Storage </AdvancedTopics/AT-AttributeStorage>`, to one storage
location. To make snapshot updates atomic, Anjay alternates between two
locations. The previous snapshot remains available if a write fails or is
interrupted. For a full explanation and an example, see
:doc:`/AdvancedTopics/AT-Persistence`.

Follow these steps if your application used the old ``*_persist()``,
``*_restore()``, or ``*_is_modified()`` functions.

#. Delete the now obsolete per-module persistence API calls and provide Anjay
   with ``persistence_open_cb``, ``persistence_close_cb``, and
   ``persistence_failure_cb`` in ``anjay_configuration_t``.
   Map the two persistence locations to separate storage areas. Keep both
   locations separate from the legacy data so the migration can still read it.
   Use the failure callback to handle a failed save.
#. During initialization, install the built-in objects whose state you want
   to restore. Call ``anjay_persistence_restore_state()`` to load a snapshot in
   the current format. Register any remaining objects before starting the
   scheduler.
#. To import data from an earlier release, build Anjay with
   ``WITH_RESTORE_LEGACY_STATE_API=ON`` then call
   ``anjay_persistence_restore_legacy_state()`` during initialization. In the
   callback provided to it, open the legacy data and call the appropriate
   ``*_restore_legacy()`` functions. If modules share a stream, read their data
   in the order in which the old application wrote it.
#. Check the result of the legacy restore call. It reports success after Anjay
   saves the imported state in the current format. On subsequent starts,
   load that snapshot with ``anjay_persistence_restore_state()``. You can
   disable legacy restore support once you no longer need to import old data.

Restoring from legacy persistence files
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. highlight:: c

When upgrading to Anjay 4.0 or newer, you can import state from existing
persistence files as a one-time migration. Build Anjay with
``WITH_RESTORE_LEGACY_STATE_API=ON``, then call
``anjay_persistence_restore_legacy_state()`` during initialization. Supply a
callback that invokes the appropriate legacy restore function for each module
whose state you want to carry over. For details on setting up the
persistence callbacks, see :doc:`/AdvancedTopics/AT-Persistence`.

- Security Object

  * ``anjay_security_object_restore_legacy()``

- Server Object

  * ``anjay_server_object_restore_legacy()``

- Access Control Object

  * ``anjay_access_control_restore_legacy()``

- Attribute Storage

  * ``anjay_attr_storage_restore_legacy()``

- EST

  * ``anjay_est_state_restore_legacy()``

- OSCORE Object

  * ``anjay_oscore_object_restore_legacy()``

.. note::

   EST and OSCORE are available as commercial features in Anjay.

If several modules share a stream, read their data in the order in which the
application wrote it. After the callback succeeds, Anjay saves the restored
state using the current persistence mechanism.

.. note::

   After this process succeeds, Anjay saves the state in the new format, so
   subsequent firmware versions can skip the legacy restore mechanism.

To try the example with the legacy test files, run this command from the
repository root after building the examples.

.. code-block:: shell

    output/bin/examples/legacy-persistence test-client

If both current snapshots are absent, the tutorial looks for
``nosec.dm`` and ``nosec.attrs`` in
``tests/integration/data/legacy_persistence/saved_persistence/base``.
The tutorial uses default settings if both current snapshots are absent and
legacy restore is not possible. If a restore fails, the tutorial reports
an error and exits. It writes current snapshots in the working directory.

.. snippet-source:: examples/tutorial/AT-LegacyPersistence/src/main.c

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

.. snippet-source:: examples/tutorial/AT-LegacyPersistence/src/main.c

    avs_error_t restore_legacy_persisted_objects_if_possible(anjay_t *anjay,
                                                             void *arg) {
        const persistence_cb_ctx_t *ctx = (const persistence_cb_ctx_t *) arg;
        avs_log(tutorial, INFO,
                "Attempting to restore objects from OLD persistence format %s",
                ctx ? ctx->magic_marker : "");

        if (faccessat(AT_FDCWD, LEGACY_DM_FILENAME, F_OK, AT_EACCESS)
                || faccessat(AT_FDCWD, LEGACY_ATTRS_FILENAME, F_OK,
                             AT_EACCESS)) {
            return avs_errno(avs_map_errno(errno));
        }

        avs_stream_t *dm_stream =
                avs_stream_file_create(LEGACY_DM_FILENAME,
                                       AVS_STREAM_FILE_READ);
        avs_stream_t *attrs_stream =
                avs_stream_file_create(LEGACY_ATTRS_FILENAME,
                                       AVS_STREAM_FILE_READ);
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
            avs_log(tutorial, ERROR,
                    "Could not restore LwM2M attribute storage");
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
