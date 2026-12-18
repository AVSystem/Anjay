/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include "demo_args.h"
#include "demo.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#    include <sys/ioctl.h>
#    include <unistd.h>
#endif // _WIN32

#include <avsystem/commons/avs_memory.h>

#include "net_traffic_interceptor.h"

#define DEFAULT_PSK_IDENTITY "sesame"
#define DEFAULT_PSK_KEY "password"

#ifdef ANJAY_WITH_LWM2M11
#    ifdef ANJAY_WITH_LWM2M12
#        define DEFAULT_MAX_LWM2M_VER "1.2"
#    else // ANJAY_WITH_LWM2M12
#        define DEFAULT_MAX_LWM2M_VER "1.1"
#    endif // ANJAY_WITH_LWM2M12
#endif     // ANJAY_WITH_LWM2M11

static const cmdline_args_t DEFAULT_CMDLINE_ARGS = {
    .connection_args = {
        .servers[0] = {
            .security_iid = ANJAY_ID_INVALID,
            .server_iid = ANJAY_ID_INVALID,
            .id = 1,
            .binding_mode = NULL,
#ifdef ANJAY_WITH_LWM2M11
            .initial_registration_delay_timer = 0,
            .retry_count = 0,
            .retry_timer = 0,
            .sequence_retry_count = 0,
            .sequence_delay_timer = 0,
            .certificate_usage = AVS_NET_SOCKET_DANE_DOMAIN_ISSUED_CERTIFICATE,
#endif // ANJAY_WITH_LWM2M11
        },
#ifdef ANJAY_WITH_BOOTSTRAP
        .bootstrap_holdoff_s = 0,
        .bootstrap_timeout_s = 0,
#endif // ANJAY_WITH_BOOTSTRAP
        .lifetime = 86400,
        .security_mode = ANJAY_SECURITY_NOSEC
    },
    .latitude = 0.0,
    .longitude = 0.0,
    .location_values_provided = false,
    .cell_connectivity_diagnostics_args = {
        .mcc = 0,
        .mnc = 0,
        .serving_cell_id = 0,
        .operator_name = NULL,
        .roaming_status = false,
        .rsrp = 0.0,
        .rsrq = 0.0,
        .rssi = 0.0,
        .sinr = 0.0
    },
    .network_bearer = 0,
    .location_area_code = 0,
    .inbuf_size = 4000,
    .outbuf_size = 4000,
    .msg_cache_size = 4000,
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
    .fw_updated_marker_path = "/tmp/anjay-fw-updated",
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
    .fw_security_info = {
        .mode = (avs_net_security_mode_t) -1
    },
#endif // ANJAY_WITH_MODULE_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    .advanced_fw_security_info = {
        .mode = (avs_net_security_mode_t) -1
    },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE

#ifdef ANJAY_WITH_MODULE_SW_MGMT
    .sw_mgmt_delayed_first_instance_install_result = UINT8_MAX,
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
    .sw_mgmt_persistence_file = "/tmp/anjay-sw-mgmt",
    .sw_mgmt_terminate_after_downloading = false,
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
#    ifdef ANJAY_WITH_DOWNLOADER
    .sw_mgmt_security_info = {
        .mode = (avs_net_security_mode_t) -1
    },
#    endif // ANJAY_WITH_DOWNLOADER
#endif     // ANJAY_WITH_MODULE_SW_MGMT

#ifdef AVS_COMMONS_STREAM_WITH_FILE
#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
    .legacy_attr_storage_file = NULL,
#    endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
           // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#    ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    .persistence_dir = NULL,
#        ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
    .legacy_dm_persistence_file = NULL,
#        endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
#    endif     // AVS_COMMONS_WITH_AVS_PERSISTENCE
#endif         // AVS_COMMONS_STREAM_WITH_FILE
    .disable_legacy_server_initiated_bootstrap = false,
#ifdef AVS_COMMONS_STREAM_WITH_FILE
#endif // AVS_COMMONS_STREAM_WITH_FILE
#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
    .provisioning_file = NULL,
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
    .tx_params = ANJAY_COAP_DEFAULT_UDP_TX_PARAMS,
    .dtls_hs_tx_params = ANJAY_DTLS_DEFAULT_UDP_HS_TX_PARAMS,
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    .fwu_tx_params_modified = false,
    .fwu_tx_params = ANJAY_COAP_DEFAULT_UDP_TX_PARAMS,
    .fwu_tcp_request_timeout = { 0, -1 },
// AVS_TIME_DURATION_INVALID
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
    .advanced_fwu_tx_params_modified = false,
    .advanced_fwu_tx_params = ANJAY_COAP_DEFAULT_UDP_TX_PARAMS,
    .advanced_fwu_tcp_request_timeout = { 0, -1 },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
    .sw_mgmt_tx_params_modified = false,
    .sw_mgmt_tx_params = ANJAY_COAP_DEFAULT_UDP_TX_PARAMS,
    .sw_mgmt_tcp_request_timeout = { 0, -1 },
// AVS_TIME_DURATION_INVALID
#endif // ANJAY_WITH_MODULE_SW_MGMT
#ifdef ANJAY_WITH_LWM2M11
    .lwm2m_version_config = {
        .minimum_version = ANJAY_LWM2M_VERSION_1_0,
        .maximum_version =
#    ifdef ANJAY_WITH_LWM2M12
                ANJAY_LWM2M_VERSION_1_2
#    else  // ANJAY_WITH_LWM2M12
                ANJAY_LWM2M_VERSION_1_1
#    endif // ANJAY_WITH_LWM2M12
    },
#endif // ANJAY_WITH_LWM2M11
    .prefer_hierarchical_formats = false,
    .update_immediately_on_dm_change = false,
    .enable_self_notify = false,
    .connection_error_is_registration_failure = false,
    .prefer_same_socket_downloads = false,
    .event_loop_with_error_handling = false
};

// ANJAY_WITH_EST_ENGINE_SUPPORT

static int parse_security_mode(const char *mode_string,
                               anjay_security_mode_t *out_mode) {
    if (!mode_string) {
        return -1;
    }

    static const struct {
        const char *name;
        anjay_security_mode_t value;
    } MODES[] = {
        // clang-format off
        { "psk",   ANJAY_SECURITY_PSK         },
        { "rpk",   ANJAY_SECURITY_RPK         },
        { "cert",  ANJAY_SECURITY_CERTIFICATE },
        { "nosec", ANJAY_SECURITY_NOSEC       },
        { "est",   ANJAY_SECURITY_EST         },
        // clang-format on
    };

    for (size_t i = 0; i < AVS_ARRAY_SIZE(MODES); ++i) {
        if (!strcmp(mode_string, MODES[i].name)) {
            *out_mode = MODES[i].value;
            return 0;
        }
    }

    char allowed_modes[64];
    size_t offset = 0;
    for (size_t i = 0; i < AVS_ARRAY_SIZE(MODES); ++i) {
        int written =
                snprintf(allowed_modes + offset, sizeof(allowed_modes) - offset,
                         " %s", MODES[i].name);
        if (written < 0 || (size_t) written >= sizeof(allowed_modes) - offset) {
            demo_log(ERROR, "could not enumerate available security modes");
            allowed_modes[0] = '\0';
            break;
        }

        offset += (size_t) written;
    }

    demo_log(ERROR, "unrecognized security mode %s (expected one of:%s)",
             mode_string, allowed_modes);
    return -1;
}

static int parse_tls_version(const char *str,
                             avs_net_ssl_version_t *out_version) {
    assert(str);
    if (strcmp(str, "default") == 0) {
        *out_version = AVS_NET_SSL_VERSION_DEFAULT;
        return 0;
    } else if (strcmp(str, "SSLv23") == 0) {
        *out_version = AVS_NET_SSL_VERSION_SSLv2_OR_3;
        return 0;
    } else if (strcmp(str, "SSLv2") == 0 || strcmp(str, "SSLv2.0") == 0
               || strcmp(str, "2.0") == 0) {
        *out_version = AVS_NET_SSL_VERSION_SSLv2;
        return 0;
    } else if (strcmp(str, "SSLv3") == 0 || strcmp(str, "SSLv3.0") == 0
               || strcmp(str, "3.0") == 0) {
        *out_version = AVS_NET_SSL_VERSION_SSLv3;
        return 0;
    } else if (strcmp(str, "TLSv1") == 0 || strcmp(str, "TLSv1.0") == 0
               || strcmp(str, "1.0") == 0) {
        *out_version = AVS_NET_SSL_VERSION_TLSv1;
        return 0;
    } else if (strcmp(str, "TLSv1.1") == 0 || strcmp(str, "1.1") == 0) {
        *out_version = AVS_NET_SSL_VERSION_TLSv1_1;
        return 0;
    } else if (strcmp(str, "TLSv1.2") == 0 || strcmp(str, "1.2") == 0) {
        *out_version = AVS_NET_SSL_VERSION_TLSv1_2;
        return 0;
    } else if (strcmp(str, "TLSv1.3") == 0 || strcmp(str, "1.3") == 0) {
        *out_version = AVS_NET_SSL_VERSION_TLSv1_3;
        return 0;
    } else {
        demo_log(ERROR, "Invalid TLS version: %s", str);
        return -1;
    }
}

static size_t get_screen_width(void) {
#ifndef _WIN32
    struct winsize ws;
    if (!ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws)) {
        return ws.ws_col;
    }
#endif // _WIN32
    // fallback to 80 columns as default
    return 80;
}

static void
print_wrapped(const char *str, size_t padding, size_t screen_width) {
    const char *str_end = str + strlen(str);
    do {
        for (size_t i = 0; i < padding; ++i) {
            putchar(' ');
        }

        const char *line_start = str;
        const char *line_end = NULL;
        bool first_word = true;
        while (str < str_end) {
            str += strspn(str, AVS_SPACES);
            str += strcspn(str, AVS_SPACES);
            if (first_word
                    || (size_t) (str - line_start) + padding < screen_width) {
                line_end = str;
                first_word = false;
            } else {
                break;
            }
        }
        str = line_end + strspn(line_end, AVS_SPACES);
        fwrite(line_start, 1, (size_t) (line_end - line_start), stdout);
        putchar('\n');
    } while (str < str_end);
}

static void
format_wrapped(size_t padding, size_t screen, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    (void) vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    print_wrapped(buf, padding, screen);
}

static bool stdout_supports_color(void) {
#ifdef _WIN32
    return false;
#else  // _WIN32
    if (!isatty(STDOUT_FILENO)) {
        return false;
    }
    const char *no_color = getenv("NO_COLOR");
    if (no_color && *no_color) {
        return false;
    }
    const char *term = getenv("TERM");
    if (!term || !*term || !strcmp(term, "dumb")) {
        return false;
    }
    return true;
#endif // _WIN32
}

