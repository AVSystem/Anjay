..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Configuring and Using the Logger
================================

Anjay provides a flexible logging system designed for embedded environments.
It is used internally by Anjay itself and is also available for end user applications.

Usage
-----

Include ``<avsystem/commons/avs_log.h>`` and use ``avs_log()``:

.. code-block:: c

    #include <avsystem/commons/avs_log.h>

    void report_temperature(double temperature) {
        avs_log(app, INFO, "Temperature: %.1f C", temperature);
    }

The first argument is a module name without quotation marks. The second is a log
level indicator without the ``AVS_LOG_`` prefix. The remaining arguments follow
the rules of ``printf()``.

By default, the logger writes to ``stderr`` with a prefix that contains
the level, module, path to the source file and line number:

.. code-block:: text

    INFO [app] [/home/user/project/main.c:42]: Temperature: 23.5 C

.. _logger-log-level:

Setting log level
-----------------

To see a message, its log call must be included in the build. Its level
must also be allowed while the application runs. A runtime level change
cannot bring back calls removed during compilation.

A module name tells you which part of the code sent a message.
For example, ``anjay_dm`` logs data model handler calls, ``coap_udp``
logs CoAP over UDP, and ``avs_net`` logs network operations.
Applications can use their own names, such as ``app``.

The message levels, from errors to the most detailed logs, are:

* ``AVS_LOG_ERROR``: an operation failed.
* ``AVS_LOG_WARNING``: something unexpected happened, but the code can continue.
* ``AVS_LOG_INFO``: normal operation, such as connection and registration events.
* ``AVS_LOG_DEBUG``: details that help you find the cause of a problem.
* ``AVS_LOG_TRACE``: individual code steps and details of protocol messages.

A threshold is the lowest message level that the logger allows.
Each level also allows messages from the levels above it in this list.
For example, ``AVS_LOG_WARNING`` allows warnings and errors.
``AVS_LOG_QUIET`` disables all messages. Use it only for filtering,
not as a level in ``avs_log()``.

Include log calls in the build
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Configure logging in each library's configuration header. Define a flag
to enable it, or leave it undefined to disable it.

.. list-table::
    :header-rows: 1
    :widths: 40 25 35

    * - Flag
      - Configuration header
      - Effect when defined
    * - ``AVS_COMMONS_WITH_AVS_LOG``
      - ``avs_commons_config.h``
      - Enables the shared logging system.
    * - ``ANJAY_WITH_LOGS``
      - ``anjay_config.h``
      - Includes Anjay's internal log calls.
    * - ``ANJAY_WITH_TRACE_LOGS``
      - ``anjay_config.h``
      - Also includes Anjay TRACE calls. Requires ``ANJAY_WITH_LOGS``.
    * - ``WITH_AVS_COAP_LOGS``
      - ``avs_coap_config.h``
      - Includes CoAP's internal log calls.
    * - ``WITH_AVS_COAP_TRACE_LOGS``
      - ``avs_coap_config.h``
      - Also includes CoAP TRACE calls. Requires ``WITH_AVS_COAP_LOGS``.
    * - ``AVS_COMMONS_WITH_INTERNAL_LOGS``
      - ``avs_commons_config.h``
      - Includes internal ``avs_commons`` log calls.
    * - ``AVS_COMMONS_WITH_INTERNAL_TRACE``
      - ``avs_commons_config.h``
      - Also includes ``avs_commons`` TRACE calls. Requires
        ``AVS_COMMONS_WITH_INTERNAL_LOGS``.

Internal logging in all three libraries requires
``AVS_COMMONS_WITH_AVS_LOG``. The TRACE flags include calls in the build,
but the runtime threshold still controls which messages reach the handler.

To set a build-time level for each module, use a separate header.
For example, this header keeps DEBUG messages for ``avs_net`` and INFO
messages for ``app``, with WARNING as the default:

.. code-block:: c
    :caption: log_levels.h

    #define AVS_LOG_LEVEL_DEFAULT WARNING
    #define AVS_LOG_LEVEL_FOR_MODULE_avs_net DEBUG
    #define AVS_LOG_LEVEL_FOR_MODULE_app INFO
    #define AVS_LOG_LEVEL_FOR_MODULE_coap_udp WARNING
    #define AVS_LOG_LEVEL_FOR_MODULE_anjay_dm QUIET

Select this header in ``avs_commons_config.h``:

.. code-block:: c

    #define AVS_COMMONS_WITH_EXTERNAL_LOG_LEVELS_HEADER "log_levels.h"

