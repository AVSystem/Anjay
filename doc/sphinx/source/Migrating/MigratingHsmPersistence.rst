..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

.. _cf-hsm-legacy-migration:

Migrating an application with HSM credentials
=============================================

An application upgrading from Anjay 3.x to 4.0 may need to migrate both its
persistent state and its HSM credentials. Before Anjay 4.0, the application
saved and restored each module separately and selected HSM addresses through
individual callbacks. With the new API, Anjay coordinates snapshots of built-in
objects and modules. A single ``hsm_query_mapper`` maps managed credentials to
HSM addresses.

For the general migration procedure, see
:doc:`MigratingFromAnjay315` and
:doc:`../AdvancedTopics/AT-Persistence`. This article first shows a PSK
example and then a certificate and EST example with separate legacy streams.
The examples use the Mbed TLS PSA backend on POSIX. The same migration principles
apply to other HSM backends, but address syntax and storage setup differ.

Changes in the HSM API
----------------------

Replace the old HSM configuration with the mapper in ``anjay_configuration_t``
before creating the Anjay object:

.. list-table::
   :header-rows: 1
   :widths: 45 55

   * - Anjay 3.15
     - Anjay 4.0
   * - ``anjay_security_object_install_with_hsm()`` and
       ``anjay_security_hsm_configuration_t`` callbacks
     - Configure ``hsm_query_mapper`` and use
       ``anjay_security_object_install()``. Map each Security Object
       credential kind, slot and partition to its reserved HSM address.
   * - ``est_engine_key_address``, ``est_engine_cert_address`` and
       ``est_engine_cacerts_address_gen_cb`` in ``anjay_configuration_t``
     - Map the corresponding EST credential kinds and partitions in the same
       ``hsm_query_mapper``; CA certificates also have numbered slots.
   * - ``anjay_security_mark_hsm_permanent()``
     - There is no direct replacement. Anjay keeps managed HSM locations
       reserved for its own use and may reuse them; application-provided
       external references remain the application's responsibility.

Unlike the old callbacks, the mapper receives a credential kind, slot and
partition, not the Security Object IID, SSID or credential contents. Adapt
addressing policies that depended on those values. Existing HSM references
restored from legacy state keep their original addresses, as described below.

Legacy references and managed credentials
-----------------------------------------

Legacy persistent state can contain raw credentials or HSM references. Anjay
keeps a restored HSM reference as an *external* reference to its original
address, including references in the Security Object and EST state. Importing
the state does not copy, remove, or assign a managed slot to that object. Keep
the old HSM object accessible for as long as it is referenced.

Anjay may offload raw Security Object credentials right after restoring them
if the mapper supports their credential kind.
New credentials subsequently supplied as raw
values may also be offloaded. Anjay selects their logical slots and partitions
and requests addresses from the mapper. External references are not considered
when Anjay chooses a location for a managed credential.

Consequently, reserve a separate HSM address range for **all** managed
credentials. It must not overlap any legacy HSM objects or other objects still
used by the application, even in partition B. The mapper must return a unique,
stable address for each supported credential kind, logical slot and partition,
and preserve the mapping across restarts and firmware updates. For numbered
slots, both partitions must be available; return an error other than
``ANJAY_ERR_HSM_NO_OFFLOAD`` when the first unsupported slot is requested.
Return ``ANJAY_ERR_HSM_NO_OFFLOAD`` consistently for a kind handled in
software. See :doc:`../CommercialFeatures/CF-HSM` for the mapper contract.

.. important::

   A current persistence snapshot may contain Security Object data and
   credentials handled in software. Choose storage with confidentiality and
   access controls appropriate for the application. In particular, moving a
   legacy Security Object snapshot out of an HSM to a regular file can change
   its protection, even if its external credentials remain in the HSM.

Build and test setup
--------------------

The examples require the commercial HSM integration, Mbed TLS with PSA Crypto,
and persistence support. The second example also requires EST and EST engine
support. Build with ``WITH_RESTORE_LEGACY_STATE_API=ON``,
``WITH_MBEDTLS_PSA_ENGINE=ON`` and the corresponding PKI and PSK engine
options. For example, from a configured Anjay source tree, run::

    make examples_psa

