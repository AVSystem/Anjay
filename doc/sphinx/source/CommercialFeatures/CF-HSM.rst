..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Hardware Security Module
========================

.. contents:: :local:

**Hardware Security Module (HSM)** is a piece of hardware designed to increase
security of the device by keeping the vulnerable data safe (mainly private
or secret keys, but also certificates) and performing operations like:

 * key generation,
 * signing/verification,
 * encryption/decryption,

while the used private and secret keys are not leaving their secure memory.
Because such idea might have a lot of various implementations, some generic APIs
were created. Commercial feature of Anjay, HSM, includes integrations with two
of them: `PKCS11 <https://datatracker.ietf.org/doc/html/rfc7512>`_ and
`PSA <https://developer.arm.com/architectures/architecture-security-features/platform-security>`_.


To increase the safety of the IoT client even more
HSMs are often used to maintain credentials used in Enrollment over Security
Transport (EST). To make this easier, when Anjay is used with both HSM and
:doc:`CF-EST` commercial features it includes also an additional integration
between them, which allows to easily setup such a secure
client (see CF-EST-PKCS11 example).


Supported features
------------------

The following features are implemented:

* integration with *PKCS11* API - working with both *OpenSSL* (using PKI)
  and *mbed TLS* (using PKI),
* integration with *Platform Security Architecure (PSA)* API - working with
  *mbed TLS* (using PKI or PSK),
* integration with the *EST* feature (see :doc:`CF-EST`) which allows to
  keep the private keys and certificates used by EST operations.

Technical documentation
-----------------------

Enabling Hardware Security Module support
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The integrations with the HSM APIs (i.e. PKCS11 and PSA) are available as
separate commercial features and the first requirement to make it work is to use
a version of Anjay containing them.

From Anjay's perspective PKCS11 and PSA engines are used in quite similar way and
are considered as backends for the APIs enabled by the corresponding macros:

* ``AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE`` - for PKI support,
* ``AVS_COMMONS_WITH_AVS_CRYPTO_PSK_ENGINE`` - for PSK support.

To enable support for PKCS11 backend one has to enable (depending on which
cryptographic library is used):

* ``AVS_COMMONS_WITH_MBEDTLS_PKCS11_ENGINE`` - while using mbed TLS,
* ``AVS_COMMONS_WITH_OPENSSL_PKCS11_ENGINE`` - while using OpenSSL.

In the case of PSA only mbed TLS support is available, so the proper macro
is ``AVS_COMMONS_WITH_MBEDTLS_PSA_ENGINE``. Additionally, the used mbed TLS
version must be compiled with ``MBEDTLS_USE_PSA_CRYPTO`` flag. If there is
PSA Protcted Storage API available and you want Anjay to be able to use it, you
need also ``AVS_COMMONS_WITH_MBEDTLS_PSA_ENGINE_PROTECTED_STORAGE`` to be
defined.


An alternative method to enable a certain integration is enabling the proper
macro in the ``avs_commons_config.h`` file (where "proper" means that its name
consists of ``AVS_COMMONS_`` and corresponding CMake option).


There are also a few macros which can be defined for the support of the
HSM-stored credentials in Anjay:

* ``ANJAY_WITH_SECURITY_STRUCTURED`` - enable support for handling complex types
  of security credentials in the data model using structured <c>avs_crypto</c>
  types. In particular, it allows to keep credentials in the form of their HSM
  address.

* ``ANJAY_WITH_MODULE_SECURITY_ENGINE_SUPPORT`` - enables the automatic
  moving to HSM the credentials stored in the built-in Anjay Security object.

* ``ANJAY_WITH_EST_ENGINE_SUPPORT`` - when the EST commercial feature is
  available, it enables the support for storing on HSM the credentials used
  during EST operations.

As before, this macros might be defined directly in ``anjay_config.h`` file,
or set using CMake.


