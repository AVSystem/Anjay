..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Queue Mode
==========

Queue Mode is an LwM2M communication mode designed for devices that spend most
of their time asleep. Instead of continuously listening for Server requests,
the Client remains reachable only for a limited period after communicating
with the Server. It can then suspend communication until it has more data to
send or needs to renew its registration.

The Server is informed about Queue Mode during registration. While the Client
is unavailable, a Server supporting Queue Mode queues requests and waits for
the Client to contact it again before delivering them. This allows the device
to reduce power consumption by switching off its radio between periods of
activity.

In this tutorial, we will enable Queue Mode, detect when Anjay closes the
Server socket, and use the scheduler to determine how long the application
can sleep.

.. note::

    Complete code of this example can be found in
    `examples/tutorial/AT-QueueMode` subdirectory of main Anjay project
    repository.

How Queue Mode works
--------------------

Listening for requests
^^^^^^^^^^^^^^^^^^^^^^

After communication, Anjay keeps the connection open for a listening period.
Once this period expires, it closes the socket. The LwM2M registration remains
valid until its Lifetime expires.

Resuming communication
^^^^^^^^^^^^^^^^^^^^^^

Anjay reopens the connection when it needs to send a Registration Update, a
Send message, or a notification. Each new period of communication gives the
Server another opportunity to deliver queued requests.

.. important::

    Some LwM2M specification diagrams show an Update before a Send or Notify.
    Anjay does not send an additional Update solely to announce that the Client
    is reachable again. An Update or a new Register may still be needed to
    maintain or restore the registration.

Enabling Queue Mode
-------------------

LwM2M 1.0
^^^^^^^^^

For LwM2M 1.0, Queue Mode is controlled by the Binding Resource in the Server
Object. Set ``anjay_server_instance_t::binding`` to ``"UQ"`` to enable it for
UDP, or ``"U"`` to keep the connection online.

LwM2M 1.1 and later
^^^^^^^^^^^^^^^^^^^

Queue Mode is a separate Register parameter in LwM2M 1.1 and later. In our
example, the Binding remains ``"U"`` and we set the preference before starting
the event loop:

.. highlight:: c
.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    if (anjay_set_queue_mode_preference(anjay, ANJAY_FORCE_QUEUE_MODE)) {
        anjay_delete(anjay);
        return -1;
    }

``ANJAY_FORCE_QUEUE_MODE`` always enables Queue Mode, while
``ANJAY_FORCE_ONLINE_MODE`` always disables it. The preference applies to all
Servers. The other choices are:

* ``ANJAY_PREFER_QUEUE_MODE`` - enables Queue Mode for LwM2M 1.1 and later - for LwM2M 1.0,
  follows the Binding Resource.
* ``ANJAY_PREFER_ONLINE_MODE`` - the default preference enables Queue Mode
  only when the Binding contains ``Q``. For LwM2M 1.1 and later, Anjay supports
  this behavior as an extension for compatibility with LwM2M 1.0.

.. note::
    Changing the preference does not immediately modify an existing registration.
    Call ``anjay_schedule_registration_update()`` to apply the change without
    waiting for the next scheduled Update. Anjay sends a new Register when the
    Queue Mode setting changes for LwM2M 1.1 or later.

Controlling the listening period
--------------------------------

Default behavior
^^^^^^^^^^^^^^^^

For UDP, Anjay uses CoAP's :ref:`MAX_TRANSMIT_WAIT <coap-max-transmit-wait>`
parameter as the listening period. With default transmission parameters, it
is 93 seconds. Further communication restarts the timer, and ongoing outgoing
exchanges can postpone socket closure.

Shortening the period for this example
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

There is no separate Queue Mode timeout setting. Our example passes the
following structure through ``anjay_configuration_t::udp_tx_params``:

.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    const avs_coap_udp_tx_params_t udp_tx_params = {
        .ack_timeout = { 2, 0 },
        .ack_random_factor = 1.5,
        .max_retransmit = 1,
        .nstart = 1
    };

This reduces ``MAX_TRANSMIT_WAIT`` to 9 seconds:

.. code-block:: none

    ACK_TIMEOUT * (2^(MAX_RETRANSMIT + 1) - 1) * ACK_RANDOM_FACTOR
    = 2 * (2^2 - 1) * 1.5 = 9 seconds

.. note::

    These values make the example demonstrate sleeping sooner. They also limit
    CoAP retransmissions to one retry, and do not change the Server's own
    retransmission settings. See :ref:`coap-retransmission-parameters` before
    using custom values in a real application.

The example sets Lifetime to 60 seconds. With these transmission parameters,
Anjay normally schedules Update about 51 seconds after Register or the previous
Update. Without other traffic, the socket closes after about 9 seconds, leaving
roughly 42 seconds before Update. Lifetime controls registration renewal, not
the length of the listening period.

Sleeping between events
-----------------------

Our example uses one Server. Before sleeping, we check that its registration
is still active and that Anjay has closed the socket. A connection status
callback provides the first piece of information - the event loop checks the
socket list and the next scheduler deadline.

Tracking registration status
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. note::

    To track the Server connection status as shown below, enable
    ``ANJAY_WITH_CONN_STATUS_API`` in the Anjay configuration.

First, we define a callback that stores the current Server connection status:

.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    static void server_connection_status_cb(void *arg,
                                            anjay_t *anjay,
                                            anjay_ssid_t ssid,
                                            anjay_server_conn_status_t status) {
        (void) anjay;
        (void) ssid;

        assert(ssid == SERVER_SSID);
        anjay_server_conn_status_t *server_status =
                (anjay_server_conn_status_t *) arg;
        *server_status = status;
        avs_log(tutorial, INFO, "Server connection status changed: %d", status);
    }

Anjay calls this function when the connection status changes. The ``arg``
parameter points to the application's status variable. The assertion reflects
the example's single-Server configuration.

Registering the callback
^^^^^^^^^^^^^^^^^^^^^^^^

In ``main()``, we initialize the status before creating the Anjay instance:

.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    anjay_server_conn_status_t server_status = ANJAY_SERV_CONN_STATUS_INITIAL;

We then pass the callback and a pointer to this variable in the configuration:

.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    const anjay_configuration_t CONFIG = {
        .endpoint_name = argv[1],
        .in_buffer_size = 4000,
        .out_buffer_size = 4000,
        .server_connection_status_cb = server_connection_status_cb,
        .server_connection_status_cb_arg = &server_status,
        .udp_tx_params = &udp_tx_params
    };


Detecting Queue Mode
^^^^^^^^^^^^^^^^^^^^

Closing a socket for Queue Mode does not change the status from
``ANJAY_SERV_CONN_STATUS_REGISTERED``. We use this together with an empty socket
list to recognize Queue Mode activation.

.. note::

    An empty socket list alone does not mean that Queue Mode is active: it may
    also occur during startup or after a connection failure. The check below
    assumes Queue Mode is enabled and the application does not manually close
    the connection.

.. warning::

    This detection method requires automatic socket closure. Defining
    ``ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE`` disables it, so sockets remain open
    and the empty socket list condition is not met. The Client keeps listening
    while idle, but still advertises Queue Mode to the Server. The Server
    therefore queues requests while it considers the Client unavailable and
    delivers them when the Client contacts it again.

Running the event loop
^^^^^^^^^^^^^^^^^^^^^^

We use ``anjay_serve_any()`` to handle incoming packets and
``anjay_sched_run()`` to execute Anjay's scheduled tasks. We then check
whether the Client is still registered and has no active sockets:

.. snippet-source:: examples/tutorial/AT-QueueMode/src/main.c

    while (true) {
        if (anjay_serve_any(anjay,
                            avs_time_duration_from_scalar(1, AVS_TIME_S))) {
            break;
        }

        anjay_sched_run(anjay);

        bool has_socket = (anjay_get_sockets(anjay) != NULL);

        if (server_status == ANJAY_SERV_CONN_STATUS_REGISTERED && !has_socket) {
            avs_time_duration_t delay;
            if (!anjay_sched_time_to_next(anjay, &delay) && delay.seconds > 0) {
                avs_log(tutorial, INFO,
                        "Queue Mode: server registered, no active socket");

                int64_t time_to_sleep = 0;
                avs_time_duration_to_scalar(&time_to_sleep, AVS_TIME_S, delay);
                avs_log(tutorial, INFO, "Sleeping for %" PRId64 " seconds",
                        time_to_sleep);
                sleep(time_to_sleep);
            }
        }
    }

.. seealso::

    :doc:`AT-CustomEventLoop` explains ``anjay_serve_any()`` and the scheduler.

Choosing how long to sleep
^^^^^^^^^^^^^^^^^^^^^^^^^^

``anjay_sched_time_to_next()`` returns the delay until the next scheduled task,
which may be for example an Update or a notification trigger. It does not promise
that the task will send a message. A notification trigger may check a Resource and
find that no notification is needed.

The ``delay.seconds > 0`` condition avoids unnecessary logs and calling ``sleep()``
with time of zero seconds. Conversion to whole seconds rounds the positive
delay down - the next call to ``anjay_serve_any()`` handles the remaining fraction
of a second. A later scheduler task may leave the socket closed, in which case the
application can sleep again.

.. note::

    POSIX ``sleep()`` suspends this thread, it does not explicitly switch off
    the modem or put the whole device into a low-power state. Replace it with
    platform-specific power management when integrating the example with
    hardware. Wake earlier for application events and recalculate the deadline
    if new work is scheduled.

Other active connections
^^^^^^^^^^^^^^^^^^^^^^^^

With multiple Servers, a Bootstrap connection, or a separate download socket,
the list may remain nonempty even after one Server connection is suspended.
Use ``anjay_get_socket_entries()`` to inspect individual connections. Do not
sleep through incoming traffic on other active sockets.

Resuming after a long idle period
---------------------------------

NAT mappings and DTLS Connection ID
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

While the socket is closed, a NAT mapping may expire. After reopening it, the
Client may appear to the Server under a different source address or port.

DTLS Connection ID (CID) lets the Server associate packets with the existing
DTLS connection despite such changes. To enable it, set
``anjay_configuration_t::use_connection_id`` to ``true`` and enable CID support
in the TLS backend. The Server must support and negotiate CID as well. With the
necessary connection state retained, communication can resume without another handshake.

Session resumption and re-registration
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Without CID, DTLS session resumption may still allow an abbreviated handshake.
If resumption is unavailable, for example because the Server discarded the
session, a full handshake is needed. Establishing a new security session or
losing the Server-side registration may also require a new Register operation.

In NoSec mode there is no DTLS session or CID to preserve the association.
If a changed NAT mapping prevents the Server from recognizing the Client's
existing registration, the Client needs to register again. Keeping the local
port unchanged does not guarantee that the external NAT mapping survives.