static void print_help_short(const char *progname) {
    size_t screen = get_screen_width();
    bool ansi_on = stdout_supports_color();
    const char *s_dim = ansi_on ? "\x1b[2m" : "";
    const char *s_cyan = ansi_on ? "\x1b[36m" : "";
    const char *s_reset = ansi_on ? "\x1b[0m" : "";
    const char *s_bold_cyan = ansi_on ? "\x1b[1;36m" : "";

    puts("Anjay Demo - quick help\n");

    printf("%sSynopsis:%s\n", s_cyan, s_reset);
    format_wrapped(2, screen,
                   "  %s [OPTIONS] --endpoint-name <name> --server-uri "
                   "<coap(s)://host:port> "
                   "[--security-mode nosec|psk|cert|est] [...]",
                   progname);
    puts("");

    printf("%sQuick examples:%s\n", s_cyan, s_reset);

    printf("%s", s_dim);
    format_wrapped(2, screen, "  # No security (management)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode nosec "
                   "--server-uri coap://eu.iot.avsystem.cloud:5683 "
                   "--lifetime 60",
                   progname);
#ifdef ANJAY_WITH_BOOTSTRAP
    printf("%s", s_dim);
    format_wrapped(2, screen, "  # No security (bootstrap)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode nosec "
                   "--server-uri coap://eu.iot.avsystem.cloud:5693 "
                   "--bootstrap",
                   progname);
#endif // ANJAY_WITH_BOOTSTRAP
    puts("");

    printf("%s", s_dim);
    format_wrapped(2, screen,
                   "  # PSK (identity/key as ASCII strings, management)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode psk "
                   "--identity-as-string my-device "
                   "--key-as-string 1234 "
                   "--server-uri coaps://eu.iot.avsystem.cloud:5684 "
                   "--lifetime 60",
                   progname);

    printf("%s", s_dim);
    format_wrapped(2, screen, "  # PSK (identity/key as hex, management)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode psk "
                   "--identity 6d792d646576696365 "
                   "--key 31323334 "
                   "--server-uri coaps://eu.iot.avsystem.cloud:5684 "
                   "--lifetime 60",
                   progname);
#ifdef ANJAY_WITH_BOOTSTRAP
    printf("%s", s_dim);
    format_wrapped(2, screen, "  # PSK (bootstrap)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode psk "
                   "--identity-as-string my-device "
                   "--key-as-string 1234 "
                   "--server-uri coaps://eu.iot.avsystem.cloud:5694 "
                   "--bootstrap",
                   progname);
#endif // ANJAY_WITH_BOOTSTRAP
    puts("");

    printf("%s", s_dim);
    format_wrapped(2, screen, "  # Certificates (management)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode cert "
                   "--client-cert-file ./client.crt.der "
                   "--key-file ./client.key.der "
                   "--server-uri coaps://eu.iot.avsystem.cloud:5684 "
                   "--lifetime 60",
                   progname);
#ifdef ANJAY_WITH_BOOTSTRAP
    printf("%s", s_dim);
    format_wrapped(2, screen, "  # Certificates (bootstrap)");
    printf("%s", s_reset);
    format_wrapped(4, screen,
                   "  %s --endpoint-name my-device "
                   "--security-mode cert "
                   "--client-cert-file ./client.crt.der "
                   "--key-file ./client.key.der "
                   "--server-uri coaps://eu.iot.avsystem.cloud:5694 "
                   "--bootstrap",
                   progname);
#endif // ANJAY_WITH_BOOTSTRAP
    puts("");

    printf("%sCommonly used options:%s\n", s_cyan, s_reset);
    format_wrapped(2, screen,
                   "  -e, --endpoint-name <name>              Endpoint name.");
    format_wrapped(2, screen,
                   "  -u, --server-uri <URI>                  LwM2M server URI "
                   "(coap:// | coaps:// | coaps+tcp://).");
    format_wrapped(
            2, screen,
            "  -s, --security-mode <mode>              nosec | psk | cert"
            ".");
    format_wrapped(2, screen,
                   "      --identity-as-string <s>            PSK identity as "
                   "ASCII (psk).");
    format_wrapped(2, screen,
                   "      --key-as-string <s>                 PSK key as ASCII "
                   "(psk).");
    format_wrapped(2, screen,
                   "  -i, --identity <hex>                    PSK identity in "
                   "hex (psk).");
    format_wrapped(
            2, screen,
            "  -k, --key <hex>                         PSK key in hex (psk).");
    format_wrapped(2, screen,
                   "  -C, --client-cert-file <file>           Client "
                   "certificate (DER) (cert"
                   ").");
    format_wrapped(2, screen,
                   "  -P, --server-public-key-file <file>     Server public "
                   "key (DER) (cert"
                   ").");
    format_wrapped(2, screen,
                   "  -K, --key-file <file>                   Private key "
                   "(DER/PKCS#8) (cert"
                   ").");
#ifdef ANJAY_WITH_BOOTSTRAP
    format_wrapped(
            2, screen,
            "  -b, --bootstrap[=client-initiated-only] Use Bootstrap Server.");
#endif // ANJAY_WITH_BOOTSTRAP
    format_wrapped(2, screen,
                   "  -l, --lifetime <s>                      Registration "
                   "lifetime (default: 86400).");
    format_wrapped(2, screen,
                   "      --use-connection-id                 Enable DTLS "
                   "connection_id.");
    format_wrapped(2, screen,
                   "      --ciphersuites <list>               Limit (D)TLS "
                   "ciphersuites, e.g. 0xC02C[,0x..].");
    format_wrapped(2, screen,
                   "      --alternative-logger                Enable "
                   "alternative logger output.");

    puts("");

    printf("%s", s_bold_cyan);
    format_wrapped(
            0, screen,
            "For the complete list of options and detailed explanations, run:\n"
            "  %s --help=full",
            progname);
    printf("%s\n", s_reset);
}

static void print_help_full(const struct option *options) {
    const struct {
        int opt_val;
        const char *args;
        const char *default_value;
        const char *help;
    } HELP_INFO[] = {
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
        { 'a', "/OID/IID,SSID,ACCESS_MASK", NULL,
          "create ACL entry for specified /OID/IID and SSID" },
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
#ifdef ANJAY_WITH_BOOTSTRAP
        { 'b', "client-initiated-only", NULL,
          "treat first URI as Bootstrap Server. If the optional "
          "\"client-initiated-only\" option is specified, the legacy LwM2M "
          "1.0-style Server-Initiated bootstrap mode is not available." },
        { 'H', "SECONDS", "0",
          "number of seconds to wait before attempting Client Initiated "
          "Bootstrap." },
        { 'T', "SECONDS", "0",
          "number of seconds to keep the Bootstrap Server Account for after "
          "successful bootstrapping, or 0 for infinity." },
#endif // ANJAY_WITH_BOOTSTRAP
        { 'e', "URN", DEFAULT_CMDLINE_ARGS.endpoint_name,
          "endpoint name to use." },
        { 'h', NULL, NULL, "show this message and exit." },
#ifndef _WIN32
        { 't', NULL, NULL,
          "disables standard input. Useful for running the client as a "
          "daemon." },
#endif // _WIN32
        { 'l', "SECONDS", "86400",
          "set registration lifetime. If SECONDS == 0, the lifetime is "
          "infinite and register updates are not being sent automatically. "
          "Negative values are not allowed." },
        { 'L', "MAX_NOTIFICATIONS", "0",
          "set limit of queued notifications in queue/offline mode. 0: "
          "unlimited; >0: keep that much newest ones" },
        { 'p', "PORT", NULL, "bind all sockets to the specified UDP port." },
        { 'i', "PSK identity (psk mode) or Public Certificate (cert mode)",
          NULL, "Both are specified as hexlified strings" },
        { 'C', "CLIENT_CERT_FILE", "$(dirname $0)/../certs/client.crt.der",
          "DER-formatted client certificate file to load. Mutually exclusive "
          "with -i" },
        { 'k', "PSK key (psk mode) or Private Certificate (cert mode)", NULL,
          "Both are specified as hexlified strings" },
        { 'K', "PRIVATE_KEY_FILE", "$(dirname $0)/../certs/client.key.der",
          "DER-formatted PKCS#8 private key complementary to the certificate "
          "specified with -C. Mutually exclusive with -k" },
        { 'P', "SERVER_PUBLIC_KEY_FILE",
          "$(dirname $0)/../certs/server.crt.der",
          "DER-formatted server public key file to load." },
        { 'q', "BINDING_MODE=UQ", NULL,
          "set the Binding Mode to use for the currently configured server. "
          "If Binding Mode is not set by this flag, client tries to derive it "
          "from URI and if it cannot, it uses the default value 'U'" },
        { 's', "MODE", NULL,
          "set security mode, one of: psk rpk cert nosec. "
          "Note: only affects coaps:// and coaps+*:// URLs" },
        { 'u', "URI", NULL,
          "server URI to use. N consecutive URIs will create N servers "
          "enumerated from 1 to N." },
        { 'D', "IID", NULL,
          "enforce particular Security Instance IID for last configured "
          "server." },
        { 'd', "IID", NULL,
          "enforce particular Server Instance IID for last configured server. "
          "Ignored if last configured server is an LwM2M Bootstrap Server." },
        { 'I', "SIZE", "4000",
          "Nonnegative integer representing maximum size of an incoming CoAP "
          "packet the client should be able to handle." },
        { 'O', "SIZE", "4000",
          "Nonnegative integer representing maximum size of a non-BLOCK CoAP "
          "packet the client should be able to send." },
        { '$', "SIZE", "0",
          "Size, in bytes, of a buffer reserved for caching sent responses to "
          "detect retransmissions. Setting it to 0 disables caching "
          "mechanism." },
        { 'N', NULL, NULL,
          "Send notifications as Confirmable messages by default" },
#ifdef ANJAY_WITH_LWM2M11
        { 'v', "VERSION", "1.0", "Lowest version of LwM2M Enabler to allow" },
        { 'V', "VERSION", DEFAULT_MAX_LWM2M_VER,
          "Highest version of LwM2M Enabler to allow" },
#endif // ANJAY_WITH_LWM2M11
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { 'r', "RESULT", NULL,
          "If specified and nonzero, initializes the Firmware Update object in "
          "UPDATING state, and sets the result to given value after a short "
          "while" },
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 256, "PATH", DEFAULT_CMDLINE_ARGS.fw_updated_marker_path,
          "File path to use as a marker for persisting firmware update state" },
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 257, "CERT_FILE", NULL,
          "Require certificate validation against specified file when "
          "downloading firmware over encrypted channels" },
        { 258, "CERT_DIR", NULL,
          "Require certificate validation against files in specified path when "
          "downloading firmware over encrypted channels; note that the TLS "
          "backend may impose specific requirements for file names and "
          "formats" },
        { 259, "PSK identity", NULL,
          "Download firmware over encrypted channels using PSK-mode encryption "
          "with the specified identity (provided as hexlified string); must be "
          "used together with --fw-psk-key" },
        { 260, "PSK key", NULL,
          "Download firmware over encrypted channels using PSK-mode encryption "
          "with the specified key (provided as hexlified string); must be used "
          "together with --fw-psk-identity" },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#if defined(ANJAY_WITH_ATTR_STORAGE)                    \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 261, "PERSISTENCE_FILE", NULL,
          "Legacy attribute storage file to import when legacy restore is "
          "enabled. Requires --persistence-dir" },
#endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE)
#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        { 'F', "PROVISIONING_FILE", NULL,
          "File where factory provisioning data is contained." },
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        { 267, "ACK_RANDOM_FACTOR", "1.5",
          "Configures ACK_RANDOM_FACTOR (defined in RFC7252)" },
        { 268, "ACK_TIMEOUT", "2.0",
          "Configures ACK_TIMEOUT (defined in RFC7252) in seconds" },
        { 269, "MAX_RETRANSMIT", "4",
          "Configures MAX_RETRANSMIT (defined in RFC7252)" },
        { 270, "DTLS_HS_RETRY_WAIT_MIN", "1",
          "Configures minimum period of time to wait before sending first "
          "DTLS HS retransmission" },
        { 271, "DTLS_HS_RETRY_WAIT_MAX", "60",
          "Configures maximum period of time to wait (after last "
          "retransmission) before giving up on handshake completely" },
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { 272, "ACK_RANDOM_FACTOR", "1.5",
          "Configures ACK_RANDOM_FACTOR (defined in RFC7252) for firmware "
          "update" },
        { 273, "ACK_TIMEOUT", "2.0",
          "Configures ACK_TIMEOUT (defined in RFC7252) in seconds for firmware "
          "update" },
        { 274, "MAX_RETRANSMIT", "4",
          "Configures MAX_RETRANSMIT (defined in RFC7252) for firmware "
          "update" },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
        { 275, NULL, NULL,
          "Sets the library to use hierarchical content formats by default for "
          "all responses." },
#ifdef ANJAY_WITH_LWM2M11
        { 276, "SNI", "server hostname",
          "Sets the Server Name Indication value for currently configured "
          "server." },
#endif // ANJAY_WITH_LWM2M11
        { 277, NULL, NULL, "Enables DTLS connection_id extension." },
        { 278, "CIPHERSUITE[,CIPHERSUITE...]", "Anjay defaults",
          "Sets the ciphersuites to be used by default for (D)TLS "
          "connections." },
#ifdef ANJAY_WITH_LWM2M11
        { 279, "RETRY_COUNT", "1",
          "Configures the number of registration retry sequences for a last "
          "server" },
        { 280, "RETRY_TIMER", "0",
          "Configures the exponential delay between registration retries" },
        { 281, "SEQUENCE_RETRY_COUNT", "1",
          "Configures the number of registration sequences" },
        { 282, "SEQUENCE_DELAY_TIMER", "86400",
          "Configures the delay between consecutive communication sequences" },
#endif // ANJAY_WITH_LWM2M11
        { 283, NULL, NULL,
          "Configures preference of re-using existing LwM2M CoAP contexts for "
          "firmware and software download" },
        { 284, "NSTART", "1", "Configures NSTART (defined in RFC7252)" },
#if defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
        { 287, NULL, NULL,
          "Enables using LwM2M Send to report state and result of firmware "
          "update" },
#endif // defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
#ifdef ANJAY_WITH_LWM2M11
        { 288, "TRUST_STORE_PATH", NULL,
          "Path (file or directory) to use as the trust store for "
          "PKIX verification" },