Addressing Hardware Security Module objects
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Objects in PSA and PKCS11 are addressed in a slightly different ways - in PSA
an object is called *key* and to access it just its identifier is required,
which is simply an integer. Thus, PSA query used by Anjay consists of a single
parameter: ``kid=KEY_ID``, where *KEY_ID* is the hex-encoded key identifier.
When PSA Protected Storage API is available and enabled in Anjay (it needs the
macro ``AVS_COMMONS_WITH_MBEDTLS_PSA_ENGINE_PROTECTED_STORAGE`` to be defined),
it may keep raw data addressed with some *ID*. In which case query will be quite
similar: ``uid=ID``.

Queries which are used to address the PKCS11 objects were defined in
`PKCS11 RFC <https://datatracker.ietf.org/doc/html/rfc7512>`_ as PKCS11 URI.
They may contain a lot of various fields, but usually three of them are used in
Anjay clients: *token*, *pin* and *label* (or *id* instead of label). In such
case, the PKCS11 query looks like:
``pkcs11:token=TOKEN;object=LABEL;pin-value=PIN``.

.. note::

    The addresses and ID ranges used in the examples, such as
    ``0x10000000`` and ``0x20000000``, are illustrative. Choose addresses
    suitable for your HSM backend and device, taking into account its
    supported identifiers and other objects already stored there. For managed
    credentials, follow the mapping and reservation rules described below.
    When migrating existing state, keep its referenced HSM objects accessible
    at their original addresses.

Using security objects already stored in HSM
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. note::

    The full code for the following example can be found in the
    ``examples/commercial-features/CF-PSA-PSK``,
    ``examples/commercial-features/CF-PSA-PKI`` and
    ``examples/commercial-features/CF-PKCS11`` directories in Anjay sources.
    Note that to compile and run it, you need to have access to
    a commercial version of Anjay that includes HSM feature.

When using HSM to store the Security objects, they shouldn't be stored in the
application memory, so they can't be kept in the buffers in the security object
instances, so some other kind of structures is needed for them. For this purpose
an additional set of fields, which are able to store them, was introduced in
`anjay_security_instance_t <../api/api_generated/structanjay__security__instance__t.html>`_
(to make them available ``ANJAY_WITH_SECURITY_STRUCTURED`` macro must be
defined):

.. highlight:: c
.. snippet-source:: include_public/anjay/security.h

    /** Resource: Public Key Or Identity;
    * This is an alternative to the @p public_cert_or_psk_identity and
    * @p psk_identity fields that may be used only if @p security_mode is
    * either @ref ANJAY_SECURITY_CERTIFICATE or @ref ANJAY_SECURITY_EST; it is
    * also an error to specify non-empty values for more than one of these
    * fields at the same time. */
    avs_crypto_certificate_chain_info_t public_cert;
    /** Resource: Secret Key;
    * This is an alternative to the @p private_cert_or_psk_key and @ref psk_key
    * fields that may be used only if @p security_mode is either
    * @ref ANJAY_SECURITY_CERTIFICATE or @ref ANJAY_SECURITY_EST; it is also an
    * error to specify non-empty values for more than one of these fields at
    * the same time. */
    avs_crypto_private_key_info_t private_key;
    /** Resource: Public Key Or Identity;
    * This is an alternative to the @p public_cert_or_psk_identity and
    * @ref public_cert fields that may be used only if @p security_mode is
    * @ref ANJAY_SECURITY_PSK; it is also an error to specify non-empty values
    * for more than one of these fields at the same time. */
    avs_crypto_psk_identity_info_t psk_identity;
    /** Resource: Secret Key;
    * This is an alternative to the @p private_cert_or_psk_key and
    * @ref private_key fields that may be used only if @p security_mode is
    * @ref ANJAY_SECURITY_PSK; it is also an error to specify non-empty values
    * for more than one of these fields at the same time. */
    avs_crypto_psk_key_info_t psk_key;


There is also a set of functions which can turn an HSM query pointing to the
required object stored on the HSM to the struct which can be used by the
instance of the Security object:

