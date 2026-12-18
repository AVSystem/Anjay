..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

EST error handling
==================

EST is a certificate provisioning protocol.
In Anjay, it is use to acquire Certification Authority (CA) certificates
and to obtain or renew a client certificate by submitting Certificate Signing
Requests (CSRs) using the EST Simple Enroll (SEN) and Simple Re-enroll (SREN)
operations, respectively. To learn more about EST support in Anjay, visit our
dedicated :doc:`article </CommercialFeatures/CF-EST>`.

.. note::

    EST is a commercial feature and requires LwM2M 1.1 or later.

EST requests
------------

The EST workflow uses the LwM2M Bootstrap Server connection to make the
following requests:

* **Initial enrollment** obtains a client certificate through ``/est/sen``
  request after Bootstrap Finish.
* **Re-enrollment** renews a certificate through ``/est/sren`` request. Anjay
  schedules this operation before certificate expiration and can schedule
  additional attempts after a failure. Re-enrollment uses the existing key
  pair.
* **CA certificate retrieval** uses ``/est/crts`` request to obtain a trust
  store. The configured `CA certificate policy <../api/api_generated/structanjay__configuration.html#_CPPv4N19anjay_configuration18est_cacerts_policyE>`_
  and Security Mode (``/0/*/2``) resource value determine when this operation
  is required (it can also be performed when Security Mode is set to
  Certificate). More about certificates and trust store usage in the dedicated
  :doc:`article <AT-CertificateUsage>`.

There are two situations in which Anjay may send an EST request:
 - after reciving the Bootstrap-Finish operation (``/est/sen``, ``/est/crts``)
 - when a certificate approaches expiration and renewal is needed
   (``/est/sren``, ``/est/crts``)

EST error handling
------------------

If an error occurs during EST requests sent after processing the 
Bootstrap-Finish operation, then any failure is treated as a failed bootstrap
process and it induce the next bootstrap sequence according to `ANJAY_MAX_HOLDOFF_TIME <../api/api_generated/define_anjay__config_8h_1a49245317e5b5d338be2351ba43734707.html#c.ANJAY_MAX_HOLDOFF_TIME>`_
and `ANJAY_HOLDOFF_JITTER_RANDOM_FACTOR <../api/api_generated/define_anjay__config_8h_1ac7870c809a27c09fd2e9d334bdb7956c.html#c.ANJAY_HOLDOFF_JITTER_RANDOM_FACTOR>`_
(more about these parameters in :ref:`this <bs_holdoff>` article).

If an error occurs during an ongoing EST exchange related to
re-enrollment, the next attempt is scheduled according to `est_reenroll_config <../api/api_generated/structanjay__configuration.html#_CPPv4N19anjay_configuration19est_reenroll_configE>`_
if the configuration allows for another attempt.

.. note::

    Anjay may send an ``/est/crts`` request during re-enrollment as well,
    not only during enrollment. If such a request fails, the failure
    is treated as an ``/est/sren`` or ``/est/sen`` request failure, depending
    on whether it occurred during re-enrollment or enrollment, respectively.

    However, if ``/est/crts`` request succeeds but ``/est/sren`` or ``/est/sen``
    request fails, the new trust store is not rolled back.

The behavior when all re-enrollment attempts fail is described in the
subsection below.

.. note::

  The retry policy above does not cover errors that prevent an ``/est/sren``
  request from being prepared or initially sent, such as a failure to
  generate the CSR or allocate request buffers. In this case, Anjay clears
  the EST client certificate and CSR immediately.

  Such a failure does not schedule another SREN attempt through the normal
  retry mechanism or explicitly trigger a new bootstrap procedure. The
  recovery sequence described below is therefore not guaranteed for these
  errors, and applications must not treat them as equivalent to exhausting
  all re-enrollment attempts.

Re-enrollment failed
--------------------

When all re-enrollment attempts have been exhausted, Anjay clears the EST
private key, EST certificate signing request (CSR) and EST client certificate.
Subsequent behavior depends on what is stored in the Security Object instances
for the Management Server and the Bootstrap Server.

The first thing Anjay will do is try to connect to the Management Server.
Because the private key and certificate obtained during EST are removed at the
end of a failed re-enrollment process, Anjay will try to use the contents of
the Public Key (``/0/*/3``) and Secret Key (``/0/*/5``) resources, even though
the Security Mode (``/0/*/2``) is still set to EST. If these resources are
empty or the connection with Management Servers fails, Anjay will fall back to
the Bootstrap Server.
If the Management Server Security Mode is set to something other than EST, the
connection proceeds normally. The behavior described below applies when a
connection to the Bootstrap Server is required.