Add this header's directory to the include path for the application and
each library that uses it. Leave ``ANJAY_WITH_TRACE_LOGS``,
``WITH_AVS_COAP_TRACE_LOGS`` and ``AVS_COMMONS_WITH_INTERNAL_TRACE`` undefined
when using this header. They define ``AVS_LOG_WITH_TRACE`` internally,
which conflicts with the external levels header. Also leave ``AVS_LOG_WITHOUT_DEBUG``
undefined, which would also conflict with the external levels header.

Compile-time filtering removes calls below the selected level.
These calls produce no code and do not compute argument values.
Rebuild the libraries and application after changing the build configuration.
The next step allows these messages through the runtime filter.

Allow messages at runtime
^^^^^^^^^^^^^^^^^^^^^^^^^

Runtime filtering applies only to calls included in the build.
The default runtime threshold is ``AVS_LOG_INFO``. Use
``avs_log_set_default_level()`` to change it, or ``avs_log_set_level()``
to set a different level for one module.
For the build configuration above, apply matching runtime levels:

.. code-block:: c

    avs_log_set_default_level(AVS_LOG_WARNING);
    avs_log_set_level(avs_net, AVS_LOG_DEBUG);
    avs_log_set_level(app, AVS_LOG_INFO);

Set the levels before ``anjay_new()`` to include messages from startup.
Module names must match exactly: ``coap`` and ``coap_udp`` have separate thresholds.

To filter logs only during compilation, define
``AVS_COMMONS_WITHOUT_LOG_CHECK_IN_RUNTIME`` in ``avs_commons_config.h``.
This removes the functions that set runtime levels.
All remaining calls then reach the handler, including lazy calls.

.. _logger-custom-output:

Custom output
-------------

When an ``avs_log()`` call passes the log level filter, the logger builds
the message text. It then calls a function to write that text to an output.
This function is called a log handler.

The logger uses its built-in handler until you register your own.
If ``AVS_COMMONS_LOG_WITH_DEFAULT_HANDLER`` is defined in
``avs_commons_config.h``, this handler prints the text to ``stderr`` and adds
a newline. If the flag is undefined, the built-in handler does not write
anything. The logger still builds the message text.

To change the output, write your own function and register it with
``avs_log_set_handler()``. For example, this function writes to ``stdout``:

.. code-block:: c

    #include <stdio.h>

    #include <avsystem/commons/avs_log.h>

    static void log_handler(avs_log_level_t level,
                            const char *module,
                            const char *message) {
        (void) level;
        (void) module;
        fprintf(stdout, "%s\n", message);
    }

    static void configure_log_handler(void) {
        avs_log_set_handler(log_handler);
    }

To write through a UART or RTT, replace ``fprintf()`` with the appropriate
output function from your platform. You can also register an extended handler with
``avs_log_set_extended_handler()`` if your platform logger requires additional
context such as the source file and line number.

The handler runs in the thread that calls ``avs_log()``.
That call waits until the handler returns, so a slow write delays the caller.

Custom logger
-------------

To replace the built-in logger code, define
``AVS_COMMONS_WITH_EXTERNAL_LOGGER_HEADER`` as a quoted header name in
``avs_commons_config.h``. It selects a header that provides the logging
macros in place of those in ``avs_log_impl.h``. This also removes the
built-in logger code, so provide any logger functions your application uses.

Binary size
-----------

Log calls add code and fixed text to the binary. Setting a runtime
threshold, even ``AVS_LOG_QUIET``, does not remove them.
To reduce the binary size:

* Leave unneeded TRACE flags in `Include log calls in the build`_ undefined.
* Use the separate levels header to keep only the levels each module needs.

To keep log calls but remove parts of their fixed text, define
``AVS_COMMONS_WITH_MICRO_LOGS`` in ``avs_commons_config.h``.
Text wrapped in ``AVS_DISPOSABLE_LOG()`` is then replaced with a single space:

.. code-block:: c

    avs_log(app, DEBUG, AVS_DISPOSABLE_LOG("Result: ") "%d", result);

The number remains in the output. This option does not remove the log call.
The call still computes its argument values.

Inside Anjay and the libraries ``_()`` is used, it is a short form of
``AVS_DISPOSABLE_LOG()``. Many library messages already use it to mark text
that micro-logs can remove. In application code, use the public
``AVS_DISPOSABLE_LOG()`` macro as shown above.