* ``avs_crypto_certificate_chain_info_from_engine()`` - creates certificate chain
  descriptor used later on to load a certificate from the engine,

* ``avs_crypto_private_key_info_from_engine()`` - creates private key descriptor
  used later on to load private key from the engine,

* ``avs_crypto_psk_key_info_from_engine()`` - creates pre-shared key descriptor
  used later on to load pre-shared key from the engine,

* ``avs_crypto_psk_identity_info_from_engine()`` - creates pre-shared key identity
  descriptor used later on to load pre-shared key identity from the engine.


One may notice that the first two of them are used when the connection is
secured using PKI, while the latter are used with PSK. Let's see how they work
with a Security object instance in PKI mode in the PKCS11 example:

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PKCS11/src/main.c

    #define KEY_QUERY "pkcs11:token=MyToken;object=ClientKey;pin-value=1234"
    #define CERTIFICATE_QUERY \
        "pkcs11:token=MyToken;object=ClientCert;pin-value=1234"

    // ...

    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5684",
        .security_mode = ANJAY_SECURITY_CERTIFICATE,
        .public_cert = avs_crypto_certificate_chain_info_from_engine(
                CERTIFICATE_QUERY),
        .private_key = avs_crypto_private_key_info_from_engine(KEY_QUERY)
    };

The only thing that must be changed to use keys and certificates on HSM which
uses PSA API are the queries for the key and the certificate:

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-PKI/src/main.c

    #define KEY_QUERY "kid=0x00000001"
    #define CERTIFICATE_QUERY "kid=0x00000002"

    // ...

    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5684",
        .security_mode = ANJAY_SECURITY_CERTIFICATE,
        .public_cert = avs_crypto_certificate_chain_info_from_engine(
                CERTIFICATE_QUERY),
        .private_key = avs_crypto_private_key_info_from_engine(KEY_QUERY),
    };

And in the similar way, we can use PSA for keeping credentials for the PSK mode
(CF-PSA-PSK example):

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-PSK/src/main.c

    #define IDENTITY_QUERY "kid=0x00000001"
    #define KEY_QUERY "kid=0x00000002"

    // ...

    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5684",
        .security_mode = ANJAY_SECURITY_PSK,
        .psk_identity =
                avs_crypto_psk_identity_info_from_engine(IDENTITY_QUERY),
        .psk_key = avs_crypto_psk_key_info_from_engine(KEY_QUERY),
    };


Storing objects on HSM
^^^^^^^^^^^^^^^^^^^^^^

.. note::

    The full code for the following example can be found in the
    ``examples/commercial-features/CF-PSA-management`` directory in Anjay
    sources. Note that to compile and run it, you need to have access to
    a commercial version of Anjay that includes HSM feature.


The avs_commons provides following functions for storing PKI private keys and
certificates in the HSM:

* ``avs_crypto_pki_engine_key_store()``,

* ``avs_crypto_pki_engine_certificate_store()``

An example of how they can be used to manage PKI objects is shown in
CF-PSA-management example:

Analogous set of functions is also available for the PSK cryptography:

* ``avs_crypto_psk_engine_key_store()``,

* ``avs_crypto_psk_engine_identity_store()``.

There is also a similar example of their usage in the CF-PSA-management example.

In PKI engine API there are also functions for private key generation,
``avs_crypto_pki_engine_key_gen``, but to use the generated key, we need to
prepare a certificate for it. This is done typically during the EST enrollment.
Please see the EST feature documentation for more information on this topic.


Automatic credentials management
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. note::

    The full code for the following example can be found in the
    ``examples/commercial-features/CF-PSA-bootstrap`` directory in Anjay
    sources. To compile and run it, you need a commercial version of Anjay
    that includes the HSM feature.

