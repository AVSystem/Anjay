# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

cmake_minimum_required(VERSION 3.16)

project(anjay C)
set(ANJAY_VERSION "4.0.0" CACHE STRING "Anjay library version")
set(ANJAY_BINARY_VERSION 1.0.0)

set(ANJAY_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(ANJAY_BUILD_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/output")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${ANJAY_BUILD_OUTPUT_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${ANJAY_BUILD_OUTPUT_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${ANJAY_BUILD_OUTPUT_DIR}/lib")

set(CMAKE_USE_RELATIVE_PATHS TRUE)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CheckFunctionExists)

if(WITH_INTEGRATION_TESTS)
    # ensure Python venv is active
    include(cmake/requirePython3venv.cmake)
endif()

# On Linux, one needs to link libdl to use dlsym(). On BSD, it is not necessary,
# and even harmful, since libdl does not exist.
set(CMAKE_REQUIRED_INCLUDES "dlfcn.h")
foreach(lib "" dl)
    message(STATUS "Looking for dlsym() in library: ${lib}")
    set(CMAKE_REQUIRED_LIBRARIES ${lib})

    # check_function_exists caches its result; make sure the check is
    # actually repeated for each lib
    unset(HAVE_DLSYM CACHE)
    check_function_exists(dlsym HAVE_DLSYM)
    set(CMAKE_REQUIRED_LIBRARIES)

    if(HAVE_DLSYM)
        set(DETECTED_DLSYM_LIBRARY "${lib}" CACHE STRING "" FORCE)
        break()
    endif()
endforeach()
set(CMAKE_REQUIRED_INCLUDES)
set(DLSYM_LIBRARY "${DETECTED_DLSYM_LIBRARY}" CACHE STRING "Name of the library containing dlsym() symbol")

include(CMakeDependentOption)
# Shared helper that checks the selected Mbed TLS headers for
# MBEDTLS_USE_PSA_CRYPTO. It is reused here, in avs_commons and in the small
# CMake probe called from devconfig.
include(
    ${CMAKE_CURRENT_LIST_DIR}/deps/avs_commons/cmake/CheckMbedTlsPsaCrypto.cmake)

# compilation flags
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_EXTENSIONS OFF)

option(WITH_EXTRA_WARNINGS "Enable extra compilation warnings" OFF)
if(WITH_EXTRA_WARNINGS)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -pedantic -Wall -Wextra -Winit-self -Wmissing-declarations -Wc++-compat -Wsign-conversion -Wconversion -Wcast-qual -Wvla -Wno-variadic-macros -Wno-long-long -Wshadow")
    if(CMAKE_C_COMPILER_ID MATCHES "GNU")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wjump-misses-init")
    endif()
endif()

include(${CMAKE_CURRENT_LIST_DIR}/deps/avs_commons/cmake/PosixFeatures.cmake)

option(WITH_LIBRARY_SHARED "Compile Anjay as shared library" "${UNIX}")
if(WITH_LIBRARY_SHARED)
    # It is not possible to create a shared library if -fPIC is not enabled for
    # either Anjay or any of its dependencies.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

################# TUNABLES #####################################################

# Following options refer to the payload of plaintext-encoded CoAP packets.
set(MAX_DOUBLE_STRING_SIZE 512 CACHE STRING
    "Maximum supported length (in characters) of a string that can be parsed as a double-precision float value, including trailing nullbyte.")

# CoAP guarantees that Uri-Path/Uri-Query/Location-Path/Location-Query option
# values are at most 255 characters long, so default values will work for all
# CoAP requests. Reducing these values is discouraged.
set(MAX_URI_SEGMENT_SIZE 256 CACHE STRING
    "Maximum supported length (in characters) of a single Uri-Path/Location-Path CoAP option value, including trailing nullbyte.")
set(MAX_URI_QUERY_SEGMENT_SIZE 256 CACHE STRING
    "Maximum supported length (in characters) of a single Uri-Query CoAP option value, including trailing nullbyte.")

set(DTLS_SESSION_BUFFER_SIZE 1024 CACHE STRING
    "Size of the buffer that caches DTLS session information for resumption support.")

set(MAX_OBSERVATION_SERVERS_REPORTED_NUMBER 0 CACHE STRING
    "Maximum number of servers observing a given Resource listed by anjay_resource_observation_status() function.")

set(ANJAY_DEFAULT_SEND_FORMAT AVS_COAP_FORMAT_NONE CACHE STRING
    "Default value of Content-Format used in Send messages. Value AVS_COAP_FORMAT_NONE(65535) means no default value.")

set(MAX_HOLDOFF_TIME 20 CACHE STRING
    "Upper limit for the Hold Off Time for the Bootstrap connection.")

set(HOLDOFF_JITTER_RANDOM_FACTOR 1.5 CACHE STRING
    "Random factor applied to the Hold Off Time for client initiated Bootstrap (delay is multiplied by a random value in [1.0, this value]).")

################# FEATURES THAT REQUIRE LIBRARY CONFIGURATION ##################

option(WITH_AVS_PERSISTENCE "Enable support for persisting objects data" ON)

option(WITH_BOOTSTRAP "Enable LwM2M Bootstrap Interface support" ON)
option(WITHOUT_TLV "Disable support for TLV content format" OFF)
option(WITH_DOWNLOADER "Enable support for downloader API" ON)
cmake_dependent_option(WITH_HTTP_DOWNLOAD "Enable support for HTTP(S) downloads" OFF "WITH_DOWNLOADER" OFF)
option(WITH_LWM2M11 "Enable support for LwM2M 1.1" ON)
cmake_dependent_option(WITH_LWM2M12 "Enable support for LwM2M 1.2 features" ON "WITH_LWM2M11" OFF)
# NOTE: WITH_EST is moved below due to dependencies

set(THREAD_SAFETY_DEFAULT OFF)
if(WIN32 OR UNIX)
    set(THREAD_SAFETY_DEFAULT ON)
endif()

option(WITH_THREAD_SAFETY "Enable guarding of all accesses to anjay_t with a mutex" "${THREAD_SAFETY_DEFAULT}")

################# LIBRARIES ####################################################

# avs_commons required components.
set(AVS_COMMONS_COMPONENTS algorithm crypto list buffer net sched stream stream_net url utils compat_threading)
if(WITH_HTTP_DOWNLOAD)
    list(APPEND AVS_COMMONS_COMPONENTS http)
endif()
if(WITH_AVS_PERSISTENCE)
    list(APPEND AVS_COMMONS_COMPONENTS persistence)