#endif // ANJAY_WITH_LWM2M11
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)    \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
        { 289, "PERSISTENCE_FILE", NULL,
          "Legacy data model file to import if current state cannot be "
          "restored. Requires --persistence-dir" },
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
        { 298, NULL, NULL,
          "Causes security credentials to be loaded as external security info "
          "objects instead of loading them into internal buffers" },
#endif // ANJAY_WITH_SECURITY_STRUCTURED
#ifdef ANJAY_WITH_LWM2M11
        { 299, NULL, NULL,
          "Enables rebuilding of client certificate chain based on the trust "
          "store" },
#endif // ANJAY_WITH_LWM2M11
        { 306, NULL, NULL,
          "Enable alternative logger as a showcase of extended logger "
          "feature." },
        { 307, NULL, NULL,
          "Provide identity from ASCII string (see -i parameter for more "
          "details)" },
        { 308, NULL, NULL,
          "Provide key from ASCII string (see -k parameter for more details)" },
        // ANJAY_WITH_EST_ENGINE_SUPPORT
        { 317, "VERSION", "TLS library default",
          "Minimum (D)TLS version to use." },
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        { 319, "TIMEOUT", "30.0",
          "Time in seconds to wait for incoming response after sending a TCP "
          "request" },
        { 320, NULL, NULL,
          "Send the Update message immediately when Object Instances are "
          "created or deleted." },
        { 321, NULL, NULL,
          "Send the Notify messages as a result of a server action (e.g. "
          "Write) even to the initiating server." },
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { 322, "ADDITIONAL_IMG_FILE_PATH", NULL,
          "Path to additional img binary file. Used to compare with obtained "
          "through advanced firmware update procedure" },
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 323, "AFU_PERSISTENCE_FILE", NULL,
          "Path to file used to persist advanced firmware update data, "
          "if file not exists, it will be created" },
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 324, "CERT_FILE", NULL,
          "Require certificate validation against specified file when "
          "downloading firmware over encrypted channels. This argument is "
          "used by Advanced Firmware Update." },
        { 325, "RESULT", NULL,
          "If specified and nonzero, initializes the Advanced Firmware Update "
          "object in "
          "UPDATING state, and sets the result to given value after a short "
          "while" },
#    ifdef ANJAY_WITH_SEND
        { 326, NULL, NULL,
          "Enables using LwM2M Send to report state and result of advanced "
          "firmware update" },
#    endif // ANJAY_WITH_SEND
        { 327, "ACK_TIMEOUT", "2.0",
          "Configures ACK_TIMEOUT (defined in RFC7252) in seconds for advanced "
          "firmware update" },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { 328, NULL, NULL,
          "Enter offline mode before starting the event loop." },
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { 329, NULL, NULL,
          "Start the Firmware Update downloads in suspended mode and resume "
          "them just when they are requested. Useful for testing purposes "
          "only." },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { 330, NULL, NULL,
          "Start the Advanced Firmware Update downloads in suspended mode and "
          "resume them just in time. Useful for testing purposes only." },
        { 331, "PSK identity", NULL,
          "Download firmware over encrypted channels using PSK-mode encryption "
          "with the specified identity (provided as hexlified string); this "
          "argument is used by Advanced Firmware Update and must be used "
          "together with --afu-psk-key" },
        { 332, "PSK key", NULL,
          "Download firmware over encrypted channels using PSK-mode encryption "
          "with the specified key (provided as hexlified string); this "
          "argument is used by Advanced Firmware Update and must be used "
          "together with --afu-psk-identity" },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { 333, "TIMEOUT", NULL,
          "Request timeout (in seconds) to use for firmware updates performed "
          "over CoAP+TCP and HTTP" },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { 334, "TIMEOUT", NULL,
          "Request timeout (in seconds) to use for Advanced Firmware Update "
          "downloads performed over CoAP+TCP and HTTP" },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
        { 335, "RESULT", NULL,
          "If specified, initializes first Software Management "
          "object in DELIVERED state, and sets the result to given value after "
          "a short "
          "while" },
        { 336, NULL, NULL,
          "Terminate the program after downloading package for instance 0. "
          "Useful for testing purposes only." },
        { 337, NULL, NULL,
          "Do not execute code related to activation/deactivation and return "
          "an error from the activation/deactivation handler when the package "
          "is already activated/deactivated." },
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 338, "PATH", DEFAULT_CMDLINE_ARGS.sw_mgmt_persistence_file,
          "Persistence file path" },
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
#    ifdef ANJAY_WITH_DOWNLOADER
        { 339, "CERT_FILE", NULL,
          "Require certificate validation against specified file when "
          "downloading software over encrypted channels" },
        { 340, "CERT_DIR", NULL,
          "Require certificate validation against files in specified path when "
          "downloading software over encrypted channels; note that the TLS "
          "backend may impose specific requirements for file names and "
          "formats" },
        { 341, "PSK identity", NULL,
          "Download software over encrypted channels using PSK-mode encryption "
          "with the specified identity (provided as hexlified string); must be "
          "used together with --sw-mgmt-psk-key" },
        { 342, "PSK key", NULL,
          "Download software over encrypted channels using PSK-mode encryption "
          "with the specified key (provided as hexlified string); must be used "
          "together with --sw-mgmt-psk-identity" },
        { 343, "ACK_RANDOM_FACTOR", "1.5",
          "Configures ACK_RANDOM_FACTOR (defined in RFC7252) for software "
          "update" },
        { 344, "ACK_TIMEOUT", "2.0",
          "Configures ACK_TIMEOUT (defined in RFC7252) in seconds for software "
          "update" },
        { 345, "MAX_RETRANSMIT", "4",
          "Configures MAX_RETRANSMIT (defined in RFC7252) for software "
          "update" },
        { 346, NULL, NULL,
          "Start the software downloads in suspended mode and resume "
          "them just when they are requested. Useful for testing purposes "
          "only." },
        { 347, "TIMEOUT", NULL,
          "Request timeout (in seconds) to use for software download performed "
          "over CoAP+TCP and HTTP" },
#    endif // ANJAY_WITH_DOWNLOADER
#endif     // ANJAY_WITH_MODULE_SW_MGMT
        { 348, NULL, NULL,
          "Treat failures of the \"connect\" socket operation (e.g. (D)TLS "
          "handshake failures) as a failed LwM2M Register operation." },
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        { 'g', NULL, NULL,
          "Enable LwM2M Gateway funcitonality and register example End Devices "
          "with their objects" },
#endif // ANJAY_WITH_LWM2M_GATEWAY
#ifdef ANJAY_WITH_DOWNLOADER
        { 349, "RETRY COUNT", NULL, "Number of CoAP downloader retry" },
        { 350, "RETRY DELAY", NULL,
          "Delay (in seconds) between CoAP downloader retry" },
#endif // ANJAY_WITH_DOWNLOADER
#ifdef ANJAY_WITH_LWM2M11
        { 351, "CERTIFICATE USAGE", "3",
          "Certificate usage to set for the last configured server" },
#endif // ANJAY_WITH_LWM2M11
#ifdef WITH_DEMO_TRAFFIC_INTERCEPTOR
        { 357, "INTERCEPTOR UNIX SOCKET PATH", NULL,
          "Required by traffic interceptor. Path to a unix socket where "
          "traffic data "
          "is written to. Each packet contains json with intercepted "
          "datagram." },
#endif // WITH_DEMO_TRAFFIC_INTERCEPTOR
#ifdef ANJAY_WITH_LWM2M11
        { 358, "INITIAL REGISTRATION DELAY", "0",
          "Configures Initial Registration Delay Timer for the last "
          "configured server" },
#endif // ANJAY_WITH_LWM2M11
        { 360, "LATITUDE", "0.0", "Initial latitude" },
        { 361, "LONGITUDE", "0.0", "Initial longitude" },
        { 362, "MCC", "0",
          "Initial MCC, reported by Cellular Connectivity Diagnostics object" },
        { 363, "MNC", "0",
          "Initial MNC, reported by Cellular Connectivity Diagnostics object" },
        { 364, "SERVING CELL ID", "0",
          "Initial Serving Cell ID, reported by Cellular Connectivity "
          "Diagnostics object" },
        { 365, "Operator Name", NULL,
          "Initial Operator Name, reported by Cellular Connectivity "
          "Diagnostics "
          "object" },
        { 366, "ROAMING STATUS", "0",
          "Initial Roaming status, reported by Cellular Connectivity "
          "Diagnostics object" },
        { 367, "RSRP", "0.0",
          "Initial RSRP, reported by Cellular Connectivity Diagnostics "
          "object" },
        { 368, "RSRQ", "0.0",
          "Initial RSRQ, reported by Cellular Connectivity Diagnostics "
          "object" },
        { 369, "RSSI", "0.0",
          "Initial RSSI, reported by Cellular Connectivity Diagnostics "
          "object" },
        { 370, "SINR", "0.0",
          "Initial SINR, reported by Cellular Connectivity Diagnostics "
          "object" },
        { 371, "LAC", "0",
          "Initial Location Area Code, reported by Connectivity Monitoring "
          "object" },
        { 372, "NETWORK BEARER", "0",
          "Initial Network Bearer, reported by Connectivity Monitoring "
          "object" },
        { 373, "EVENT LOOP WITH ERROR HANDLING", "0",
          "Enable event loop with error handling" },
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { 374, "DIRECTORY", NULL,
          "Directory for automatic full-state persistence. The directory must "
          "exist. State is stored in state-a and state-b" },
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE)
#if defined(ANJAY_WITH_SECURITY_STRUCTURED) \
        && defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
        { 375, "ADDRESS", NULL,
          "Use an existing HSM certificate as an external reference, instead "
          "of --client-cert-file or --identity. The private key is configured "
          "separately. This certificate is not imported through "
          "--hsm-location." },
#endif // defined(ANJAY_WITH_SECURITY_STRUCTURED) &&
       // defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
    };

    const size_t screen_width = get_screen_width();

    puts("Anjay Demo - full list of options:\n");
    for (size_t i = 0; options[i].name || options[i].val; ++i) {
        assert(i < AVS_ARRAY_SIZE(HELP_INFO));
        assert(HELP_INFO[i].opt_val == options[i].val);

        printf("  ");
        if (isprint(options[i].val)) {
            printf("-%c, ", options[i].val);
        }

        int chars_written = 0;
        printf("--%s%n", options[i].name, &chars_written);

        const char *args = HELP_INFO[i].args ? HELP_INFO[i].args : "";
        const char *arg_prefix = "";
        const char *arg_suffix = "";
        if (options[i].has_arg == required_argument) {
            arg_prefix = " ";
        } else if (options[i].has_arg == optional_argument) {
            arg_prefix = "[=";
            arg_suffix = "]";
        }
        printf("%s%s%s\n", arg_prefix, args, arg_suffix);

        print_wrapped(HELP_INFO[i].help, 6, screen_width);
        if (HELP_INFO[i].default_value) {
            printf("      (default: %s)\n", HELP_INFO[i].default_value);
        }
        printf("\n");
    }
}

static int parse_i32(const char *str, int32_t *out_value) {
    long long_value;
    if (demo_parse_long(str, &long_value) || long_value < INT32_MIN
            || long_value > INT32_MAX) {
        demo_log(ERROR,
                 "value out of range: expected 32-bit signed value, got %s",
                 str);
        return -1;
    }

    *out_value = (int32_t) long_value;
    return 0;
}

static int parse_u32(const char *str, uint32_t *out_value) {
    long long_value;
    if (demo_parse_long(str, &long_value) || long_value < 0
            || long_value > UINT32_MAX) {
        demo_log(ERROR,
                 "value out of range: expected 32-bit unsigned value, got %s",
                 str);
        return -1;
    }

    *out_value = (uint32_t) long_value;
    return 0;
}

static int parse_u16(const char *str, uint16_t *out_value) {
    long long_value;
    if (demo_parse_long(str, &long_value) || long_value < 0
            || long_value > UINT16_MAX) {
        demo_log(ERROR,
                 "value out of range: expected 16-bit unsigned value, got %s",
                 str);
        return -1;
    }

    *out_value = (uint16_t) long_value;
    return 0;
}

static int parse_size(const char *str, size_t *out_value) {
    long long_value;
    if (demo_parse_long(str, &long_value) || long_value < 0
#if SIZE_MAX < LONG_MAX
            || long_value > SIZE_MAX
#endif
    ) {
        demo_log(ERROR,
                 "value out of range: expected %d-bit unsigned value, got %s",
                 (int) (CHAR_BIT * sizeof(size_t)), str);
        return -1;
    }

    *out_value = (size_t) long_value;
    return 0;
}