If the PSA-enabled Mbed TLS installation is not in a standard location, set
``MBEDTLS_ROOT_DIR`` when configuring Anjay; it is passed to the builds of both
Anjay and the examples. For a custom Mbed TLS installation, explicitly enable
``WITH_MBEDTLS_PSA_ENGINE`` and disable ``WITH_MBEDTLS_PKCS11_ENGINE``.
The legacy data and test certificates are included in the repository and are
not regenerated by the build.

The commands below assume that the PSA implementation uses Mbed TLS
file-backed storage. The supplied keys and certificates are for testing only.
Real devices must use their own HSM objects and their own legacy streams; do
not re-provision existing objects during an upgrade.

The ``--restore-only`` argument makes the examples exit after restoring state,
without contacting a server. Omit it to start the event loop; the sample server
address is ``coaps://127.0.0.1:5684`` and requires a separately configured
server. As in :doc:`MigratingFromAnjay315`, each example
uses two files for Anjay snapshots. The PSK example uses
``psk_persistence_state_A.dat`` and ``psk_persistence_state_B.dat``; the EST
example uses ``est_persistence_state_A.dat`` and
``est_persistence_state_B.dat``. These files contain serialized Anjay state,
including references to HSM objects; they are not HSM storage files. Anjay
uses the two locations to maintain a previous snapshot while writing a new one.


PSK example
-----------

From the repository root, run::

    output/bin/examples/anjay-psa-legacy-restore test-client

The bundled legacy file contains the Security Object, Server Object and
Attribute Storage, in that order. The Security Object refers to a PSK identity
at ``kid=0x10000001`` and a PSK at ``kid=0x10000002``. On the first run, if
neither object exists, the example creates these test-only objects in PSA. If
both already exist, it uses them without changing or verifying their contents;
if only one exists or PSA storage is inaccessible, it reports an error. It does
not initialize test objects when a current snapshot exists. Stop the event loop
with Ctrl-C.

Alternatively, append ``--restore-only`` to restore and exit without starting
the event loop. The example uses the legacy file included in the repository.

The application configures the persistence callbacks and the mapper when it
creates Anjay. PSK and PSK identity have independent logical slots. The mapper
supports eight slots (0 through 7) for each kind and returns ``AVS_ENOSPC`` for
larger slot numbers. It reserves four IDs for each slot number, with a different
ID for each credential kind and partition. The first two slots are mapped as
follows:

================= ========== ============== ==============
Credential kind   Slot       Partition A    Partition B
================= ========== ============== ==============
PSK               0          0x20000000     0x20000001
PSK identity      0          0x20000002     0x20000003
PSK               1          0x20000004     0x20000005
PSK identity      1          0x20000006     0x20000007
================= ========== ============== ==============

The range starts at ``0x20000000``, separate from the legacy addresses.

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-legacy-restore/src/main.c

    #define HSM_MAX_LOGICAL_SLOTS 8

    // ...

    // Both partitions are available for slots 0 through 7, for each kind.
    if (query->args.security.slot >= HSM_MAX_LOGICAL_SLOTS) {
        return avs_errno(AVS_ENOSPC);
    }

    // Reserve four IDs per slot number: separate PSK and identity IDs, each
    // with A/B partitions, away from legacy IDs 0x10000001 and 0x10000002.
    uint32_t key_id = UINT32_C(0x20000000)
                      + 4u * (uint32_t) query->args.security.slot + kind_offset
                      + (query->partition == ANJAY_HSM_QUERY_PARTITION_B);
    static char buffer[sizeof("kid=0x00000000")];
    snprintf(buffer, sizeof(buffer), "kid=0x%08" PRIx32, key_id);
    *out_address = buffer;
    return AVS_OK;

After installing the objects, the application imports legacy state only if
both current snapshot files are absent. It calls
``anjay_persistence_restore_legacy_state()`` with a callback that opens the
legacy file and restores its modules in their original write order. Once the
callback succeeds, Anjay saves a current-format snapshot. The call succeeds
only when both restore from old format of persistence and save to a new
persistence format succeed.

.. snippet-source:: examples/commercial-features/CF-PSA-legacy-restore/src/main.c

    // Read the modules in the order used by the old application.
    avs_error_t err = anjay_security_object_restore_legacy(anjay, stream);
    if (avs_is_ok(err)) {
        err = anjay_server_object_restore_legacy(anjay, stream);
    }
    if (avs_is_ok(err)) {
        err = anjay_attr_storage_restore_legacy(anjay, stream);
    }