endif()
if(WITH_MODULE_sim_bootstrap)
    list(APPEND AVS_COMMONS_COMPONENTS stream_md5)
endif()
if(NOT DEFINED WITH_AVS_RBTREE OR WITH_AVS_RBTREE)
    set(WITH_AVS_RBTREE ON CACHE INTERNAL "")
endif()

set(AVS_COMMONS_LIBRARIES)
foreach(_component ${AVS_COMMONS_COMPONENTS})
    string(TOUPPER ${_component} _component_uppercase)

    # Enable compilation of each component.
    set(WITH_AVS_${_component_uppercase} ON CACHE INTERNAL "")

    # And mark it as a weak dependency.
    list(APPEND AVS_COMMONS_LIBRARIES avs_${_component})
endforeach()

option(WITH_LOCAL_AVS_COMMONS "Use locally installed avs_commons libraries" OFF)

if(WITH_LOCAL_AVS_COMMONS)
    # WITH_TEST is also defined in Commons
    # it defaults to ON there, but if we have external avs_commons, let's better not depend on avs_unit by default
    cmake_dependent_option(WITH_TEST "Enable Anjay tests" OFF WITH_AVS_UNIT OFF)
    if(WITH_TEST)
        set(AVS_COMMONS_COMPONENTS ${AVS_COMMONS_COMPONENTS} unit)

        find_program(VALGRIND_EXECUTABLE valgrind)
        cmake_dependent_option(WITH_VALGRIND "Enable usage of valgrind during unit and integration tests" OFF "VALGRIND_EXECUTABLE" OFF)
    endif()
    find_package(avs_commons COMPONENTS ${AVS_COMMONS_COMPONENTS} REQUIRED)

    function(read_avs_commons_compile_time_option OPTION_NAME)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/avs_commons_check.c
             "#include <avsystem/commons/avs_commons_config.h>\nint main() {\n#ifndef ${OPTION_NAME}\nint error[-1];\n#endif\nreturn 0; }\n")
        get_target_property(INCLUDE_DIRS avs_utils INTERFACE_INCLUDE_DIRECTORIES)
        try_compile(OPTION_VALUE
                    ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp
                    ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/avs_commons_check.c
                    CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${INCLUDE_DIRS}")
        set(${OPTION_NAME} ${OPTION_VALUE} CACHE INTERNAL "")
    endfunction()

    read_avs_commons_compile_time_option(AVS_COMMONS_HAVE_VISIBILITY)
    read_avs_commons_compile_time_option(AVS_COMMONS_STREAM_WITH_FILE)
    set(WITH_AVS_STREAM_FILE "${AVS_COMMONS_STREAM_WITH_FILE}")
    read_avs_commons_compile_time_option(AVS_COMMONS_SCHED_THREAD_SAFE)
    set(WITH_SCHEDULER_THREAD_SAFE "${AVS_COMMONS_SCHED_THREAD_SAFE}")
    read_avs_commons_compile_time_option(AVS_COMMONS_NET_WITH_POSIX_AVS_SOCKET)
    set(WITH_POSIX_AVS_SOCKET "${AVS_COMMONS_NET_WITH_POSIX_AVS_SOCKET}")
else()
    set(_DTLS_BACKENDS "mbedtls" "openssl" "custom")
    set(DTLS_BACKEND "mbedtls" CACHE STRING "DTLS backend to use; possible values: <empty> ${_DTLS_BACKENDS}")

    # Reset enabled backends first, to avoid issues with CMakeCache
    set(WITH_CUSTOM_TLS OFF CACHE INTERNAL "")
    set(WITH_MBEDTLS OFF CACHE INTERNAL "")
    set(WITH_OPENSSL OFF CACHE INTERNAL "")

    string(TOLOWER "${DTLS_BACKEND}" _DTLS_BACKEND_LOWERCASE)
    if(_DTLS_BACKEND_LOWERCASE STREQUAL "mbedtls")
        set(WITH_MBEDTLS ON CACHE INTERNAL "")
    elseif(_DTLS_BACKEND_LOWERCASE STREQUAL "openssl")
        set(OPENSSL_CUSTOM_CIPHERS_ENABLED ON CACHE INTERNAL "")
        set(WITH_OPENSSL ON CACHE INTERNAL "")
        set(WITH_OPENSSL_CUSTOM_CIPHERS "ECDHE-ECDSA-AES128-CCM8:PSK-AES128-CCM8" CACHE INTERNAL "")
    elseif(_DTLS_BACKEND_LOWERCASE STREQUAL "custom")
        set(WITH_CUSTOM_TLS ON CACHE INTERNAL "")
    elseif(NOT _DTLS_BACKEND_LOWERCASE STREQUAL "")
        message(FATAL_ERROR "Unsupported DTLS backend: ${_DTLS_BACKEND_LOWERCASE}; possible values: ${_DTLS_BACKENDS}")
    endif()

    message(STATUS "DTLS backend: ${_DTLS_BACKEND_LOWERCASE}")

    if(WITH_MBEDTLS OR WITH_OPENSSL OR WITH_CUSTOM_TLS)
        set(SSL_ERROR_API_DEFAULT ON)
    else()
        set(SSL_ERROR_API_DEFAULT OFF)
    endif()

endif()

option(WITH_AVS_COAP_TCP "Enable CoAP over TCP support" "${WITH_LWM2M11}")
option(WITH_CONN_STATUS_API "Enable support for the experimental anjay_get_server_connection_status() API and related callback." ON)
option(WITH_SSL_ERROR_API "Enable support for the experimental server SSL error callback." "${SSL_ERROR_API_DEFAULT}")



set(ENABLE_ADVANCED_CRYPTO OFF)

option(WITH_AVS_LOG "Enable logging support" ON)

if(NOT WITH_LOCAL_AVS_COMMONS)
    set(WITH_SCHEDULER_THREAD_SAFE "${WITH_THREAD_SAFETY}" CACHE INTERNAL "")
    set(WITH_AVS_CRYPTO_ADVANCED_FEATURES ${ENABLE_ADVANCED_CRYPTO} CACHE INTERNAL "")

    add_subdirectory(deps/avs_commons)
endif()

option(WITH_LOCAL_AVS_COAP "Use locally installed avs_coap library" OFF)
if(WITH_LOCAL_AVS_COAP)
    find_package(avs_coap REQUIRED)

    function(read_avs_coap_compile_time_option OPTION_NAME)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/avs_coap_check.c
             "#include <avsystem/coap/avs_coap_config.h>\nint main() {\n#ifndef ${OPTION_NAME}\nint error[-1];\n#endif\nreturn 0; }\n")
        get_target_property(INCLUDE_DIRS avs_coap INTERFACE_INCLUDE_DIRECTORIES)
        try_compile(OPTION_VALUE
                    ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp
                    ${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/avs_coap_check.c
                    CMAKE_FLAGS "-DINCLUDE_DIRECTORIES=${INCLUDE_DIRS}")
        set(${OPTION_NAME} ${OPTION_VALUE} CACHE INTERNAL "")
    endfunction()

    read_avs_coap_compile_time_option(WITH_AVS_COAP_UDP)
    read_avs_coap_compile_time_option(WITH_AVS_COAP_TCP)
    read_avs_coap_compile_time_option(WITH_AVS_COAP_OBSERVE)
    read_avs_coap_compile_time_option(WITH_AVS_COAP_BLOCK)
    read_avs_coap_compile_time_option(WITH_AVS_COAP_STREAMING_API)
else()
    add_subdirectory(deps/avs_coap)
endif()

if(NOT WITH_AVS_COAP_STREAMING_API)
    message(FATAL_ERROR "avs_coap streaming API is required, but disabled")
endif()

if(WITH_AVS_LOG)
    list(APPEND AVS_COMMONS_LIBRARIES avs_log)
endif()

################# FEATURES #####################################################

option(WITH_ACCESS_CONTROL "Enable core support for Access Control mechanism" ON)
option(WITH_DISCOVER "Enable support for LwM2M Discover operation" ON)
cmake_dependent_option(WITH_OBSERVE "Enable support for Information Reporting interface (Observe)" ON "WITH_AVS_COAP_OBSERVE" OFF)
cmake_dependent_option(WITH_CON_ATTR "Enable support for the Confirmable Notification attribute" "${WITH_LWM2M12}" WITH_OBSERVE OFF)
option(WITH_LEGACY_CONTENT_FORMAT_SUPPORT
       "Enable support for pre-LwM2M 1.0 CoAP Content-Format values (1541-1543)" OFF)
option(WITH_LWM2M_JSON "Enable support for LwM2M 1.0 JSON (output only)" ON)
option(WITHOUT_PLAINTEXT "Disable support for Plain Text content format" OFF)
option(WITHOUT_DEREGISTER "Disable use of the Deregister message" OFF)
option(WITHOUT_IP_STICKINESS "Disable support for IP stickiness" OFF)
option(WITHOUT_COMPOSITE_OPERATIONS "Disable composite operations" OFF)
cmake_dependent_option(WITH_SENML_JSON "Enable support for SenML JSON content format" ON WITH_LWM2M11 OFF)
cmake_dependent_option(WITH_CBOR "Enable support for CBOR and SenML CBOR content formats" ON WITH_LWM2M11 OFF)
cmake_dependent_option(WITH_LWM2M_GATEWAY "Enable support /25 LwM2M Gateway Object" OFF "WITH_LWM2M11;NOT WITH_CORE_PERSISTENCE" OFF)
cmake_dependent_option(WITH_BOOTSTRAP_PACK "Enable LwM2M Bootstrap-Pack support" ON "WITH_LWM2M12;WITH_BOOTSTRAP;WITH_CBOR OR WITH_SENML_JSON" OFF)
cmake_dependent_option(WITH_SEND "Enable support for LwM2M 1.1 Send operation" ON "WITH_CBOR OR WITH_SENML_JSON" OFF)
cmake_dependent_option(WITH_OBSERVATION_ATTRIBUTES "Enable support for Observation Attributes" ON "WITH_OBSERVE;WITH_LWM2M12" OFF)
option(WITHOUT_QUEUE_MODE_AUTOCLOSE "Disable automatic closing of server connection sockets after MAX_TRANSMIT_WAIT of inactivity" OFF)

cmake_dependent_option(WITH_OBSERVATION_STATUS "Enable support for anjay_resource_observation_status() API" ON "WITH_OBSERVE" OFF)
cmake_dependent_option(WITH_COAP_DOWNLOAD "Enable support for CoAP(S) downloads" ON WITH_DOWNLOADER OFF)

option(WITH_UNSECURE_CONNECTIONS "Allow the library to use unsecured connections for management, bootstrap, and firmware update operations. Intended for development use only." OFF)

cmake_dependent_option(WITH_ANJAY_LOGS "Enable logging support" ON WITH_AVS_LOG OFF)
cmake_dependent_option(WITH_ANJAY_TRACE_LOGS "Enable logging support" ON "WITH_ANJAY_LOGS;NOT EXTERNAL_LOG_LEVELS_HEADER" OFF)

cmake_dependent_option(AVS_LOG_WITH_TRACE "Enable TRACE level logging" OFF WITH_AVS_LOG OFF)
cmake_dependent_option(WITH_INTERNAL_LOGS "Enable logging from inside AVSystem Commons libraries" ON WITH_AVS_LOG OFF)
cmake_dependent_option(WITH_INTERNAL_TRACE "Enable TRACE-level logs inside AVSystem Commons libraries" ON AVS_LOG_WITH_TRACE OFF)

option(WITH_NET_STATS "Enable measuring amount of LwM2M traffic" ON)

option(WITH_COMMUNICATION_TIMESTAMP_API "Enable communication timestamps" ON)

option(WITH_EVENT_LOOP "Enable default implementation of the event loop" "${WITH_POSIX_AVS_SOCKET}")

if(DEFINED WITH_MODULE_attr_storage)
    message(FATAL_ERROR "WITH_MODULE_attr_storage has been removed since Anjay 3.0. Please use WITH_ATTR_STORAGE instead.")
endif()

cmake_dependent_option(WITH_ATTR_STORAGE "Enable automatic attribute storage" ON WITH_AVS_PERSISTENCE OFF)
cmake_dependent_option(WITH_RESTORE_LEGACY_STATE_API "Enable support for restoring Anjay state from the legacy persistence format" OFF WITH_AVS_PERSISTENCE OFF)

option(WITH_SECURITY_STRUCTURED "Enable support for avs_crypto types in the data model" ON)

# ANJAY_MUTEX_LOCK() variant based on nested functions
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/nested_funcs.c"
     "int main() { int nested(void) { return 0; } return nested(); }")