static int parse_double(const char *str, double *out_value) {
    assert(str);
    errno = 0;
    char *endptr = NULL;
    *out_value = strtod(str, &endptr);
    if (!*str || isspace((unsigned char) *str) || errno || !endptr || *endptr) {
        return -1;
    }
    return 0;
}

static int parse_hexstring(cmdline_args_t *cmdline_args,
                           const char *str,
                           uint8_t **out,
                           size_t *out_size) {
    if (!str) {
        return -1;
    }

    size_t length = strlen(str);
    if (length % 2 || !length) {
        return -1;
    }
    if (*out) {
        return -1;
    }
    AVS_LIST(anjay_demo_allocated_buffer_t) buffer = (AVS_LIST(
            anjay_demo_allocated_buffer_t)) AVS_LIST_NEW_BUFFER(length / 2);
    if (!buffer) {
        return -1;
    }
    *out = (uint8_t *) buffer;
    *out_size = 0;
    const char *curr = str;
    uint8_t *data = *out;
    while (*curr) {
        unsigned value;
        if (sscanf(curr, "%2x", &value) != 1 || (uint8_t) value != value) {
            AVS_LIST_DELETE(&buffer);
            return -1;
        }
        *data++ = (uint8_t) value;
        curr += 2;
    }
    *out_size = length / 2;
    AVS_LIST_INSERT(&cmdline_args->allocated_buffers, buffer);
    return 0;
}

static void build_getopt_string(const struct option *options,
                                char *buffer,
                                size_t buffer_size) {
    const struct option *curr_opt = options;
    char *getopt_string_ptr = buffer;

    memset(buffer, 0, buffer_size);

    while (curr_opt->val != 0) {
        if (curr_opt->val > UCHAR_MAX) {
            curr_opt++;
            continue;
        }

        assert(getopt_string_ptr - buffer < (ptrdiff_t) buffer_size - 1);
        *getopt_string_ptr++ = (char) curr_opt->val;

        int colons = curr_opt->has_arg;
        assert(colons >= 0 && colons <= 2); // 2 colons signify optional arg
        while (colons-- > 0) {
            assert(getopt_string_ptr - buffer < (ptrdiff_t) buffer_size - 1);
            *getopt_string_ptr++ = ':';
        }

        ++curr_opt;
    }
}

static int clone_buffer(cmdline_args_t *cmdline_args,
                        uint8_t **out,
                        size_t *out_size,
                        const void *src,
                        size_t src_size) {
    AVS_LIST(anjay_demo_allocated_buffer_t) buffer = (AVS_LIST(
            anjay_demo_allocated_buffer_t)) AVS_LIST_NEW_BUFFER(src_size);
    if (!buffer) {
        return -1;
    }
    *out = (uint8_t *) buffer;
    *out_size = src_size;
    memcpy((void *) buffer, src, src_size);
    AVS_LIST_INSERT(&cmdline_args->allocated_buffers, buffer);
    return 0;
}

static int load_buffer_from_file(cmdline_args_t *cmdline_args,
                                 uint8_t **out,
                                 size_t *out_size,
                                 const char *filename) {
    AVS_LIST(anjay_demo_allocated_buffer_t) buffer = NULL;
    FILE *f = fopen(filename, "rb");
    if (!f) {
        return -1;
    }
    int result = -1;
    long size;
    if (fseek(f, 0, SEEK_END)) {
        goto finish;
    }
    size = ftell(f);
    if (size < 0 || (unsigned long) size > SIZE_MAX || fseek(f, 0, SEEK_SET)) {
        goto finish;
    }
    if (!(*out_size = (size_t) size)) {
        *out = NULL;
    } else {
        if (!(buffer = (AVS_LIST(anjay_demo_allocated_buffer_t))
                      AVS_LIST_NEW_BUFFER(*out_size))) {
            goto finish;
        }
        *out = (uint8_t *) buffer;
        if (fread(*out, *out_size, 1, f) != 1) {
            AVS_LIST_DELETE(&buffer);
            *out = NULL;
            goto finish;
        }
    }
    result = 0;
    if (buffer) {
        AVS_LIST_INSERT(&cmdline_args->allocated_buffers, buffer);
    }
finish:
    fclose(f);
    return result;
}

#ifdef ANJAY_WITH_LWM2M11
static int parse_lwm2m_version(const char *str,
                               anjay_lwm2m_version_t *out_version) {
    assert(str);
    if (strcmp(str, "1.0") == 0) {
        *out_version = ANJAY_LWM2M_VERSION_1_0;
        return 0;
    } else if (strcmp(str, "1.1") == 0) {
        *out_version = ANJAY_LWM2M_VERSION_1_1;
        return 0;
    }
#    ifdef ANJAY_WITH_LWM2M12
    else if (strcmp(str, "1.2") == 0) {
        *out_version = ANJAY_LWM2M_VERSION_1_2;
        return 0;
    }
#    endif // ANJAY_WITH_LWM2M12
    else {
        demo_log(ERROR, "Invalid LwM2M version: %s", str);
        return -1;
    }
}
#endif // ANJAY_WITH_LWM2M11

int demo_parse_argv(cmdline_args_t *parsed_args, int argc, char *argv[]) {
    static const char DEFAULT_CERT_FILE[] = "../certs/client.crt.der";
    static const char DEFAULT_KEY_FILE[] = "../certs/client.key.der";
    const char *last_arg0_slash = strrchr(argv[0], '/');
    size_t arg0_prefix_length =
            (size_t) (last_arg0_slash ? (last_arg0_slash - argv[0] + 1) : 0);
    bool identity_set, key_set;
    int num_servers = 0;

    const struct option options[] = {
    // clang-format off
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
        { "access-entry",                  required_argument, 0, 'a' },
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
#ifdef ANJAY_WITH_BOOTSTRAP
        { "bootstrap",                     optional_argument, 0, 'b' },
        { "bootstrap-holdoff",             required_argument, 0, 'H' },
        { "bootstrap-timeout",             required_argument, 0, 'T' },
#endif // ANJAY_WITH_BOOTSTRAP
        { "endpoint-name",                 required_argument, 0, 'e' },
        { "help",                          optional_argument, 0, 'h' },
#ifndef _WIN32
        { "disable-stdin",                 no_argument,       0, 't' },
#endif // _WIN32
        { "lifetime",                      required_argument, 0, 'l' },
        { "stored-notification-limit",     required_argument, 0, 'L' },
        { "port",                          required_argument, 0, 'p' },
        { "identity",                      required_argument, 0, 'i' },
        { "client-cert-file",              required_argument, 0, 'C' },
        { "key",                           required_argument, 0, 'k' },
        { "key-file",                      required_argument, 0, 'K' },
        { "server-public-key-file",        required_argument, 0, 'P' },
        { "binding",                       required_argument, 0, 'q' },
        { "security-mode",                 required_argument, 0, 's' },
        { "server-uri",                    required_argument, 0, 'u' },
        { "security-iid",                  required_argument, 0, 'D' },
        { "server-iid",                    required_argument, 0, 'd' },
        { "inbuf-size",                    required_argument, 0, 'I' },
        { "outbuf-size",                   required_argument, 0, 'O' },
        { "cache-size",                    required_argument, 0, '$' },
        { "confirmable-notifications",     no_argument,       0, 'N' },
#ifdef ANJAY_WITH_LWM2M11
        { "minimum-version",               required_argument, 0, 'v' },
        { "maximum-version",               required_argument, 0, 'V' },
#endif // ANJAY_WITH_LWM2M11
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { "delayed-upgrade-result",        required_argument, 0, 'r' },
#   if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "fw-updated-marker-path",        required_argument, 0, 256 },
#   endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "fw-cert-file",                  required_argument, 0, 257 },
        { "fw-cert-path",                  required_argument, 0, 258 },
        { "fw-psk-identity",               required_argument, 0, 259 },
        { "fw-psk-key",                    required_argument, 0, 260 },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#if defined(ANJAY_WITH_ATTR_STORAGE)                  \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "legacy-attribute-storage-persistence-file", required_argument, 0, 261 },
#endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE)
#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        { "factory-provisioning-file",     required_argument, 0, 'F' },
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        { "ack-random-factor",             required_argument, 0, 267 },
        { "ack-timeout",                   required_argument, 0, 268 },
        { "max-retransmit",                required_argument, 0, 269 },
        { "dtls-hs-retry-wait-min",        required_argument, 0, 270 },
        { "dtls-hs-retry-wait-max",        required_argument, 0, 271 },
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { "fwu-ack-random-factor",         required_argument, 0, 272 },
        { "fwu-ack-timeout",               required_argument, 0, 273 },
        { "fwu-max-retransmit",            required_argument, 0, 274 },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
        { "prefer-hierarchical-formats",   no_argument,       0, 275 },
#ifdef ANJAY_WITH_LWM2M11
        { "sni",                           required_argument, 0, 276 },
#endif // ANJAY_WITH_LWM2M11
        { "use-connection-id",             no_argument,       0, 277 },
        { "ciphersuites",                  required_argument, 0, 278 },
#ifdef ANJAY_WITH_LWM2M11
        { "retry-count",                   required_argument, 0, 279 },
        { "retry-timer",                   required_argument, 0, 280 },
        { "sequence-retry-count",          required_argument, 0, 281 },
        { "sequence-delay-timer",          required_argument, 0, 282 },
#endif // ANJAY_WITH_LWM2M11
        { "prefer-same-socket-downloads",  no_argument,       0, 283 },
        { "nstart",                        required_argument, 0, 284 },
#if defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
        { "fw-update-use-send",            no_argument,       0, 287 },
#endif // defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
#ifdef ANJAY_WITH_LWM2M11
        { "pkix-trust-store",              required_argument, 0, 288 },
#endif // ANJAY_WITH_LWM2M11
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
        { "legacy-dm-persistence-file",    required_argument, 0, 289 },
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
        { "use-external-security-info",    no_argument,       0, 298 },
#endif // ANJAY_WITH_SECURITY_STRUCTURED
#ifdef ANJAY_WITH_LWM2M11
        { "rebuild-client-cert-chain",     no_argument,       0, 299 },
#endif // ANJAY_WITH_LWM2M11
        { "alternative-logger",            no_argument,       0, 306 },
        { "identity-as-string",            required_argument, 0, 307 },
        { "key-as-string",                 required_argument, 0, 308 },
        { "tls-version",                   required_argument, 0, 317 },
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        { "tcp-request-timeout",           required_argument, 0, 319 },
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        { "update-immediately-on-dm-change", no_argument,     0, 320 },
        { "enable-self-notify",              no_argument,     0, 321 },
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { "afu-original-img-file-path",    required_argument, 0, 322 },
#   if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "afu-marker-path",               required_argument, 0, 323 },
#   endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "afu-cert-file",                 required_argument, 0, 324 },
        { "delayed-afu-result",            required_argument, 0, 325 },
#   if defined(ANJAY_WITH_SEND)
        { "afu-use-send",                  no_argument,       0, 326 },
#   endif // defined(ANJAY_WITH_SEND)
        { "afu-ack-timeout",               required_argument, 0, 327 },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { "start-offline",                 no_argument,       0, 328 },
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { "fw-auto-suspend",               no_argument,       0, 329 },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { "afu-auto-suspend",              no_argument,       0, 330 },
        { "afu-psk-identity",              required_argument, 0, 331 },
        { "afu-psk-key",                   required_argument, 0, 332 },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        { "fwu-tcp-request-timeout",       required_argument, 0, 333 },
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        { "afu-tcp-request-timeout",       required_argument, 0, 334 },
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
        { "delayed-sw-mgmt-result",        required_argument, 0, 335 },
        { "sw-mgmt-terminate-after-downloading", no_argument, 0, 336 },
        { "sw-mgmt-disable-repeated-activation-deactivation", no_argument, 0, 337 },
#   if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "sw-mgmt-persistence-file",      required_argument, 0, 338 },
#   endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
#    ifdef ANJAY_WITH_DOWNLOADER
        { "sw-mgmt-cert-file",             required_argument, 0, 339 },
        { "sw-mgmt-cert-path",             required_argument, 0, 340 },
        { "sw-mgmt-psk-identity",          required_argument, 0, 341 },
        { "sw-mgmt-psk-key",               required_argument, 0, 342 },
        { "sw-mgmt-ack-random-factor",     required_argument, 0, 343 },
        { "sw-mgmt-ack-timeout",           required_argument, 0, 344 },
        { "sw-mgmt-max-retransmit",        required_argument, 0, 345 },
        { "sw-mgmt-auto-suspend",          no_argument,       0, 346 },
        { "sw-mgmt-tcp-request-timeout",   required_argument, 0, 347 },
#    endif // ANJAY_WITH_DOWNLOADER
#endif // ANJAY_WITH_MODULE_SW_MGMT
        { "connection-error-is-registration-failure", no_argument, 0, 348 },
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        { "lwm2m_gateway",                 no_argument,       0, 'g' },
#endif // ANJAY_WITH_LWM2M_GATEWAY
#ifdef ANJAY_WITH_DOWNLOADER
        {"coap-downloader-retry-count", required_argument, 0, 349},
        {"coap-downloader-retry-delay", required_argument, 0, 350},
#endif // ANJAY_WITH_DOWNLOADER
#ifdef ANJAY_WITH_LWM2M11
        {"certificate-usage", required_argument, 0, 351},
#endif // ANJAY_WITH_LWM2M11
#ifdef WITH_DEMO_TRAFFIC_INTERCEPTOR
{ "traffic_interceptor_path", required_argument, 0, 357 },
#endif// WITH_DEMO_TRAFFIC_INTERCEPTOR
#ifdef ANJAY_WITH_LWM2M11
        { "initial-registration-delay-timer", required_argument, 0, 358 },
#endif // ANJAY_WITH_LWM2M11
        { "latitude", required_argument, 0, 360 },
        { "longitude", required_argument, 0, 361 },
        { "mcc", required_argument, 0, 362 },
        { "mnc", required_argument, 0, 363 },
        { "serving-cell-id", required_argument, 0, 364 },
        { "operator-name", required_argument, 0, 365 },
        { "roaming-status", required_argument, 0, 366 },
        { "rsrp", required_argument, 0, 367 },
        { "rsrq", required_argument, 0, 368 },
        { "rssi", required_argument, 0, 369 },
        { "sinr", required_argument, 0, 370 },
        { "lac", required_argument, 0, 371 },
        { "network-bearer", required_argument, 0, 372 },
        { "event-loop-with-error-handling", no_argument, 0, 373 },
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
        { "persistence-dir",               required_argument, 0, 374 },
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) && defined(AVS_COMMONS_STREAM_WITH_FILE)
#if defined(ANJAY_WITH_SECURITY_STRUCTURED) \
        && defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
        { "cert-engine-address",           required_argument, 0, 375 },
#endif // defined(ANJAY_WITH_SECURITY_STRUCTURED) &&
       // defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
        { 0, 0, 0, 0 }
        // clang-format on
    };

    int retval = -1;

    *parsed_args = DEFAULT_CMDLINE_ARGS;

    char *default_cert_path =
            (char *) avs_malloc(arg0_prefix_length + sizeof(DEFAULT_CERT_FILE));
    char *default_key_path =
            (char *) avs_malloc(arg0_prefix_length + sizeof(DEFAULT_KEY_FILE));
    const char *cert_path = default_cert_path;
    const char *key_path = default_key_path;
    const char *server_public_key_path = NULL;
    bool cert_from_engine = false;
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
    bool use_external_security_info = false;
