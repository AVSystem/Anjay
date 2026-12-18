/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#ifndef ANJAY_INCLUDE_ANJAY_CORE_H
#define ANJAY_INCLUDE_ANJAY_CORE_H

#include <stdint.h>

#include <avsystem/coap/udp.h>

#include <avsystem/commons/avs_list.h>
#include <avsystem/commons/avs_net.h>
#include <avsystem/commons/avs_prng.h>
#include <avsystem/commons/avs_sched.h>
#include <avsystem/commons/avs_stream.h>
#include <avsystem/commons/avs_time.h>

#include <anjay/anjay_config.h>

#ifdef ANJAY_WITH_LWM2M_GATEWAY
#    define ANJAY_GATEWAY_MAX_PREFIX_LEN sizeof("dev65535")
#endif // ANJAY_WITH_LWM2M_GATEWAY

#ifdef __cplusplus
extern "C" {
#endif

/** Short Server ID type. */
typedef uint16_t anjay_ssid_t;

/** A constant that may be used in @ref anjay_schedule_registration_update
 * call instead of Short Server ID to send Update messages to all connected
 * servers. */
#define ANJAY_SSID_ANY 0

/** An SSID value reserved by LwM2M to refer to the Bootstrap Server.
 * NOTE: The value of a "Short Server ID" Resource in the Security Object
 * Instance referring to the Bootstrap Server is irrelevant and cannot be used
 * to identify the Bootstrap Server. */
#define ANJAY_SSID_BOOTSTRAP UINT16_MAX

/** Anjay object containing all information required for LwM2M communication. */
typedef struct anjay_struct anjay_t;

/**
 * Default transmission params recommended by the CoAP specification (RFC 7252).
 */
// clang-format off
#define ANJAY_COAP_DEFAULT_UDP_TX_PARAMS \
    {                                    \
        /* .ack_timeout = */ { 2, 0 },   \
        /* .ack_random_factor = */ 1.5,  \
        /* .max_retransmit = */ 4,       \
        /* .nstart = */ 1                \
    }
// clang-format on

/**
 * Default handshake retransmission params recommended by the DTLS specification
 * (RFC 6347), i.e: 1s for the initial response, growing exponentially (with
 * each retransmission) up to maximum of 60s.
 */
// clang-format off
#define ANJAY_DTLS_DEFAULT_UDP_HS_TX_PARAMS \
    {                                       \
        /* .min = */ { 1, 0 },              \
        /* .max = */ { 60, 0 }              \
    }
// clang-format on

#ifdef ANJAY_WITH_LWM2M11
typedef enum {
    /**
     * Lightweight Machine to Machine Technical Specification, Approved Version
     * 1.0.2 - 2018-02-09 (OMA-TS-LightweightM2M-V1_0_2-20180209-A).
     */
    ANJAY_LWM2M_VERSION_1_0,
    /**
     * Lightweight Machine to Machine Technical Specification, Approved Version
     * 1.1.1 - 2019-06-17; Core (OMA-TS-LightweightM2M_Core-V1_1_1-20190617-A)
     * and Transport Bindings
     * (OMA-TS-LightweightM2M_Transport-V1_1_1-20190617-A).
     */
    ANJAY_LWM2M_VERSION_1_1
#    ifdef ANJAY_WITH_LWM2M12
    ,
    /**
     * Lightweight Machine to Machine Technical Specification, Approved Version
     * 1.2 - 2020-11-10; Core (OMA-TS-LightweightM2M_Core-V1_2-20201110-A) and
     * Transport Bindings (OMA-TS-LightweightM2M_Transport-V1_2-20201110-A).
     */
    ANJAY_LWM2M_VERSION_1_2
#    endif // ANJAY_WITH_LWM2M12
} anjay_lwm2m_version_t;

typedef struct {
    /**
     * The lowest version to attempt using when registering to LwM2M Servers.
     */
    anjay_lwm2m_version_t minimum_version;

    /**
     * The highest version to attempt using when registering to LwM2M Servers.
     * This is also the version number sent in reponse to Bootstrap Discover.
     */
    anjay_lwm2m_version_t maximum_version;
} anjay_lwm2m_version_config_t;
#endif // ANJAY_WITH_LWM2M11

// defined(ANJAY_WITH_EST_ENGINE_SUPPORT)

// NOTE: A lot of code depends on numerical values of these constants.
// Please be careful when refactoring.
typedef enum {
    ANJAY_ID_OID,
    ANJAY_ID_IID,
    ANJAY_ID_RID,
    ANJAY_ID_RIID,
    _ANJAY_URI_PATH_MAX_LENGTH
} anjay_id_type_t;

/**
 * A data type that represents a data model path.
 *
 * It may represent a root path, an Object path, an Object Instance path, a
 * Resource path, or a Resource Instance path.
 *
 * The path is terminated either by an @ref ANJAY_ID_INVALID value, or
 * end-of-array (in case of Resource Instance paths). In case of root, Object
 * and Object Instance paths, the array elements past the terminating invalid ID
 * value are undefined and shall not be used. They are NOT required to be set to
 * @ref ANJAY_ID_INVALID. Paths object that numerically differ only in values
 * past the terminating invalid ID shall be treated as equal (and this is how
 * _anjay_uri_path_equal is implemented).
 *
 * The <c>ids</c> array is designed to be safely and meaningfully indexed by
 * @ref anjay_id_type_t values.
 */
typedef struct {
    uint16_t ids[_ANJAY_URI_PATH_MAX_LENGTH];

#ifdef ANJAY_WITH_LWM2M_GATEWAY
    // NULL-terminated string
    char prefix[ANJAY_GATEWAY_MAX_PREFIX_LEN];
#endif // ANJAY_WITH_LWM2M_GATEWAY
} anjay_uri_path_t;

/**
 * A handler called if acknowledgement for confirmable notification is received
 * from the Server or some error has occurred.
 *
 * We consider a notification sent by a confirmable transport to be a
 * confirmable notification. This means that the callback will be triggered both
 * for notifications sent via a Confirmable CoAP message (which is sent over
 * UDP) and for notifications sent via CoAP over TCP.
 *
 * Please note that even if you have not set the
 * <c>anjay_configuration_t::confirmable_notifications</c> option, the
 * Confirmable Notification attribute is not configured on the specified path,
 * and you are not using TCP, this callback can still be triggered in two
 * situations:
 *
 * 1. Once every 24 hours, Anjay must send a confirmable notification (see RFC
 *    7641, Section 4.5).
 * 2. If an error occurs while preparing the notification-then the notification
 *    containing the error code (e.g., 4.04 Not Found) is sent as a confirmable
 *    message (if the server acknowledges that notification, the @p err is set
 *    to <c>AVS_OK</c>).
 *
 * @param anjay             Anjay object to operate on.
 * @param ssid              LwM2M Short Server ID.
 * @param observation_paths Array containing observation paths used during
 *                          notification process.
 * @param paths_count       Number of paths used during notification process.
 * @param err               Notification error status in category/code format.
 *                          It includes in particular:
 *                            - Reset
 *                              .category = AVS_COAP_ERR_CATEGORY
 *                              .code = AVS_COAP_ERR_UDP_RESET_RECEIVED
 *                            - Timeout/missing
 *                              .category = AVS_COAP_ERR_CATEGORY
 *                              .code = AVS_COAP_ERR_TIMEOUT
 *                            - Delivered
 *                              .code = 0 regardless of .category
 *                          For more information, please refer to @ref
 *                          deps/avs_coap/include_public/avsystem/coap/ctx.h.
 */
typedef void anjay_confirmable_notification_status_cb_t(
        anjay_t *anjay,
        anjay_ssid_t ssid,
        const anjay_uri_path_t *observation_paths,
        const size_t paths_count,
        avs_error_t err);

#ifdef ANJAY_WITH_CONN_STATUS_API
/**
 * This enum represents the possible states of a server connection.
 */
typedef enum anjay_server_conn_status {
    /**
     * Invalid state. It is only returned if a given server connection object
     * does not exist, or there was an error in determining its state.
     */
    ANJAY_SERV_CONN_STATUS_INVALID,
    /**
     * Generic state for any errors for which more specific states are not
     * defined. For a regular LwM2M Server, this means that the primary
     * connection is invalid or de-register/update operation has failed. For a
     * LwM2M Bootstrap Server, it means that the bootstrap process failed.
     */
    ANJAY_SERV_CONN_STATUS_ERROR,
    /**
     * This status means that the server connection object has been just created
     * as a result of the Security and Server object instances having been
     * previously added to the data model. A connection attempt is scheduled to
     * be made during subsequent calls to @ref anjay_sched_run.
     */
    ANJAY_SERV_CONN_STATUS_INITIAL,
    /**
     * This status is reported just before attempting the connection procedure,
     * which may include binding the socket to a local port, performing DNS
     * resolution, connecting the socket, and performing a (D)TLS handshake.
     */
    ANJAY_SERV_CONN_STATUS_CONNECTING,
    /**
     * This status means that the bootstrap process is in progress. It only
     * applies to LwM2M Bootstrap Servers.
     */
    ANJAY_SERV_CONN_STATUS_BOOTSTRAPPING,
    /**
     * This status means that the bootstrap process has completed successfully.
     * It only applies to LwM2M Bootstrap Servers.
     */
    ANJAY_SERV_CONN_STATUS_BOOTSTRAPPED,
    /**
     * This status means that the register operation is in progress. It only
     * applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_REGISTERING,
    /**
     * This status means that the Anjay is registered to the LwM2M Server. It
     * only applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_REGISTERED,
    /**
     * This status means that the last register operation has failed due to no
     * response, a non-success CoAP response was received, or network problems.
     * It only applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_REG_FAILURE,
    /**
     * This status means that the de-register operation is in progress. It
     * only applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_DEREGISTERING,
    /**
     * This status means that the the library has de-registered with the LwM2M
     * Server, either explicitly by successfully performing the De-register
     * operation, or implicitly by discarding the registration state (which
     * happens when the server is disabled while offline). It only applies to
     * regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_DEREGISTERED,
    /**
     * This status means that the /1/x/4 resource has been executed and Anjay
     * will try to suspend the LwM2M Server. It only applies to regular LwM2M
     * Servers.
     */
    ANJAY_SERV_CONN_STATUS_SUSPENDING,
    /**
     * This status means that the suspend process has completed successfully. It
     * only applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_SUSPENDED,
    /**
     * This status means that the last update operation has failed due to either
     * no response or a non-success CoAP response was received. It only
     * applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_REREGISTERING,
    /**
     * This status means that the update operation is in progress. It only
     * applies to regular LwM2M Servers.
     */
    ANJAY_SERV_CONN_STATUS_UPDATING
} anjay_server_conn_status_t;

/**
 * Callback called each time there is a transition of a server connection status
 * (as listed in @ref anjay_server_conn_status_t ).
 *
 * @param arg    Opaque argument as set through the @c
 *               server_connection_status_cb_arg field in @ref
 *               anjay_configuration_t
 *
 * @param anjay  Anjay object that calls this callback
 *
 * @param ssid   Short Server ID of the server for which the status is reported
 *
 * @param status New status of the server connection
 */
typedef void
anjay_server_connection_status_cb_t(void *arg,
                                    anjay_t *anjay,
                                    anjay_ssid_t ssid,
                                    anjay_server_conn_status_t status);

/**
 * This function returns the server connection status. Possible statuses are
 * given in the @ref anjay_server_conn_status_t. Statuses for a LwM2M Bootstrap
 * Server are different from the statuses for a regular LwM2M Server.
 *
 * @param anjay Anjay object to operate on.
 * @param ssid Short Server ID of the server which status will be returned. @ref
 * ANJAY_SSID_ANY is not a valid argument.
 *
 * @returns Server status on success, in case of error
 * ANJAY_SERV_CONN_STATUS_UNKNOWN.
 */
anjay_server_conn_status_t
anjay_get_server_connection_status(anjay_t *anjay, anjay_ssid_t ssid);
#endif // ANJAY_WITH_CONN_STATUS_API

#ifdef ANJAY_WITH_SSL_ERROR_API
/**
 * @experimental This is experimental SSL error callback API. This API
 *               can change in future versions without any notice.
 *
 * Callback called each time a (D)TLS error is reported.
 *
 * @param arg    Opaque argument as set through the
 *               @ref anjay_configuration_t::ssl_error_cb_arg
 *
 * @param anjay  Anjay object that calls this callback
 *
 * @param ssid   Short Server ID of the server for which the error is reported
 *
 * @param error  SSL error encoded as `avs_error_t`. It includes in particular:
 *                 - SSL alert received from the peer:
 *                   - `.category` is `AVS_NET_SSL_ALERT_CATEGORY`
 *                   - `.code` is SSL alert code as defined in TLS specification
 *                 - SSL error from the crypto library
 *                   - `.category` is `AVS_SSL_LIB_ERR_CATEGORY`
 *                   - `.code` is SSL error code as defined in the library
 *                      documentation mapped to `uint16_t`. Example MbedTLS
 *                      mapping: `map_mbedtls_error_to_uint16()` in
 *                      `deps/avs_commons/src/net/mbedtls/avs_mbedtls_socket.c`
 */
typedef void anjay_ssl_error_cb_t(void *arg,
                                  anjay_t *anjay,
                                  anjay_ssid_t ssid,
                                  avs_error_t error);

#endif // ANJAY_WITH_SSL_ERROR_API

/**
 * Default size of the message cache for incoming UDP CoAP messages.
 * This limit is combined for all servers, and is used if the @ref
 * anjay_configuration_t::msg_cache_size is set to NULL.
 */
#define ANJAY_DEFAULT_MESSAGE_CACHE_SIZE 4000

/**
 * @experimental This is experimental SSL error callback API. This API
 *               can change in future versions without any notice.
 *
 * Callback called each time the Bootstrap Request, Register or Update message
 * gets a response different than expected.
 *
 * @param arg    Opaque argument as set through the
 *               @ref anjay_configuration_t::communication_error_cb_arg
 *
 * @param anjay  Anjay object that calls this callback
 *
 * @param ssid   Short Server ID of the server which responded with error code
 *
 * @param code   Error code received. See <c>AVS_COAP_CODE()</c> and
 *               <c>AVS_COAP_CODE_*</c> definitions in
 *               `deps/avs_coap/include_public/avsystem/coap/code.h` file.
 */
typedef void anjay_server_communication_error_cb_t(void *arg,
                                                   anjay_t *anjay,
                                                   anjay_ssid_t ssid,
                                                   uint8_t code);

#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
/**
 * Access modes supported by the persistence open callback.
 */
typedef enum {
    /**
     * Opens an existing persistence file for reading.
     *
     * The returned stream only needs to support read operations.
     *
     * If the file does not exist, the callback shall return
     * avs_errno(AVS_ENOENT).
     */
    ANJAY_PERSISTENCE_OPEN_READ,

    /**
     * Opens a persistence file for writing, truncating its existing contents.
     *
     * The returned stream only needs to support write operations.
     *
     * If the file already exists, its contents shall be discarded.
     * Otherwise, a new file shall be created.
     *
     * If no data is written, successfully closing the stream shall
     * leave the file empty.
     */
    ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE
} anjay_persistence_open_mode_t;

/**
 * Identifies one of the two persistence storage locations used by Anjay.
 *
 * Anjay alternates between two locations when persisting its state.
 * The initial state is written to location A. Each subsequent update is
 * written to the currently inactive location, which becomes the active
 * persistence location once the new state has been successfully committed
 * to persistent storage.
 *
 * This ensures that the previously persisted state is not overwritten
 * while a new state is being written. If the write fails, the previously
 * active location remains unchanged.
 *
 * The application is responsible for mapping each location identifier
 * to a separate storage area. The underlying storage mechanism and
 * physical locations are determined by the application.
 */
typedef enum {
    /** First persistence location, used for the initial write. */
    ANJAY_PERSISTENCE_LOCATION_A,

    /** Second persistence location, used alternately with location A. */
    ANJAY_PERSISTENCE_LOCATION_B
} anjay_persistence_location_t;

/**
 * Opens a persistence file for reading or writing.
 *
 * Anjay uses two alternating persistence files to preserve the previously
 * stored state while writing a new one. See @ref anjay_persistence_location_t
 * for details.
 *
 * The application is responsible for providing access to the underlying
 * storage and mapping each file identifier to a separate storage location.
 *
 * @param arg               Application-provided argument, configured through
 *                          @c persistence_cb_arg in @ref anjay_configuration_t.
 * @param location          Identifier of the persistence storage location to
 *                          open.
 * @param mode              Requested access mode.
 * @param out_stream        Pointer to a stream pointer to initialize.
 *                          On success, the callback shall set it to a valid
 *                          stream. On failure, it shall be set to NULL.
 *
 * @returns AVS_OK on success, or an error code on failure.
 *
 * In @ref ANJAY_PERSISTENCE_OPEN_READ mode:
 * - the returned stream only needs to support reading,
 * - if the file does not exist, avs_errno(AVS_ENOENT) shall be returned.
 *
 * In @ref ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE mode:
 * - the returned stream only needs to support writing,
 * - an existing file shall be truncated,
 * - a missing file shall be created.
 *
 * Anjay will pass each successfully opened stream to the persistence close
 * callback when it is no longer needed. The application shall not close
 * or destroy the stream before that callback is invoked.
 */
typedef avs_error_t
anjay_persistence_open_cb_t(void *arg,
                            anjay_persistence_location_t location,
                            anjay_persistence_open_mode_t mode,
                            avs_stream_t **out_stream);

/**
 * Closes a previously opened persistence stream.
 *
 * This callback is responsible for closing the underlying storage,
 * destroying the stream, and releasing all associated resources.
 * These resources shall be released even if closing the stream fails.
 *
 * For streams opened in @ref ANJAY_PERSISTENCE_OPEN_WRITE_TRUNCATE mode,
 * returning AVS_OK indicates that all data written to the stream has
 * been successfully committed to persistent storage. Any failure to
 * commit the data shall be reported as an error.
 *
 * @param arg     Application-provided argument, configured through
 *                @c persistence_cb_arg in @ref anjay_configuration_t.
 * @param stream  Stream to close and destroy. Anjay will not access
 *                the stream after invoking this callback.
 *
 * @returns AVS_OK on success, or an error code on failure.
 */
typedef avs_error_t anjay_persistence_close_cb_t(void *arg,
                                                 avs_stream_t *stream);

/**
 * Reports a fatal failure to store new Anjay state. Anjay calls this
 * function once per failed store attempt, including failures to schedule or
 * reschedule the store job, open the stream, write the state, or commit it.
 * If the stream was opened successfully, Anjay calls this function after the
 * persistence close callback returns.
 *
 * After this failure, Anjay's state may be uncertain. Continuing to operate
 * in this state may corrupt data or cause data loss after a restart.
 *
 * The application determines how to recover but it is recommended to shutdown
 * Anjay and restart the device. The callback runs synchronously within the
 * Anjay operation.
 *
 * NOTE: With <c>ANJAY_WITH_EVENT_LOOP</c> enabled, it is safe to call
 * @ref anjay_event_loop_interrupt from this callback.
 *
 * WARNING: Defer other calls to Anjay APIs until the enclosing Anjay operation
 * returns.
 *
 * @param arg Application-provided context, configured through
 *            @ref anjay_configuration_t::persistence_failure_cb_arg.
 */
typedef void anjay_persistence_failure_cb_t(void *arg);

/**
 * Restores Anjay state from the current persistence format.
 *
 * This function uses the persistence open and close callbacks configured
 * in @ref anjay_configuration_t to read and restore previously stored
 * Anjay state.
 *
 * The persisted state may have been stored by a different build of the
 * library with a different set of enabled features (e.g. before a firmware
 * update). Data of components that are not available in the current build
 * is skipped, and components that have no data in the persisted state are
 * left unchanged. Integrity of the whole persisted state is verified
 * regardless.
 *
 * If restoration fails, the application may attempt to restore the state
 * from the legacy persistence format using
 * @ref anjay_persistence_restore_legacy_state.
 *
 * Call this function during initialization, after you install the modules
 * that this function restores. You can install other objects, after restore
 * and before the scheduler start.
 *
 * After commit, this function schedules cleanup of attributes for objects,
 * instances, and resources that do not exist. If scheduling fails, this
 * function returns an error but keeps the restored attributes.
 *
 * @param anjay Anjay instance whose state shall be restored.
 *
 * @returns AVS_OK on successful restoration, or an error code on failure.
 */
avs_error_t anjay_persistence_restore_state(anjay_t *anjay);

#    ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
/**
 * Callback for restoring Anjay state from the legacy persistence format.
 *
 * The application is responsible for locating the legacy persistence data
 * and restoring the relevant objects in the order in which they were
 * originally persisted.
 *
 * This callback is invoked by
 * @ref anjay_persistence_restore_legacy_state.
 *
 * @param anjay Anjay instance into which the legacy state shall be restored.
 * @param arg   Application-provided argument passed to
 *              @ref anjay_persistence_restore_legacy_state.
 *
 * @returns AVS_OK on successful restoration,
 *          avs_errno(AVS_ENOENT) if no legacy persistence data exists,
 *          or another error code on failure.
 */
typedef avs_error_t anjay_restore_legacy_state_cb_t(anjay_t *anjay, void *arg);

/**
 * Restores Anjay state from the legacy persistence format and stores it
 * using the current persistence format.
 *
 * This function is intended to support migration from older Anjay versions
 * that used application-managed persistence.
 *
 * It invokes the application-provided callback to restore the legacy state.
 * If restoration succeeds, Anjay attempts to store the restored state using
 * the current persistence format.
 *
 * The application should call this function only if migration is necessary.
 *
 * Call this function during initialization, after you install the modules
 * that this function restores. You can install other objects, after restore
 * and before the scheduler start.
 *
 * @param anjay      Anjay instance whose state shall be restored.
 * @param restore_cb Callback responsible for restoring the legacy state.
 *                   Must not be NULL.
 * @param arg        Application-provided argument passed to @p restore_cb. May
 * be NULL.
 *
 * @returns AVS_OK if legacy restoration and subsequent persistence succeed,
 *          or the error code returned by the restoration callback or
 *          persistence operation on failure.
 */
avs_error_t anjay_persistence_restore_legacy_state(
        anjay_t *anjay, anjay_restore_legacy_state_cb_t restore_cb, void *arg);
#    endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
#endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE

typedef struct anjay_configuration {
    /**
     * Endpoint name as presented to the LwM2M server. Must be non-NULL, or
     * otherwise @ref anjay_new() will fail.
     *
     * NOTE: Endpoint name is copied during @ref anjay_new() and cannot be
     * modified later on.
     */
    const char *endpoint_name;

    /**
     * UDP port number that all listening sockets will be bound to. It may be
     * left at 0 - in that case, connection with each server will use a freshly
     * generated ephemeral port number.
     */
    uint16_t udp_listen_port;

    /**
     * DTLS version to use for communication.
     */
    avs_net_ssl_version_t dtls_version;

    /**
     * Maximum size of a single incoming CoAP message. Decreasing this value
     * reduces memory usage, but packets bigger than this value will
     * be dropped.
     */
    size_t in_buffer_size;

    /**
     * Maximum size of a single outgoing CoAP message. If the message exceeds
     * this size, the library performs the block-wise CoAP transfer
     * ( https://tools.ietf.org/html/rfc7959 ).
     * NOTE: in case of block-wise transfers, this value limits the payload size
     * for a single block, not the size of a whole packet.
     */
    size_t out_buffer_size;

    /**
     * Pointer to the number of bytes reserved for caching CoAP responses.
     * It must be either NULL or point to a valid size_t variable. If NULL,
     * the library sets the default value of 4000 bytes.
     *
     * If NULL or pointed value is not 0, the library looks up recently
     * generated responses and reuses them to handle retransmitted packets (ones
     * with identical CoAP message ID).
     *
     * NOTE: while a single cache is used for all LwM2M servers, cached
     * responses are tied to a particular server and not reused for other ones.
     */
    size_t *msg_cache_size;

    /**
     * Socket configuration to use when creating TCP/UDP sockets.
     *
     * Note that:
     * - <c>reuse_addr</c> will be forced to true.
     * - Value pointed to by the <c>preferred_endpoint</c> will be ignored.
     */
    avs_net_socket_configuration_t socket_config;

    /**
     * Configuration of the CoAP transmission params for UDP connection, as per
     * RFC 7252.
     *
     * If NULL, the default configuration @ref ANJAY_COAP_DEFAULT_UDP_TX_PARAMS
     * will be selected.
     *
     * NOTE: Parameters are copied during @ref anjay_new() and cannot be
     * modified later on.
     */
    const avs_coap_udp_tx_params_t *udp_tx_params;

    /**
     * Configuration of the DTLS handshake retransmission timeouts for UDP
     * connection.
     *
     * If NULL, the default configuration
     * @ref ANJAY_DTLS_DEFAULT_UDP_HS_TX_PARAMS will be selected.
     *
     * NOTE: Parameters are copied during @ref anjay_new() and cannot be
     * modified later on.
     *
     * IMPORTANT: In case of a need to adjust DTLS retransmission params to
     * match the CoAP retransmission params, the @ref udp_dtls_hs_tx_params
     * shall be initialized as `dtls_hs_params` is in the following code
     * snippet:
     * @code
     *  const avs_coap_udp_tx_params_t coap_tx_params = {
     *      // ... some initialization
     *  };
     *
     *  // Without ACK_RANDOM_FACTOR = 1.0, it is impossible to create a DTLS HS
     *  // configuration that matches CoAP retransmission configuration
     *  // perfectly.
     *  assert(coap_tx_params.ack_random_factor == 1.0);
     *
     *  const avs_net_dtls_handshake_timeouts_t dtls_hs_tx_params = {
     *      .min = avs_time_duration_fmul(coap_tx_params.ack_timeout,
     *                                    coap_tx_params.ack_random_factor),
     *      .max = avs_time_duration_fmul(
     *              coap_tx_params.ack_timeout,
     *              (1 << coap_tx_params.max_retransmit)
     *                  * coap_tx_params.ack_random_factor)
     *  };
     * @endcode
     */
    const avs_net_dtls_handshake_timeouts_t *udp_dtls_hs_tx_params;

    /**
     * Controls whether Notify operations are conveyed using Confirmable CoAP
     * messages by default.
     */
    bool confirmable_notifications;

    /**
     * If set to true, connection to the Bootstrap Server will be closed
     * immediately after making a successful connection to any regular LwM2M
     * Server and only opened again if (re)connection to a regular server is
     * rejected.
     *
     * If set to false, legacy Server-Initiated Bootstrap is possible, i.e. the
     * Bootstrap Server can reach the client at any time to re-initiate the
     * bootstrap sequence.
     *
     * NOTE: This parameter controls a legacy Server-Initiated Bootstrap
     * mechanism based on an interpretation of LwM2M 1.0 TS that is not
     * universally accepted. Server-Initiated Bootstrap as specified in LwM2M
     * 1.1 TS is always supported, regardless of this setting.
     */
    bool disable_legacy_server_initiated_bootstrap;

    /**
     * If "Notification Storing When Disabled or Offline" resource is set to
     * true and either the client is in offline mode, or uses Queue Mode,
     * Notify messages are enqueued and sent whenever the client is online
     * again. This value allows one to limit the size of said notification
     * queue. The limit applies to notifications queued for all servers.
     *
     * If set to 0, size of the stored notification queue is only limited by
     * the amount of available RAM.
     *
     * If set to a positive value, that much *most recent* notifications are
     * stored. Attempting to add a notification to the queue while it is
     * already full drops the oldest one to make room for new one.
     */
    size_t stored_notification_limit;

    /**
     * Sets the preference of the library for Content-Format used when
     * responding to a request without Accept option.
     *
     * If set to true, the formats used would be:
     *  - for LwM2M 1.0: TLV,
     *  - for LwM2M 1.1: SenML CBOR, or if not compiled in, SenML JSON, or if
     *    not compiled in TLV.
     */
    bool prefer_hierarchical_formats;

    /**
     * Enables support for DTLS connection_id extension for all DTLS
     * connections.
     */
    bool use_connection_id;

    /**
     * Send the Update message immediately when Object Instances are created or
     * deleted.
     *
     * NOTE: In case of Create and Delete operations, the Update message will be
     * immediately sent to <strong>all</strong> the servers, including the one
     * that initiated the operation.
     *
     * By default, such data model changes are reported in the next scheduled
     * update message (or the message can be requested using
     * @ref anjay_schedule_registration_update), but the Update is not triggered
     * automatically.
     */
    bool update_immediately_on_dm_change;

    /**
     * Send the Notify messages as a result of a server action (e.g. Write) even
     * to the initiating server.
     *
     * By default, notifications resulting from server actions are only sent to
     * the servers other than the one which initiated the action.
     */
    bool enable_self_notify;

    /**
     * Treat failures of the "connect" socket operation (e.g. (D)TLS handshake
     * failures) as a failed LwM2M Register operation. This enables automatic
     * retrying of them as described in the "Bootstrap and LwM2M Server
     * Registration Mechanisms" of LwM2M Core TS 1.1.
     *
     * When disabled, such failures are treated as fatal errors and cause the
     * entire registration sequence for that server to be aborted (which will
     * trigger a fallback to Bootstrap if applicable).
     */
    bool connection_error_is_registration_failure;

    /**
     * (D)TLS ciphersuites to use if the "DTLS/TLS Ciphersuite" Resource
     * (/0/x/16) is not available or empty.
     *
     * Passing a value with <c>num_ids == 0</c> (default) and lack of the
     * /0/x/16 Resource will cause Anjay to use its built-in default ciphersuite
     * list. This list contains only ciphersuites considered suitable for
     * general use by Anjay. It may be narrower than the set of ciphersuites
     * supported by the TLS backend library.
     *
     * Contents of the <c>ids</c> array are copied, so it is safe to free the
     * passed array after the call to @ref anjay_new.
     */
    avs_net_socket_tls_ciphersuites_t default_tls_ciphersuites;

    /**
     * Custom PRNG context to use. If @c NULL , a default one is used, with
     * entropy source specific to selected cryptograpic backend. If default
     * entropy source isn't available, creation of Anjay object will fail.
     *
     * Used for establishing TLS and DTLS connections, generation of tokens and
     * by OSCORE module, if it's available.
     *
     * If not @c NULL , then MUST outlive created Anjay object.
     */
    avs_crypto_prng_ctx_t *prng_ctx;

    /**
     * Callback that will be executed when initializing TLS and DTLS
     * connections, that can be used for additional configuration of the TLS
     * backend.
     */
    avs_ssl_additional_configuration_clb_t *additional_tls_config_clb;

#if defined(WITH_AVS_COAP_TCP) \
        && (defined(ANJAY_WITH_LWM2M11) || defined(ANJAY_WITH_COAP_DOWNLOAD))
    /**
     * Maximum expected TCP options size. CoAP messages with options longer
     * than this value will be rejected.
     *
     * If set to 0, a hard-coded default value (128) will be used.
     */
    size_t coap_tcp_max_options_size;

    /**
     * Time to wait for incoming response after sending a request. After this
     * time request is considered unsuccessful.
     *
     * If zero-initialized or set to @c AVS_TIME_DURATION_ZERO, a default
     * value of 30s is used.
     */
    avs_time_duration_t coap_tcp_request_timeout;
#endif // defined(WITH_AVS_COAP_TCP) && (defined(ANJAY_WITH_LWM2M11) ||
       // defined(ANJAY_WITH_COAP_DOWNLOAD))

#ifdef ANJAY_WITH_LWM2M11
    /**
     * Configuration of LwM2M protocol versions to use when attempting to
     * register to LwM2M servers.
     *
     * If NULL, the default configuration, that allows all supported versions to
     * be used, will be selected.
     *
     * Notes:
     * - Configuration is copied during @ref anjay_new() and cannot be
     *   modified later on.
     * - Restricting the set of supported versions may speed up the Register
     *   operation, as less versions will be attempted for registration.
     * - If <c>minimum_version</c> is set to a higher value than
     *   <c>maximum_version</c>, @ref anjay_new will fail.
     * - If <c>minimum_version</c> is set to a version higher than LwM2M 1.0,
     *   <c>disable_legacy_server_initiated_bootstrap</c> will be effectively
     *   implied even if that field is set to <c>false</c>.
     */
    const anjay_lwm2m_version_config_t *lwm2m_version_config;

    /**
     * Enable usage of system-wide trust store (e.g. <c>/etc/ssl/certs</c> on
     * most Unix-like systems) for PKIX certificate verification in addition to
     * those specified via <c>trust_store_certs</c> and <c>trust_store_crls</c>.
     *
     * NOTE: System-wide trust store is currently supported only by the OpenSSL
     * backend. This field will not have the intended effect with the Mbed TLS
     * backend.
     *
     * NOTE: PKIX certificate verification is only used in certain "Certificate
     * Usage" modes configured in the Security object of the data model. It is
     * also not automatically propagated to downloads, although is passed
     * through by @ref anjay_security_config_from_dm.
     *
     * NOTE: System-wide trust store will be disabled for connections using the
     * trust store updated through the <c>/est/crts</c> request, regardless of
     * the value of this flag.
     */
    bool use_system_trust_store;

    /**
     * Store of trust anchor certificates to use for PKIX certificate
     * verification. This field is optional and can be left zero-initialized. If
     * used, it shall be initialized using one of the
     * <c>avs_crypto_trusted_cert_info_from_*</c> helper functions.
     *
     * Any data passed is copied immediately, so it is safe to free any
     * associated buffers after calling @ref anjay_new.
     *
     * NOTE: PKIX certificate verification is only used in certain "Certificate
     * Usage" modes configured in the Security object of the data model. It is
     * also not automatically propagated to downloads, although is passed
     * through by @ref anjay_security_config_from_dm.
     */
    avs_crypto_certificate_chain_info_t trust_store_certs;

    /**
     * Store of certificate revocation lists to use for PKIX certificate
     * verification. This field is optional and can be left zero-initialized. If
     * used, it shall be initialized using one of the
     * <c>avs_crypto_cert_revocation_list_info_from_*</c> helper functions.
     *
     * Any data passed is copied immediately, so it is safe to free any
     * associated buffers after calling @ref anjay_new.
     *
     * NOTE: PKIX certificate verification is only used in certain "Certificate
     * Usage" modes configured in the Security object of the data model. It is
     * also not automatically propagated to downloads, although is passed
     * through by @ref anjay_security_config_from_dm.
     */
    avs_crypto_cert_revocation_list_info_t trust_store_crls;

    /**
     * Enable rebuilding of client certificate chain based on certificates in
     * the trust store.
     *
     * If this field is set to <c>true</c>, when performing a (D)TLS handshake,
     * if the client certificate configured in the data model (or the last
     * certificate in a chain) is not self-signed, Anjay will attempt to find
     * its ancestors in the appropriate trust store (which may be
     * <c>trust_store_certs</c> or the one provisioned by <c>/est/crts</c>
     * operation) and append them to the chain presented during handshake.
     */
    bool rebuild_client_cert_chain;
#endif // ANJAY_WITH_LWM2M11

    // defined(ANJAY_WITH_EST_ENGINE_SUPPORT)

    /**
     * A handler called if acknowledgement for confirmable notification is
     * received from the Server or some error has occurred.
     */
    anjay_confirmable_notification_status_cb_t
            *confirmable_notification_status_cb;

#ifdef ANJAY_WITH_CONN_STATUS_API
    /**
     * Function called each time there is a transition of a server connection
     * status (as listed in @ref anjay_server_conn_status_t ).
     */
    anjay_server_connection_status_cb_t *server_connection_status_cb;

    /**
     * Opaque argument that will be passed to the function configured in the
     * <c>server_connection_status_cb</c> field.
     *
     * If <c>server_connection_status_cb</c> is NULL, this field is ignored.
     */
    void *server_connection_status_cb_arg;
#endif // ANJAY_WITH_CONN_STATUS_API
#ifdef ANJAY_WITH_SSL_ERROR_API
    /**
     * @experimental This is experimental SSL error callback API. This
     *               API can change in future versions without any notice.
     *
     * Function called each time a (D)TLS error is reported.
     */
    anjay_ssl_error_cb_t *ssl_error_cb;

    /**
     * @experimental This is experimental SSL error callback API. This
     *               API can change in future versions without any notice.
     *
     * Opaque argument that will be passed to the function configured in the
     * <c>ssl_error_cb</c> field.
     *
     * If <c>ssl_error_cb</c> is NULL, this field is ignored.
     */
    void *ssl_error_cb_arg;
#endif // ANJAY_WITH_SSL_ERROR_API
    /**
     * @experimental This is experimental server communication error callback
     *               API. This API can change in future versions without any
     *               notice.
     *
     * Function called each time a response different than expected is received
     * in response to a Bootstrap Request, Register or Update message.
     */
    anjay_server_communication_error_cb_t *server_communication_error_cb;

    /**
     * @experimental This is experimental server communication error callback
     *               API. This API can change in future versions without any
     *               notice.
     *
     * Opaque argument that will be passed to the function configured in the
     * <c>server_communication_error_cb</c> field.
     *
     * If <c>server_communication_error_cb</c> is NULL, this field is ignored.
     */
    void *server_communication_error_cb_arg;

#ifdef ANJAY_WITH_COAP_DOWNLOAD
    /**
     * If set, defines the number of additional CoAP download attempts that will
     * be made in case of failure. Can be useful for large files (Firmware
     * Update) and poor network quality. If the resumption of the transfer
     * was successful then the retry counter is reset.
     *
     * Retries are performed only in case of network problems - @ref
     * AVS_ERRNO_CATEGORY or exchange timeout, in case of internal problems or
     * error server responses the download is stopped.
     *
     * Each try will establish new connections and start a new exchange but
     * preserve the download status. This logic does not comply with CoAP, but
     * it can prevent multiple downloads of the same file.
     *
     * NOTE: Keep in mind that the behavior of this feature changes when the
     * same socket is used for both file downloads and other CoAP operations
     * (which may happen if the
     * @ref anjay_download_config_t::prefer_same_socket_downloads flag is set).
     * A specific difference is how network errors (e.g., ICMP) are handled: if
     * a separate socket is used for downloads, Anjay will retry downloading;
     * however, if the same socket is used for other CoAP operations, Anjay will
     * abort the download. In the event of a timeout, Anjay will retry
     * downloading in both cases.
     */
    size_t coap_downloader_retry_count;

    /**
     * If set, defines the delay between CoAP download attempts in case of
     * failure. If not set, next attempt will be made immediately. Related to
     * @ref coap_downloader_retry_count.
     */
    avs_time_duration_t coap_downloader_retry_delay;
#endif // ANJAY_WITH_COAP_DOWNLOAD
#ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    /**
     * Callback used by Anjay to open persistence storage for reading or
     * writing.
     *
     * Must be set together with @ref persistence_close_cb and
     * @ref persistence_failure_cb.
     * Leave all callbacks NULL to disable automatic persistence.
     */
    anjay_persistence_open_cb_t *persistence_open_cb;

    /**
     * Callback used by Anjay to close persistence streams and ensure that
     * written data is committed to persistent storage.
     *
     * Must be set together with @ref persistence_open_cb and
     * @ref persistence_failure_cb.
     * Leave all callbacks NULL to disable automatic persistence.
     */
    anjay_persistence_close_cb_t *persistence_close_cb;

    /**
     * Opaque argument that will be passed to the @ref persistence_open_cb and
     * @ref persistence_close_cb callback functions.
     *
     * If <c>persistence_cb_arg</c> is NULL, this field is ignored.
     */
    void *persistence_cb_arg;

    /**
     * Callback for failures to store Anjay state.
     *
     * Must be set together with @ref persistence_open_cb and
     * @ref persistence_close_cb.
     * Leave all callbacks NULL to disable automatic persistence.
     */
    anjay_persistence_failure_cb_t *persistence_failure_cb;

    /**
     * Opaque context passed to @ref persistence_failure_cb when configured.
     */
    void *persistence_failure_cb_arg;
#endif // AVS_COMMONS_WITH_AVS_PERSISTENCE
} anjay_configuration_t;

/**
 * @returns pointer to the string representing current version of the library.
 */
const char *anjay_get_version(void);

/**
 * Creates a new Anjay object.
 *
 * @param config Initial configuration. For details, see
 *               @ref anjay_configuration_t .
 *
 * @returns Created Anjay object on success, NULL in case of error.
 */
anjay_t *anjay_new(const anjay_configuration_t *config);

/**
 * Cleans up all resources and releases the Anjay object.
 *
 * <strong>NOTE:</strong> It shall be called <strong>before</strong> freeing
 * LwM2M Objects registered within the <c>anjay</c> object.
 *
 * <strong>NOTE:</strong> The <c>anjay</c> pointer is invalidated during the
 * call to this function. If Anjay is compiled with thread safety enabled, all
 * the intermediary cleanup code is properly synchronized, but you should still
 * make sure that no other thread is able to access the <c>anjay</c> object
 * before calling this function, to avoid its usage after <em>free</em>.
 *
 * @param anjay Anjay object to delete. MUST NOT be @c NULL .
 */
void anjay_delete(anjay_t *anjay);

/**
 * Retrieves a list of sockets used for communication with LwM2M servers.
 * Returned list must not be freed nor modified.
 *
 * Example usage: poll()-based application loop
 *
 * @code
 * struct pollfd poll_fd = { .events = POLLIN, .fd = -1 };
 *
 * while (true) {
 *     AVS_LIST(avs_net_socket_t*) sockets = anjay_get_sockets(anjay);
 *     if (sockets) {
 *         // assuming there is only one socket
 *         poll_fd.fd = *(const int*)avs_net_socket_get_system(*sockets);
 *     } else {
 *         // sockets not initialized yet
 *         poll_fd.fd = -1;
 *     }
 *     if (poll(&poll_fd, 1, 1000) > 0) {
 *          if (poll_fd.revents & POLLIN) {
 *              if (anjay_serve(anjay, *sockets)) {
 *                  log("anjay_serve failed");
 *              }
 *          }
 *     }
 * }
 * @endcode
 *
 * <strong>NOTE:</strong> The returned list will be invalidated by any
 * subsequent call to <c>anjay_get_sockets()</c> or
 * @ref anjay_get_socket_entries . If you need to call these functions from
 * multiple threads, you need to implement additional synchronization to achieve
 * thread safety.
 *
 * The socket object pointers themselves may additionally be invalidated by a
 * call to @ref anjay_sched_run, @ref anjay_serve, @ref anjay_serve_any or
 * during the execution of @ref anjay_event_loop_run or
 * @ref anjay_event_loop_run_with_error_handling . For this reason, it is
 * recommended to only call this function from callback functions called from
 * within Anjay, in scheduler jobs, or as part of a custom event loop.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns A list of valid server sockets on success,
 *          NULL when the device is not connected to any server.
 */
AVS_LIST(avs_net_socket_t *const) anjay_get_sockets(anjay_t *anjay);

typedef enum {
    ANJAY_SOCKET_TRANSPORT_INVALID = -1,
    ANJAY_SOCKET_TRANSPORT_UDP = 0,
    ANJAY_SOCKET_TRANSPORT_TCP,
    ANJAY_SOCKET_TRANSPORT_SMS,
    ANJAY_SOCKET_TRANSPORT_NIDD
} anjay_socket_transport_t;

/**
 * A structure that describes an open socket used by Anjay. Returned by
 * @ref anjay_get_socket_entries.
 */
typedef struct {
    /**
     * The socket described by this structure. It is intended to be used
     * directly only for checking whether there is data ready, using mechanisms
     * such as <c>select()</c> or <c>poll()</c>.
     */
    avs_net_socket_t *socket;

    /**
     * Transport layer used by <c>socket</c>.
     *
     * Guaranteed to not be @ref ANJAY_SOCKET_TRANSPORT_INVALID, that value is
     * only used internally.
     */
    anjay_socket_transport_t transport;

    /**
     * SSID of the server to which the socket is related. May be:
     * - <c>ANJAY_SSID_ANY</c> if the socket is not directly and unambiguously
     *   related to any server, which includes:
     *   - download sockets
     *   - SMS communication socket (common for all servers; only in versions of
     *     Anjay that include the SMS commercial feature)
     * - <c>ANJAY_SSID_BOOTSTRAP</c> for the Bootstrap Server socket
     * - any other value for sockets related to regular LwM2M servers
     */
    anjay_ssid_t ssid;

    /**
     * Flag that is true in the following cases:
     * - it is a UDP communication socket for a regular LwM2M server that is
     *   configured to use the "queue mode", or
     * - it is an SMS communication socket and all LwM2M servers that use this
     *   transport use the "queue mode" (only relevant to versions of Anjay that
     *   include the SMS commercial feature)
     *
     * In either case, a queue mode socket will stop being returned from
     * @ref anjay_get_sockets and @ref anjay_get_socket_entries after period
     * defined by CoAP <c>MAX_TRANSMIT_WAIT</c> since last communication.
     */
    bool queue_mode;
} anjay_socket_entry_t;

/**
 * Retrieves a list of structures that describe sockets used for communication
 * with LwM2M servers. Returned list must not be freed nor modified.
 *
 * The returned data is equivalent to the one that can be retrieved using
 * @ref anjay_get_sockets - but includes additional data that describes the
 * socket in addition to the socket itself. See @ref anjay_socket_entry_t for
 * details.
 *
 * <strong>NOTE:</strong> The returned list will be invalidated by any
 * subsequent call to @ref anjay_get_sockets or <c>anjay_get_socket_entries</c>.
 * If you need to call these functions from multiple threads, you need to
 * implement additional synchronization to achieve thread safety.
 *
 * The socket object pointers themselves may additionally be invalidated by a
 * call to @ref anjay_sched_run, @ref anjay_serve, @ref anjay_serve_any or
 * during the execution of @ref anjay_event_loop_run or
 * @ref anjay_event_loop_run_with_error_handling . For this reason, it is
 * recommended to only call this function from callback functions called from
 * within Anjay, in scheduler jobs, or as part of a custom event loop.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns A list of valid server socket entries on success,
 *          NULL when the device is not connected to any server.
 */
AVS_LIST(const anjay_socket_entry_t) anjay_get_socket_entries(anjay_t *anjay);

/**
 * Reads a message from given @p ready_socket and handles it appropriately.
 *
 * Initially, the receive method on the underlying socket is called with receive
 * timeout set to zero. Subsequent receive requests may block with non-zero
 * timeout values when e.g. waiting for retransmissions or subsequent BLOCK
 * chunks - this is necessary to hide this complexity from the user callbacks in
 * streaming mode.
 *
 * This function may handle more than one request at once. Upon successful
 * return, it is guaranteed that there is no more data to be received on the
 * socket at the moment.
 *
 * @param anjay        Anjay object to operate on.
 * @param ready_socket A socket to read the message from.
 *
 * @returns 0 on success, a negative value in case of error. Note that it
 *          includes non-fatal errors, such as receiving a malformed packet.
 */
int anjay_serve(anjay_t *anjay, avs_net_socket_t *ready_socket);

/** Object ID */
typedef uint16_t anjay_oid_t;

/** Object Instance ID */
typedef uint16_t anjay_iid_t;

/** Resource ID */
typedef uint16_t anjay_rid_t;

/** Resource Instance ID */
typedef uint16_t anjay_riid_t;

/**
 * Value reserved by the LwM2M spec for all kinds of IDs (Object IDs, Object
 * Instance IDs, Resource IDs, Resource Instance IDs, Short Server IDs).
 */
#define ANJAY_ID_INVALID UINT16_MAX

/** Helper macro used to define ANJAY_ERR_ constants.
 * Generated values are valid CoAP Status Codes encoded as a single byte. */
#define ANJAY_COAP_STATUS(Maj, Min) ((uint8_t) ((Maj << 5) | (Min & 0x1F)))

/** Error values that may be returned from data model handlers. @{ */
/**
 * Request sent by the LwM2M Server was malformed or contained an invalid
 * value.
 */
#define ANJAY_ERR_BAD_REQUEST (-(int) ANJAY_COAP_STATUS(4, 0))
/**
 * LwM2M Server is not allowed to perform the operation due to lack of
 * necessary access rights.
 */
#define ANJAY_ERR_UNAUTHORIZED (-(int) ANJAY_COAP_STATUS(4, 1))
/**
 * Low-level CoAP error code; used internally by Anjay when CoAP option values
 * were invalid.
 */
#define ANJAY_ERR_BAD_OPTION (-(int) ANJAY_COAP_STATUS(4, 2))
#define ANJAY_ERR_FORBIDDEN (-(int) ANJAY_COAP_STATUS(4, 3))
/** Target of the operation (Object/Instance/Resource) does not exist. */
#define ANJAY_ERR_NOT_FOUND (-(int) ANJAY_COAP_STATUS(4, 4))
/**
 * Operation is not allowed in current device state or the attempted operation
 * is invalid for this target (Object/Instance/Resource)
 */
#define ANJAY_ERR_METHOD_NOT_ALLOWED (-(int) ANJAY_COAP_STATUS(4, 5))
/**
 * Low-level CoAP error code; used internally by Anjay when the client is
 * unable to encode response in requested content format.
 */
#define ANJAY_ERR_NOT_ACCEPTABLE (-(int) ANJAY_COAP_STATUS(4, 6))
/**
 * Low-level CoAP error code; used internally by Anjay in case of unrecoverable
 * problems during block-wise transfer.
 */
#define ANJAY_ERR_REQUEST_ENTITY_INCOMPLETE (-(int) ANJAY_COAP_STATUS(4, 8))
/**
 * The server requested operation has a Content Format option that is
 * unsupported by Anjay.
 */
#define ANJAY_ERR_UNSUPPORTED_CONTENT_FORMAT (-(int) ANJAY_COAP_STATUS(4, 15))
/** Unspecified error, no other error code was suitable. */
#define ANJAY_ERR_INTERNAL (-(int) ANJAY_COAP_STATUS(5, 0))
/** Operation is not implemented by the LwM2M Client. */
#define ANJAY_ERR_NOT_IMPLEMENTED (-(int) ANJAY_COAP_STATUS(5, 1))
/**
 * LwM2M Client is busy processing some other request; LwM2M Server may retry
 * sending the same request after some delay.
 */
#define ANJAY_ERR_SERVICE_UNAVAILABLE (-(int) ANJAY_COAP_STATUS(5, 3))
/** @} */

/**
 * Extracts the scheduler used by Anjay allowing the user to schedule his own
 * tasks.
 *
 * See docs of [avs_commons library](https://github.com/AVSystem/avs_commons/
 * blob/master/include_public/avsystem/commons/sched.h) for API of
 * @c avs_sched_t object.
 *
 * **Must not** use @c avs_sched_cleanup on the returned scheduler. Anjay will
 * cleanup it itself.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns non-null scheduler object used by Anjay.
 */
avs_sched_t *anjay_get_scheduler(anjay_t *anjay);

/**
 * Determines time of next scheduled task.
 *
 * May be used to determine how long the device may wait before calling
 * @ref anjay_sched_run .
 *
 * @param      anjay     Anjay object to operate on.
 * @param[out] out_delay Relative time from now of next scheduled task.
 *
 * @returns 0 on success, or a negative value if no tasks are scheduled.
 */
int anjay_sched_time_to_next(anjay_t *anjay, avs_time_duration_t *out_delay);

/**
 * Determines time of next scheduled task in milliseconds.
 *
 * This function is equivalent to @ref anjay_sched_time_to_next but, as a
 * convenience for users of system calls such as <c>poll()</c>, the result is
 * returned as a single integer number of milliseconds.
 *
 * @param      anjay        Anjay object to operate on.
 * @param[out] out_delay_ms Relative time from now of next scheduled task, in
 *                          milliseconds.
 *
 * @returns 0 on success, or a negative value if no tasks are scheduled.
 */
int anjay_sched_time_to_next_ms(anjay_t *anjay, int *out_delay_ms);

/**
 * Calculates time in milliseconds the client code may wait for incoming events
 * before the need to call @ref anjay_sched_run .
 *
 * This function combines @ref anjay_sched_time_to_next_ms with a user-provided
 * limit, so that a conclusive value will always be returned. It is provided as
 * a convenience for users of system calls such as <c>poll()</c>.
 *
 * @param anjay    Anjay object to operate on.
 * @param limit_ms The longest amount of time the function shall return.
 *
 * @returns Relative time from now of next scheduled task, in milliseconds, if
 *          such task exists and it's scheduled to run earlier than
 *          <c>limit_ms</c> seconds from now, or <c>limit_ms</c> otherwise.
 */
int anjay_sched_calculate_wait_time_ms(anjay_t *anjay, int limit_ms);

/**
 * Runs all scheduled events which need to be invoked at or before the time of
 * this function invocation.
 *
 * @param anjay Anjay object to operate on.
 */
void anjay_sched_run(anjay_t *anjay);

#ifdef ANJAY_WITH_EVENT_LOOP
/**
 * Runs Anjay's main event loop that executes @ref anjay_serve and
 * @ref anjay_sched_run as appropriate.
 *
 * This function will only return after either:
 *
 * - @ref anjay_event_loop_interrupt is called (from a different thread or from
 *   a user callback), or
 * - a fatal error (e.g. out-of-memory) occurs in the loop itself (errors from
 *   @ref anjay_serve are <em>not</em> considered fatal)
 *
 * <strong>IMPORTANT:</strong> The preimplemented event loop is primarily
 * intended to be run in a dedicated thread, while other threads may handle
 * tasks not related to LwM2M. It is safe to control the same instance of Anjay
 * concurrently from a different thread <strong>only if</strong> the thread
 * safety features have been enabled at Anjay's compile time:
 *
 * - <c>AVS_COMMONS_SCHED_THREAD_SAFE</c> (<c>WITH_SCHEDULER_THREAD_SAFE</c> in
 *   CMake) is required to safely use Anjay's internal scheduler (see
 *   @ref anjay_get_scheduler)
 *   - Please note that only managing scheduler tasks from another thread is
 *     safe. Attempting to call @ref anjay_sched_run (or
 *     <c>avs_sched_run(anjay_get_scheduler(anjay))</c> while the event loop is
 *     running <strong>may lead to undefined behavior in the loop</strong>
 * - <c>ANJAY_WITH_THREAD_SAFETY</c> (<c>WITH_THREAD_SAFETY</c> in CMake) is
 *   required to call any other functions, aside from the cleanup functions
 *   (which are only safe to call after the event loop has finished) and
 *   @ref anjay_event_loop_interrupt (which is always safe to call)
 *
 * <strong>CAUTION:</strong> The preimplemented event loop will only work if all
 * the sockets that may be created by Anjay will return file descriptors
 * compatible with <c>poll()</c> or <c>select()</c> through
 * <c>avs_net_socket_get_system()</c>.
 *
 * In particular, please be cautious when using SMS or NIDD transports (in
 * versions of Anjay that include the relevant commercial features) - your
 * <c>anjay_smsdrv_system_socket_t</c> and
 * <c>anjay_nidd_driver_system_descriptor_t</c> functions need to populate the
 * output argument with a valid file descriptor (e.g.
 * <c>int fd = ...; *out = &fd;</c>), and that file descriptor must be valid to
 * use with the <c>poll()</c> or <c>select()</c> functions (which may not true
 * if the socket API is separate from other IO APIs, as is the case e.g. on
 * Windows). Otherwise attempting to use this event loop implementation will not
 * handle NIDD and SMS transports properly, and may even lead to undefined
 * behavior.
 *
 * @param anjay         Anjay object to operate on.
 * @param max_wait_time Maximum time to spend in each single call to
 *                      <c>poll()</c> or <c>select()</c>. Larger times will
 *                      prevent the event loop thread from waking up too
 *                      frequently. However, during this wait time, the call to
 *                      @ref anjay_event_loop_interrupt may not be handled
 *                      immediately, and scheduler jobs requested from other
 *                      threads (see @ref anjay_get_scheduler) will not be
 *                      executed, so shortening this time will make the
 *                      scheduler more responsive.
 *
 * @returns 0 after having been successfully interrupted by
 *          @ref anjay_event_loop_interrupt, or a negative value in case of a
 *          fatal error.
 */
int anjay_event_loop_run(anjay_t *anjay, avs_time_duration_t max_wait_time);

/**
 * Acts like @ref anjay_event_loop_run, but schedules new activation attempts
 * when all configured LwM2M server connections have failed. Dedicated download
 * sockets are not reconnected by this recovery mechanism.
 *
 * @param anjay         Anjay object to operate on.
 * @param max_wait_time Maximum time to spend in each single call to
 *                      <c>poll()</c> or <c>select()</c>. Larger times will
 *                      prevent the event loop thread from waking up too
 *                      frequently. However, during this wait time, the call to
 *                      @ref anjay_event_loop_interrupt may not be handled
 *                      immediately, and scheduler jobs requested from other
 *                      threads (see @ref anjay_get_scheduler) will not be
 *                      executed, so shortening this time will make the
 *                      scheduler more responsive.
 *
 * @returns 0 after having been successfully interrupted by
 *          @ref anjay_event_loop_interrupt, or a negative value in case of a
 *          fatal error.
 */
int anjay_event_loop_run_with_error_handling(anjay_t *anjay,
                                             avs_time_duration_t max_wait_time);

/**
 * Interrupts an ongoing execution of @ref anjay_event_loop_run.
 *
 * This function may be called from another thread, or from a callback running
 * within the event loop itself.
 *
 * After the call to this function, the event loop will finish as soon as
 * possible while gracefully executing any outstanding tasks.
 *
 * Please note that the event loop may not be interrupted immediately and
 * instead wait until either of the following:
 *
 * - any ongoing scheduler tasks finish
 * - any incoming operation involving a blockwise transfer finishes
 * - the <c>poll</c> or <c>select()</c> operation finishes (see the
 *   <c>max_wait_time</c> argument to @ref anjay_event_loop_run)
 *
 * Interrupting the two latter cases may be possible by performing a
 * system-specific call that would interrupt ongoing socket operations (e.g.
 * raising a signal with an appropriately crafted signal handler on Unix-like
 * systems) <em>immediately after</em> having called
 * <c>anjay_event_loop_interrupt()</c>.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns 0 if the interrupt has been successfully raised, or a negative value
 *          if the event loop is either not running or already in the process of
 *          finishing due to a previous interrupt.
 *
 * Please note that this function always returns immediately, without waiting
 * for the event loop to actually finish. Please use an appropriate system API
 * (e.g. <c>pthread_join()</c> on Unix-like systems) if you need to ensure that
 * the event loop has finished.
 */
int anjay_event_loop_interrupt(anjay_t *anjay);

/**
 * Executes <c>select()</c> or <c>poll()</c> on all sockets currently in use and
 * calls @ref anjay_serve if appropriate.
 *
 * This is intended as a building block for custom event loops. In particular,
 * this code:
 *
 * @code
 * while (true) {
 *     anjay_serve_any(anjay, max_wait_time);
 *     anjay_sched_run(anjay);
 * }
 * @endcode
 *
 * is equivalent to <c>anjay_event_loop_run(anjay, max_wait_time)</c>, as long
 * as @ref anjay_event_loop_interrupt is never called.
 *
 * <strong>CAUTION:</strong> Most of the caveats described in the documentation
 * for @ref anjay_event_loop_run also apply to this function. Please refer there
 * for more information.
 *
 * @param anjay         Anjay object to operate on.
 * @param max_wait_time Maximum time to spend in <c>poll()</c> or
 *                      <c>select()</c>.
 *
 * @returns 0 for success, or a negative value in case of a fatal error. Please
 *          note that errors from @ref anjay_serve are <em>not</em> considered
 *          fatal.
 */
int anjay_serve_any(anjay_t *anjay, avs_time_duration_t max_wait_time);
#endif // ANJAY_WITH_EVENT_LOOP

/**
 * Schedules sending a Register message to the server identified by given
 * Short Server ID.
 *
 * For currently connected servers, the Register message will be sent during the
 * next @ref anjay_sched_run call, without reconnecting (and thus without a new
 * DTLS handshake, if applicable). Please additionally call
 * @ref anjay_server_schedule_reconnect before or after this function (without
 * running @ref anjay_sched_run in between - so in multi-threaded applications
 * you may need to do that from within an intermediary scheduler job) if you
 * want to force a reconnect.
 *
 * For servers that are disabled or in a failure state, this function will
 * invalidate the registration state, so that a new Register message will
 * definitely be sent once the server is re-enabled (even if the DTLS session
 * is successfully resumed), but will not re-enable it itself. Please
 * additionally call @ref anjay_enable_server before or after this funciton if
 * you want the server reactivated immediately.
 *
 * Note: This function will not change the offline state of the server's
 * transport.
 *
 * @param anjay Anjay object to operate on.
 * @param ssid  Short Server ID of the server to send Register to or
 *              @ref ANJAY_SSID_ANY to send Register to all known servers.
 *              NOTE: Since Register is not useful for the Bootstrap Server,
 *              this function does not send one for @ref ANJAY_SSID_BOOTSTRAP
 *              @p ssid .
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_schedule_register(anjay_t *anjay, anjay_ssid_t ssid);

/**
 * Schedules sending an Update message to the server identified by given
 * Short Server ID.
 *
 * The Update will be sent during the next @ref anjay_sched_run call.
 *
 * Note: This function will not schedule registration update if Anjay is in
 * offline mode.
 *
 * @param anjay Anjay object to operate on.
 * @param ssid  Short Server ID of the server to send Update to or
 *              @ref ANJAY_SSID_ANY to send Updates to all connected servers.
 *              NOTE: Since Updates are not useful for the Bootstrap Server,
 *              this function does not send one for @ref ANJAY_SSID_BOOTSTRAP
 *              @p ssid .
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_schedule_registration_update(anjay_t *anjay, anjay_ssid_t ssid);

#ifdef ANJAY_WITH_LWM2M11
/**
 * Schedules sending a Bootstrap-Request message to the LwM2M Bootstrap Server.
 *
 * The Bootstrap-Request will be sent during one of subsequent
 * @ref anjay_sched_run calls.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns 0 on success, or a negative value in case of error (including the
 *          case where there might not be a Bootstrap Server available or
 *          Bootstrap support might not be enabled at compile time).
 */
int anjay_schedule_bootstrap_request(anjay_t *anjay);
#endif // ANJAY_WITH_LWM2M11

/**
 * This function shall be called when an LwM2M Server Object shall be disabled.
 * The standard case for this is when Execute is performed on the Disable
 * resource (/1/x/4).
 *
 * The server will be disabled for the period of time determined by the value
 * of the Disable Timeout resource (/1/x/5). The resource is read soon after
 * the invocation of this function (during next @ref anjay_sched_run) and is
 * <strong>not</strong> updated upon any subsequent Writes to that resource.
 *
 * If the server is already disabled, its re-enable action will be re-scheduled
 * according to the value of the Disable Timeout resource added to current time.
 *
 *
 * @param anjay Anjay object to operate on.
 * @param ssid  Short Server ID of the server to put in a disabled state.
 *              NOTE: disabling a server requires a Server Object Instance
 *              to be present for given @p ssid . Because the Bootstrap Server
 *              does not have one, this function fails when called with
 *              @ref ANJAY_SSID_BOOTSTRAP .
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_disable_server(anjay_t *anjay, anjay_ssid_t ssid);

/**
 * This function shall be called when an LwM2M Server Object shall be disabled.
 * The standard case for this is when Execute is performed on the Disable
 * resource (/1/x/4). It may also be used to prevent reconnections if the
 * server becomes unreachable.
 *
 * The server will become disabled during next @ref anjay_sched_run call.
 *
 * If the server is already disabled, its re-enable action will be re-scheduled
 * or cancelled, according to the @p timeout argument.
 *
 * NOTE: disabling a server with dual binding (e.g. UDP+SMS trigger) closes both
 * communication channels. Shutting down only one of them requires changing
 * the Binding Resource in Server object.
 *
 *
 * @param anjay   Anjay object to operate on.
 * @param ssid    Short Server ID of the server to put in a disabled state.
 * @param timeout Disable timeout. If set to @c AVS_TIME_DURATION_INVALID,
 *                the server will remain disabled until explicit call to
 *                @ref anjay_enable_server . Otherwise, the server will get
 *                enabled automatically after @p timeout . This function fails
 *                when called with @ref ANJAY_SSID_BOOTSTRAP .
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_disable_server_with_timeout(anjay_t *anjay,
                                      anjay_ssid_t ssid,
                                      avs_time_duration_t timeout);

/**
 * Schedules a job for re-enabling a previously disabled (with a call to
 * @ref anjay_disable_server_with_timeout ) server. The server will be enabled
 * during next @ref anjay_sched_run call.
 *
 * This function fails when called with ssid == @ref ANJAY_SSID_BOOTSTRAP .
 * Use @ref anjay_schedule_bootstrap_request instead.
 *
 * @param anjay Anjay object to operate on.
 * @param ssid  Short Server ID of the server to enable.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_enable_server(anjay_t *anjay, anjay_ssid_t ssid);

/**
 * Reconnects sockets associated with a specific LwM2M Server.
 *
 * The reconnection will be performed during the next @ref anjay_sched_run call
 * and will trigger sending any messages necessary to maintain valid
 * registration (DTLS session resumption and/or Register or Update operations).
 *
 * If the server connection is disconnected due to queue mode, and there are no
 * outstanding messages (Register, Update, Notify or Send), the socket will not
 * be reconnected.
 *
 * If the server is in a disabled state, an error will be returned. Use
 * @ref anjay_enable_server if you want to re-enable such a server.
 *
 * This function fails when called with ssid == @ref ANJAY_SSID_BOOTSTRAP .
 * Use @ref anjay_schedule_bootstrap_request instead.
 *
 * @param anjay Anjay object to operate on.
 * @param ssid  Short Server ID of the server to reconnect.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_server_schedule_reconnect(anjay_t *anjay, anjay_ssid_t ssid);

/**
 * Structure defining the set of transports that
 * @ref anjay_transport_is_offline, @ref anjay_transport_enter_offline,
 * @ref anjay_transport_exit_offline, @ref anjay_transport_set_online and
 * @ref anjay_transport_schedule_reconnect operate on.
 */
typedef struct {
    bool udp : 1;
    bool tcp : 1;
} anjay_transport_set_t;

/**
 * @ref anjay_transport_set_t constant with all fields set to <c>true</c>.
 */
extern const anjay_transport_set_t ANJAY_TRANSPORT_SET_ALL;

/**
 * @ref anjay_transport_set_t constant with <c>udp</c> and <c>tcp</c> fields set
 * to <c>true</c>.
 *
 * NOTE: In the open-source version, @ref ANJAY_TRANSPORT_SET_ALL and
 * @ref ANJAY_TRANSPORT_SET_IP are equivalent.
 */
extern const anjay_transport_set_t ANJAY_TRANSPORT_SET_IP;

/**
 * @ref anjay_transport_set_t constant with just the <c>udp</c> field set to
 * <c>true</c>.
 */
extern const anjay_transport_set_t ANJAY_TRANSPORT_SET_UDP;

/**
 * @ref anjay_transport_set_t constant with just the <c>tcp</c> field set to
 * <c>true</c>.
 */
extern const anjay_transport_set_t ANJAY_TRANSPORT_SET_TCP;

/**
 * Checks whether all the specified transports are in offline mode.
 *
 * @param anjay         Anjay object to operate on.
 * @param transport_set Set of transports to check.
 *
 * @returns true if all of the transports speicifed by @p transport_set are in
 *          offline mode, false otherwise
 */
bool anjay_transport_is_offline(anjay_t *anjay,
                                anjay_transport_set_t transport_set);

/**
 * Puts all the transports specified by @p transport_set into offline mode.
 * This should be done when the connectivity for these transports is deemed
 * unavailable or lost.
 *
 * During subsequent calls to @ref anjay_sched_run, Anjay will close all of the
 * sockets corresponding to the specified transport and stop attempting to make
 * any contact with remote hosts over it, until a call to
 * @ref anjay_transport_exit_offline for any of the corresponding transports.
 *
 * Note that offline mode also affects downloads. E.g., putting the TCP
 * transport into offline mode will pause all ongoing downloads over TCP and
 * prevent new such download requests from being performed.
 *
 * User code shall still interface normally with the library, even if all the
 * transports are in the offline state. This include regular calls to
 * @ref anjay_sched_run. Notifications (as reported using
 * @ref anjay_notify_changed and @ref anjay_notify_instances_changed) continue
 * to be tracked, and may be sent after reconnecting, depending on values of the
 * "Notification Storing When Disabled or Offline" resource.
 *
 * @param anjay         Anjay object to operate on.
 * @param transport_set Set of transports to put into offline mode.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_transport_enter_offline(anjay_t *anjay,
                                  anjay_transport_set_t transport_set);

/**
 * Puts all the transports specified by @p transport_set back into online
 * mode, if any of them were previously put into offline mode using
 * @ref anjay_transport_enter_offline.
 *
 * Transports that are unavailable due to compile-time or runtime configuration
 * are ignored.
 *
 * During subsequent calls to @ref anjay_sched_run, new connections to all
 * LwM2M servers disconnected due to offline mode will be attempted, and
 * Register or Registration Update messages will be sent as appropriate.
 * Downloads paused due to offline mode will be resumed as well.
 *
 * @param anjay         Anjay object to operate on.
 * @param transport_set Set of transports to put into online mode.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_transport_exit_offline(anjay_t *anjay,
                                 anjay_transport_set_t transport_set);

/**
 * Puts all the transports that are enabled through the compile-time and
 * runtime configuration, and specified in @p transport_set, into online mode.
 * At the same time, puts all the other transports into offline mode.
 *
 * This function combines the functionality of @p anjay_transport_enter_offline
 * and @p anjay_transport_exit_offline into a single function. See their
 * documentation for details about the semantics of online and offline modes.
 *
 * @param anjay         Anjay object to operate on.
 * @param transport_set Set of transports to put into online mode.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_transport_set_online(anjay_t *anjay,
                               anjay_transport_set_t transport_set);

/**
 * Reconnects sockets associated with all servers and ongoing downloads over the
 * specified transports. Should be called if something related to the
 * connectivity over those transports changes.
 *
 * The reconnection will be performed during the next @ref anjay_sched_run call
 * and will trigger sending any messages necessary to maintain valid
 * registration (DTLS session resumption and/or Register or Update operations).
 *
 * In case of ongoing downloads (started via @ref anjay_download or the
 * <c>fw_update</c> module), if the reconnection fails, the download will be
 * aborted with an error.
 *
 * Note: This function puts all the transports in @p transport_set into online
 * mode.
 *
 * @param anjay         Anjay object to operate on.
 * @param transport_set Set of transports whose sockets shall be reconnected.
 *
 * @returns 0 on success, a negative value in case of error.
 */
int anjay_transport_schedule_reconnect(anjay_t *anjay,
                                       anjay_transport_set_t transport_set);

/**
 * Tests whether all configured LwM2M server connections have failed.
 *
 * If this function returns <c>true</c>,
 * @ref anjay_transport_schedule_reconnect may be called to retry connections
 * over the specified transports. Alternatively, @ref anjay_enable_server may
 * be used to retry connection only to a specific server.
 * @ref anjay_event_loop_run_with_error_handling also schedules new activation
 * attempts automatically.
 *
 * @param anjay Anjay object to operate on.
 *
 * @returns <c>true</c> if all configured server connections have failed,
 *          <c>false</c> otherwise, including when no servers are configured.
 */
bool anjay_all_connections_failed(anjay_t *anjay);

#ifdef ANJAY_WITH_LWM2M11
typedef enum {
    /**
     * Force Queue Mode: Anjay will always register with LwM2M Servers with
     * Queue Mode enabled, even if LwM2M 1.0 is used and server-configured
     * Binding Mode does not contain the "Q" letter.
     *
     * Use of this setting breaks strict LwM2M 1.0 compliance, but makes sure
     * that all idle connections will be suspended.
     */
    ANJAY_FORCE_QUEUE_MODE,

    /**
     * Prefer Queue Mode: Anjay will register with LwM2M Servers with Queue Mode
     * enabled if LwM2M 1.1 is used. For LwM2M 1.0 registrations, the
     * server-configured Binding Mode will be respected.
     */
    ANJAY_PREFER_QUEUE_MODE,

    /**
     * Prefer Online Mode: Anjay will use Queue Mode only when the
     * server-configured Binding Mode contains the "Q" letter - either in
     * compliance with LwM2M 1.0, or as a custom extension to LwM2M 1.1.
     *
     * This is the default setting.
     */
    ANJAY_PREFER_ONLINE_MODE,

    /**
     * Force Online Mode: Anjay will always register with LwM2M Server with
     * Queue Mode disabled, even if LwM2M 1.0 is used and server-configured
     * Binding Mode contains the "Q" letter.
     *
     * Use of this setting breaks strict LwM2M 1.0 compliance, but makes sure
     * that all server connections are kept in connected state even when idle.
     */
    ANJAY_FORCE_ONLINE_MODE
} anjay_queue_mode_preference_t;

/**
 * Configures the client's usage of the LwM2M Queue Mode.
 *
 * Please see the documentation of @ref anjay_queue_mode_preference_t for the
 * description of available configurations. The default value is
 * <c>ANJAY_PREFER_ONLINE_MODE</c>.
 *
 * NOTE: Changing the Queue Mode status of an existing registration is not
 * possible without sending the Register (for LwM2M 1.1) or Update (for LwM2M
 * 1.0) message again. For this reason, this call does <strong>NOT</strong>
 * immediately take effect for connections that already have active
 * registrations at the time of a call to this function. The changes will be
 * applied at the time when next Register or Update message is scheduled to be
 * sent. If you wish to apply the queue mode state change immediately, you can
 * call either of @ref anjay_schedule_registration_update,
 * @ref anjay_transport_schedule_reconnect, @ref anjay_transport_exit_offline or
 * @ref anjay_transport_set_online .
 *
 *
 * @param anjay      Anjay object to operate on.
 *
 * @param preference Queue Mode preference to use.
 *
 * @returns 0 for success, or a negative value if @p preference is not any of
 *          the supported values.
 */
int anjay_set_queue_mode_preference(anjay_t *anjay,
                                    anjay_queue_mode_preference_t preference);
#endif // ANJAY_WITH_LWM2M11

typedef struct {
    /**
     * DTLS keys or certificates.
     */
    avs_net_security_info_t security_info;

    /**
     * Single DANE TLSA record to use for certificate verification, if
     * applicable.
     */
    const avs_net_socket_dane_tlsa_record_t *dane_tlsa_record;

    /**
     * TLS ciphersuites to use.
     *
     * A value with <c>num_ids == 0</c> (default) will cause defaults configured
     * through <c>anjay_configuration_t::default_tls_ciphersuites</c>
     * to be used.
     */
    avs_net_socket_tls_ciphersuites_t tls_ciphersuites;

    /*
     * Server Name Indicator to use for authenticating with the peer during
     * secure TLS connection. The value is passed to the underlying TLS library
     * that need to take this variable into account for it make any effect. This
     * field is optional and can be left zero-initialized. If not set the
     * integration layer should use the Server URI instead.
     */
    const char *server_name_indication;
} anjay_security_config_t;

/**
 * Queries security configuration appropriate for a specified URI.
 *
 * Given a URI, the Security object is scanned for instances with Server URI
 * resource matching it in the following way:
 * - if there is at least one instance with matching hostname, protocol and port
 *   number, and valid secure connection configuration, the first such instance
 *   (in the order as returned via @ref anjay_dm_list_instances_t) is used
 * - otherwise, if there is at least one instance with matching hostname and
 *   valid secure connection configuration, the first such instance (in the
 *   order as returned via @ref anjay_dm_list_instances_t) is used
 *
 * The returned security information is exactly the same configuration that is
 * used for LwM2M connection with the server chosen with the rules described
 * above.
 *
 * @param anjay      Anjay object whose data model shall be queried.
 *
 * @param out_config Pointer to an @ref anjay_security_config_t structure that
 *                   will be filled with the appropriate information, if found.
 *
 * @param uri        URI for which to find security configuration.
 *
 * @returns 0 for success, or a negative value in case of error, including if
 *          no suitable LwM2M Security Object instance could be found.
 *
 * <strong>NOTE:</strong> The returned structure will contain pointers to
 * buffers allocated within the @p anjay object. They will only be valid until
 * next call to <c>anjay_security_config_from_dm()</c> or @ref anjay_serve.
 * Note that this is enough for direct use in
 * @ref anjay_fw_update_get_security_config_t implementations. If you need this
 * information for a longer period, you will need to manually create a deep
 * copy.
 *
 * In particular, you may need to implement additional synchronization to
 * achieve thread safety if calling this function from multiple threads.
 * Instead, it is recommended to only call it from callback functions called
 * from within Anjay, or in scheduler jobs.
 */
int anjay_security_config_from_dm(anjay_t *anjay,
                                  anjay_security_config_t *out_config,
                                  const char *uri);

/**
 * Returns the security configuration that Anjay is configured to use for X.509
 * certificate-based security, if no server-specific certificate is known, but
 * PKIX certificate validation is requested.
 *
 * The returned security information is determined by the
 * <c>default_tls_ciphersuites</c>, <c>use_system_trust_store</c>,
 * <c>trust_store_certs</c> and <c>trust_store_crls</c> fields of
 * @ref anjay_configuration_t, which may be overridden by an <c>/est/crts</c>
 * request if <c>est_cacerts_policy</c> is set to
 * <c>ANJAY_EST_CACERTS_IF_EST_CONFIGURED</c> or
 * <c>ANJAY_EST_CACERTS_ALWAYS</c>.
 *
 * @returns Security configuration for the global trust store. The structure
 *          contains no dynamically allocated data.
 *
 * NOTE: Pointers in the returned structure will point to internal Anjay
 * structures. Attempting to modify or deallocate them will result in undefined
 * behavior.
 *
 * NOTE: If no valid trust store is available, an unsafe "trust everything"
 * configuration is returned
 * (<c>security_info.data.cert.server_cert_validation</c> is set to false).
 */
anjay_security_config_t anjay_security_config_pkix(anjay_t *anjay);

/**
 * Returns @c false if registration to all LwM2M Servers either succeeded or
 * failed with no more retries pending and @c true if a registration or
 * bootstrap is in progress.
 */
bool anjay_ongoing_registration_exists(anjay_t *anjay);

typedef enum {
    /**
     * Anjay registration is valid, expiration time got from
     * @ref anjay_registration_expiration_time_with_status informs when the
     * registration expires.
     */
    ANJAY_REGISTRATION_EXPIRATION_STATUS_VALID,
    /**
     * Anjay registration expired, expiration time is set to
     * <c>AVS_TIME_REAL_INVALID</c>.
     */
    ANJAY_REGISTRATION_EXPIRATION_STATUS_EXPIRED,
    /**
     * Anjay lifetime is set to infinity and expiration time is set to
     * <c>AVS_TIME_REAL_INVALID</c>.
     */
    ANJAY_REGISTRATION_EXPIRATION_STATUS_INFINITE_LIFETIME,
} anjay_registration_expiration_status_t;

/**
 * Returns the time at which the lifetime of a registration to a given LwM2M
 * Server expires. Returns the registration status through an inout parameter
 * <c>out_status</c>.
 *
 * Note that this is <strong>not</strong> the time at which the Update message
 * will be sent. Update messages are planned for <c>MAX_TRANSMIT_WAIT</c> before
 * the expiration time (or at halfway between last registration update and the
 * expiration time if that is less than <c>MAX_TRANSMIT_WAIT</c>) to allow some
 * leeway to make sure that the registration is renewed strictly <em>before</em>
 * it expires.
 *
 * If you want to retrieve the information about the next scheduled Update
 * operation, please use @ref anjay_next_planned_lifecycle_operation.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  Short Server ID of a non-bootstrap LwM2M Server for which to get
 *              the information.
 * @param out_status Status of expiration.
 *
 * @returns Point in time according to the real-time clock at which the
 *          registration expires, or <c>AVS_TIME_REAL_INVALID</c> if there is
 *          no active registration for a given server or no such server
 *          connection exists. <c>AVS_TIME_REAL_INVALID</c> is returned also in
 *          case of inifinite lifetime
 */
avs_time_real_t anjay_registration_expiration_time_with_status(
        anjay_t *anjay,
        anjay_ssid_t ssid,
        anjay_registration_expiration_status_t *out_status);

/**
 * Function replaced with anjay_registration_expiration_time_with_status(),
 * which support LwM2M 1.2.
 *
 * Returns the time at which the lifetime of a registration to a given LwM2M
 * Server expires.
 *
 * Note that this is <strong>not</strong> the time at which the Update message
 * will be sent. Update messages are planned for <c>MAX_TRANSMIT_WAIT</c> before
 * the expiration time (or at halfway between last registration update and the
 * expiration time if that is less than <c>MAX_TRANSMIT_WAIT</c>) to allow some
 * leeway to make sure that the registration is renewed strictly <em>before</em>
 * it expires.
 *
 * If you want to retrieve the information about the next scheduled Update
 * operation, please use @ref anjay_next_planned_lifecycle_operation.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  Short Server ID of a non-bootstrap LwM2M Server for which to get
 *              the information.
 *
 * @returns Point in time according to the real-time clock at which the
 *          registration expires, or <c>AVS_TIME_REAL_INVALID</c> if there is
 *          no active registration for a given server or no such server
 *          connection exists.
 */
static inline avs_time_real_t
anjay_registration_expiration_time(anjay_t *anjay, anjay_ssid_t ssid) {
    return anjay_registration_expiration_time_with_status(anjay, ssid, NULL);
}

/**
 * Returns the time at which next outgoing lifecycle message is planned to be
 * sent if no outside intervention that might reschedule it (e.g. change of
 * Lifetime - either by user code or from a server) happens until that time.
 *
 * Lifecycle operations may include:
 * - DTLS handshake
 * - for non-bootstrap LwM2M Server:
 *   - Register
 *   - Registration Update
 * - for the Bootstrap Server:
 *   - Request Bootstrap
 *   - EST Simple Re-enroll
 *
 * <strong>NOTE:</strong> This function may internally perform conversion
 * between time values attached to different clocks (real-time clock vs.
 * monotonic clock), which depends on immediate readings of those clocks. For
 * this reason, the calculated value may slightly change from call to call, even
 * if no action was performed in between. This accuracy depends on the accuracy
 * of the underlying clocks as well as CPU performance. It is generally expected
 * to be accurate within single-digit milliseconds, but it is recommended to
 * avoid code that would perform direct comparisons on those values.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  Either one of:
 *              - Short Server ID of a single regular LwM2M Server for which to
 *                get the information
 *              - @ref ANJAY_SSID_BOOTSTRAP if information about the Bootstrap
 *                Server is requested
 *              - @ref ANJAY_SSID_ANY to get time of the nearest operation
 *                scheduled for any known server connection
 *
 * @returns Point in time according to the real-time clock at which some of the
 *          operations mentioned above is scheduled, or
 *          <c>AVS_TIME_REAL_INVALID</c> if there are none.
 */
avs_time_real_t anjay_next_planned_lifecycle_operation(anjay_t *anjay,
                                                       anjay_ssid_t ssid);

/**
 * Returns the time at which next outgoing lifecycle message is planned to be
 * sent via any of the given transports if no outside intervention that might
 * reschedule it (e.g. change of Lifetime - either by user code or from a
 * server) happens until that time.
 *
 * <c>anjay_transport_next_planned_lifecycle_operation(anjay,
 * ANJAY_TRANSPORT_SET_ALL)</c> is mostly equivalent to
 * <c>anjay_next_planned_lifecycle_operation(anjay, ANJAY_SSID_ANY)</c> (see
 * below for more details). Different transport sets may be used to filter the
 * set of server connections queried to only those for which the last known
 * transport matches the provided set.
 *
 * Server connection entries which have not yet been matched to any transport
 * are ignored. Such entries may exist for a short time between refreshing the
 * list of known servers (triggered e.g. by adding a new instance to the
 * Security or Server object) and the actual attempt to connect to that server,
 * as those two actions are performed in separate runs of @ref anjay_sched_run.
 * During that brief period when such entries exist,
 * <c>anjay_next_planned_lifecycle_operation(anjay, ANJAY_SSID_ANY)</c> will
 * return the current time, while
 * <c>anjay_transport_next_planned_lifecycle_operation(anjay,
 * ANJAY_TRANSPORT_SET_ALL)</c> may return time of some later planned operation
 * or <c>AVS_TIME_REAL_INVALID</c>.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param transport_set Set of transports to include in calculation.
 *
 * @returns Point in time according to the real-time clock at which some
 *          lifecycle operation is scheduled, or <c>AVS_TIME_REAL_INVALID</c>
 *          if there are none.
 */
avs_time_real_t anjay_transport_next_planned_lifecycle_operation(
        anjay_t *anjay, anjay_transport_set_t transport_set);

/**
 * Returns the time at which the earliest notification trigger is scheduled if
 * no outside intervention that might reschedule it (e.g. @ref
 * anjay_notify_changed or a Write Attributes request from a server) happens
 * until that time.
 *
 * Notification trigger checks value of one or more resources and might send a
 * notification (if the resource value actually changed and other criteria
 * specified by the &lt;NOTIFICATION&gt; Class attributes are met), but it might
 * also not cause any action. In this sense, the time point returned by this
 * function is the earliest point in time at which a notification MAY be
 * generated, i.e. the lower bound estimate for time of the nearest
 * notification.
 *
 * Notification triggers may be scheduled:
 * - by @ref anjay_notify_changed (it might not be scheduled for immediate
 *   execution if the Minimum Period attribute is in effect)
 * - by certain requests from a server, including Write, Write Composite, Write
 *   Attributes and Bootstrap Finish
 * - after generating every new notification, if Maximum Period is in effect
 *   (see @ref anjay_next_planned_pmax_notify_trigger that only reports this
 *   case)
 *
 * The point in time is calculated for one specific server, or for all known
 * servers at once. In versions that include the SMS commercial feature, only
 * the primary connections are included (including the case where SMS transport
 * is the only one in use for a given Server Account), secondary SMS Trigger
 * connections are not.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  A Short Server ID of a single regular LwM2M Server for which to
 *              get the information, or @ref ANJAY_SSID_ANY to get time of the
 *              nearest notification trigger scheduled for any known server
 *              connection.
 *
 * @returns Point in time according to the real-time clock at which the earliest
 *          notification trigger is scheduled, or <c>AVS_TIME_REAL_INVALID</c>
 *          if there are none.
 */
avs_time_real_t anjay_next_planned_notify_trigger(anjay_t *anjay,
                                                  anjay_ssid_t ssid);

/**
 * Returns the time at which the earliest notification trigger based on the
 * Maximum Period attribute is scheduled if no outside intervention that might
 * reschedule it (e.g. @ref anjay_notify_changed or a Write Attributes request
 * from a server) happens until that time.
 *
 * This type of notification triggers are scheduled after sending each
 * notification, for after a period of time specified by the Maximum Period
 * attribute. In this sense, the time point returned by this function is the
 * earliest point in time at which a notification is REQUIRED to be generated,
 * i.e. the upper bound estimate for time of a the nearest notification.
 *
 * The point in time is calculated for one specific server, or for all known
 * servers at once. In versions that include the SMS commercial feature, only
 * the primary connections are included (including the case where SMS transport
 * is the only one in use for a given Server Account), secondary SMS Trigger
 * connections are not.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  A Short Server ID of a single regular LwM2M Server for which to
 *              get the information, or @ref ANJAY_SSID_ANY to get time of the
 *              nearest notification trigger based on the Maximum Period
 *              attribute scheduled for any known server connection.
 *
 * @returns Point in time according to the real-time clock at which the earliest
 *          notification trigger based on the Maximum Period attribute is
 *          scheduled, or <c>AVS_TIME_REAL_INVALID</c> if there are none.
 */
avs_time_real_t anjay_next_planned_pmax_notify_trigger(anjay_t *anjay,
                                                       anjay_ssid_t ssid);

/**
 * Returns the time at which the earliest notification trigger is scheduled for
 * any of the given transports if no outside intervention that might reschedule
 * it (e.g. @ref anjay_notify_changed or a Write Attributes request from a
 * server) happens until that time.
 *
 * In versions that do not include the SMS commercial feature, or if no SMS
 * trigger connections exist,
 * <c>anjay_transport_next_planned_notify_trigger(anjay,
 * ANJAY_TRANSPORT_SET_ALL)</c> is equivalent to
 * <c>anjay_next_planned_notify_trigger(anjay, ANJAY_SSID_ANY)</c>. In contrast
 * to that function, both primary and secondary (SMS trigger) connections are
 * queried, if present. Different transport sets may be used to filter the set
 * of server connections queried to only those for which the connection
 * transport matches the provided set.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param transport_set Set of transports to include in calculation.
 *
 * @returns Point in time according to the real-time clock at which the earliest
 *          notification trigger is scheduled, or <c>AVS_TIME_REAL_INVALID</c>
 *          if there are none.
 */
avs_time_real_t anjay_transport_next_planned_notify_trigger(
        anjay_t *anjay, anjay_transport_set_t transport_set);

/**
 * Returns the time at which the earliest notification trigger based on the
 * Maximum Period attribute is scheduled for any given transports if no outside
 * intervention that might reschedule it (e.g. @ref anjay_notify_changed or a
 * Write Attributes request from a server) happens until that time.
 *
 * In versions that do not include the SMS commercial feature, or if no SMS
 * trigger connections exist,
 * <c>anjay_transport_next_planned_pmax_notify_trigger(anjay,
 * ANJAY_TRANSPORT_SET_ALL)</c> is equivalent to
 * <c>anjay_next_planned_pmax_notify_trigger(anjay, ANJAY_SSID_ANY)</c>. In
 * contrast to that function, both primary and secondary (SMS trigger)
 * connections are queried, if present. Different transport sets may be used to
 * filter the set of server connections queried to only those for which the
 * connection transport matches the provided set.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param transport_set Set of transports to include in calculation.
 *
 * @returns Point in time according to the real-time clock at which the earliest
 *          notification trigger based on the Maximum Period attribute is
 *          scheduled, or <c>AVS_TIME_REAL_INVALID</c> if there are none.
 */
avs_time_real_t anjay_transport_next_planned_pmax_notify_trigger(
        anjay_t *anjay, anjay_transport_set_t transport_set);

/**
 * Returns whether there are some notifications which have been postponed to be
 * sent later, either due to the connection being offline or a previous failure
 * to send some notification.
 *
 * The check is performed for one specific server, or for all known servers at
 * once. In versions that do not include the SMS commercial feature, only the
 * primary connections are included (including the case where SMS transport is
 * the only one in use for a given Server Account), secondary SMS Trigger
 * connections are not.
 *
 * @param anjay Anjay object to operate on.
 *
 * @param ssid  A Short Server ID of a single regular LwM2M Server for which to
 *              get the information, or @ref ANJAY_SSID_ANY to check whether
 *              unsent notifications exist for any known server connection.
 *
 * @returns False if all generated notifications for given server(s) have been
 *          either successfully sent, discarded or are being sent at the moment.
 *          True otherwise, i.e. if unsent, postponed notifications exist in
 *          memory.
 */
bool anjay_has_unsent_notifications(anjay_t *anjay, anjay_ssid_t ssid);

/**
 * Returns whether there are some notifications which have been postponed to be
 * sent later on any of the given transports, either due to the connection being
 * offline or a previous failure to send some notification.
 *
 * In versions that do not include the SMS commercial feature, or if no SMS
 * trigger connections exist,
 * <c>anjay_transport_has_unsent_notifications(anjay,
 * ANJAY_TRANSPORT_SET_ALL)</c> is equivalent to
 * <c>anjay_has_unsent_notifications(anjay, ANJAY_SSID_ANY)</c>. In contrast to
 * that function, both primary and secondary (SMS trigger) connections are
 * queried, if present. Different transport sets may be used to filter the set
 * of server connections queried to only those for which the connection
 * transport matches the provided set.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param transport_set Set of transports to include in the check.
 *
 * @returns False if all generated notifications for given transports(s) have
 *          been either successfully sent, discarded or are being sent at the
 *          moment. True otherwise, i.e. if unsent, postponed notifications
 *          exist in memory.
 */
bool anjay_transport_has_unsent_notifications(
        anjay_t *anjay, anjay_transport_set_t transport_set);

#ifdef WITH_AVS_COAP_UDP
/**
 * Changes transmission parameters for given transports.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param transport_set Set of transports for which parameters should be
 *                      changed.
 *
 * @param tx_params     New transmission parameters.
 *
 * @returns AVS_OK in case of success (parameters have been changed for at least
 *          one transport), or an error code.
 */
avs_error_t
anjay_update_transport_tx_params(anjay_t *anjay,
                                 anjay_transport_set_t transport_set,
                                 const avs_coap_udp_tx_params_t *tx_params);
#endif // WITH_AVS_COAP_UDP

/**
 * Changes the CoAP exchange update timeout for given transports.
 *
 * @param anjay              Anjay object to operate on.
 *
 * @param transport_set      Set of transport for which the exchange update
 *                           timeout should be changed.
 *
 * @param exchange_timeout   New exchange update timeout.
 *
 * @returns AVS_OK in case of success (update timeout has been changed for at
 *          least one transport), or an error code.
 */
avs_error_t
anjay_update_coap_exchange_timeout(anjay_t *anjay,
                                   anjay_transport_set_t transport_set,
                                   avs_time_duration_t exchange_timeout);

/**
 * Changes handshake timeouts for sockets that communicate using DTLS over UDP.
 *
 * @param anjay                   Anjay object to operate on.
 *
 * @param dtls_handshake_timeouts New DTLS handshake timeouts.
 *
 * @returns AVS_OK in case of success, or an error code.
 */
avs_error_t anjay_update_dtls_handshake_timeouts(
        anjay_t *anjay,
        avs_net_dtls_handshake_timeouts_t dtls_handshake_timeouts);

#ifdef ANJAY_WITH_COMMUNICATION_TIMESTAMP_API
/**
 * Gets the time at which the client most recently completed a successful
 * registration or registration update operation with a given LwM2M Server.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param ssid          A Short Server ID of a single regular LwM2M Server for
 *                      which to get the information, or @ref ANJAY_SSID_ANY to
 *                      get the time of the last successful registration to any
 *                      known server.
 *
 * @param[out] out_time Non-NULL pointer to an @ref avs_time_real_t structure.
 *                      The structure will be filled with information about a
 *                      point in time according to the real-time clock at which
 *                      the last registration happened, or
 *                      <c>AVS_TIME_REAL_INVALID</c> if there was no successful
 *                      registration to a given server.
 *
 * @returns AVS_OK on success, or an error code.
 */
avs_error_t anjay_get_server_last_registration_time(anjay_t *anjay,
                                                    anjay_ssid_t ssid,
                                                    avs_time_real_t *out_time);

/**
 * Gets the time at which next registration update operation with a given
 * LwM2M Server is scheduled.
 *
 * <strong>NOTE:</strong> This function may internally perform conversion
 * between time values attached to different clocks (real-time clock vs.
 * monotonic clock), which depends on immediate readings of those clocks. For
 * this reason, the calculated value may slightly change from call to call, even
 * if no action was performed in between. This accuracy depends on the accuracy
 * of the underlying clocks as well as CPU performance. It is generally expected
 * to be accurate within single-digit milliseconds, but it is recommended to
 * avoid code that would perform direct comparisons on those values.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param ssid          A Short Server ID of a single regular LwM2M Server for
 *                      which to get the information, or @ref ANJAY_SSID_ANY to
 *                      get the time of the closes registration update operation
 *                      to any known server.
 *
 * @param[out] out_time Non-NULL pointer to an @ref avs_time_real_t structure.
 *                      The structure will be filled with information about a
 *                      point in time according to the real-time clock at which
 *                      next registration update operation is scheduled, or
 *                      <c>AVS_TIME_REAL_INVALID</c> if a registration update
 *                      operation isn't scheduled for a given SSID.
 *
 * @returns AVS_OK on success, or an error code.
 */
avs_error_t anjay_get_server_next_update_time(anjay_t *anjay,
                                              anjay_ssid_t ssid,
                                              avs_time_real_t *out_time);
/**
 * Gets the time at which the client has communicated with a given LwM2M Server
 * for the last time.
 *
 * @param anjay         Anjay object to operate on.
 *
 * @param ssid          A Short Server ID of a single regular LwM2M Server for
 *                      which to get the information, or @ref ANJAY_SSID_ANY to
 *                      get the time of last communication attempt to any known
 *                      server.
 *
 * @param[out] out_time Non-NULL pointer to an @ref avs_time_real_t structure.
 *                      The structure will be filled with information about a
 *                      point in time according to the real-time clock at which
 *                      the last communication happened, or
 *                      <c>AVS_TIME_REAL_INVALID</c> if there was no
 *                      communication attempt with a given server.
 *
 * @returns AVS_OK on success, or an error code.
 */
avs_error_t anjay_get_server_last_communication_time(anjay_t *anjay,
                                                     anjay_ssid_t ssid,
                                                     avs_time_real_t *out_time);
#endif // ANJAY_WITH_COMMUNICATION_TIMESTAMP_API

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /*ANJAY_INCLUDE_ANJAY_CORE_H*/