try_compile(HAVE_NESTED_FUNCTIONS
            "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp"
            "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/CMakeTmp/nested_funcs.c")

set(WITH_NESTED_FUNCTION_MUTEX_LOCKS_DEFAULT OFF)
if(WITH_EXTRA_WARNINGS AND NOT CMAKE_BUILD_TYPE MATCHES "Rel")
    set(WITH_NESTED_FUNCTION_MUTEX_LOCKS_DEFAULT ON)
endif()

cmake_dependent_option(WITH_NESTED_FUNCTION_MUTEX_LOCKS
                       "Enable mutex locking variant based on nested functions (provides more compiler warnings)"
                       "${WITH_NESTED_FUNCTION_MUTEX_LOCKS_DEFAULT}" "WITH_THREAD_SAFETY;HAVE_NESTED_FUNCTIONS;AVS_COMMONS_HAVE_PRAGMA_DIAGNOSTIC" OFF)

# This option is not exposed in anjay_config.h,
# as it is basically useless outside of development of the Anjay library itself
if(WITH_NESTED_FUNCTION_MUTEX_LOCKS)
    add_definitions(-DANJAY_WITH_NESTED_FUNCTION_MUTEX_LOCKS)
endif()

################# MODULES ######################################################


cmake_dependent_option(WITH_MODULE_access_control "Access control object implementation module" ON WITH_ACCESS_CONTROL OFF)
option(WITH_MODULE_ipso_objects "Generic implementation of certain kinds of IPSO objects" ON)
option(WITH_MODULE_ipso_objects_v2 "Experimental generic implementation of certain kinds of IPSO objects" ON)
option(WITH_MODULE_security "Security object module" ON)
option(WITH_MODULE_server "Server object module" ON)
option(WITH_MODULE_fw_update "Firmware Update object module" ON)
cmake_dependent_option(WITHOUT_MODULE_fw_update_PUSH_MODE
                       "Disable support for PUSH mode Firmware Update"
                       OFF "WITH_MODULE_fw_update;WITH_DOWNLOADER" OFF)