#endif // ANJAY_WITH_SECURITY_STRUCTURED

    if (!default_cert_path || !default_key_path) {
        demo_log(ERROR, "Out of memory");
        goto finish;
    }

    memcpy(default_cert_path, argv[0], arg0_prefix_length);
    strcpy(default_cert_path + arg0_prefix_length, DEFAULT_CERT_FILE);

    memcpy(default_key_path, argv[0], arg0_prefix_length);
    strcpy(default_key_path + arg0_prefix_length, DEFAULT_KEY_FILE);

    char getopt_str[3 * AVS_ARRAY_SIZE(options)];
    build_getopt_string(options, getopt_str, sizeof(getopt_str));

    while (true) {
        int option_index = 0;

        switch (getopt_long(argc, argv, getopt_str, options, &option_index)) {
        case '?':
            demo_log(ERROR, "unrecognized cmdline argument: %s",
                     argv[option_index]);
            goto finish;
        case -1:
            if (optind >= argc) {
                goto process;
            }
            demo_log(ERROR, "unrecognized free argument: %s", argv[optind]);
            goto finish;
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
        case 'a': {
            uint16_t oid;
            uint16_t iid;
            uint16_t ssid;
            uint16_t mask;
            if (sscanf(optarg, "/%" SCNu16 "/%" SCNu16 ",%" SCNu16 ",%" SCNu16,
                       &oid, &iid, &ssid, &mask)
                    != 4) {
                demo_log(ERROR, "insufficient arguments");
                goto finish;
            }
            AVS_LIST(access_entry_t) entry =
                    AVS_LIST_NEW_ELEMENT(access_entry_t);
            if (!entry) {
                goto finish;
            }
            entry->oid = (anjay_oid_t) oid;
            entry->iid = (anjay_iid_t) iid;
            entry->ssid = (anjay_ssid_t) ssid;
            entry->mask = (anjay_access_mask_t) mask;
            AVS_LIST_INSERT(&parsed_args->access_entries, entry);
            break;
        }
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
#ifdef ANJAY_WITH_BOOTSTRAP
        case 'b': {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            parsed_args->connection_args.servers[idx].is_bootstrap = true;
            if (optarg && *optarg) {
                if (strcmp(optarg, "client-initiated-only") == 0) {
                    parsed_args->disable_legacy_server_initiated_bootstrap =
                            true;
                } else {
                    demo_log(ERROR,
                             "Invalid bootstrap optional argument: \"%s\"; "
                             "available options: client-initiated-only",
                             optarg);
                    goto finish;
                }
            }
            break;
        }
        case 'H':
            if (parse_i32(optarg,
                          &parsed_args->connection_args.bootstrap_holdoff_s)) {
                goto finish;
            }
            break;
        case 'T':
            if (parse_i32(optarg,
                          &parsed_args->connection_args.bootstrap_timeout_s)) {
                goto finish;
            }
            break;
#endif // ANJAY_WITH_BOOTSTRAP
        case 'e':
            parsed_args->endpoint_name = optarg;
            break;
        case 'h': {
            if (optarg && *optarg) {
                if (strcmp(optarg, "full") == 0) {
                    print_help_full(options);
                } else {
                    demo_log(ERROR,
                             "Invalid help optional argument: \"%s\"; "
                             "for full help run with --help=full",
                             optarg);
                }
            } else {
                print_help_short(argv[0]);
            }
            goto finish;
        }
#ifndef _WIN32
        case 't':
            parsed_args->disable_stdin = true;
            break;
#endif // _WIN32
        case 'l':
            if (parse_i32(optarg, &parsed_args->connection_args.lifetime)) {
                goto finish;
            }
            break;
        case 'L':
            if (parse_size(optarg, &parsed_args->stored_notification_limit)) {
                goto finish;
            }
            break;
        case 'p': {
            long port;
            if (demo_parse_long(optarg, &port) || port <= 0
                    || port > UINT16_MAX) {
                demo_log(ERROR, "invalid UDP port number: %s", optarg);
                goto finish;
            }

            parsed_args->udp_listen_port = (uint16_t) port;
            break;
        }
        case 'i':
            if (parse_hexstring(parsed_args, optarg,
                                &parsed_args->connection_args
                                         .public_cert_or_psk_identity,
                                &parsed_args->connection_args
                                         .public_cert_or_psk_identity_size)) {
                demo_log(ERROR, "Invalid identity");
                goto finish;
            }
            break;
        case 'C':
            cert_path = optarg;
            break;
        case 'k':
            if (parse_hexstring(
                        parsed_args, optarg,
                        &parsed_args->connection_args.private_cert_or_psk_key,
                        &parsed_args->connection_args
                                 .private_cert_or_psk_key_size)) {
                demo_log(ERROR, "Invalid key");
                goto finish;
            }
            break;
        case 'K':
            key_path = optarg;
            break;
        case 'P':
            server_public_key_path = optarg;
            break;
        case 'q': {
            if (num_servers == 0) {
                demo_log(ERROR, "Undefined server. Use --server-uri/-u first");
                goto finish;
            }
            int idx = num_servers - 1;
            if (parsed_args->connection_args.servers[idx].binding_mode
                    != NULL) {
                demo_log(ERROR,
                         "Binding mode already defined for the current server");
                goto finish;
            }
            parsed_args->connection_args.servers[idx].binding_mode = optarg;
            break;
        }
        case 'D': {
            if (num_servers == 0) {
                demo_log(ERROR, "Undefined server. Use --server-uri/-u first");
                goto finish;
            }
            int idx = num_servers - 1;
            if (parsed_args->connection_args.servers[idx].security_iid
                    != ANJAY_ID_INVALID) {
                demo_log(ERROR, "Security IID already defined");
                goto finish;
            }
            if (parse_u16(optarg,
                          &parsed_args->connection_args.servers[idx]
                                   .security_iid)) {
                goto finish;
            }
            break;
        }
        case 's':
            if (parse_security_mode(
                        optarg, &parsed_args->connection_args.security_mode)) {
                goto finish;
            }
            break;
        case 'd': {
            if (num_servers == 0) {
                demo_log(ERROR, "Undefined server. Use --server-uri/-u first");
                goto finish;
            }
            int idx = num_servers - 1;
            if (parsed_args->connection_args.servers[idx].server_iid
                    != ANJAY_ID_INVALID) {
                demo_log(ERROR, "Server IID already defined");
                goto finish;
            }
            if (parse_u16(optarg,
                          &parsed_args->connection_args.servers[idx]
                                   .server_iid)) {
                goto finish;
            }
            break;
        }
        case 'u': {
            AVS_ASSERT(num_servers < MAX_SERVERS, "Too many servers");
            const server_entry_t *prev_entry = NULL;
            if (num_servers > 0) {
                prev_entry =
                        &parsed_args->connection_args.servers[num_servers - 1];
            }
            server_entry_t *entry =
                    &parsed_args->connection_args.servers[num_servers++];
            if (prev_entry) {
                memcpy(entry, prev_entry, sizeof(*prev_entry));
                entry->security_iid = ANJAY_ID_INVALID;
                entry->server_iid = ANJAY_ID_INVALID;
                entry->binding_mode = NULL;
                entry->is_bootstrap = false;
            }

            entry->uri = optarg;

            break;
        }
        case 'I':
            if (parse_i32(optarg, &parsed_args->inbuf_size)
                    || parsed_args->inbuf_size <= 0) {
                goto finish;
            }
            break;
        case 'O':
            if (parse_i32(optarg, &parsed_args->outbuf_size)
                    || parsed_args->outbuf_size <= 0) {
                goto finish;
            }
            break;
        case '$':
            if (parse_size(optarg, &parsed_args->msg_cache_size)) {
                goto finish;
            }
            break;
        case 'N':
            parsed_args->confirmable_notifications = true;
            break;
#ifdef ANJAY_WITH_LWM2M11
        case 'v':
            if (parse_lwm2m_version(
                        optarg,
                        &parsed_args->lwm2m_version_config.minimum_version)) {
                goto finish;
            }
            break;
        case 'V':
            if (parse_lwm2m_version(
                        optarg,
                        &parsed_args->lwm2m_version_config.maximum_version)) {
                goto finish;
            }
            break;
#endif // ANJAY_WITH_LWM2M11
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        case 'r': {
            int result;
            if (parse_i32(optarg, &result)
                    || result < (int) ANJAY_FW_UPDATE_RESULT_INITIAL
                    || result > (int) ANJAY_FW_UPDATE_RESULT_UNSUPPORTED_PROTOCOL) {
                demo_log(ERROR, "invalid update result value: %s", optarg);
                goto finish;
            }
            parsed_args->fw_update_delayed_result =
                    (anjay_fw_update_result_t) result;
            break;
        }
        case 256:
            parsed_args->fw_updated_marker_path = optarg;
            break;
        case 257: {
            if (parsed_args->fw_security_info.mode
                    != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for firmware upgrade");
                goto finish;
            }

            const avs_net_certificate_info_t cert_info = {
                .server_cert_validation = true,
                .trusted_certs =
                        avs_crypto_certificate_chain_info_from_file(optarg)
            };
            parsed_args->fw_security_info =
                    avs_net_security_info_from_certificates(cert_info);
            break;
        }
        case 258: {
            if (parsed_args->fw_security_info.mode
                    != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for firmware upgrade");
                goto finish;
            }
            const avs_net_certificate_info_t cert_info = {
                .server_cert_validation = true,
                .trusted_certs =
                        avs_crypto_certificate_chain_info_from_path(optarg)
            };
            parsed_args->fw_security_info =
                    avs_net_security_info_from_certificates(cert_info);
            break;
        }
        case 259: {
            if (parsed_args->fw_security_info.mode != AVS_NET_SECURITY_PSK
                    && parsed_args->fw_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for firmware upgrade");
                goto finish;
            }
            if (parsed_args->fw_security_info.mode == AVS_NET_SECURITY_PSK
                    && parsed_args->fw_security_info.data.psk.identity.desc
                                       .source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR, "--fw-psk-identity specified more than once");
                goto finish;
            }
            uint8_t *identity_buf = NULL;
            size_t identity_size = 0;
            if (parse_hexstring(parsed_args, optarg, &identity_buf,
                                &identity_size)) {
                demo_log(ERROR, "Invalid PSK identity for firmware upgrade");
                goto finish;
            }
            parsed_args->fw_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->fw_security_info.data.psk.identity =
                    avs_crypto_psk_identity_info_from_buffer(identity_buf,
                                                             identity_size);
            break;
        }
        case 260: {
            if (parsed_args->fw_security_info.mode != AVS_NET_SECURITY_PSK
                    && parsed_args->fw_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for firmware upgrade");
                goto finish;
            }
            if (parsed_args->fw_security_info.mode == AVS_NET_SECURITY_PSK
                    && parsed_args->fw_security_info.data.psk.key.desc.source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR, "--fw-psk-key specified more than once");
                goto finish;
            }
            uint8_t *psk_buf = NULL;
            size_t psk_size = 0;
            if (parse_hexstring(parsed_args, optarg, &psk_buf, &psk_size)) {
                demo_log(ERROR, "Invalid pre-shared key for firmware upgrade");
                goto finish;
            }
            parsed_args->fw_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->fw_security_info.data.psk.key =
                    avs_crypto_psk_key_info_from_buffer(psk_buf, psk_size);
            break;
        }
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#if defined(ANJAY_WITH_ATTR_STORAGE)                    \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
        case 261:
            parsed_args->legacy_attr_storage_file = optarg;
            break;
#endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE)
#ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        case 'F':
            if (!optarg || strlen(optarg) < 1) {
                goto finish;
            }
            parsed_args->provisioning_file = optarg;
            break;
#endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
        case 267:
            if (parse_double(optarg,
                             &parsed_args->tx_params.ack_random_factor)) {
                demo_log(ERROR, "Expected ACK_RANDOM_FACTOR to be a floating "
                                "point number");
                goto finish;
            }
            break;
        case 268: {
            double ack_timeout_s;
            if (parse_double(optarg, &ack_timeout_s)) {
                demo_log(ERROR,
                         "Expected ACK_TIMEOUT to be a floating point number");
                goto finish;
            }
            parsed_args->tx_params.ack_timeout =
                    avs_time_duration_from_fscalar(ack_timeout_s, AVS_TIME_S);
            break;
        }
        case 269: {
            uint32_t max_retransmit;
            if (parse_u32(optarg, &max_retransmit)) {
                demo_log(ERROR, "Expected MAX_RETRANSMIT to be an unsigned "
                                "integer");
                goto finish;
            }
            parsed_args->tx_params.max_retransmit = (unsigned) max_retransmit;
            break;
        }
        case 270: {
            double min_wait_s;
            if (parse_double(optarg, &min_wait_s) || min_wait_s <= 0) {
                demo_log(ERROR, "Expected DTLS_HS_RETRY_WAIT_MIN > 0");
                goto finish;
            }
            parsed_args->dtls_hs_tx_params.min =
                    avs_time_duration_from_fscalar(min_wait_s, AVS_TIME_S);
            break;
        }
        case 271: {
            double max_wait_s;
            if (parse_double(optarg, &max_wait_s) || max_wait_s <= 0) {
                demo_log(ERROR, "Expected DTLS_HS_RETRY_WAIT_MAX > 0");
                goto finish;
            }
            parsed_args->dtls_hs_tx_params.max =
                    avs_time_duration_from_fscalar(max_wait_s, AVS_TIME_S);
            break;
        }
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        case 272:
            if (parse_double(optarg,
                             &parsed_args->fwu_tx_params.ack_random_factor)) {
                demo_log(ERROR, "Expected ACK_RANDOM_FACTOR to be a floating "
                                "point number");
                goto finish;
            }
            parsed_args->fwu_tx_params_modified = true;
            break;
        case 273: {
            double ack_timeout_s;
            if (parse_double(optarg, &ack_timeout_s)) {
                demo_log(ERROR,
                         "Expected ACK_TIMEOUT to be a floating point number");
                goto finish;
            }
            parsed_args->fwu_tx_params.ack_timeout =
                    avs_time_duration_from_fscalar(ack_timeout_s, AVS_TIME_S);
            parsed_args->fwu_tx_params_modified = true;
            break;
        }
        case 274: {
            uint32_t max_retransmit;
            if (parse_u32(optarg, &max_retransmit)) {
                demo_log(ERROR, "Expected MAX_RETRANSMIT to be an unsigned "
                                "integer");
                goto finish;
            }
            parsed_args->fwu_tx_params.max_retransmit =
                    (unsigned) max_retransmit;
            parsed_args->fwu_tx_params_modified = true;
            break;
        }
#endif // ANJAY_WITH_MODULE_FW_UPDATE
        case 275:
            parsed_args->prefer_hierarchical_formats = true;
            break;
#ifdef ANJAY_WITH_LWM2M11
        case 276: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            parsed_args->connection_args.servers[idx].sni = optarg;
            break;
        }
#endif // ANJAY_WITH_LWM2M11
        case 277:
            parsed_args->use_connection_id = true;
            break;
        case 278: {
            char *saveptr = NULL;
            char *str = optarg;
            const char *token;
            while ((token = avs_strtok(str, ",", &saveptr))) {
                uint32_t *reallocated = (uint32_t *) avs_realloc(
                        parsed_args->default_ciphersuites,
                        sizeof(*parsed_args->default_ciphersuites)
                                * ++parsed_args->default_ciphersuites_count);
                if (!reallocated) {
                    demo_log(ERROR, "Out of memory");
                    goto finish;
                }
                parsed_args->default_ciphersuites = reallocated;
                if (parse_u32(token,
                              &parsed_args->default_ciphersuites
                                       [parsed_args->default_ciphersuites_count
                                        - 1])) {
                    demo_log(ERROR, "Invalid ciphersuite ID: %s", token);
                    goto finish;
                }
                str = NULL;
            }
            break;
        }
#ifdef ANJAY_WITH_LWM2M11
        case 279: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            if (parse_u32(optarg, &parsed_args->connection_args.servers[idx]
                                           .retry_count)) {
                demo_log(ERROR, "Invalid Retry Count value: %s", optarg);
                goto finish;
            }
            break;
        }
        case 280: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            if (parse_u32(optarg, &parsed_args->connection_args.servers[idx]
                                           .retry_timer)) {
                demo_log(ERROR, "Invalid Retry Timer value: %s", optarg);
                goto finish;
            }
            break;
        }
        case 281: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            if (parse_u32(optarg, &parsed_args->connection_args.servers[idx]
                                           .sequence_retry_count)) {
                demo_log(ERROR, "Invalid Sequence Retry Count value: %s",
                         optarg);
                goto finish;
            }
            break;
        }
        case 282: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            if (parse_u32(optarg, &parsed_args->connection_args.servers[idx]
                                           .sequence_delay_timer)) {
                demo_log(ERROR, "Invalid Sequence Delay Timer value: %s",
                         optarg);
                goto finish;
            }
            break;
        }
#endif // ANJAY_WITH_LWM2M11
        case 283:
            parsed_args->prefer_same_socket_downloads = true;
            break;
        case 284:
            if (parse_size(optarg, &parsed_args->tx_params.nstart)) {
                demo_log(ERROR,
                         "Invalid NSTART value, expected non-negative integer, "
                         "got %s",
                         optarg);
                goto finish;
            }
            break;
#if defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
        case 287:
            parsed_args->fw_update_use_send = true;
            break;
#endif // defined(ANJAY_WITH_SEND) && defined(ANJAY_WITH_MODULE_FW_UPDATE)
#ifdef ANJAY_WITH_LWM2M11
        case 288:
            parsed_args->pkix_trust_store = optarg;
            break;
#endif // ANJAY_WITH_LWM2M11
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)    \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
        case 289:
            parsed_args->legacy_dm_persistence_file = optarg;
            break;
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
        case 298:
            use_external_security_info = true;
            break;
#endif // ANJAY_WITH_SECURITY_STRUCTURED
#ifdef ANJAY_WITH_LWM2M11
        case 299:
            parsed_args->rebuild_client_cert_chain = true;
            break;
#endif // ANJAY_WITH_LWM2M11
        case 306:
            parsed_args->alternative_logger = true;
            break;
        case 307: {
            const size_t identity_length = optarg ? strlen(optarg) : 0;
            if (parsed_args->connection_args.public_cert_or_psk_identity != NULL
                    || identity_length == 0) {
                demo_log(ERROR, "Invalid identity, either identity was set "
                                "twice or empty parameter was passed");
                goto finish;
            }
            if (clone_buffer(parsed_args,
                             &parsed_args->connection_args
                                      .public_cert_or_psk_identity,
                             &parsed_args->connection_args
                                      .public_cert_or_psk_identity_size,
                             optarg, identity_length)) {
                retval = -ENOMEM;
                demo_log(ERROR,
                         "Error copying identity string, out of memory?");
                goto finish;
            }
            break;
        }
        case 308: {
            const size_t key_length = optarg ? strlen(optarg) : 0;
            if (parsed_args->connection_args.private_cert_or_psk_key != NULL
                    || key_length == 0) {
                demo_log(ERROR, "Invalid key, either key was set "
                                "twice or empty parameter was passed");
                goto finish;
            }
            if (clone_buffer(
                        parsed_args,
                        &parsed_args->connection_args.private_cert_or_psk_key,
                        &parsed_args->connection_args
                                 .private_cert_or_psk_key_size,
                        optarg, key_length)) {
                retval = -ENOMEM;
                demo_log(ERROR, "Error copying key string, out of memory?");
                goto finish;
            }
            break;
        }
            // ANJAY_WITH_EST_ENGINE_SUPPORT
        case 317:
            if (parse_tls_version(optarg, &parsed_args->dtls_version)) {
                goto finish;
            }
            break;
#if defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        case 319: {
            double tcp_request_timeout;
            if (parse_double(optarg, &tcp_request_timeout)) {
                demo_log(ERROR, "Expected TCP request timeout to be a floating "
                                "point number");
                goto finish;
            }
            parsed_args->tcp_request_timeout =
                    avs_time_duration_from_fscalar(tcp_request_timeout,
                                                   AVS_TIME_S);
            break;
        }
#endif // defined(ANJAY_WITH_LWM2M11) && defined(WITH_AVS_COAP_TCP)
        case 320:
            parsed_args->update_immediately_on_dm_change = true;
            break;
        case 321:
            parsed_args->enable_self_notify = true;
            break;
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        case 322:
            parsed_args->original_img_file_path = optarg;
            break;
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
        case 323:
            parsed_args->advanced_fw_updated_marker_path = optarg;
            break;
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
        case 324: {
            if (parsed_args->advanced_fw_security_info.mode
                    != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for advanced firmware upgrade");
                goto finish;
            }
            const avs_net_certificate_info_t cert_info = {
                .server_cert_validation = true,
                .trusted_certs =
                        avs_crypto_certificate_chain_info_from_file(optarg)
            };
            parsed_args->advanced_fw_security_info =
                    avs_net_security_info_from_certificates(cert_info);
            break;
        }
        case 325: {
            int result;
            if (parse_i32(optarg, &result)
                    || result < (int) ANJAY_ADVANCED_FW_UPDATE_RESULT_INITIAL
                    || result > (int) ANJAY_ADVANCED_FW_UPDATE_RESULT_UNSUPPORTED_PROTOCOL) {
                demo_log(ERROR, "invalid update result value: %s", optarg);
                goto finish;
            }
            parsed_args->advanced_fw_update_delayed_result =
                    (anjay_advanced_fw_update_result_t) result;
            break;
        }
#    ifdef ANJAY_WITH_SEND
        case 326:
            parsed_args->advanced_fw_update_use_send = true;
            break;