The examples above pass addresses of HSM objects explicitly or manage those
objects through the engine API. Anjay can also store credentials received
during Bootstrap or EST in the HSM. In this case, the application
provides a callback that maps Anjay's requests to HSM addresses, while Anjay
manages which credential is stored at each address.

Slots and partitions
""""""""""""""""""""

Anjay identifies each managed credential by its *kind*. Some kinds may have
more than one credential (e.g. different PSK key for Bootstrap and Management 
Servers), so Anjay also assigns them numbered *logical slots*.
Slot numbers start at 0 and are independent for each kind. A slot identifies
one credential; it is not itself an HSM address.

Similarily to the classic :doc:`Anjay persistence<../AdvancedTopics/AT-Persistence>`,
every logical slot has two *partitions*, A and B. These are two different HSM
locations for the same credential.

The application must reserve the mapped HSM locations for Anjay. It must not
modify or remove objects at those locations itself, even if a partition is not
currently active: Anjay may still need it to restore an earlier state. Anjay
may leave objects in these locations after they are no longer referenced and
reuse the locations for subsequent credentials. HSM objects explicitly
provided by the application remain the application's responsibility.

The application registers the mapping callback in
``anjay_configuration_t::hsm_query_mapper``
when creating the Anjay object. Anjay calls it when it needs an HSM address.
The ``anjay_hsm_query_t`` passed to the
callback contains the credential kind, partition and, where applicable, the
slot number. The available kinds are listed in ``anjay_hsm_query_kind_t``:

.. list-table::
   :header-rows: 1

   * - Credential kind
     - Logical slots
   * - EST private key and EST client certificate
     - One slot for each kind. The query has no applicable slot-number argument.
   * - EST CA certificates
     - Consecutive slots starting at 0, one for each certificate in the set.
   * - Security Object credentials, including keys, certificates, PSKs and
       PSK identities
     - Consecutive slots starting at 0, separately for each credential kind.

For kinds with numbered slots, the slot number is available in
``query->args.est_ca_cert.slot`` or ``query->args.security.slot``.

.. important::

    Even a credential kind with only one logical slot still needs both
    partitions. The application maps each requested ``partition``
    to a separate HSM location.

Anjay chooses the slot and partition when it stores or updates a managed
credential. The callback must return the same address for the same query
across restarts and firmware updates, and different addresses for different
queries. These addresses must also be separate from addresses supplied
explicitly by the application, including references restored from older
persistent state. See ``anjay_hsm_query_mapper_t`` for the complete callback
contract.

.. important::

    It is allowed to enable HSM offloading for a credential kind that was
    previously handled in software, e.g., after a firmware update. However,
    disabling HSM offloading for a credential kind that was previously offloaded
    is not supported, as this may prevent Anjay from accessing credentials
    already stored in the HSM.

    The number of available slots may be increased, e.g., after a firmware
    update, to accommodate additional credentials. However, it must not be
    decreased, as doing so may prevent Anjay from accessing credentials
    previously stored in higher-numbered slots.