cmake_dependent_option(WITH_MODULE_fw_update_v11_resources
                       "Enable support for optional resources in Firmware Update object that were added in LwM2M 1.1"
                       OFF "WITH_LWM2M11" OFF)
cmake_dependent_option(WITH_MODULE_factory_provisioning "Factory provisioning module" ON "WITH_BOOTSTRAP;WITH_CBOR" OFF)
option(WITH_MODULE_advanced_fw_update "Advanced Firmware Update object module" OFF)
option(WITH_MODULE_sw_mgmt "Software Management object module" OFF)

################# CODE #########################################################

add_library(anjay
            include_public/anjay/access_control.h
            include_public/anjay/advanced_fw_update.h
            include_public/anjay/anjay.h
            include_public/anjay/attr_storage.h
            include_public/anjay/core.h
            include_public/anjay/dm.h
            include_public/anjay/download.h
            include_public/anjay/factory_provisioning.h
            include_public/anjay/fw_update.h
            include_public/anjay/io.h
            include_public/anjay/ipso_objects.h
            include_public/anjay/ipso_objects_v2.h
            include_public/anjay/lwm2m_gateway.h
            include_public/anjay/lwm2m_send.h
            include_public/anjay/security.h
            include_public/anjay/server.h
            include_public/anjay/stats.h
            include_public/anjay/sw_mgmt.h
            src/anjay_config_log.h
            src/anjay_init.h
            src/anjay_modules/anjay_access_utils.h
            src/anjay_modules/anjay_bootstrap.h
            src/anjay_modules/anjay_dm_utils.h
            src/anjay_modules/anjay_io_utils.h
            src/anjay_modules/anjay_notify.h
            src/anjay_modules/anjay_raw_buffer.h
            src/anjay_modules/anjay_sched.h
            src/anjay_modules/anjay_servers.h
            src/anjay_modules/anjay_time_defs.h
            src/anjay_modules/anjay_utils_core.h
            src/anjay_modules/dm/anjay_execute.h
            src/anjay_modules/dm/anjay_modules.h
            src/core/anjay_access_utils.c
            src/core/anjay_access_utils_private.h
            src/core/anjay_bootstrap_core.c
            src/core/anjay_bootstrap_core.h
            src/core/anjay_core.c
            src/core/anjay_core.h
            src/core/anjay_dm_core.c
            src/core/anjay_dm_core.h
            src/core/anjay_downloader.h
            src/core/anjay_event_loop.c
            src/core/anjay_io_core.c
            src/core/anjay_io_core.h
            src/core/anjay_io_utils.c
            src/core/anjay_lwm2m_send.c
            src/core/anjay_lwm2m_send.h
            src/core/anjay_notify.c
            src/core/anjay_persistence_frame.c
            src/core/anjay_persistence_frame.h
            src/core/anjay_raw_buffer.c
            src/core/anjay_servers_inactive.h
            src/core/anjay_servers_private.h
            src/core/anjay_servers_reload.h
            src/core/anjay_servers_utils.c
            src/core/anjay_servers_utils.h
            src/core/anjay_stats.c
            src/core/anjay_stats.h
            src/core/anjay_utils_core.c
            src/core/anjay_utils_private.h
            src/core/attr_storage/anjay_attr_storage.h
            src/core/attr_storage/anjay_attr_storage_persistence.c
            src/core/attr_storage/anjay_attr_storage_private.h
            src/core/attr_storage/anjay_attr_storage.c
            src/core/coap/anjay_content_format.h
            src/core/coap/anjay_msg_details.h
            src/core/dm/anjay_discover.c
            src/core/dm/anjay_discover.h
            src/core/dm/anjay_dm_attributes.c
            src/core/dm/anjay_dm_attributes.h
            src/core/dm/anjay_dm_create.c
            src/core/dm/anjay_dm_create.h
            src/core/dm/anjay_dm_execute.c
            src/core/dm/anjay_dm_execute.h
            src/core/dm/anjay_dm_handlers.c
            src/core/dm/anjay_dm_read.c
            src/core/dm/anjay_dm_read.h
            src/core/dm/anjay_dm_write_attrs.c
            src/core/dm/anjay_dm_write_attrs.h
            src/core/dm/anjay_dm_write.c
            src/core/dm/anjay_dm_write.h
            src/core/dm/anjay_modules.c
            src/core/dm/anjay_query.c
            src/core/dm/anjay_query.h
            src/core/downloader/anjay_coap.c
            src/core/downloader/anjay_downloader.c
            src/core/downloader/anjay_http.c
            src/core/downloader/anjay_private.h
            src/core/io/anjay_base64_out.c
            src/core/io/anjay_base64_out.h
            src/core/io/anjay_batch_builder.c
            src/core/io/anjay_batch_builder.h
            src/core/io/anjay_cbor_in.c
            src/core/io/anjay_cbor_out.c
            src/core/io/anjay_common.c
            src/core/io/anjay_common.h
            src/core/io/anjay_corelnk.c
            src/core/io/anjay_corelnk.h
            src/core/io/anjay_dynamic.c
            src/core/io/anjay_input_buf.c
            src/core/io/anjay_json_encoder.c
            src/core/io/anjay_json_like_decoder.c
            src/core/io/anjay_json_like_decoder.h
            src/core/io/anjay_json_like_decoder_vtable.h
            src/core/io/anjay_lwm2m_cbor_in.c
            src/core/io/anjay_lwm2m_cbor_out.c
            src/core/io/anjay_opaque.c
            src/core/io/anjay_output_buf.c
            src/core/io/anjay_senml_in.c
            src/core/io/anjay_senml_like_encoder.c
            src/core/io/anjay_senml_like_encoder.h
            src/core/io/anjay_senml_like_encoder_vtable.h
            src/core/io/anjay_senml_like_out.c
            src/core/io/anjay_text.c
            src/core/io/anjay_tlv.h
            src/core/io/anjay_tlv_in.c
            src/core/io/anjay_tlv_out.c
            src/core/io/anjay_vtable.h
            src/core/io/cbor/anjay_cbor_encoder_ll.c
            src/core/io/cbor/anjay_cbor_encoder_ll.h
            src/core/io/cbor/anjay_cbor_types.h
            src/core/io/cbor/anjay_json_like_cbor_decoder.c
            src/core/io/cbor/anjay_json_like_cbor_decoder.h
            src/core/io/cbor/anjay_senml_cbor_encoder.c
            src/core/io/json/anjay_json_decoder.c
            src/core/io/json/anjay_json_decoder.h
            src/core/observe/anjay_observe_core.c
            src/core/observe/anjay_observe_core.h
            src/core/observe/anjay_observe_internal.h
            src/core/observe/anjay_observe_planning.c
            src/core/servers/anjay_activate.c
            src/core/servers/anjay_activate.h
            src/core/servers/anjay_connection_ip.c
            src/core/servers/anjay_connections.c
            src/core/servers/anjay_connections.h
            src/core/servers/anjay_connections_internal.h
            src/core/servers/anjay_register.c
            src/core/servers/anjay_register.h
            src/core/servers/anjay_reload.c
            src/core/servers/anjay_security_generic.c
            src/core/servers/anjay_security.h
            src/core/servers/anjay_server_connections.c
            src/core/servers/anjay_server_connections.h
            src/core/servers/anjay_servers_internal.c
            src/core/servers/anjay_servers_internal.h
            src/modules/access_control/anjay_access_control_handlers.c
            src/modules/access_control/anjay_access_control_persistence.c
            src/modules/access_control/anjay_mod_access_control.c
            src/modules/access_control/anjay_mod_access_control.h
            src/modules/advanced_fw_update/anjay_advanced_fw_update.c
            src/modules/factory_provisioning/anjay_provisioning.c
            src/modules/fw_update/anjay_fw_update.c
            src/modules/ipso/anjay_ipso_3d_sensor.c
            src/modules/ipso/anjay_ipso_basic_sensor.c
            src/modules/ipso/anjay_ipso_button.c
            src/modules/ipso_v2/anjay_ipso_v2_3d_sensor.c
            src/modules/ipso_v2/anjay_ipso_v2_basic_sensor.c
            src/modules/lwm2m_gateway/anjay_lwm2m_gateway.c
            src/modules/security/anjay_mod_security.c
            src/modules/security/anjay_mod_security.h
            src/modules/security/anjay_security_persistence.c
            src/modules/security/anjay_security_transaction.c
            src/modules/security/anjay_security_transaction.h
            src/modules/security/anjay_security_utils.c
            src/modules/security/anjay_security_utils.h
            src/modules/server/anjay_mod_server.c
            src/modules/server/anjay_mod_server.h
            src/modules/server/anjay_server_persistence.c
            src/modules/server/anjay_server_transaction.c
            src/modules/server/anjay_server_transaction.h
            src/modules/server/anjay_server_utils.c
            src/modules/server/anjay_server_utils.h
            src/modules/sw_mgmt/anjay_sw_mgmt.c
            )