The size reduction depends on the enabled modules, compiler and linker.
Compare release builds with the same compiler and linker options.
Use your toolchain's tools, such as the ``size`` utility, or linker map to
compare flash and RAM use. An ELF file can also contain debug information that
does not use flash on the device. Its file size alone does not show flash use.

Lazy logging
------------

Use ``avs_log_lazy()`` when a log argument needs extra work,
such as a function call that builds a string.
It tests the runtime log level before it computes argument values.
A normal ``avs_log()`` call computes those values first.

.. code-block:: c

    // format_diagnostics() is an application function that returns a string.

    // Ordinary log: prepares the string even if DEBUG messages are blocked.
    avs_log(app, DEBUG, "Diagnostics: %s", format_diagnostics());

    // Lazy log: prepares the string only if DEBUG messages are allowed.
    avs_log_lazy(app, DEBUG, "Diagnostics: %s", format_diagnostics());

Lazy logging can save time, but does not remove code or strings
from the binary. Compile-time filtering removes either kind of call.
If your application needs an operation to run, keep it outside log arguments.
A lazy call can skip it. The compiler can also remove the whole log call.

Log buffer and RAM use
----------------------

The logger builds each message in a buffer, a temporary area of RAM.
In ``avs_commons_config.h``, set ``AVS_COMMONS_LOG_MAX_LINE_LENGTH`` to
the buffer size in bytes, including the final null character.
You must set this value when logging is enabled. A typical value is 512.
Longer messages are cut short. A smaller buffer uses less RAM.

``AVS_COMMONS_LOG_USE_GLOBAL_BUFFER`` moves the buffer from each caller's stack
to shared RAM and requires ``avs_compat_threading`` support.
This reduces stack use, but other log writers must wait until the handler returns.

Anjay Logging Policy
--------------------

Logs at any level may contain sensitive information. The integrator is
responsible for designing and operating the logging system and protecting logs
throughout their lifecycle, including collection, transmission, storage, access,
retention and disposal.

Purpose and severity
^^^^^^^^^^^^^^^^^^^^

**Anjay logs events at the ERROR, WARNING, and INFO levels to support
cybersecurity and operational monitoring.** The following are examples of events
covered by this policy.

* Successful LwM2M registrations and registration updates.
* Authentication outcomes and authorization failures.
* Requests rejected because of invalid input.
* Configuration changes.
* Connection failures and reconnection attempts.

Development diagnostics and sensitive information
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

DEBUG and TRACE are intended for development and troubleshooting.

.. warning::

    Depending on the module, these logs may contain highly sensitive data,
    such as credentials and cryptographic keys,
    access tokens and session identifiers, personal data, or raw protocol payloads.

    **Those log levels should not be enabled in production environments.**

Practical recommendations
-------------------------

Binary size impact
^^^^^^^^^^^^^^^^^^

If the binary must be small, remove unneeded log calls during compilation.
See `Binary size`_ for the available options.

Adding timestamps
^^^^^^^^^^^^^^^^^

Default log messages do not include the time. Add a timestamp in your
handler, before you queue the message, so it records when the handler ran.
If the device has no current date and time, use the time since startup - for
example, from ``avs_time_monotonic_now()``.

Saving logs through a queue
^^^^^^^^^^^^^^^^^^^^^^^^^^^

If storage or output is slow, copy each message into a queue before the
handler returns. Let another thread or the main loop write the queued
messages to storage or send them. Set a limit on the queue size.
Count messages dropped when the queue is full, so you can detect gaps
in the saved logs.

Logging application events
^^^^^^^^^^^^^^^^^^^^^^^^^^

Log startup, the reason for a reset, and when the device enters or leaves
sleep mode. Also log clock changes, such as time synchronization.
These events help explain what happened around a library message.

Shortening source paths
^^^^^^^^^^^^^^^^^^^^^^^

The logger takes the source path from ``__FILE__``. Full paths can
therefore appear in both log messages and the binary.
With GCC or Clang, use ``-fmacro-prefix-map`` to remove the project directory
from these paths. In the top-level ``CMakeLists.txt``, add this before
the application and library targets:

.. code-block:: cmake

    add_compile_options("-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=")

A path such as ``/home/user/project/src/main.c`` then becomes ``src/main.c``.
Rebuild the application and libraries with this option.
Use ``-ffile-prefix-map`` to change paths in both macros and debug information.

To display only ``main.c``, an extended log handler can remove the directories
from its ``file`` argument. This changes the output, but keeps the full
compiled path in the binary.