PSA bootstrap example
"""""""""""""""""""""

The ``CF-PSA-bootstrap`` example provides a PSK identity and key for its
initial Bootstrap Server account. It configures the ``hsm_query_mapper``
field before creating the Anjay object:

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-bootstrap/src/main.c

    const anjay_configuration_t config = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .hsm_query_mapper = hsm_query_mapper,
    };

The example installs the Security Object with the usual
`anjay_security_object_install()
<../api/api_generated/function_security_8h_1a5fffaeedfc5c2933e58ac1446fd0401d.html>`_
function, supplies the initial credentials as buffers and adds the instance:

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-bootstrap/src/main.c

    if (anjay_security_object_install(anjay)) {
        return -1;
    }

    const anjay_security_instance_t security_instance = {
        .ssid = 1,
        .server_uri = "coaps://eu.iot.avsystem.cloud:5694",
        .bootstrap_server = true,
        .security_mode = ANJAY_SECURITY_PSK,
        .public_cert_or_psk_identity = identity,
        .public_cert_or_psk_identity_size = strlen(identity),
        .private_cert_or_psk_key = key,
        .private_cert_or_psk_key_size = strlen(key)
    };

    // Anjay will assign Instance ID automatically
    anjay_iid_t security_instance_id = ANJAY_ID_INVALID;
    if (anjay_security_object_add_instance(anjay, &security_instance,
                                           &security_instance_id)) {
        return -1;
    }

When ``anjay_security_object_add_instance()`` validates this instance, Anjay
calls the mapper for each nonempty PSK identity and key, stores them at the
returned HSM addresses and keeps managed references to them. If the mapper
returns ``ANJAY_ERR_HSM_NO_OFFLOAD`` for a credential kind, Anjay keeps its
value in software instead.

The mapper supports PSK keys and PSK identities. It provides eight slots for
each kind, with separate PSA key IDs for both partitions:

.. highlight:: c
.. snippet-source:: examples/commercial-features/CF-PSA-bootstrap/src/main.c

    #define HSM_MAX_LOGICAL_SLOTS 8

    // ...

    static avs_error_t hsm_query_mapper(const char **out_address,
                                        const anjay_hsm_query_t *query,
                                        void *arg) {
        (void) arg;
        unsigned kind_offset;
        switch (query->kind) {
        case ANJAY_HSM_QUERY_KIND_SECURITY_PSK:
            kind_offset = 0;
            break;
        case ANJAY_HSM_QUERY_KIND_SECURITY_PSK_IDENTITY:
            kind_offset = 2;
            break;
        default:
            return ANJAY_ERR_HSM_NO_OFFLOAD;
        }

        // Both partitions are available for slots 0 through 7, for each kind.
        if (query->args.security.slot >= HSM_MAX_LOGICAL_SLOTS) {
            return avs_errno(AVS_ENOSPC);
        }

        // Reserve four consecutive IDs per zero-based slot above the old random
        // ID range. Each slot starts at 0x10000 + 4 * slot:
        // ID        Credential             Partition
        // 0x10000   PSK, slot 0            A
        // 0x10001   PSK, slot 0            B
        // 0x10002   PSK identity, slot 0   A
        // 0x10003   PSK identity, slot 0   B
        // 0x10004   PSK, slot 1            A
        // 0x10005   PSK, slot 1            B
        // 0x10006   PSK identity, slot 1   A
        // 0x10007   PSK identity, slot 1   B
        // Calculate in 32 bits so the highest uint16_t slot cannot wrap on a
        // target with 16-bit unsigned int.
        uint32_t key_id =
                UINT32_C(0x10000) + 4u * (uint32_t) query->args.security.slot
                + kind_offset
                + (query->partition == ANJAY_HSM_QUERY_PARTITION_B ? 1u : 0u);
        static char buffer[sizeof("kid=0x00000000")];
        snprintf(buffer, sizeof(buffer), "kid=0x%08" PRIx32, key_id);
        *out_address = buffer;
        return AVS_OK;
    }

The mapper returns
`ANJAY_ERR_HSM_NO_OFFLOAD
<../api/api_generated/variable_core_8h_1a456217a66e13d509a72f0ffd9335ba0e.html>`_
for other credential kinds, so Anjay handles those kinds in software. This
decision must be consistent across all slots and partitions of a kind. For a
kind with numbered slots, a different error indicates that the first
unsupported slot has been reached; both partitions must be available for each
supported slot.

.. important::
  Custom engine functions that generate, store, load, or append PKI objects
  must handle communication errors with the hardware security module and
  perform any necessary retransmissions internally. Return an error only if
  the failure is permanent or all internal retries have been exhausted.

Migration guide
^^^^^^^^^^^^^^^

If you want to upgrade from Anjay 3.x to Anjay 4.x, see the
:doc:`../Migrating/MigratingHsmPersistence` guide.
It explains how to restore an application's legacy persistent state while
introducing managed HSM slots and partitions.