target_include_directories(anjay PUBLIC
                           $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include_public>
                           $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include_public>
                           $<INSTALL_INTERFACE:include>)
target_include_directories(anjay PRIVATE
                           $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)
target_link_libraries(anjay PUBLIC avs_coap ${AVS_COMMONS_LIBRARIES})
set_property(TARGET anjay APPEND PROPERTY COMPILE_DEFINITIONS "ANJAY_VERSION=\"${ANJAY_VERSION}\"")

################# LINK #########################################################

set(ANJAY_WITH_ACCESS_CONTROL "${WITH_ACCESS_CONTROL}")
set(ANJAY_WITH_ATTR_STORAGE "${WITH_ATTR_STORAGE}")
set(ANJAY_WITH_RESTORE_LEGACY_STATE_API "${WITH_RESTORE_LEGACY_STATE_API}")
set(ANJAY_WITH_BOOTSTRAP "${WITH_BOOTSTRAP}")
set(ANJAY_WITH_BOOTSTRAP_PACK "${WITH_BOOTSTRAP_PACK}")
set(ANJAY_WITH_COAP_DOWNLOAD "${WITH_COAP_DOWNLOAD}")
set(ANJAY_WITH_CON_ATTR "${WITH_CON_ATTR}")
set(ANJAY_WITH_DISCOVER "${WITH_DISCOVER}")
set(ANJAY_WITH_DOWNLOADER "${WITH_DOWNLOADER}")
set(ANJAY_WITH_HTTP_DOWNLOAD "${WITH_HTTP_DOWNLOAD}")
set(ANJAY_WITH_LEGACY_CONTENT_FORMAT_SUPPORT "${WITH_LEGACY_CONTENT_FORMAT_SUPPORT}")
set(ANJAY_WITH_UNSECURE_CONNECTIONS "${WITH_UNSECURE_CONNECTIONS}")
set(ANJAY_WITH_LOGS "${WITH_ANJAY_LOGS}")
set(ANJAY_WITH_LWM2M_JSON "${WITH_LWM2M_JSON}")
set(ANJAY_WITHOUT_TLV "${WITHOUT_TLV}")
set(ANJAY_WITHOUT_PLAINTEXT "${WITHOUT_PLAINTEXT}")
set(ANJAY_WITHOUT_DEREGISTER "${WITHOUT_DEREGISTER}")
set(ANJAY_WITHOUT_IP_STICKINESS "${WITHOUT_IP_STICKINESS}")
set(ANJAY_WITHOUT_COMPOSITE_OPERATIONS "${WITHOUT_COMPOSITE_OPERATIONS}")
set(ANJAY_WITH_MODULE_ACCESS_CONTROL "${WITH_MODULE_access_control}")
set(ANJAY_WITH_MODULE_IPSO_OBJECTS "${WITH_MODULE_ipso_objects}")
set(ANJAY_WITH_MODULE_IPSO_OBJECTS_V2 "${WITH_MODULE_ipso_objects_v2}")
set(ANJAY_WITH_MODULE_FW_UPDATE "${WITH_MODULE_fw_update}")
set(ANJAY_WITH_MODULE_FW_UPDATE_V11_RESOURCES "${WITH_MODULE_fw_update_v11_resources}")
set(ANJAY_WITH_MODULE_ADVANCED_FW_UPDATE "${WITH_MODULE_advanced_fw_update}")
set(ANJAY_WITHOUT_MODULE_FW_UPDATE_PUSH_MODE "${WITHOUT_MODULE_fw_update_PUSH_MODE}")
set(ANJAY_WITH_MODULE_SECURITY "${WITH_MODULE_security}")
set(ANJAY_WITH_MODULE_SERVER "${WITH_MODULE_server}")
set(ANJAY_WITH_MODULE_SW_MGMT "${WITH_MODULE_sw_mgmt}")
set(ANJAY_WITH_NET_STATS "${WITH_NET_STATS}")
set(ANJAY_WITH_COMMUNICATION_TIMESTAMP_API "${WITH_COMMUNICATION_TIMESTAMP_API}")
set(ANJAY_WITH_EVENT_LOOP "${WITH_EVENT_LOOP}")
set(ANJAY_WITH_OBSERVATION_STATUS "${WITH_OBSERVATION_STATUS}")
set(ANJAY_WITH_OBSERVE "${WITH_OBSERVE}")
set(ANJAY_WITH_THREAD_SAFETY "${WITH_THREAD_SAFETY}")
set(ANJAY_WITH_TRACE_LOGS "${WITH_ANJAY_TRACE_LOGS}")
set(ANJAY_WITH_MODULE_FACTORY_PROVISIONING "${WITH_MODULE_factory_provisioning}")