#    endif // ANJAY_WITH_SEND
        case 327: {
            double ack_timeout_s;
            if (parse_double(optarg, &ack_timeout_s)) {
                demo_log(ERROR,
                         "Expected ACK_TIMEOUT to be a floating point number");
                goto finish;
            }
            parsed_args->advanced_fwu_tx_params.ack_timeout =
                    avs_time_duration_from_fscalar(ack_timeout_s, AVS_TIME_S);
            parsed_args->advanced_fwu_tx_params_modified = true;
            break;
        }
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        case 328:
            parsed_args->start_offline = true;
            break;
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        case 329:
            parsed_args->fw_update_auto_suspend = true;
            break;
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        case 330:
            parsed_args->advanced_fw_update_auto_suspend = true;
            break;
        case 331: {
            if (parsed_args->advanced_fw_security_info.mode
                            != AVS_NET_SECURITY_PSK
                    && parsed_args->advanced_fw_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for advanced firmware upgrade");
                goto finish;
            }
            if (parsed_args->advanced_fw_security_info.mode
                            == AVS_NET_SECURITY_PSK
                    && parsed_args->advanced_fw_security_info.data.psk.identity
                                       .desc.source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR, "--afu-psk-identity specified more than once");
                goto finish;
            }
            uint8_t *identity_buf = NULL;
            size_t identity_size = 0;
            if (parse_hexstring(parsed_args, optarg, &identity_buf,
                                &identity_size)) {
                demo_log(ERROR,
                         "Invalid PSK identity for advanced firmware upgrade");
                goto finish;
            }
            parsed_args->advanced_fw_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->advanced_fw_security_info.data.psk.identity =
                    avs_crypto_psk_identity_info_from_buffer(identity_buf,
                                                             identity_size);
            break;
        }
        case 332: {
            if (parsed_args->advanced_fw_security_info.mode
                            != AVS_NET_SECURITY_PSK
                    && parsed_args->advanced_fw_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for advanced firmware upgrade");
                goto finish;
            }
            if (parsed_args->advanced_fw_security_info.mode
                            == AVS_NET_SECURITY_PSK
                    && parsed_args->advanced_fw_security_info.data.psk.key.desc
                                       .source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR, "--afu-psk-key specified more than once");
                goto finish;
            }
            uint8_t *psk_buf = NULL;
            size_t psk_size = 0;
            if (parse_hexstring(parsed_args, optarg, &psk_buf, &psk_size)) {
                demo_log(
                        ERROR,
                        "Invalid pre-shared key for advanced firmware upgrade");
                goto finish;
            }
            parsed_args->advanced_fw_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->advanced_fw_security_info.data.psk.key =
                    avs_crypto_psk_key_info_from_buffer(psk_buf, psk_size);
            break;
        }
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
        case 333: {
            double timeout_s;
            if (parse_double(optarg, &timeout_s) || !isfinite(timeout_s)
                    || timeout_s <= 0.0) {
                demo_log(ERROR, "Expected TCP request timeout to be a positive "
                                "floating point number");
                goto finish;
            }
            parsed_args->fwu_tcp_request_timeout =
                    avs_time_duration_from_fscalar(timeout_s, AVS_TIME_S);
            break;
        }
#endif // ANJAY_WITH_MODULE_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
        case 334: {
            double timeout_s;
            if (parse_double(optarg, &timeout_s) || !isfinite(timeout_s)
                    || timeout_s <= 0.0) {
                demo_log(ERROR, "Expected TCP request timeout to be a positive "
                                "floating point number");
                goto finish;
            }
            parsed_args->advanced_fwu_tcp_request_timeout =
                    avs_time_duration_from_fscalar(timeout_s, AVS_TIME_S);
            break;
        }
#endif // ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE
#ifdef ANJAY_WITH_MODULE_SW_MGMT
        case 335: {
            uint16_t result;
            if (parse_u16(optarg, &result) || (result != 0 && result != 1)) {
                demo_log(ERROR, "invalid install result value: %s", optarg);
                goto finish;
            }
            parsed_args->sw_mgmt_delayed_first_instance_install_result =
                    (uint8_t) result;
            break;
        }
        case 336: {
            parsed_args->sw_mgmt_terminate_after_downloading = true;
            break;
        }
        case 337: {
            parsed_args->sw_mgmt_disable_repeated_activation_deactivation =
                    true;
            break;
        }
#    if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
            && defined(AVS_COMMONS_STREAM_WITH_FILE)
        case 338: {
            parsed_args->sw_mgmt_persistence_file = optarg;
            break;
        }
#    endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)
#    ifdef ANJAY_WITH_DOWNLOADER
        case 339: {
            if (parsed_args->sw_mgmt_security_info.mode
                    != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for software managment");
                goto finish;
            }

            const avs_net_certificate_info_t cert_info = {
                .server_cert_validation = true,
                .trusted_certs =
                        avs_crypto_certificate_chain_info_from_file(optarg)
            };
            parsed_args->sw_mgmt_security_info =
                    avs_net_security_info_from_certificates(cert_info);
            break;
        }
        case 340: {
            if (parsed_args->sw_mgmt_security_info.mode
                    != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for software managment");
                goto finish;
            }
            const avs_net_certificate_info_t cert_info = {
                .server_cert_validation = true,
                .trusted_certs =
                        avs_crypto_certificate_chain_info_from_path(optarg)
            };
            parsed_args->sw_mgmt_security_info =
                    avs_net_security_info_from_certificates(cert_info);
            break;
        }
        case 341: {
            if (parsed_args->sw_mgmt_security_info.mode != AVS_NET_SECURITY_PSK
                    && parsed_args->sw_mgmt_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for software managment");
                goto finish;
            }
            if (parsed_args->sw_mgmt_security_info.mode == AVS_NET_SECURITY_PSK
                    && parsed_args->sw_mgmt_security_info.data.psk.identity.desc
                                       .source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR,
                         "--sw-mgmt-psk-identity specified more than once");
                goto finish;
            }
            uint8_t *identity_buf = NULL;
            size_t identity_size = 0;
            if (parse_hexstring(parsed_args, optarg, &identity_buf,
                                &identity_size)) {
                demo_log(ERROR, "Invalid PSK identity for software managment");
                goto finish;
            }
            parsed_args->sw_mgmt_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->sw_mgmt_security_info.data.psk.identity =
                    avs_crypto_psk_identity_info_from_buffer(identity_buf,
                                                             identity_size);
            break;
        }
        case 342: {
            if (parsed_args->sw_mgmt_security_info.mode != AVS_NET_SECURITY_PSK
                    && parsed_args->sw_mgmt_security_info.mode
                                   != (avs_net_security_mode_t) -1) {
                demo_log(ERROR, "Multiple incompatible security information "
                                "specified for software managment");
                goto finish;
            }
            if (parsed_args->sw_mgmt_security_info.mode == AVS_NET_SECURITY_PSK
                    && parsed_args->sw_mgmt_security_info.data.psk.key.desc
                                       .source
                                   != AVS_CRYPTO_DATA_SOURCE_EMPTY) {
                demo_log(ERROR, "--sw-mgmt-psk-key specified more than once");
                goto finish;
            }
            uint8_t *psk_buf = NULL;
            size_t psk_size = 0;
            if (parse_hexstring(parsed_args, optarg, &psk_buf, &psk_size)) {
                demo_log(ERROR,
                         "Invalid pre-shared key for software managment");
                goto finish;
            }
            parsed_args->sw_mgmt_security_info.mode = AVS_NET_SECURITY_PSK;
            parsed_args->sw_mgmt_security_info.data.psk.key =
                    avs_crypto_psk_key_info_from_buffer(psk_buf, psk_size);
            break;
        }
        case 343:
            if (parse_double(
                        optarg,
                        &parsed_args->sw_mgmt_tx_params.ack_random_factor)) {
                demo_log(ERROR, "Expected ACK_RANDOM_FACTOR to be a floating "
                                "point number");
                goto finish;
            }
            parsed_args->sw_mgmt_tx_params_modified = true;
            break;
        case 344: {
            double ack_timeout_s;
            if (parse_double(optarg, &ack_timeout_s)) {
                demo_log(ERROR,
                         "Expected ACK_TIMEOUT to be a floating point number");
                goto finish;
            }
            parsed_args->sw_mgmt_tx_params.ack_timeout =
                    avs_time_duration_from_fscalar(ack_timeout_s, AVS_TIME_S);
            parsed_args->sw_mgmt_tx_params_modified = true;
            break;
        }
        case 345: {
            uint32_t max_retransmit;
            if (parse_u32(optarg, &max_retransmit)) {
                demo_log(ERROR, "Expected MAX_RETRANSMIT to be an unsigned "
                                "integer");
                goto finish;
            }
            parsed_args->sw_mgmt_tx_params.max_retransmit =
                    (unsigned) max_retransmit;
            parsed_args->sw_mgmt_tx_params_modified = true;
            break;
        }
        case 346:
            parsed_args->sw_mgmt_auto_suspend = true;
            break;
        case 347: {
            double timeout_s;
            if (parse_double(optarg, &timeout_s) || !isfinite(timeout_s)
                    || timeout_s <= 0.0) {
                demo_log(ERROR, "Expected TCP request timeout to be a positive "
                                "floating point number");
                goto finish;
            }
            parsed_args->sw_mgmt_tcp_request_timeout =
                    avs_time_duration_from_fscalar(timeout_s, AVS_TIME_S);
            break;
        }
#    endif // ANJAY_WITH_DOWNLOADER
#endif     // ANJAY_WITH_MODULE_SW_MGMT
        case 348:
            parsed_args->connection_error_is_registration_failure = true;
            break;
#ifdef ANJAY_WITH_LWM2M_GATEWAY
        case 'g': {
            parsed_args->lwm2m_gateway_enabled = true;
            break;
        }
#endif // ANJAY_WITH_LWM2M_GATEWAY
#ifdef ANJAY_WITH_DOWNLOADER
        case 349:
            if (parse_size(optarg, &parsed_args->coap_downloader_retry_count)) {
                demo_log(ERROR, "Invalid retry count value: %s", optarg);
                goto finish;
            }
            break;
        case 350: {
            double delay_s;
            if (parse_double(optarg, &delay_s) || !isfinite(delay_s)
                    || delay_s <= 0.0) {
                demo_log(ERROR, "Expected retry delay to be a positive "
                                "floating point number");
                goto finish;
            }
            parsed_args->coap_downloader_retry_delay =
                    avs_time_duration_from_fscalar(delay_s, AVS_TIME_S);
            break;
        }
#endif // ANJAY_WITH_DOWNLOADER
#ifdef ANJAY_WITH_LWM2M11
        case 351: {
            if (num_servers == 0) {
                demo_log(ERROR, "Undefined server. Use --server-uri/-u first");
                goto finish;
            }
            int idx = num_servers - 1;
            if (parse_u16(optarg,
                          &parsed_args->connection_args.servers[idx]
                                   .certificate_usage)) {
                goto finish;
            }
            break;
        }
#endif // ANJAY_WITH_LWM2M11
#ifdef WITH_DEMO_TRAFFIC_INTERCEPTOR
        case 357: {
            parsed_args->traffic_intercept_path = optarg;
            break;
        }
#endif // WITH_DEMO_TRAFFIC_INTERCEPTOR
#ifdef ANJAY_WITH_LWM2M11
        case 358: {
            int idx = num_servers == 0 ? 0 : num_servers - 1;
            if (parse_u32(optarg,
                          &parsed_args->connection_args.servers[idx]
                                   .initial_registration_delay_timer)) {
                demo_log(ERROR,
                         "Invalid Initial Registration Delay Timer value: %s",
                         optarg);
                goto finish;
            }
            break;
        }
#endif // ANJAY_WITH_LWM2M11
        case 360: {
            if (parse_double(optarg, &parsed_args->latitude)) {
                demo_log(ERROR,
                         "Expected LATITUDE to be a floating point number");
                goto finish;
            }
            parsed_args->location_values_provided = true;
            break;
        }
        case 361: {
            if (parse_double(optarg, &parsed_args->longitude)) {
                demo_log(ERROR,
                         "Expected LONGITUDE to be a floating point number");
                goto finish;
            }
            parsed_args->location_values_provided = true;
            break;
        }
        case 362: {
            if (parse_i32(
                        optarg,
                        &parsed_args->cell_connectivity_diagnostics_args.mcc)) {
                demo_log(ERROR, "Expected MCC to be an integer");
                goto finish;
            }
            break;
        }
        case 363: {
            if (parse_i32(
                        optarg,
                        &parsed_args->cell_connectivity_diagnostics_args.mnc)) {
                demo_log(ERROR, "Expected MNC to be an integer");
                goto finish;
            }
            break;
        }
        case 364: {
            if (parse_i32(optarg,
                          &parsed_args->cell_connectivity_diagnostics_args
                                   .serving_cell_id)) {
                demo_log(ERROR, "Expected Serving Cell ID to be an integer");
                goto finish;
            }
            break;
        }
        case 365: {
            if (!optarg || !*optarg) {
                demo_log(ERROR,
                         "Expected Operator Name to be a non-empty string");
                goto finish;
            }
            parsed_args->cell_connectivity_diagnostics_args.operator_name =
                    optarg;
            break;
        }
        case 366: {
            int32_t roaming_status;
            if (parse_i32(optarg, &roaming_status)) {
                demo_log(ERROR, "Expected Roaming Status to be an integer");
                goto finish;
            }
            parsed_args->cell_connectivity_diagnostics_args.roaming_status =
                    (bool) roaming_status;
            break;
        }
        case 367: {
            if (parse_double(optarg,
                             &parsed_args->cell_connectivity_diagnostics_args
                                      .rsrp)) {
                demo_log(ERROR, "Expected RSRP to be a number");
                goto finish;
            }
            break;
        }
        case 368: {
            if (parse_double(optarg,
                             &parsed_args->cell_connectivity_diagnostics_args
                                      .rsrq)) {
                demo_log(ERROR, "Expected RSRQ to be a number");
                goto finish;
            }
            break;
        }
        case 369: {
            if (parse_double(optarg,
                             &parsed_args->cell_connectivity_diagnostics_args
                                      .rssi)) {
                demo_log(ERROR, "Expected RSSI to be a number");
                goto finish;
            }
            break;
        }
        case 370: {
            if (parse_double(optarg,
                             &parsed_args->cell_connectivity_diagnostics_args
                                      .sinr)) {
                demo_log(ERROR, "Expected SINR to be a number");
                goto finish;
            }
            break;
        }
        case 371: {
            if (parse_i32(optarg, &parsed_args->location_area_code)) {
                demo_log(ERROR, "Expected Location Area Code to be an integer");
                goto finish;
            }
            break;
        }
        case 372: {
            if (parse_i32(optarg, &parsed_args->network_bearer)) {
                demo_log(ERROR, "Expected Network Bearer to be an integer");
                goto finish;
            }
            break;
        }
        case 373: {
            parsed_args->event_loop_with_error_handling = true;
            break;
        }