When connecting to the Bootstrap Server, the situation is similar. If the
Security Mode resource (``/0/*/2``) is set to EST, Anjay will try to use the
certificate and key from the data model. If the resource is set to a different
security mode, the connection proceeds normally.

.. note::

    Some LwM2M Bootstrap Servers (including Coiote DM from AVSystem) may refuse
    performing EST operations over a transport that does not use certificates.

After connecting and completing all Bootstrap operations, if at least one of
the servers has its Security Mode set to EST, Anjay will generate a new public
and private key pair and then send a CSR via ``/est/sen`` request.

.. note::

    This differs from a successful ``/est/sren`` request, which renews the
    certificate for the same public key.

Re-enrollment disabled
----------------------

It is possible to completely `disable <../api/api_generated/structanjay__est__reenroll__config__t.html#_CPPv4N27anjay_est_reenroll_config_t6enableE>`_
re-enrollment. Anjay will not take any action when the EST certificate expires.
If expiration happens and the connection is lost, Anjay will try to reconnect
to the Management Server. This time, however, if the connection attempt fails,
Anjay will not try to use the certificate and key from the data model. Instead,
it will fallback directly to the Bootstrap Server. If Bootstrap Server Security
Mode is set to EST it will again attempt to connect using the expired
certificate. After that Anjay clears EST private key, certificate signing
request (CSR), client certificate and CA certificates. Next Anjay will try to
connect to the Bootstrap Server using certificate and key from the data model,
provided that they are populated.

.. note::

    The fallback described above is triggered only when re-enrollment is
    disabled, the EST client certificate has expired, and communication with
    the Bootstrap Server fails with an error in the
    ``AVS_NET_SSL_ALERT_CATEGORY`` category. With the Mbed TLS backend, this
    error is created from a TLS/DTLS alert received from the server, for
    example ``certificate_expired``. A timeout or an error in another category
    does not trigger this fallback.

    If the handshake fails without an error in this category, Anjay disables
    the Bootstrap Server indefinitely and does not retry the connection
    automatically. To retry the handshake, the application must explicitly
    request reconnection, for example by calling
    ``anjay_transport_schedule_reconnect()`` for the appropriate transport.
    This call does not clear the EST credentials or trigger the fallback by
    itself.

    When using a custom TLS/DTLS integration, make sure that received alerts
    are returned from socket operations as ``avs_error_t`` values created with
    ``avs_net_ssl_alert()``. Mapping these alerts to generic errors instead
    prevents Anjay from recognizing them and triggering this fallback.

If the Management Server Security Mode (``/0/*/2``) is set to anything other than
EST, the behavior described above will occur when connecting to the Bootstrap
Server.

After connecting and completing all Bootstrap operations, if at least one of
the servers has its Security Mode set to EST, Anjay will generate a new public
and private key pair and then send a CSR via ``/est/sen`` request.

What counts as an enrollment error?
-----------------------------------

Anjay checks both the exchange result and the returned certificate data. In
particular, a response to ``/est/sen`` or ``/est/sren`` request must have the
CoAP code ``2.04 Changed`` and a supported Content-Format: a raw X.509
certificate or PKCS#7 certs-only data. An unexpected response code, unsupported
or missing Content-Format, invalid blockwise payload offset, or failure to
process the certificate is an error, even if the server sent a response.

Anjay also rejects a client certificate whose expiration date cannot be read
or is already in the past. However, Anjay does not check whether the current
time is later than the certificate's validity start time and use certificate
immediately after reciving it.

A PKCS#7 enrollment response must contain exactly one certificate and no
certificate revocation lists.

Transport failures, timeouts, memory allocation failures and, when applicable,
failure to store a certificate in a hardware security module can also prevent
an enrollment operation from completing.

A response to ``/est/crts`` request must have the code ``2.05 Content``, a
supported certificate Content-Format and a non-empty payload. If CA certificate
retrieval is required, it precedes ``/est/sen`` or ``/est/sren`` request. Anjay
does not skip a failed required trust-store download and continue with the
enrollment request. Such a failure is handled as a failure of the enrollment or
re-enrollment attempt it belongs to; it does not have a separate retry counter.

Real time
---------

To properly schedule re-enrollment according to the configured settings and
correctly verify whether the received certificate is expired, Anjay requires a
properly implemented real clock (``avs_time_real_now()``, :ref:`see porting article <timeapi_avs_time_real_now>`)
to work correctly. Also, make sure to synchronize it first (by using e.g. RTC
or NTP protocol) before starting the client.

HSM error handling
------------------

A Hardware Security Module (HSM) is a hardware device that securely stores
cryptographic credentials and performs cryptographic operations without exposing
private or secret keys. Anjay can use an HSM to store keys and certificates used
by EST, as described in the dedicated
:doc:`article </CommercialFeatures/CF-HSM>`.

.. note::

    HSM is a commercial feature and requires LwM2M 1.1 or later.

If storing any CA certificate received through ``/est/crts`` in the HSM fails,
Anjay retains the references to the previous EST trust store. Some of the new
CA certificates may already have been written to the HSM. The failure is
treated as a failure of the enrollment or re-enrollment attempt, as described
above.

If storing a client certificate received through ``/est/sen`` or ``/est/sren``
in the HSM fails, Anjay does not install the new certificate. During
re-enrollment, it retains the references to the previous client certificate and
key while further attempts are available. When all re-enrollment attempts fail,
or when enrollment fails, Anjay clears the EST client credentials as described
above.