set(ANJAY_WITH_CBOR "${WITH_CBOR}")
set(ANJAY_WITH_LWM2M11 "${WITH_LWM2M11}")
set(ANJAY_WITH_LWM2M12 "${WITH_LWM2M12}")
set(ANJAY_WITH_OBSERVATION_ATTRIBUTES "${WITH_OBSERVATION_ATTRIBUTES}")
set(ANJAY_WITH_SECURITY_STRUCTURED "${WITH_SECURITY_STRUCTURED}")
set(ANJAY_WITH_SEND "${WITH_SEND}")
set(ANJAY_WITH_SENML_JSON "${WITH_SENML_JSON}")
set(ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE "${WITHOUT_QUEUE_MODE_AUTOCLOSE}")
set(ANJAY_WITH_CONN_STATUS_API "${WITH_CONN_STATUS_API}")
set(ANJAY_WITH_SSL_ERROR_API "${WITH_SSL_ERROR_API}")
set(ANJAY_WITH_LWM2M_GATEWAY "${WITH_LWM2M_GATEWAY}")

configure_file(include_public/anjay/anjay_config.h.in
               include_public/anjay/anjay_config.h)

if(BUILD_SHARED_LIBS)
    set_target_properties(anjay PROPERTIES
                          VERSION ${ANJAY_BINARY_VERSION})
    if(AVS_COMMONS_HAVE_VISIBILITY)
        get_property(LINK_FLAGS TARGET anjay PROPERTY LINK_FLAGS)
        set_property(TARGET anjay PROPERTY LINK_FLAGS "${LINK_FLAGS} -Wl,--exclude-libs,ALL")
    endif()
    if(APPLE)
        get_property(LINK_FLAGS TARGET anjay PROPERTY LINK_FLAGS)
        set_property(TARGET anjay PROPERTY LINK_FLAGS "${LINK_FLAGS} -Wl,-undefined,dynamic_lookup")
    endif()
endif()

################# DEMO #########################################################

set(DEMO_DEPENDENCIES
    WITH_AVS_LOG
    WITH_EVENT_LOOP
    # WITH_SCHEDULER_THREAD_SAFE
    WITH_MODULE_security
    WITH_MODULE_server)

cmake_dependent_option(WITH_DEMO "Compile DEMO applications" ON "${DEMO_DEPENDENCIES}" OFF)

if(WITH_DEMO)
    find_program(OPENSSL_EXECUTABLE openssl)
    if(OPENSSL_EXECUTABLE)
        if(NOT EXISTS "${ANJAY_BUILD_OUTPUT_DIR}/certs/client.crt.der")
            execute_process(COMMAND
                            env bash
                            "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate-certs.sh"
                            "${ANJAY_BUILD_OUTPUT_DIR}/certs"
                            RESULT_VARIABLE RES)
            if(NOT ${RES} EQUAL 0)
                message(FATAL_ERROR "could not generate SSL certificates")
            endif()
        endif()
    elseif(WITH_AVS_UNIT)
        message(FATAL_ERROR "OpenSSL command line utility is required for unit tests")
    endif()

    add_subdirectory(demo)
endif()

################# TEST ########################################################

cmake_dependent_option(WITH_INTEGRATION_TESTS "Enable integration tests" OFF "WITH_TEST;WITH_DEMO" OFF)