#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
        case 374:
            parsed_args->persistence_dir = optarg;
            break;
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE)
#if defined(ANJAY_WITH_SECURITY_STRUCTURED) \
        && defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
        case 375:
            if (!*optarg || cert_from_engine) {
                demo_log(ERROR,
                         "Expected one non-empty certificate engine address");
                goto finish;
            }
            cert_from_engine = true;
            parsed_args->connection_args.public_cert =
                    avs_crypto_certificate_chain_info_from_engine(optarg);
            break;
#endif // defined(ANJAY_WITH_SECURITY_STRUCTURED) &&
       // defined(AVS_COMMONS_WITH_AVS_CRYPTO_PKI_ENGINE)
        case 0:
            goto process;
        }
    }
process:
    // ANJAY_WITH_EST_ENGINE_SUPPORT
    if (argc <= 1) {
        print_help_short(argv[0]);
        goto finish;
    }

#if defined(WITH_DEMO_USE_STANDALONE_OBJECTS) \
        && defined(AVS_COMMONS_STREAM_WITH_FILE)
#    ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
    if (parsed_args->persistence_dir
#        ifdef ANJAY_WITH_RESTORE_LEGACY_STATE_API
            || parsed_args->legacy_dm_persistence_file
#        endif // ANJAY_WITH_RESTORE_LEGACY_STATE_API
    ) {
        demo_log(ERROR, "Persistence does not support standalone objects");
        goto finish;
    }
#    endif // AVS_COMMONS_WITH_AVS_PERSISTENCE
#    if defined(ANJAY_WITH_ATTR_STORAGE) \
            && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
    if (parsed_args->legacy_attr_storage_file) {
        demo_log(ERROR,
                 "Attribute persistence does not support standalone objects");
        goto finish;
    }
#    endif // defined(ANJAY_WITH_ATTR_STORAGE) &&
           // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
#endif     // defined(WITH_DEMO_USE_STANDALONE_OBJECTS) &&
           // defined(AVS_COMMONS_STREAM_WITH_FILE)

#if defined(AVS_COMMONS_WITH_AVS_PERSISTENCE)    \
        && defined(AVS_COMMONS_STREAM_WITH_FILE) \
        && defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)
    if (!parsed_args->persistence_dir) {
        if (parsed_args->legacy_dm_persistence_file) {
            demo_log(ERROR,
                     "--legacy-dm-persistence-file requires --persistence-dir");
            goto finish;
        }

#    ifdef ANJAY_WITH_ATTR_STORAGE
        if (parsed_args->legacy_attr_storage_file) {
            demo_log(ERROR,
                     "--legacy-attribute-storage-persistence-file requires "
                     "--persistence-dir");
            goto finish;
        }
#    endif // ANJAY_WITH_ATTR_STORAGE
    }
#endif // defined(AVS_COMMONS_WITH_AVS_PERSISTENCE) &&
       // defined(AVS_COMMONS_STREAM_WITH_FILE) &&
       // defined(ANJAY_WITH_RESTORE_LEGACY_STATE_API)

    retval = 0;
    if (!parsed_args->endpoint_name) {
        demo_log(ERROR,
                 "Endpoint name not specified, please use the -e option");
        retval = -1;
    }
    if (num_servers == 0
#ifdef AVS_COMMONS_STREAM_WITH_FILE
#    ifdef AVS_COMMONS_WITH_AVS_PERSISTENCE
            && !parsed_args->persistence_dir
#    endif // AVS_COMMONS_WITH_AVS_PERSISTENCE
#    ifdef ANJAY_WITH_MODULE_FACTORY_PROVISIONING
            && !parsed_args->provisioning_file
#    endif // ANJAY_WITH_MODULE_FACTORY_PROVISIONING
#endif     // AVS_COMMONS_STREAM_WITH_FILE
    ) {
        demo_log(ERROR, "At least one LwM2M Server URI needs to be specified, "
                        "please use the -u option");
        retval = -1;
    }
    for (int i = 0; i < num_servers; ++i) {
        server_entry_t *entry = &parsed_args->connection_args.servers[i];
        entry->id = (anjay_ssid_t) (i + 1);
        if (entry->security_iid == ANJAY_ID_INVALID) {
            entry->security_iid = (anjay_iid_t) entry->id;
        }
        if (entry->server_iid == ANJAY_ID_INVALID) {
            entry->server_iid = (anjay_iid_t) entry->id;
        }
    }
    identity_set =
            !!parsed_args->connection_args.public_cert_or_psk_identity_size;
    key_set = !!parsed_args->connection_args.private_cert_or_psk_key_size;
    if (cert_from_engine
            && (identity_set || cert_path != default_cert_path
                || (parsed_args->connection_args.security_mode
                            != ANJAY_SECURITY_CERTIFICATE
                    && parsed_args->connection_args.security_mode
                               != ANJAY_SECURITY_EST))) {
        demo_log(ERROR,
                 "An engine certificate requires certificate or EST mode "
                 "and cannot be combined with another certificate source");
        retval = -1;
        goto finish;
    }
    if ((identity_set && (cert_path != default_cert_path))
            || (key_set && (key_path != default_key_path))) {
        demo_log(ERROR, "Certificate information cannot be loaded both from "
                        "file and immediate hex data at the same time");
        parsed_args->connection_args.security_mode = ANJAY_SECURITY_NOSEC;
        retval = -1;
    }
    if (parsed_args->connection_args.security_mode == ANJAY_SECURITY_PSK) {
        if (!identity_set
                && clone_buffer(parsed_args,
                                &parsed_args->connection_args
                                         .public_cert_or_psk_identity,
                                &parsed_args->connection_args
                                         .public_cert_or_psk_identity_size,
                                DEFAULT_PSK_IDENTITY,
                                sizeof(DEFAULT_PSK_IDENTITY) - 1)) {
            retval = -1;
        }
        if (!key_set
                && clone_buffer(parsed_args,
                                &parsed_args->connection_args
                                         .private_cert_or_psk_key,
                                &parsed_args->connection_args
                                         .private_cert_or_psk_key_size,
                                DEFAULT_PSK_KEY, sizeof(DEFAULT_PSK_KEY) - 1)) {
            retval = -1;
        }
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
        if (use_external_security_info) {
            // NOTE: psk_identity and psk_key take priority in
            // security_object_reload()
            parsed_args->connection_args
                    .psk_identity = avs_crypto_psk_identity_info_from_buffer(
                    parsed_args->connection_args.public_cert_or_psk_identity,
                    parsed_args->connection_args
                            .public_cert_or_psk_identity_size);
            parsed_args->connection_args
                    .psk_key = avs_crypto_psk_key_info_from_buffer(
                    parsed_args->connection_args.private_cert_or_psk_key,
                    parsed_args->connection_args.private_cert_or_psk_key_size);
        }
#endif // ANJAY_WITH_SECURITY_STRUCTURED
    } else if (parsed_args->connection_args.security_mode
                       == ANJAY_SECURITY_CERTIFICATE
               || parsed_args->connection_args.security_mode
                          == ANJAY_SECURITY_EST) {
        if ((identity_set ^ key_set) && !cert_from_engine) {
            demo_log(ERROR, "Setting public cert but not private cert (and "
                            "other way around) makes little sense");
            retval = -1;
        } else if (!identity_set) {
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
            if (use_external_security_info) {
                if (!cert_from_engine) {
                    parsed_args->connection_args.public_cert =
                            avs_crypto_certificate_chain_info_from_file(
                                    cert_path);
                }
                parsed_args->connection_args.private_key =
                        key_set ? avs_crypto_private_key_info_from_buffer(
                                          parsed_args->connection_args
                                                  .private_cert_or_psk_key,
                                          parsed_args->connection_args
                                                  .private_cert_or_psk_key_size,
                                          NULL)
                                : avs_crypto_private_key_info_from_file(
                                          key_path, NULL);
            } else
#endif // ANJAY_WITH_SECURITY_STRUCTURED
            {
                if (!cert_from_engine
                        && load_buffer_from_file(
                                   parsed_args,
                                   &parsed_args->connection_args
                                            .public_cert_or_psk_identity,
                                   &parsed_args->connection_args
                                            .public_cert_or_psk_identity_size,
                                   cert_path)) {
                    demo_log(ERROR, "Could not load certificate from %s",
                             cert_path);
                    retval = -1;
                }
                if (!key_set
                        && load_buffer_from_file(
                                   parsed_args,
                                   &parsed_args->connection_args
                                            .private_cert_or_psk_key,
                                   &parsed_args->connection_args
                                            .private_cert_or_psk_key_size,
                                   key_path)) {
                    demo_log(ERROR, "Could not load private key from %s",
                             key_path);
                    retval = -1;
                }
            }
        }
#ifdef ANJAY_WITH_SECURITY_STRUCTURED
        else if (use_external_security_info) {
            // NOTE: public_cert and private_key take priority in
            // security_object_reload()
            parsed_args->connection_args.public_cert =
                    avs_crypto_certificate_chain_info_from_buffer(
                            parsed_args->connection_args
                                    .public_cert_or_psk_identity,
                            parsed_args->connection_args
                                    .public_cert_or_psk_identity_size);
            parsed_args->connection_args
                    .private_key = avs_crypto_private_key_info_from_buffer(
                    parsed_args->connection_args.private_cert_or_psk_key,
                    parsed_args->connection_args.private_cert_or_psk_key_size,
                    NULL);
        }
#endif // ANJAY_WITH_SECURITY_STRUCTURED
        if (server_public_key_path
                && load_buffer_from_file(
                           parsed_args,
                           &parsed_args->connection_args.server_public_key,
                           &parsed_args->connection_args.server_public_key_size,
                           server_public_key_path)) {
            demo_log(ERROR, "Could not load server public key from %s",
                     server_public_key_path);
            retval = -1;
        }
    }
#ifdef ANJAY_WITH_MODULE_FW_UPDATE
    if (parsed_args->fw_security_info.mode == AVS_NET_SECURITY_PSK
            && (parsed_args->fw_security_info.data.psk.identity.desc.source
                        == AVS_CRYPTO_DATA_SOURCE_EMPTY
                || parsed_args->fw_security_info.data.psk.key.desc.source
                           == AVS_CRYPTO_DATA_SOURCE_EMPTY)) {
        demo_log(ERROR, "Both identity and key must be provided when using PSK "
                        "for firmware upgrade security");
        retval = -1;
    }
#endif // ANJAY_WITH_MODULE_FW_UPDATE
finish:
    if (retval) {
        // ANJAY_WITH_EST_ENGINE_SUPPORT
        AVS_LIST_CLEAR(&parsed_args->allocated_buffers);
#ifdef ANJAY_WITH_MODULE_ACCESS_CONTROL
        AVS_LIST_CLEAR(&parsed_args->access_entries);
#endif // ANJAY_WITH_MODULE_ACCESS_CONTROL
        avs_free(parsed_args->default_ciphersuites);
        parsed_args->default_ciphersuites = NULL;
    }
    avs_free(default_cert_path);
    avs_free(default_key_path);
    return retval;
}