On the first run, the log says ``Importing legacy persistence`` followed by
``Successfully restored Anjay state using legacy method``. Run the same command
again:

.. code-block:: shell

    output/bin/examples/anjay-psa-legacy-restore test-client --restore-only

The second log says ``Restoring the current persistence snapshot``. which
indicates that a new persistence file was restored. The restored state
has references to the previous credentials stored on the HSM. The persistence
snapshots and PSA storage must remain available across starts.
The restored PSK and identity continue to use their old PSA IDs, not the IDs
returned by the new mapper.
The example's test setup creates only the legacy objects, so it does not create
objects in the mapper's ``0x20000000`` range by itself.

A successful restore alone does not prove that the HSM objects are present and
usable. To test the PSK over DTLS, start a temporary OpenSSL server in a second
terminal:

.. code-block:: shell

    openssl s_server -dtls1_2 -accept 5684 -nocert \
        -psk 70617373776f7264 -psk_identity sesame \
        -cipher PSK-AES128-GCM-SHA256 -quiet

In the first terminal, from the repository root, run the client without
``--restore-only``:

.. code-block:: shell

    output/bin/examples/anjay-psa-legacy-restore test-client

The client should log ``reconnected`` and ``Register sent``. The OpenSSL server
prints the binary CoAP Register request; it is not an LwM2M server and will not
complete registration. Stop both processes with Ctrl-C.


Certificate and EST example
---------------------------

The second example follows a layout similar to an embedded application where
the Security Object was persisted in HSM-backed storage and the Server Object,
Attribute Storage and EST state were persisted in a filesystem stream. On
POSIX, the example reads both streams from files; its credentials are still
stored through PSA. The legacy state refers to a certificate, private key and
CA certificate at IDs ``0x10000003``, ``0x10000004`` and ``0x10000005``.

From the repository root, run:

.. code-block:: shell

    output/bin/examples/anjay-psa-est-legacy-restore test-client --restore-only

Before the first import, the example initializes the three test PSA objects
from the certificates and key in the repository. It uses existing objects if
all three IDs are occupied, without changing or verifying their contents. If
only some IDs are occupied, it reports an error. This test setup assumes no
other process writes these PSA IDs concurrently. Once a current snapshot
exists, it does not initialize the objects again.

The log should include ``EST state restored`` and ``Successfully restored Anjay
state using legacy method``. Run the same command a second time:

.. code-block:: shell

    output/bin/examples/anjay-psa-est-legacy-restore test-client --restore-only

The second run restores the current snapshot. Neither run provisions new
credentials in the mapper's managed range.

The callback opens both streams and restores each module from the stream used
by the old application. A hardware integration can supply its own
``avs_stream_t`` for the Security Object instead of a file stream.

.. snippet-source:: examples/commercial-features/CF-PSA-EST-legacy-restore/src/main.c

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

The EST example's mapper reserves separate ranges for Security Object private
keys and client certificates, EST private keys, client certificates and CA
certificates. It supports eight slots for each numbered kind and assigns two
IDs per logical slot. Neither
partition overlaps the legacy range. The existing EST references remain
external; future EST operations can store new credentials in the managed
ranges. Re-run the command to restore the current snapshot. This example does
not perform EST enrollment during ``--restore-only``.

EST retry and renewal scheduling uses real time. On an embedded device,
synchronize the clock before restoring EST state and starting the scheduler.
The POSIX example assumes the operating system clock is already set. The test
credentials demonstrate persistence; configure a matching certificate chain
and server before using them to test an actual certificate connection.


Failed migration and recovery
-----------------------------

Do not remove the legacy streams or their referenced HSM objects before a
successful migration and any application-specific recovery period. The
examples treat an existing current snapshot file as a reason to try current
restore, even when it is damaged. They report an error rather than silently
reimporting potentially stale legacy state.

An interrupted or failed first save can leave a partial current snapshot. In
that case, stop the client and determine which state and HSM objects are still
valid before retrying. An application-specific recovery procedure may remove
an incomplete snapshot and retry legacy import only after confirming that no
newer state would be lost. Do not remove old HSM objects merely because a
current snapshot exists. A failed save can leave the in-memory state
inconsistent; the failure callback interrupts the example's event loop.