if(WITH_TEST)
    enable_testing()

    add_custom_target(check)
    add_custom_target(anjay_unit_check)
    add_dependencies(check anjay_unit_check)

    # anjay_test
    add_executable(anjay_test EXCLUDE_FROM_ALL
                   $<TARGET_PROPERTY:anjay,SOURCES>
                   tests/core/coap/utils.c
                   tests/core/coap/utils.h
                   tests/core/bootstrap_mock.h
                   tests/core/io/bigdata.h
                   tests/core/observe/observe_mock.h
                   tests/core/socket_mock.c
                   tests/core/socket_mock.h
                   tests/utils/dm.c
                   tests/utils/dm.h
                   tests/utils/hsm.c
                   tests/utils/hsm.h
                   tests/utils/hsm_mock.h
                   tests/utils/mock_clock.c
                   tests/utils/mock_clock.h
                   tests/utils/mock_dm.c
                   tests/utils/mock_dm.h
                   tests/utils/utils.h
                   tests/utils/coap/socket.h
                   tests/utils/coap/socket.c)
    if(WITH_SENML_JSON)
        target_sources(anjay_test PRIVATE tests/core/io/senml_json_encoder.c)
    endif()
    if(WITH_CBOR)
        target_sources(anjay_test PRIVATE tests/core/io/senml_cbor_encoder.c)
    endif()
    if(WITH_SEND)
        target_sources(anjay_test PRIVATE tests/core/lwm2m_send.c)
    endif()
    if(WITH_MODULE_factory_provisioning)
        target_sources(anjay_test PRIVATE tests/modules/factory_provisioning/provisioning.c)
    endif()
    target_include_directories(anjay_test PRIVATE
                               "${CMAKE_CURRENT_SOURCE_DIR}"
                               $<TARGET_PROPERTY:anjay,INCLUDE_DIRECTORIES>)
    target_link_libraries(anjay_test PRIVATE avs_unit avs_coap_for_tests ${AVS_COMMONS_LIBRARIES})

    if(NOT HAVE_DLSYM AND NOT DLSYM_LIBRARY)
        message(FATAL_ERROR "dlsym() is required for tests, but its definition "
                "could not be found; either use -DDLSYM_LIBRARY to select the "
                "library or disable tests")
    elseif(DLSYM_LIBRARY)
        target_link_libraries(anjay_test PRIVATE ${DLSYM_LIBRARY})
    endif()
    set_property(TARGET anjay_test APPEND PROPERTY COMPILE_DEFINITIONS
                 ANJAY_TEST
                 "ANJAY_BIN_DIR=\"${CMAKE_RUNTIME_OUTPUT_DIRECTORY}\"")

    target_compile_options(anjay_test PRIVATE -Wno-overlength-strings -Wno-vla -Wno-c++-compat)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU")
        target_compile_options(anjay_test PRIVATE -Wno-jump-misses-init)
        if(CMAKE_C_COMPILER_VERSION VERSION_LESS 4.8)
            target_compile_options(anjay_test PRIVATE -Wno-missing-field-initializers -Wno-uninitialized -Wno-unused-value)
        else()
            # before GCC 4.8 there was no -Wpedantic, only -pedantic; and no way to disable it
            target_compile_options(anjay_test PRIVATE -Wno-pedantic)
        endif()
    endif()

    if(WITH_VALGRIND)
        set(VALGRIND ${VALGRIND_EXECUTABLE} --leak-check=full --track-origins=yes -q --error-exitcode=63 --suppressions=${CMAKE_CURRENT_SOURCE_DIR}/valgrind_test.supp)
    endif()

    if(VALGRIND)
        set(VALGRIND_LOG ${VALGRIND} --log-file=${ANJAY_BUILD_OUTPUT_DIR}/VALGRIND.anjay_test.log)
    else()
        set(VALGRIND_LOG)
    endif()

    add_test(NAME anjay_test
             WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
             COMMAND ${VALGRIND_LOG} $<TARGET_FILE:anjay_test>)

    add_custom_target(anjay_check COMMAND ${CMAKE_CTEST_COMMAND} -R "^anjay_test$$" -V DEPENDS anjay_test)
    add_dependencies(anjay_unit_check anjay_check)

    if(TARGET avs_commons_check)
        add_dependencies(check avs_commons_check)
    endif()

    if(TARGET avs_coap_check)
        add_dependencies(check avs_coap_check)
    endif()

    # Source validation
    get_target_property(ANJAY_SOURCES anjay SOURCES)
    set(ABSOLUTE_HEADERS)
    foreach(F ${ANJAY_SOURCES})
        add_test(NAME test_anjay_${F}_visibility
                 COMMAND deps/avs_commons/test_visibility.py ${F}
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME test_anjay_${F}_headers
                 COMMAND deps/avs_commons/test_headers.py ${F} tools/conditional_headers_whitelist.json
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        if(F MATCHES [.]h$)
            list(APPEND ABSOLUTE_HEADERS "${CMAKE_CURRENT_SOURCE_DIR}/${F}")
        endif()
    endforeach()

    add_custom_target(visibility_check COMMAND ${CMAKE_CTEST_COMMAND} -R "'^test_anjay_.*_visibility$$'")
    add_dependencies(anjay_unit_check visibility_check)

    add_custom_target(headers_check COMMAND ${CMAKE_CTEST_COMMAND} -R "'^test_anjay_.*_headers$$'")
    add_dependencies(anjay_unit_check headers_check)

    add_test(NAME test_function_duplicates COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_duplicates.py ${ABSOLUTE_HEADERS})
    add_test(NAME test_markdown_toc COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/markdown-toc.py --check "${CMAKE_CURRENT_SOURCE_DIR}/README.md")
    add_test(NAME test_config_log COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tools/anjay_config_log_tool.py validate)

    add_custom_target(function_duplicates_check COMMAND ${CMAKE_CTEST_COMMAND} -V -R "'^test_function_duplicates$$'")

    add_custom_target(toc_check COMMAND ${CMAKE_CTEST_COMMAND} -V -R "'^test_markdown_toc$$'")

    add_custom_target(config_log_check COMMAND ${CMAKE_CTEST_COMMAND} -V -R "'^test_config_log$$'")

    add_dependencies(anjay_unit_check
                     function_duplicates_check
                     toc_check
                     config_log_check)


    # Symbol validation
    add_custom_target(symbols_check COMMAND ${CMAKE_CTEST_COMMAND} -R "'^test_.*_symbols$$'" --output-on-failure)

    if(BUILD_SHARED_LIBS)
        add_test(NAME test_so_symbols COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/deps/avs_commons/test_symbols.sh $<TARGET_FILE:anjay> anjay_ ANJAY_ "__odr_asan[.]")
    else()
        add_test(NAME test_a_symbols COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/deps/avs_commons/test_symbols.sh $<TARGET_FILE:anjay> anjay_ ANJAY_ _anjay_ _ANJAY_ "__odr_asan[.]")
    endif()
    add_dependencies(symbols_check anjay)
    add_dependencies(anjay_unit_check symbols_check)

    add_custom_target(anjay_extern_c_check COMMAND
                      "${CMAKE_CURRENT_SOURCE_DIR}/deps/avs_commons/tools/check_extern_c.py" --path "${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anjay_unit_check anjay_extern_c_check)

    add_custom_target(anjay_filename_check
                      COMMAND ! find src -name "'*.[ch]'" | sed -e "'s|^.*/||'" | grep -v "'^anjay_'"
                      COMMAND ! find src -name "'*.[ch]'" | sed -e "'s|^.*/||'" | sort | uniq -c | grep -v "'^ *1 '"
                      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(anjay_check anjay_filename_check)

    add_custom_target(symlink_check COMMAND
                      "${CMAKE_CURRENT_SOURCE_DIR}/tools/symlink-check.sh")
    add_dependencies(anjay_check symlink_check)

    # Unit tests
    include(ProcessorCount)
    ProcessorCount(ANJAY_DEFAULT_NPROC)

    set(NPROC "${ANJAY_DEFAULT_NPROC}" CACHE STRING "Number of threads for multi-threaded build/test operations")

    add_subdirectory(tests/codegen)

    if(WITH_INTEGRATION_TESTS)
        set(TEST_RERUNS 3 CACHE STRING "Maximal number of times we try to rerun each testsuite")
        option(TEST_KEEP_SUCCESS_LOGS "Store all logs from test cases, even if no error happened" ON)
        add_subdirectory(tests/integration)
    endif()
else(WITH_TEST)
    macro(add_anjay_test NAME)
    endmacro()
endif(WITH_TEST)

################# FUZZ TESTING #################################################

add_subdirectory(tests/fuzz)

if(WITH_DOCS)
    add_subdirectory(doc)
endif()

################# STATIC ANALYSIS ##############################################


option(WITH_STATIC_ANALYSIS
       "Perform CodeChecker standard analysis"
       OFF)

find_program(CODECHECKER_BINARY CodeChecker)
find_program(CLANG_BINARY clang-20)
find_program(CLANG_TIDY_BINARY clang-tidy-20)
find_program(GCC_BINARY gcc)
find_program(INFER_BINARY infer)
find_program(CPPCHECK_BINARY cppcheck)

function(require_static_analysis_tool VARIABLE DESCRIPTION)
    set(_tool_path "${${VARIABLE}}")
    if(NOT _tool_path OR NOT EXISTS "${_tool_path}")
        message(FATAL_ERROR
                "${DESCRIPTION} not found; install it, specify path with -D${VARIABLE}=<path>, or disable the relevant analysis option")
    endif()
endfunction()

if(WITH_STATIC_ANALYSIS)
    if(WITH_NESTED_FUNCTION_MUTEX_LOCKS)
        message(FATAL_ERROR
                "WITH_STATIC_ANALYSIS is not possible with WITH_NESTED_FUNCTION_MUTEX_LOCKS; disable WITH_NESTED_FUNCTION_MUTEX_LOCKS")
    endif()

    if(WITH_TEST)
        message(WARNING
                "WITH_STATIC_ANALYSIS is not recommended with WITH_TEST; disable WITH_TEST")
    endif()
    require_static_analysis_tool(CODECHECKER_BINARY "CodeChecker")
    require_static_analysis_tool(CLANG_BINARY "clang-20")
    require_static_analysis_tool(CLANG_TIDY_BINARY "clang-tidy-20")
    require_static_analysis_tool(GCC_BINARY "gcc")
    require_static_analysis_tool(INFER_BINARY "infer")
    require_static_analysis_tool(CPPCHECK_BINARY "cppcheck")

    add_custom_target(analyze
                      COMMAND python3
                              "${CMAKE_CURRENT_SOURCE_DIR}/tools/codechecker/static_analyze.py"
                              analyze
                      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

    add_custom_target(cppcheck_analyze
                      COMMAND python3
                              "${CMAKE_CURRENT_SOURCE_DIR}/tools/codechecker/static_analyze.py"
                              analyze --analyzer cppcheck
                      WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

cmake_dependent_option(WITH_FIND_UNUSED_CODE "Check for unused symbols on `make check`" ON "WITH_TEST;UNIX;NOT APPLE" OFF)
if(WITH_FIND_UNUSED_CODE)
    add_custom_target(find_unused_code
                      COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/tools/find_unused_code.py"
                              # avs_commons global cleanup functions
                              --ignore-symbol "^_avs_.*_cleanup_global.*_state$$"
                              # hardware crypto PSK support
                              --ignore-symbol "^_avs_crypto_mbedtls_engine_load_psk_\\(identity\\|key\\)$$"
                              # gcc internals
                              --ignore-object ".*/crtbegin.o"
                              # external libraries
                              --ignore-file "^/usr/lib/.*$$")
    add_dependencies(check find_unused_code)
endif()

option(WITH_EXAMPLES "Compile and test examples" ON)
if(WITH_EXAMPLES)
    add_subdirectory(examples)
endif()

################# INSTALL ######################################################

# libraries
install(TARGETS anjay EXPORT anjay-targets DESTINATION lib)

install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/include_public/anjay/anjay_config.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/anjay.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/core.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/dm.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/download.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/io.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/stats.h"
        DESTINATION include/anjay)
if(WITH_ATTR_STORAGE)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/attr_storage.h"
            DESTINATION include/anjay)
endif()
if(WITH_SEND)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/lwm2m_send.h"
            DESTINATION include/anjay)
endif()
if(WITH_LWM2M_GATEWAY)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/lwm2m_gateway.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_access_control)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/access_control.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_ipso_objects)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/ipso_objects.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_ipso_objects_v2)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/ipso_objects_v2.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_fw_update)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/fw_update.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_advanced_fw_update)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/advanced_fw_update.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_security)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/security.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_server)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/server.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_factory_provisioning)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/factory_provisioning.h"
            DESTINATION include/anjay)
endif()
if(WITH_MODULE_sw_mgmt)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/include_public/anjay/sw_mgmt.h"
            DESTINATION include/anjay)
endif()

# install CMake package
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/cmake/anjay-config.cmake.in
               ${ANJAY_BUILD_OUTPUT_DIR}/cmake/anjay-config.cmake
               @ONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/cmake/anjay-version.cmake.in
               ${ANJAY_BUILD_OUTPUT_DIR}/cmake/anjay-version.cmake
               @ONLY)

install(EXPORT anjay-targets DESTINATION lib/anjay)
install(FILES
        ${ANJAY_BUILD_OUTPUT_DIR}/cmake/anjay-config.cmake
        ${ANJAY_BUILD_OUTPUT_DIR}/cmake/anjay-version.cmake
        DESTINATION lib/anjay)
