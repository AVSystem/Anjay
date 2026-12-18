/*
 * Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
 * AVSystem Anjay LwM2M SDK
 * All rights reserved.
 *
 * Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
 * See the attached LICENSE file for details.
 */

#include <anjay_init.h>

#ifdef ANJAY_WITH_OBSERVE

#    include <inttypes.h>
#    include <math.h>

#    include <avsystem/commons/avs_errno.h>
#    include <avsystem/commons/avs_stream_membuf.h>
#    include <avsystem/commons/avs_stream_v_table.h>

#    include <anjay_modules/anjay_time_defs.h>
#    ifdef ANJAY_WITH_LWM2M_GATEWAY
#        include <string.h>

#        include <anjay_modules/anjay_dm_utils.h>
#        include <anjay_modules/anjay_lwm2m_gateway.h>
#    endif // ANJAY_WITH_LWM2M_GATEWAY

#    include "../anjay_core.h"
#    include "../anjay_io_core.h"
#    include "../anjay_servers_utils.h"
#    include "../coap/anjay_content_format.h"
#    include "../dm/anjay_dm_attributes.h"
#    include "../dm/anjay_dm_read.h"
#    include "../dm/anjay_dm_write_attrs.h"
#    include "../dm/anjay_query.h"

#    define ANJAY_OBSERVE_SOURCE

#    include "../anjay_servers_inactive.h"

#    include "anjay_observe_internal.h"

VISIBILITY_SOURCE_BEGIN

static int32_t connection_ref_cmp(const anjay_connection_ref_t *left,
                                  const anjay_connection_ref_t *right) {
    int32_t tmp_diff = (int32_t) _anjay_server_ssid(left->server)
                       - (int32_t) _anjay_server_ssid(right->server);
    if (!tmp_diff) {
        tmp_diff = (int32_t) left->conn_type - (int32_t) right->conn_type;
    }
    return tmp_diff;
}

int _anjay_observe_token_cmp(const avs_coap_token_t *left,
                             const avs_coap_token_t *right) {
    int tmp_diff = left->size - right->size;
    if (!tmp_diff) {
        tmp_diff = memcmp(left->bytes, right->bytes, left->size);
    }
    return tmp_diff < 0 ? -1 : (tmp_diff > 0 ? 1 : 0);
}

int _anjay_observation_cmp(const void *left, const void *right) {
    return _anjay_observe_token_cmp(
            &((const anjay_observation_t *) left)->token,
            &((const anjay_observation_t *) right)->token);
}

int _anjay_observe_path_entry_cmp(const void *left, const void *right) {
    return _anjay_uri_path_compare(
            &((const anjay_observe_path_entry_t *) left)->path,
            &((const anjay_observe_path_entry_t *) right)->path);
}

void _anjay_observe_init(anjay_observe_state_t *observe,
                         bool confirmable_notifications,
                         size_t stored_notification_limit) {
    assert(!observe->connection_entries);
    observe->confirmable_notifications = confirmable_notifications;

    if (stored_notification_limit == 0) {
        observe->notify_queue_limit_mode = NOTIFY_QUEUE_UNLIMITED;
    } else {
        observe->notify_queue_limit = stored_notification_limit;
        observe->notify_queue_limit_mode = NOTIFY_QUEUE_DROP_OLDEST;
    }
}

static inline bool is_error_value(const anjay_observation_value_t *value) {
    return _anjay_observe_is_error_details(&value->details);
}

static void delete_value(anjay_unlocked_t *anjay,
                         AVS_LIST(anjay_observation_value_t) *value_ptr) {
    (void) anjay;
    assert(value_ptr && *value_ptr);
    if (!is_error_value(*value_ptr)) {
        for (size_t i = 0; i < (*value_ptr)->ref->paths_count; ++i) {
            if ((*value_ptr)->values[i]) {
                _anjay_batch_release(&(*value_ptr)->values[i]);
            }
        }
    }
#    ifdef ANJAY_WITH_LWM2M12
    (*value_ptr)->ref->notifications_count--;
#    endif // ANJAY_WITH_LWM2M12
    AVS_LIST_DELETE(value_ptr);
}

static inline const anjay_observe_path_entry_t *
path_entry_query(const anjay_uri_path_t *path) {
    return AVS_CONTAINER_OF(path, anjay_observe_path_entry_t, path);
}

static AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t)
find_or_create_observe_path_entry(anjay_observe_connection_entry_t *connection,
                                  const anjay_uri_path_t *path) {
    AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) entry =
            AVS_SORTED_SET_FIND(connection->observed_paths,
                                path_entry_query(path));
    if (!entry) {
        AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) new_entry =
                AVS_SORTED_SET_ELEM_NEW(anjay_observe_path_entry_t);
        if (!new_entry) {
            _anjay_log_oom();
            return NULL;
        }

        memcpy((void *) (intptr_t) (const void *) &new_entry->path, path,
               sizeof(*path));
        entry = AVS_SORTED_SET_INSERT(connection->observed_paths, new_entry);
        assert(entry == new_entry);
    }
    return entry;
}

static int add_path_to_observed_paths(
        anjay_observe_connection_entry_t *conn,
        const anjay_uri_path_t *path,
        AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) observed_path =
            find_or_create_observe_path_entry(conn, path);
    if (!observed_path) {
        return -1;
    }
    AVS_LIST(AVS_SORTED_SET_ELEM(anjay_observation_t)) entry =
            AVS_LIST_INSERT_NEW(AVS_SORTED_SET_ELEM(anjay_observation_t),
                                &observed_path->refs);
    if (!entry) {
        _anjay_log_oom();
        if (!observed_path->refs) {
            AVS_SORTED_SET_DELETE_ELEM(conn->observed_paths, &observed_path);
        }
        return -1;
    }
    *entry = observation;
    return 0;
}

static void remove_path_from_observed_paths(
        anjay_observe_connection_entry_t *conn,
        const anjay_uri_path_t *path,
        AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) observed_path =
            AVS_SORTED_SET_FIND(conn->observed_paths, path_entry_query(path));
    assert(observed_path);
    AVS_LIST(AVS_SORTED_SET_ELEM(anjay_observation_t)) *ref_ptr;
    AVS_LIST_FOREACH_PTR(ref_ptr, &observed_path->refs) {
        if (**ref_ptr == observation) {
            AVS_LIST_DELETE(ref_ptr);
            if (!observed_path->refs) {
                AVS_SORTED_SET_DELETE_ELEM(conn->observed_paths,
                                           &observed_path);
            }
            return;
        }
    }
    AVS_UNREACHABLE("Observation not attached to observed paths");
}

int _anjay_observe_add_to_observed_paths(
        anjay_observe_connection_entry_t *conn,
        AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    for (size_t i = 0; i < observation->paths_count; ++i) {
        int result = add_path_to_observed_paths(conn, &observation->paths[i],
                                                observation);
        if (result) {
            for (size_t j = 0; j < i; ++j) {
                remove_path_from_observed_paths(conn, &observation->paths[j],
                                                observation);
            }
            return result;
        }
    }
    return 0;
}

static void remove_from_observed_paths(
        anjay_observe_connection_entry_t *conn,
        AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    for (size_t i = 0; i < observation->paths_count; ++i) {
        remove_path_from_observed_paths(conn, &observation->paths[i],
                                        observation);
    }
}

static void clear_observation(anjay_observe_connection_entry_t *connection,
                              anjay_observation_t *observation) {
    anjay_unlocked_t *anjay = _anjay_from_server(connection->conn_ref.server);
    avs_sched_del(&observation->notify_task);
    while (observation->last_sent) {
        delete_value(anjay, &observation->last_sent);
    }

    if (observation->last_unsent) {
        anjay_observation_value_t **unsent_ptr;
        anjay_observation_value_t *helper;
        anjay_observation_value_t *server_last_unsent = NULL;
        AVS_LIST_DELETABLE_FOREACH_PTR(unsent_ptr, helper,
                                       &connection->unsent) {
            if ((*unsent_ptr)->ref != observation) {
                server_last_unsent = *unsent_ptr;
            } else {
                delete_value(anjay, unsent_ptr);
            }
        }
        connection->unsent_last = server_last_unsent;
        observation->last_unsent = NULL;
    }
}

static void
detach_observation(anjay_observe_connection_entry_t *conn,
                   AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    AVS_SORTED_SET_DETACH(conn->observations, observation);
    remove_from_observed_paths(conn, observation);
}

static void
cleanup_observation(anjay_observe_connection_entry_t *conn,
                    AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    if (conn->observed_paths) {
        remove_from_observed_paths(conn, observation);
    }
    avs_sched_del(&observation->notify_task);
    if (observation->last_sent) {
        delete_value(_anjay_from_server(conn->conn_ref.server),
                     &observation->last_sent);
    }
    assert(!observation->last_sent);
}

static void cleanup_connection_without_observations_set(
        anjay_observe_connection_entry_t *conn) {
    if (conn->conn_ref.server) {
        anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
        while (conn->unsent) {
            delete_value(anjay, &conn->unsent);
        }
    }
    assert(!conn->unsent);
    AVS_SORTED_SET_ELEM(anjay_observation_t) observation;
    AVS_SORTED_SET_FOREACH(observation, conn->observations) {
        cleanup_observation(conn, observation);
    }
    if (conn->observed_paths) {
        assert(!AVS_SORTED_SET_FIRST(conn->observed_paths));
        AVS_SORTED_SET_DELETE(&conn->observed_paths);
    }
    if (conn->flush_task) {
        avs_sched_del(&conn->flush_task);
    }
}

void _anjay_observe_cleanup_connection(anjay_observe_connection_entry_t *conn) {
    cleanup_connection_without_observations_set(conn);
    AVS_SORTED_SET_DELETE(&conn->observations);
}

static void
cancel_ongoing_notify_exchange(anjay_observe_connection_entry_t *conn) {
    avs_coap_ctx_t *coap = _anjay_connection_get_coap(conn->conn_ref);
    if (coap && avs_coap_exchange_id_valid(conn->notify_exchange_id)) {
        avs_coap_exchange_cancel(coap, conn->notify_exchange_id);
    }
    assert(!avs_coap_exchange_id_valid(conn->notify_exchange_id));
    assert(!conn->serialization_state.membuf_stream);
    assert(!conn->serialization_state.out_ctx);
}

void _anjay_observe_invalidate(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(ref);
    if (!conn_ptr) {
        return;
    }
    cancel_ongoing_notify_exchange(*conn_ptr);

    // We clean up the observations but not remove the actual sorted set
    // elements, so that we still have the tokens ready for the later phase.
    cleanup_connection_without_observations_set(*conn_ptr);

    // Detach the connection entry so that it won't be found by
    // _anjay_observe_find_connection_state() in _anjay_observe_cancel_handler()
    AVS_LIST(anjay_observe_connection_entry_t) conn = AVS_LIST_DETACH(conn_ptr);
    avs_coap_ctx_t *coap = _anjay_connection_get_coap(ref);

    // Now cancel the observations. We're doing it after having cleaned up all
    // the state first - otherwise cancelling each observation would reschedule
    // things related to the next scheduled one, might re-read attributes and
    // such. That would be very suboptimal considering that we're removing all
    // of them.
    AVS_SORTED_SET_DELETE(&conn->observations) {
        if (coap) {
            avs_coap_observe_cancel(coap,
                                    (avs_coap_observe_id_t) {
                                        .token = (*conn->observations)->token
                                    });
        }
    }
    AVS_LIST_DELETE(&conn);
}

void _anjay_observe_cleanup(anjay_observe_state_t *observe) {
    AVS_LIST_CLEAR(&observe->connection_entries) {
        _anjay_observe_cleanup_connection(observe->connection_entries);
    }
}

static void
delete_connection(AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr) {
    _anjay_observe_cleanup_connection(*conn_ptr);
    AVS_LIST_DELETE(conn_ptr);
}

static void delete_connection_if_empty(
        AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr) {
    if (!AVS_SORTED_SET_FIRST((*conn_ptr)->observations)) {
        assert(!AVS_SORTED_SET_FIRST((*conn_ptr)->observed_paths));
        assert(!(*conn_ptr)->unsent);
        assert(!(*conn_ptr)->unsent_last);
        delete_connection(conn_ptr);
    }
}

typedef struct {
    anjay_observe_connection_entry_t *conn_state;
    anjay_observation_t *observation;
} trigger_observe_args_t;

static void trigger_observe(avs_sched_t *sched, const void *args_);

static const anjay_observation_value_t *
newest_value(const anjay_observation_t *observation) {
    if (observation->last_unsent) {
        return observation->last_unsent;
    } else {
        assert(observation->last_sent);
        return observation->last_sent;
    }
}

typedef enum {
    SCHEDULE_PERIOD_MIN,
    SCHEDULE_PERIOD_MAX
} schedule_period_type_t;

static int schedule_trigger(anjay_observe_connection_entry_t *conn_state,
                            anjay_observation_t *observation,
                            int32_t period,
                            schedule_period_type_t period_type) {
    if (period < 0) {
        return 0;
    }

    avs_time_monotonic_t monotonic_now = avs_time_monotonic_now();
    avs_time_real_t real_now = avs_time_real_now();

    avs_time_real_t trigger_instant_real = avs_time_real_add(
            newest_value(observation)->timestamp,
            avs_time_duration_from_scalar(period, AVS_TIME_S));
    if (avs_time_real_before(trigger_instant_real, real_now)) {
        trigger_instant_real = real_now;
    }

    if (!avs_time_real_before(conn_state->next_trigger, trigger_instant_real)) {
        conn_state->next_trigger = trigger_instant_real;
    }
    if (period_type == SCHEDULE_PERIOD_MAX
            && !avs_time_real_before(observation->next_pmax_trigger,
                                     trigger_instant_real)) {
        observation->next_pmax_trigger = trigger_instant_real;
        if (!avs_time_real_before(conn_state->next_pmax_trigger,
                                  trigger_instant_real)) {
            conn_state->next_pmax_trigger = trigger_instant_real;
        }
    }

    avs_time_monotonic_t trigger_instant_monotonic = avs_time_monotonic_add(
            monotonic_now, avs_time_real_diff(trigger_instant_real, real_now));
    if (avs_time_monotonic_before(avs_sched_time(&observation->notify_task),
                                  trigger_instant_monotonic)) {
        anjay_log(
                LAZY_TRACE,
                _("Notify for token ") "%s" _(" already scheduled earlier "
                                              "than requested ") "%ld.%09lds",
                ANJAY_TOKEN_TO_STRING(observation->token),
                (long) trigger_instant_monotonic.since_monotonic_epoch.seconds,
                (long) trigger_instant_monotonic.since_monotonic_epoch
                        .nanoseconds);
        return 0;
    }

    anjay_log(
            LAZY_TRACE,
            _("Notify for token ") "%s" _(" scheduled: ") "%ld.%09lds",
            ANJAY_TOKEN_TO_STRING(observation->token),
            (long) trigger_instant_monotonic.since_monotonic_epoch.seconds,
            (long) trigger_instant_monotonic.since_monotonic_epoch.nanoseconds);

    int retval =
            AVS_SCHED_AT(_anjay_from_server(conn_state->conn_ref.server)->sched,
                         &observation->notify_task, trigger_instant_monotonic,
                         trigger_observe,
                         (&(const trigger_observe_args_t) {
                             .conn_state = conn_state,
                             .observation = observation
                         }),
                         sizeof(trigger_observe_args_t));
    if (retval) {
        anjay_log(ERROR,
                  _("Could not schedule automatic notification trigger, "
                    "result: ") "%d",
                  retval);
    }
    return retval;
}

static AVS_LIST(anjay_observation_value_t)
create_observation_value(const anjay_msg_details_t *details,
                         avs_coap_notify_reliability_hint_t reliability_hint,
                         anjay_observation_t *ref,
                         const avs_time_real_t *timestamp,
                         const anjay_batch_t *const *values) {
    const size_t values_count =
            _anjay_observe_is_error_details(details) ? 0 : ref->paths_count;
    const size_t element_size = offsetof(anjay_observation_value_t, values)
                                + values_count * sizeof(anjay_batch_t *);
    AVS_LIST(anjay_observation_value_t) result = (AVS_LIST(
            anjay_observation_value_t)) AVS_LIST_NEW_BUFFER(element_size);
    if (!result) {
        _anjay_log_oom();
        return NULL;
    }
    result->details = *details;
    result->reliability_hint = reliability_hint;
    memcpy((void *) (intptr_t) (const void *) &result->ref, &ref, sizeof(ref));
    result->timestamp = *timestamp;
    for (size_t i = 0; i < values_count; ++i) {
        assert(values);
        assert(values[i]);
        if (!(result->values[i] = _anjay_batch_acquire(values[i]))) {
            AVS_LIST_CLEAR(&result);
            break;
        }
    }
    return result;
}

static size_t count_queued_notifications(const anjay_observe_state_t *observe) {
    size_t count = 0;

    AVS_LIST(anjay_observe_connection_entry_t) conn;
    AVS_LIST_FOREACH(conn, observe->connection_entries) {
        count += AVS_LIST_SIZE(conn->unsent);
    }

    return count;
}

static bool is_observe_queue_full(const anjay_observe_state_t *observe) {
    if (observe->notify_queue_limit_mode == NOTIFY_QUEUE_UNLIMITED) {
        return false;
    }

    size_t num_queued = count_queued_notifications(observe);
    anjay_log(TRACE, "%u/%u" _(" queued notifications"), (unsigned) num_queued,
              (unsigned) observe->notify_queue_limit);

    assert(num_queued <= observe->notify_queue_limit);
    return num_queued >= observe->notify_queue_limit;
}

static AVS_LIST(anjay_observe_connection_entry_t)
find_oldest_queued_notification(anjay_observe_state_t *observe) {
    AVS_LIST(anjay_observe_connection_entry_t) oldest = NULL;

    AVS_LIST(anjay_observe_connection_entry_t) conn;
    AVS_LIST_FOREACH(conn, observe->connection_entries) {
        if (conn->unsent) {
            if (!oldest
                    || avs_time_real_before(conn->unsent->timestamp,
                                            oldest->unsent->timestamp)) {
                oldest = conn;
            }
        }
    }

    return oldest;
}

static anjay_observation_value_t *
detach_first_unsent_value(anjay_observe_connection_entry_t *conn_state) {
    assert(conn_state->unsent);
    anjay_observation_t *observation = conn_state->unsent->ref;
    if (observation->last_unsent == conn_state->unsent) {
        observation->last_unsent = NULL;
    }
    anjay_observation_value_t *result = AVS_LIST_DETACH(&conn_state->unsent);
    if (conn_state->unsent_last == result) {
        assert(!conn_state->unsent);
        conn_state->unsent_last = NULL;
    }
    return result;
}

static int drop_oldest_queued_notification(anjay_unlocked_t *anjay,
                                           anjay_observe_state_t *observe) {
    anjay_log(TRACE, "Try to drop oldest queued notification");
    AVS_LIST(anjay_observe_connection_entry_t) oldest =
            find_oldest_queued_notification(observe);

    AVS_ASSERT(oldest, "function is not supposed to be called when there are "
                       "no queued notifications");

    if (avs_coap_exchange_id_valid(oldest->notify_exchange_id)) {
        return -1;
    }

    anjay_observation_value_t *entry = detach_first_unsent_value(oldest);
    delete_value(anjay, &entry);
    return 0;
}

#    ifdef ANJAY_WITH_LWM2M12
static bool is_historical_queue_full(const anjay_observation_t *observation) {
    if (observation->historical_queue_size < 1) {
        return false;
    }

    anjay_log(TRACE, "%u/%u" _(" notifications in historical queue"),
              (unsigned) observation->notifications_count,
              (unsigned) observation->historical_queue_size);

    return observation->notifications_count
           >= (size_t) observation->historical_queue_size;
}

static AVS_LIST(anjay_observation_value_t) *
find_oldest_queued_notification_from_observation(
        anjay_observe_connection_entry_t *conn,
        anjay_observation_t *observation) {
    AVS_LIST(anjay_observation_value_t) *unsent_value;
    AVS_LIST_FOREACH_PTR(unsent_value, &conn->unsent) {
        if (unsent_value && *unsent_value
                && (*unsent_value)->ref == observation) {
            return unsent_value;
        }
    }

    return NULL;
}

static anjay_observation_value_t *detach_first_unsent_value_from_observation(
        AVS_LIST(anjay_observation_value_t) *value,
        anjay_observe_connection_entry_t *conn_state,
        anjay_observation_t *observation) {
    assert(conn_state->unsent);
    if (observation->last_unsent == *value) {
        observation->last_unsent = NULL;
    }

    anjay_observation_value_t *result = AVS_LIST_DETACH(value);

    if (conn_state->unsent_last == result) {
        assert(!conn_state->unsent);
        conn_state->unsent_last = NULL;
    }

    return result;
}

static void drop_oldest_queued_notification_from_observation(
        anjay_observe_connection_entry_t *conn_state,
        anjay_observation_t *observation) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn_state->conn_ref.server);
    AVS_LIST(anjay_observation_value_t) *oldest_value =
            find_oldest_queued_notification_from_observation(conn_state,
                                                             observation);

    AVS_ASSERT(oldest_value,
               "function is not supposed to be called when there are "
               "no notifications in historical queue");

    anjay_observation_value_t *entry =
            detach_first_unsent_value_from_observation(oldest_value, conn_state,
                                                       observation);
    delete_value(anjay, &entry);
}
#    endif // ANJAY_WITH_LWM2M12

typedef enum {
    INSERT_NEW_VALUE_ERROR = -1,
    INSERT_NEW_VALUE_SKIPPED = 0,
    INSERT_NEW_VALUE_INSERTED = 1
} insert_new_value_result_t;

static insert_new_value_result_t
insert_new_value(anjay_observe_connection_entry_t *conn_state,
                 anjay_observation_t *observation,
                 avs_coap_notify_reliability_hint_t reliability_hint,
                 const anjay_msg_details_t *details,
                 const avs_time_real_t *timestamp,
                 const anjay_batch_t *const *values) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn_state->conn_ref.server);
    anjay_observe_state_t *observe = &anjay->observe;
#    ifdef ANJAY_WITH_LWM2M12
    if (is_historical_queue_full(observation)) {
        drop_oldest_queued_notification_from_observation(conn_state,
                                                         observation);
    } else
#    endif // ANJAY_WITH_LWM2M12
            if (is_observe_queue_full(observe)) {
        switch (observe->notify_queue_limit_mode) {
        case NOTIFY_QUEUE_UNLIMITED:
            AVS_UNREACHABLE("is_observe_queue_full broken");
            return INSERT_NEW_VALUE_ERROR;

        case NOTIFY_QUEUE_DROP_OLDEST:
            assert(observe->notify_queue_limit != 0);
            if (drop_oldest_queued_notification(anjay, observe)) {
                anjay_log(
                        WARNING,
                        _("Stored notification queue is full, skipping new ")
                                _("notification for SSID ") "%u" _(
                                        ", limit: ") "%zu" _(", oldest Notify "
                                                             "still active"),
                        _anjay_server_ssid(conn_state->conn_ref.server),
                        observe->notify_queue_limit);
                return INSERT_NEW_VALUE_SKIPPED; // shouldn't be treated as a
                                                 // error in the layer above
            }
            break;
        }
    }

    AVS_LIST(anjay_observation_value_t) res_value =
            create_observation_value(details, reliability_hint, observation,
                                     timestamp, values);
    if (!res_value) {
        return INSERT_NEW_VALUE_ERROR;
    }

    AVS_LIST_APPEND(&conn_state->unsent_last, res_value);
#    ifdef ANJAY_WITH_LWM2M12
    observation->notifications_count++;
#    endif // ANJAY_WITH_LWM2M12
    conn_state->unsent_last = res_value;
    if (!conn_state->unsent) {
        conn_state->unsent = res_value;
    }
    observation->last_unsent = res_value;
    return INSERT_NEW_VALUE_INSERTED;
}

static int insert_error(anjay_observe_connection_entry_t *conn_state,
                        anjay_observation_t *observation,
                        int outer_result) {
    avs_sched_del(&observation->notify_task);
    const anjay_msg_details_t details = {
        .msg_code = _anjay_make_error_response_code(outer_result),
        .format = AVS_COAP_FORMAT_NONE
    };
    if (details.msg_code != -outer_result) {
        anjay_log(DEBUG, _("invalid error code: ") "%d", outer_result);
    }
    const avs_time_real_t timestamp = avs_time_real_now();
    return insert_new_value(conn_state, observation,
                            AVS_COAP_NOTIFY_PREFER_CONFIRMABLE, &details,
                            &timestamp, NULL)
                           == INSERT_NEW_VALUE_ERROR
                   ? -1
                   : 0;
}

static int get_effective_attrs(anjay_unlocked_t *anjay,
                               anjay_dm_r_attributes_t *out_attrs,
                               const anjay_uri_path_t *path,
                               anjay_ssid_t ssid) {
    const anjay_dm_t *dm;
#    ifdef ANJAY_WITH_LWM2M_GATEWAY
    if (_anjay_uri_path_has_prefix(path)) {
        if (_anjay_lwm2m_gateway_prefix_to_dm(anjay, path->prefix, &dm)) {
            return ANJAY_ERR_NOT_FOUND;
        }
    } else
#    endif // ANJAY_WITH_LWM2M_GATEWAY
    {
        dm = &anjay->dm;
    }
    anjay_dm_attrs_query_details_t details = {
        .obj = _anjay_uri_path_has(path, ANJAY_ID_OID)
                       ? _anjay_dm_find_object_by_oid(dm,
                                                      path->ids[ANJAY_ID_OID])
                       : NULL,
        .iid = ANJAY_ID_INVALID,
        .rid = ANJAY_ID_INVALID,
        .riid = ANJAY_ID_INVALID,
        .ssid = ssid,
        .with_server_level_attrs = true
    };

    if (details.obj && _anjay_uri_path_has(path, ANJAY_ID_IID)
            && !_anjay_dm_verify_instance_present(anjay, details.obj,
                                                  path->ids[ANJAY_ID_IID])) {
        details.iid = path->ids[ANJAY_ID_IID];
    } else {
        return _anjay_dm_effective_attrs(anjay, &details, out_attrs);
    }

    if (_anjay_uri_path_has(path, ANJAY_ID_RID)
            && !_anjay_dm_verify_resource_present(
                       anjay, details.obj, path->ids[ANJAY_ID_IID],
                       path->ids[ANJAY_ID_RID], NULL)) {
        details.rid = path->ids[ANJAY_ID_RID];
    } else {
        return _anjay_dm_effective_attrs(anjay, &details, out_attrs);
    }

    if (_anjay_uri_path_has(path, ANJAY_ID_RIID)
            && !_anjay_dm_verify_resource_instance_present(
                       anjay, details.obj, path->ids[ANJAY_ID_IID],
                       path->ids[ANJAY_ID_RID], path->ids[ANJAY_ID_RIID])) {
        details.riid = path->ids[ANJAY_ID_RIID];
    }
    return _anjay_dm_effective_attrs(anjay, &details, out_attrs);
}

static inline bool is_pmax_valid(anjay_dm_oi_attributes_t attr) {
    if (attr.max_period < 0) {
        return false;
    }

    if (attr.max_period == 0 || attr.max_period < attr.min_period) {
        anjay_log(DEBUG,
                  _("invalid pmax (") "%" PRIi32 _(
                          "); expected pmax > 0 && pmax >= pmin (") "%" PRIi32
                          _(")"),
                  attr.max_period, attr.min_period);
        return false;
    }

    return true;
}

static void update_batch_pmax(int32_t *out_ptr,
                              const anjay_dm_r_attributes_t *attrs) {
    if (is_pmax_valid(attrs->common)
            && (*out_ptr < 0 || attrs->common.max_period < *out_ptr)) {
        *out_ptr = attrs->common.max_period;
    }
}

int _anjay_observe_schedule_pmax_trigger(
        anjay_observe_connection_entry_t *conn_state,
        anjay_observation_t *observation) {
    int32_t pmax = -1;

#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    if (!_anjay_dm_resource_attributes_empty(&observation->attrs)) {
        pmax = observation->attrs.common.max_period;
        if (pmax < 0) {
            int result;
            anjay_iid_t server_iid;
            anjay_unlocked_t *anjay =
                    _anjay_from_server(conn_state->conn_ref.server);
            if ((result = _anjay_find_server_iid(
                         anjay, _anjay_server_ssid(conn_state->conn_ref.server),
                         &server_iid))
                    || (result = _anjay_read_period(
                                anjay, server_iid,
                                ANJAY_DM_RID_SERVER_DEFAULT_PMAX, &pmax))) {
                return result;
            }
        }
    } else {
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
        for (size_t i = 0; i < observation->paths_count; ++i) {
            anjay_dm_r_attributes_t attrs;
            int result = get_effective_attrs(
                    _anjay_from_server(conn_state->conn_ref.server), &attrs,
                    &observation->paths[i],
                    _anjay_server_ssid(conn_state->conn_ref.server));
            if (result) {
                anjay_log(DEBUG,
                          _("Could not get observe attributes, result: ") "%d",
                          result);
                return result;
            }

            update_batch_pmax(&pmax, &attrs);
        }
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    }
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES

    if (pmax >= 0) {
        return schedule_trigger(conn_state, observation, pmax,
                                SCHEDULE_PERIOD_MAX);
    }
    return 0;
}

static int insert_initial_value(anjay_observe_connection_entry_t *conn_state,
                                anjay_observation_t *observation,
                                const anjay_msg_details_t *details,
                                const avs_time_real_t *timestamp,
                                const anjay_batch_t *const *values) {
    assert(!observation->last_sent);
    assert(!observation->last_unsent);

    avs_time_real_t now = avs_time_real_now();

    int result = -1;
    // we assume that the initial value should be treated as sent,
    // even though we haven't actually sent it ourselves
    if ((observation->last_sent = create_observation_value(
                 details, AVS_COAP_NOTIFY_PREFER_NON_CONFIRMABLE, observation,
                 timestamp, values))
            && !(result = _anjay_observe_schedule_pmax_trigger(conn_state,
                                                               observation))) {
        observation->last_confirmable = now;
    }
    return result;
}

typedef enum { PATHS_POINTER_LIST, PATHS_POINTER_ARRAY } paths_pointer_type_t;

typedef struct {
    paths_pointer_type_t type;
    const anjay_uri_path_t *paths;
    size_t count;
} paths_arg_t;

static AVS_SORTED_SET_ELEM(anjay_observation_t)
create_detached_observation(const avs_coap_token_t *token,
                            const anjay_request_t *request,
                            const paths_arg_t *paths
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
                            ,
                            const anjay_dm_r_attributes_t *attributes
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
) {
    AVS_SORTED_SET_ELEM(anjay_observation_t) new_observation =
            (AVS_SORTED_SET_ELEM(anjay_observation_t))
                    AVS_SORTED_SET_ELEM_NEW_BUFFER(
                            offsetof(anjay_observation_t, paths)
                            + paths->count * sizeof(const anjay_uri_path_t));
    if (!new_observation) {
        _anjay_log_oom();
        return NULL;
    }
    memcpy((void *) (intptr_t) (const void *) &new_observation->token, token,
           sizeof(*token));
    memcpy((void *) (intptr_t) (const void *) &new_observation->action,
           &request->action, sizeof(request->action));
    memcpy((void *) (intptr_t) (const void *) &new_observation->paths_count,
           &paths->count, sizeof(paths->count));
    if (paths->type == PATHS_POINTER_LIST) {
        AVS_LIST(anjay_uri_path_t) it =
                (AVS_LIST(anjay_uri_path_t)) (intptr_t) paths->paths;
        for (size_t i = 0; i < paths->count; ++i) {
            memcpy((void *) (intptr_t) (const void *) &new_observation
                           ->paths[i],
                   it, sizeof(*it));
            AVS_LIST_ADVANCE(&it);
        }
    } else {
        assert(paths->count == 1);
        memcpy((void *) (intptr_t) (const void *) &new_observation->paths[0],
               paths->paths, sizeof(*paths->paths));
    }
    new_observation->next_pmax_trigger = AVS_TIME_REAL_INVALID;
#    ifdef ANJAY_WITH_LWM2M12
    new_observation->historical_queue_size = -1;
#    endif // ANJAY_WITH_LWM2M12
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    memcpy((void *) (intptr_t) (const void *) &new_observation->attrs,
           attributes, sizeof(new_observation->attrs));
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
    return new_observation;
}

static AVS_LIST(anjay_observe_connection_entry_t) *
find_connection_state_insert_ptr(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            &_anjay_from_server(ref.server)->observe.connection_entries;
    while (*conn_ptr && connection_ref_cmp(&(*conn_ptr)->conn_ref, &ref) < 0) {
        AVS_LIST_ADVANCE_PTR(&conn_ptr);
    }
    return conn_ptr;
}

AVS_LIST(anjay_observe_connection_entry_t) *
_anjay_observe_find_connection_state(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            find_connection_state_insert_ptr(ref);
    if (*conn_ptr && connection_ref_cmp(&(*conn_ptr)->conn_ref, &ref) == 0) {
        return conn_ptr;
    }
    return NULL;
}

static AVS_LIST(anjay_observe_connection_entry_t) *
find_or_create_connection_state(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            find_connection_state_insert_ptr(ref);
    if (!*conn_ptr || connection_ref_cmp(&(*conn_ptr)->conn_ref, &ref) != 0) {
        if (!AVS_LIST_INSERT_NEW(anjay_observe_connection_entry_t, conn_ptr)
                || !((*conn_ptr)->observations = AVS_SORTED_SET_NEW(
                             anjay_observation_t, _anjay_observation_cmp))
                || !((*conn_ptr)->observed_paths = AVS_SORTED_SET_NEW(
                             anjay_observe_path_entry_t,
                             _anjay_observe_path_entry_cmp))) {
            _anjay_log_oom();
            if (*conn_ptr) {
                AVS_SORTED_SET_DELETE(&(*conn_ptr)->observations);
                AVS_LIST_DELETE(conn_ptr);
            }
            return NULL;
        }
        memcpy((void *) (intptr_t) (const void *) &(*conn_ptr)->conn_ref, &ref,
               sizeof(ref));
        (*conn_ptr)->next_trigger = AVS_TIME_REAL_INVALID;
        (*conn_ptr)->next_pmax_trigger = AVS_TIME_REAL_INVALID;
    }
    return conn_ptr;
}

static int schedule_all_triggers(anjay_observe_connection_entry_t *conn) {
    int result = 0;
    AVS_SORTED_SET_ELEM(anjay_observation_t) observation;
    AVS_SORTED_SET_FOREACH(observation, conn->observations) {
        if (!observation->notify_task) {
            _anjay_update_ret(&result, _anjay_observe_schedule_pmax_trigger(
                                               conn, observation));
        }
    }
    return result;
}

static void flush_next_unsent(anjay_observe_connection_entry_t *conn);

static void flush_send_queue_job(avs_sched_t *sched, const void *conn_ptr) {
    anjay_t *anjay_locked = _anjay_get_from_sched(sched);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    anjay_observe_connection_entry_t *conn =
            *(anjay_observe_connection_entry_t *const *) conn_ptr;
    if (conn && conn->unsent
            && !avs_coap_exchange_id_valid(conn->notify_exchange_id)
            && _anjay_connection_ready_for_outgoing_message(conn->conn_ref)
            && _anjay_connection_get_online_socket(conn->conn_ref)) {
        flush_next_unsent(conn);
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

static int
sched_flush_send_queue(AVS_LIST(anjay_observe_connection_entry_t) conn) {
    if (conn->flush_task
            || avs_coap_exchange_id_valid(conn->notify_exchange_id)) {
        anjay_log(TRACE, _("skipping notification flush scheduling: flush "
                           "already scheduled"));
        return 0;
    }
    if (AVS_SCHED_NOW(_anjay_from_server(conn->conn_ref.server)->sched,
                      &conn->flush_task, flush_send_queue_job, &conn,
                      sizeof(conn))) {
        anjay_log(WARNING, _("Could not schedule notification flush"));
        return -1;
    }
    return 0;
}

static int sched_flush(anjay_observe_connection_entry_t *conn) {
    if (conn->unsent) {
        return sched_flush_send_queue(conn);
    } else {
        return schedule_all_triggers(conn);
    }
}

static void
delete_observation(AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr,
                   AVS_SORTED_SET_ELEM(anjay_observation_t) *observation_ptr) {
    AVS_LIST(anjay_observe_connection_entry_t) conn = *conn_ptr;
    clear_observation(conn, *observation_ptr);
    detach_observation(conn, *observation_ptr);
    AVS_SORTED_SET_ELEM_DELETE_DETACHED(observation_ptr);
    delete_connection_if_empty(conn_ptr);

    if (*conn_ptr == conn) {
        // Connection has not been removed
        sched_flush(conn);
    }
}

static void
recalculate_conn_trigger_times(anjay_observe_connection_entry_t *conn) {
    avs_time_monotonic_t monotonic_now = avs_time_monotonic_now();
    avs_time_real_t real_now = avs_time_real_now();
    conn->next_trigger = AVS_TIME_REAL_INVALID;
    conn->next_pmax_trigger = AVS_TIME_REAL_INVALID;
    AVS_SORTED_SET_ELEM(anjay_observation_t) observation;
    AVS_SORTED_SET_FOREACH(observation, conn->observations) {
        if (avs_time_real_valid(observation->next_pmax_trigger)
                && !avs_time_real_before(conn->next_pmax_trigger,
                                         observation->next_pmax_trigger)) {
            conn->next_pmax_trigger = observation->next_pmax_trigger;
        }
        avs_time_real_t next_trigger = avs_time_real_add(
                real_now,
                avs_time_monotonic_diff(avs_sched_time(
                                                &observation->notify_task),
                                        monotonic_now));
        if (avs_time_real_valid(next_trigger)
                && !avs_time_real_before(conn->next_trigger, next_trigger)) {
            conn->next_trigger = next_trigger;
        }
    }
}

static void observe_remove_entry(anjay_connection_ref_t connection,
                                 const avs_coap_token_t *token) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(connection);
    if (!conn_ptr) {
        return;
    }
    cancel_ongoing_notify_exchange(*conn_ptr);
    AVS_SORTED_SET_ELEM(anjay_observation_t) observation =
            AVS_SORTED_SET_FIND((*conn_ptr)->observations,
                                _anjay_observation_query(token));
    if (observation) {
        delete_observation(conn_ptr, &observation);
    }
    if (*conn_ptr) {
        recalculate_conn_trigger_times(*conn_ptr);
    }
}

void _anjay_observe_cancel_handler(avs_coap_observe_id_t id, void *ref_ptr) {
    observe_remove_entry(*(anjay_connection_ref_t *) ref_ptr, &id.token);
    avs_free(ref_ptr);
}

static int start_coap_observe(anjay_connection_ref_t connection,
                              const anjay_request_t *request) {
    anjay_connection_ref_t *heap_conn = (anjay_connection_ref_t *) avs_malloc(
            sizeof(anjay_connection_ref_t));
    if (!heap_conn) {
        return -1;
    }
    *heap_conn = connection;
    if (avs_is_err(avs_coap_observe_streaming_start(
                request->ctx, *request->observe, _anjay_observe_cancel_handler,
                heap_conn))) {
        avs_free(heap_conn);
        return -1;
    }
    return 0;
}

static int
attach_new_observation(anjay_observe_connection_entry_t *conn_state,
                       AVS_SORTED_SET_ELEM(anjay_observation_t) observation) {
    AVS_SORTED_SET_INSERT(conn_state->observations, observation);
    int result = _anjay_observe_add_to_observed_paths(conn_state, observation);
    if (result) {
        AVS_SORTED_SET_DETACH(conn_state->observations, observation);
    }
    return result;
}

static AVS_SORTED_SET_ELEM(anjay_observation_t)
put_entry_into_connection_state(const anjay_request_t *request,
                                anjay_observe_connection_entry_t *conn_state,
                                const paths_arg_t *paths
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
                                ,
                                const anjay_dm_r_attributes_t *attributes
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
) {
    AVS_SORTED_SET_ELEM(anjay_observation_t) observation =
            create_detached_observation(&request->observe->token, request, paths
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
                                        ,
                                        attributes
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
            );
    if (!observation) {
        return NULL;
    }
    assert(!AVS_SORTED_SET_FIND(conn_state->observations, observation));

    if (attach_new_observation(conn_state, observation)) {
        clear_observation(conn_state, observation);
        AVS_SORTED_SET_ELEM_DELETE_DETACHED(&observation);
        return NULL;
    }
    return observation;
}

static int read_as_batch(anjay_unlocked_t *anjay,
                         const anjay_dm_installed_object_t *obj_ptr,
                         const anjay_dm_path_info_t *path_info,
                         anjay_request_action_t action,
                         anjay_ssid_t connection_ssid,
                         const avs_time_real_t *timestamp,
                         anjay_batch_t **out_batch) {
    assert(out_batch && !*out_batch);
    anjay_batch_builder_t *builder = _anjay_batch_builder_new();
    if (!builder) {
        _anjay_log_oom();
        return -1;
    }

    int result = _anjay_dm_read_into_batch(builder, anjay, obj_ptr, path_info,
                                           connection_ssid, timestamp);
#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    if (action == ANJAY_ACTION_READ_COMPOSITE
            && (result == ANJAY_ERR_UNAUTHORIZED
                || result == ANJAY_ERR_NOT_FOUND)) {
        result = 0;
    }
#    else  // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    (void) action;
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    if (!result && !(*out_batch = _anjay_batch_builder_compile(&builder))) {
        _anjay_log_oom();
        result = -1;
    }
    _anjay_batch_builder_cleanup(&builder);
    return result;
}

static inline const anjay_batch_t *const *
cast_to_const_batch_array(anjay_batch_t **batch_array) {
    return (const anjay_batch_t *const *) batch_array;
}

#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
static anjay_uri_path_t
get_composite_root_path(const anjay_batch_t *const *values,
                        size_t values_count) {
    anjay_uri_path_t prefix_buf = MAKE_ROOT_PATH();
    const anjay_uri_path_t *prefix_ptr = NULL;
    for (size_t i = 0; i < values_count; ++i) {
        _anjay_batch_update_common_path_prefix(&prefix_ptr, &prefix_buf,
                                               values[i]);
    }
    return prefix_buf;
}
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)

static anjay_uri_path_t get_response_path(anjay_observation_value_t *value) {
    anjay_observation_t *observation = value->ref;
#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    if (observation->action == ANJAY_ACTION_READ_COMPOSITE) {
        return get_composite_root_path(cast_to_const_batch_array(value->values),
                                       observation->paths_count);
    }
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    return observation->paths[0];
}

static int write_notify_payload(size_t payload_offset,
                                void *payload_buf,
                                size_t payload_buf_size,
                                size_t *out_payload_chunk_size,
                                void *conn_) {
    anjay_observe_connection_entry_t *conn =
            (anjay_observe_connection_entry_t *) conn_;
    if (payload_offset != conn->serialization_state.expected_offset) {
        anjay_log(DEBUG,
                  _("Server requested unexpected chunk of payload (expected "
                    "offset ") "%u" _(", got ") "%u" _(")"),
                  (unsigned) conn->serialization_state.expected_offset,
                  (unsigned) payload_offset);
        return -1;
    }

    anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
    anjay_observation_value_t *value = conn->unsent;
    anjay_observation_t *observation = value->ref;

    char *write_ptr = (char *) payload_buf;
    const char *end_ptr = write_ptr + payload_buf_size;
    while (true) {
        size_t bytes_read;
        if (avs_is_err(avs_stream_read(conn->serialization_state.membuf_stream,
                                       &bytes_read, NULL, write_ptr,
                                       (size_t) (end_ptr - write_ptr)))) {
            return -1;
        }
        write_ptr += bytes_read;
        if (write_ptr >= end_ptr || !conn->serialization_state.out_ctx) {
            break;
        }
        // NOTE: Access Control permissions have been checked during the
        // read_as_batch() stage, so we're "spoofing" ANJAY_SSID_BOOTSTRAP
        // as the permissions are checked now
        int result = _anjay_batch_data_output_entry(
                anjay, value->values[conn->serialization_state.curr_value_idx],
                ANJAY_SSID_BOOTSTRAP,
                conn->serialization_state.serialization_time,
                &conn->serialization_state.output_state,
                conn->serialization_state.out_ctx);
        if (!result && !conn->serialization_state.output_state) {
            ++conn->serialization_state.curr_value_idx;
            if (conn->serialization_state.curr_value_idx
                    >= observation->paths_count) {
                result = _anjay_output_ctx_destroy_and_process_result(
                        &conn->serialization_state.out_ctx, result);
            }
        }
        if (result) {
            return result;
        }
    }
    *out_payload_chunk_size = (size_t) (write_ptr - (char *) payload_buf);
    conn->serialization_state.expected_offset += *out_payload_chunk_size;
    return 0;
}

static anjay_msg_details_t
initial_response_details(anjay_unlocked_t *anjay,
                         const anjay_request_t *request,
                         anjay_lwm2m_version_t lwm2m_version,
                         const anjay_batch_t *const *values) {
    bool requires_hierarchical_format;
#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    if (request->action == ANJAY_ACTION_READ_COMPOSITE) {
        requires_hierarchical_format = true;
    } else
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    {
        assert(request->action == ANJAY_ACTION_READ);
        assert(values);
        requires_hierarchical_format =
                _anjay_batch_data_requires_hierarchical_format(values[0]);
    }
    return _anjay_dm_response_details_for_read(
            anjay, request, requires_hierarchical_format, lwm2m_version);
}

static int multiple_batches_item_count(anjay_unlocked_t *anjay,
                                       size_t values_count,
                                       const anjay_batch_t *const *values,
                                       size_t *out_count) {
    size_t item_count = 0;
    for (size_t i = 0; i < values_count; ++i) {
        size_t batch_count;
        if (_anjay_batch_outputable_item_count(
                    anjay, values[i], ANJAY_SSID_BOOTSTRAP, &batch_count)) {
            return -1;
        } else {
            item_count += batch_count;
        }
    }
    *out_count = item_count;
    return 0;
}

static int send_initial_response(anjay_unlocked_t *anjay,
                                 const anjay_msg_details_t *details,
                                 const anjay_request_t *request,
                                 size_t values_count,
                                 const anjay_batch_t *const *values) {

    avs_stream_t *notify_stream =
            _anjay_coap_setup_response_stream(request->ctx, details);
    if (!notify_stream) {
        return -1;
    }

    anjay_uri_path_t root_path = request->uri;
#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
    if (request->action == ANJAY_ACTION_READ_COMPOSITE) {
        root_path = get_composite_root_path(values, values_count);
    }
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)

    size_t item_count;
    anjay_unlocked_output_ctx_t *out_ctx = NULL;
    int result = _anjay_output_dynamic_construct(
            &out_ctx, notify_stream, &root_path, details->format,
            multiple_batches_item_count(anjay, values_count, values,
                                        &item_count)
                    ? NULL
                    : &item_count,
            request->action);
    for (size_t i = 0; !result && i < values_count; ++i) {
        // NOTE: Access Control permissions have been checked during the
        // read_as_batch() stage, so we're "spoofing" ANJAY_SSID_BOOTSTRAP
        // as the permissions are checked now
        result = _anjay_batch_data_output(anjay, values[i],
                                          ANJAY_SSID_BOOTSTRAP, out_ctx);
    }
    return _anjay_output_ctx_destroy_and_process_result(&out_ctx, result);
}

#    ifdef ANJAY_TEST
// This defines a mock macro for send_initial_response(),
// so it needs to be included after definition of the real
// send_initial_response(), but before its usages.
#        include "tests/core/observe/observe_mock.h"
#    endif // ANJAY_TEST

static void delete_batch_array(anjay_batch_t ***batches_ptr,
                               size_t batches_count) {
    for (size_t i = 0; i < batches_count; ++i) {
        if ((*batches_ptr)[i]) {
            _anjay_batch_release(&(*batches_ptr)[i]);
        }
    }
    avs_free(*batches_ptr);
    *batches_ptr = NULL;
}

static int read_observation_path(anjay_unlocked_t *anjay,
                                 const anjay_uri_path_t *path,
                                 anjay_request_action_t action,
                                 anjay_ssid_t connection_ssid,
                                 const avs_time_real_t *timestamp,
                                 anjay_batch_t **out_batch) {
    const anjay_dm_installed_object_t *obj = NULL;
    if (_anjay_uri_path_has(path, ANJAY_ID_OID)) {
        const anjay_dm_t *dm;
#    ifdef ANJAY_WITH_LWM2M_GATEWAY
        if (_anjay_uri_path_has_prefix(path)) {
            if (_anjay_lwm2m_gateway_prefix_to_dm(anjay, path->prefix, &dm)) {
                return ANJAY_ERR_NOT_FOUND;
            }
        } else
#    endif // ANJAY_WITH_LWM2M_GATEWAY
        {
            dm = &anjay->dm;
        }
        obj = _anjay_dm_find_object_by_oid(dm, path->ids[ANJAY_ID_OID]);
    }
    int result;
    anjay_dm_path_info_t path_info;
    (void) ((result = _anjay_dm_path_info(anjay, obj, path, &path_info))
            || (result = read_as_batch(anjay, obj, &path_info, action,
                                       connection_ssid, timestamp, out_batch)));
    return result;
}

static int read_observation_values(anjay_unlocked_t *anjay,
                                   const paths_arg_t *paths,
                                   anjay_request_action_t action,
                                   anjay_ssid_t connection_ssid,
                                   const avs_time_real_t *timestamp,
                                   anjay_batch_t ***out_batches) {
    assert(out_batches && !*out_batches);
    assert(paths->type != PATHS_POINTER_LIST
           || paths->count == AVS_LIST_SIZE(paths->paths));

    if (paths->count
            && !(*out_batches = (anjay_batch_t **) avs_calloc(
                         paths->count, sizeof(anjay_batch_t *)))) {
        _anjay_log_oom();
        return -1;
    }

    int result = 0;
    switch (paths->type) {
    case PATHS_POINTER_LIST: {
        size_t index = 0;
        AVS_LIST(const anjay_uri_path_t) path;
        AVS_LIST_FOREACH(path, paths->paths) {
#    ifdef ANJAY_WITH_LWM2M_GATEWAY
            if (action == ANJAY_ACTION_READ_COMPOSITE
                    && _anjay_uri_path_has_prefix(path)) {
                dm_log(ERROR, _("Observe Composite on End Devices DMs is not "
                                "supported"));
                result = ANJAY_ERR_METHOD_NOT_ALLOWED;
                break;
            }
#    endif // ANJAY_WITH_LWM2M_GATEWAY
            if ((result = read_observation_path(anjay, path, action,
                                                connection_ssid, timestamp,
                                                &(*out_batches)[index]))) {
                break;
            }
            ++index;
        }
        break;
    }
    case PATHS_POINTER_ARRAY:
        for (size_t index = 0; index < paths->count; ++index) {
#    ifdef ANJAY_WITH_LWM2M_GATEWAY
            if (action == ANJAY_ACTION_READ_COMPOSITE
                    && _anjay_uri_path_has_prefix(&paths->paths[index])) {
                dm_log(ERROR, _("Observe Composite on End Devices DMs is not "
                                "supported"));
                result = ANJAY_ERR_METHOD_NOT_ALLOWED;
                break;
            }
#    endif // ANJAY_WITH_LWM2M_GATEWAY
            if ((result = read_observation_path(
                         anjay, &paths->paths[index], action, connection_ssid,
                         timestamp, &(*out_batches)[index]))) {
                break;
            }
        }
        break;
    default:
        AVS_UNREACHABLE("The switch above shall be exhaustive");
        result = -1;
    }

    if (result) {
        delete_batch_array(out_batches, paths->count);
    }
    return result;
}

static int observe_handle(anjay_connection_ref_t ref,
                          const paths_arg_t *paths,
                          const anjay_request_t *request) {
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    anjay_dm_r_attributes_t attributes = ANJAY_DM_R_ATTRIBUTES_EMPTY;
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES

    if (!_anjay_dm_request_attrs_empty(&request->attributes)) {
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
        if (_anjay_server_registration_info(ref.server)->lwm2m_version
                < ANJAY_LWM2M_VERSION_1_2) {
            return ANJAY_ERR_BAD_REQUEST;
        }

        _anjay_update_r_attrs(&attributes, &request->attributes);
        if (!_anjay_r_attrs_valid(&attributes)) {
            return ANJAY_ERR_BAD_REQUEST;
        }
#    else  // ANJAY_WITH_OBSERVATION_ATTRIBUTES
        return ANJAY_ERR_BAD_REQUEST;
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
    }

    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            find_or_create_connection_state(ref);
    if (!conn_ptr) {
        return -1;
    }

    anjay_unlocked_t *anjay = _anjay_from_server(ref.server);
    const avs_time_real_t timestamp = avs_time_real_now();

    AVS_SORTED_SET_ELEM(anjay_observation_t) observation;
    anjay_msg_details_t response_details;
    anjay_batch_t **batches = NULL;
    int result = read_observation_values(anjay, paths, request->action,
                                         _anjay_server_ssid(ref.server),
                                         &timestamp, &batches);
    if (result) {
        delete_connection_if_empty(conn_ptr);
        return result;
    }
    response_details = initial_response_details(
            anjay, request,
            _anjay_server_registration_info(ref.server)->lwm2m_version,
            cast_to_const_batch_array(batches));

    if (!(observation =
                  put_entry_into_connection_state(request, *conn_ptr, paths
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
                                                  ,
                                                  &attributes
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
                                                  ))
            || insert_initial_value(*conn_ptr, observation, &response_details,
                                    &timestamp,
                                    cast_to_const_batch_array(batches))
            || start_coap_observe(ref, request)) {
        result = -1;
    }
    // No matter if we succeeded with adding the observation to internal
    // state or not, as long as we have some payload, we may as well just
    // "process the request as usual" (RFC 7641, section 4.1).
    int send_result = send_initial_response(anjay, &response_details, request,
                                            paths->count,
                                            cast_to_const_batch_array(batches));

    if (result || send_result) {
        // On success, avs_coap_observe_cancel() calls
        // _anjay_observe_cancel_handler() to remove the Anjay entry.
        if (result
                || avs_is_err(avs_coap_observe_cancel(
                           _anjay_connection_get_coap(ref),
                           *request->observe))) {
            observe_remove_entry(ref, &request->observe->token);
            if (conn_ptr && *conn_ptr) {
                delete_connection_if_empty(conn_ptr);
            }
        }
    }
    delete_batch_array(&batches, paths->count);

    // avs_coap sends an error if building the response failed. If only
    // observation registration failed, avs_coap sends a normal Read response.
    return send_result;
}

int _anjay_observe_handle(anjay_connection_ref_t ref,
                          const anjay_request_t *request) {
    assert(request->action == ANJAY_ACTION_READ);
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    if (!_anjay_uri_path_has(&request->uri, ANJAY_ID_RID)
            && !_anjay_dm_resource_specific_request_attrs_empty(
                       &request->attributes)) {
        return ANJAY_ERR_BAD_REQUEST;
    }
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
    return observe_handle(ref,
                          &(const paths_arg_t) {
                              .type = PATHS_POINTER_ARRAY,
                              .paths = &request->uri,
                              .count = 1
                          },
                          request);
}

#    if defined(ANJAY_WITH_LWM2M11) \
            && !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)
int _anjay_observe_composite_handle(anjay_connection_ref_t ref,
                                    AVS_LIST(anjay_uri_path_t) paths,
                                    const anjay_request_t *request) {
    assert(request->action == ANJAY_ACTION_READ_COMPOSITE);
#        ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
    if (!_anjay_dm_resource_specific_request_attrs_empty(
                &request->attributes)) {
        return ANJAY_ERR_BAD_REQUEST;
    }
#        endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
    return observe_handle(ref,
                          &(const paths_arg_t) {
                              .type = PATHS_POINTER_LIST,
                              .paths = paths,
                              .count = AVS_LIST_SIZE(paths)
                          },
                          request);
}
#    endif // defined(ANJAY_WITH_LWM2M11) &&
           // !defined(ANJAY_WITHOUT_COMPOSITE_OPERATIONS)

static int observe_gc_ssid_iterate(anjay_unlocked_t *anjay,
                                   anjay_ssid_t ssid,
                                   void *conn_ptr_ptr_) {
    (void) anjay;
    AVS_LIST(anjay_observe_connection_entry_t) **conn_ptr_ptr =
            (AVS_LIST(anjay_observe_connection_entry_t) **) conn_ptr_ptr_;
    while (**conn_ptr_ptr
           && _anjay_server_ssid((**conn_ptr_ptr)->conn_ref.server) < ssid) {
        delete_connection(*conn_ptr_ptr);
    }
    while (**conn_ptr_ptr
           && _anjay_server_ssid((**conn_ptr_ptr)->conn_ref.server) == ssid) {
        AVS_LIST_ADVANCE_PTR(conn_ptr_ptr);
    }
    return 0;
}

void _anjay_observe_gc(anjay_unlocked_t *anjay) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            &anjay->observe.connection_entries;
    _anjay_servers_foreach_ssid(anjay, observe_gc_ssid_iterate, &conn_ptr);
    while (*conn_ptr) {
        delete_connection(conn_ptr);
    }
}

static bool has_pmax_expired(const anjay_observation_value_t *value,
                             const anjay_dm_oi_attributes_t *attrs) {
    return is_pmax_valid(*attrs)
           && avs_time_real_diff(avs_time_real_now(), value->timestamp).seconds
                      >= attrs->max_period;
}

static bool has_epmin_expired(const anjay_batch_t *value_element,
                              const anjay_dm_oi_attributes_t *attrs) {
    return attrs->min_eval_period == ANJAY_ATTRIB_INTEGER_NONE
           || avs_time_real_diff(avs_time_real_now(),
                                 _anjay_batch_get_compilation_time(
                                         value_element))
                              .seconds
                      >= attrs->min_eval_period;
}

static bool process_step(const anjay_dm_r_attributes_t *attrs,
                         double previous_value,
                         double new_value) {
    return !isnan(attrs->step)
           && fabs(new_value - previous_value) >= attrs->step;
}

static bool
process_ltgt(double threshold, double previous_value, double new_value) {
    return !isnan(threshold)
           && ((previous_value <= threshold && new_value > threshold)
               || (previous_value >= threshold && new_value < threshold));
}

#    ifdef ANJAY_WITH_LWM2M12
static bool process_edge(anjay_dm_edge_attr_t edge,
                         bool new_value,
                         bool is_previous_value_boolean,
                         bool is_new_value_boolean) {
    if (!is_previous_value_boolean || !is_new_value_boolean) {
        return false;
    }
    switch (edge) {
    case ANJAY_DM_EDGE_ATTR_FALLING:
        return !new_value;
    case ANJAY_DM_EDGE_ATTR_RISING:
        return new_value;
    default:
        return false;
    }
}
#    endif // ANJAY_WITH_LWM2M12

static bool should_update(const anjay_uri_path_t *path,
                          const anjay_dm_r_attributes_t *attrs,
                          const anjay_batch_t *previous_value,
                          const anjay_batch_t *new_value) {
    if (_anjay_batch_values_equal(previous_value, new_value)) {
        return false;
    }

    double previous_numeric = NAN;
    double new_numeric = NAN;
    bool is_previous_value_boolean = false;
    bool is_new_value_boolean = false;
    bool new_boolean = false;
    if (_anjay_uri_path_has(path, ANJAY_ID_RID)) {
        previous_numeric = _anjay_batch_data_numeric_value(previous_value);
        new_numeric = _anjay_batch_data_numeric_value(new_value);
        if (!_anjay_batch_data_boolean_value(previous_value, NULL)) {
            is_previous_value_boolean = true;
        }
        if (!_anjay_batch_data_boolean_value(new_value, &new_boolean)) {
            is_new_value_boolean = true;
        }
    }
    if ((isnan(new_numeric) && !is_new_value_boolean)
            || (isnan(previous_numeric) && !is_previous_value_boolean)
            || (isnan(attrs->greater_than) && isnan(attrs->less_than)
                && isnan(attrs->step)
#    ifdef ANJAY_WITH_LWM2M12
                && attrs->edge == ANJAY_DM_EDGE_ATTR_NONE
#    endif // ANJAY_WITH_LWM2M12
                )) {
        // either previous or current value is not numeric/boolean, or none of
        // lt/gt/st/edge attributes are set - notifying each value change
        return true;
    }

    return process_step(attrs, previous_numeric, new_numeric)
           || process_ltgt(attrs->less_than, previous_numeric, new_numeric)
           || process_ltgt(attrs->greater_than, previous_numeric, new_numeric)
#    ifdef ANJAY_WITH_LWM2M12
           || process_edge(attrs->edge, new_boolean, is_previous_value_boolean,
                           is_new_value_boolean)
#    endif // ANJAY_WITH_LWM2M12
            ;
}

static bool confirmable_required(const anjay_observe_connection_entry_t *conn) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
    anjay_socket_transport_t transport =
            _anjay_connection_transport(conn->conn_ref);
    anjay_observation_t *observation = conn->unsent->ref;
    avs_time_real_t confirmable_necessary_at = avs_time_real_add(
            observation->last_confirmable,
            avs_time_duration_diff(
                    avs_time_duration_from_scalar(1, AVS_TIME_DAY),
                    _anjay_max_transmit_wait_for_transport(anjay, transport)));
    return !avs_time_real_before(avs_time_real_now(), confirmable_necessary_at);
}

static void value_sent(anjay_observe_connection_entry_t *conn_state) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn_state->conn_ref.server);
    anjay_observation_value_t *sent = detach_first_unsent_value(conn_state);
    anjay_observation_t *observation = sent->ref;
    assert(AVS_LIST_SIZE(observation->last_sent) <= 1);
    if (observation->last_sent) {
        delete_value(anjay, &observation->last_sent);
    }
    observation->last_sent = sent;
}

static bool notification_storing_enabled(anjay_connection_ref_t conn_ref) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn_ref.server);
    anjay_iid_t server_iid;
    if (!_anjay_find_server_iid(anjay, _anjay_server_ssid(conn_ref.server),
                                &server_iid)) {
        const anjay_uri_path_t path =
                MAKE_RESOURCE_PATH(ANJAY_DM_OID_SERVER, server_iid,
                                   ANJAY_DM_RID_SERVER_NOTIFICATION_STORING);
        bool storing;
        if (!_anjay_dm_read_resource_bool(anjay, &path, &storing) && !storing) {
            // default value is true, use false only if explicitly set
            return false;
        }
    }
    return true;
}

static void remove_all_unsent_values(anjay_observe_connection_entry_t *conn) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
    while (conn->unsent && !is_error_value(conn->unsent)) {
        AVS_LIST(anjay_observation_value_t) value =
                detach_first_unsent_value(conn);
        delete_value(anjay, &value);
    }
}

#    ifdef ANJAY_WITH_LWM2M12
static void remove_last_unsent_value_from_observation(
        anjay_observe_connection_entry_t *conn,
        anjay_observation_t *observation) {
    anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
    AVS_ASSERT(observation->historical_queue_size == 0 && conn->unsent_last,
               "function is supposed to be called if there is a stored "
               "notification which must be dropped");
    AVS_LIST(anjay_observation_value_t) *value_to_drop =
            find_oldest_queued_notification_from_observation(conn, observation);
    AVS_ASSERT(
            *value_to_drop == conn->unsent_last,
            "there must be only one notification referencing the observation");
    AVS_LIST(anjay_observation_value_t) detached_value =
            detach_first_unsent_value_from_observation(value_to_drop, conn,
                                                       observation);
    delete_value(anjay, &detached_value);
}
#    endif // ANJAY_WITH_LWM2M12

static bool connection_exists(anjay_unlocked_t *anjay,
                              anjay_observe_connection_entry_t *conn) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            (AVS_LIST(anjay_observe_connection_entry_t) *) AVS_LIST_FIND_PTR(
                    &anjay->observe.connection_entries, conn);
    return conn_ptr && *conn_ptr == conn;
}

static void on_network_error(anjay_connection_ref_t conn_ref, avs_error_t err) {
    anjay_log(WARNING, _("network communication error while sending Notify"));
    if (conn_ref.conn_type == ANJAY_CONNECTION_PRIMARY) {
        _anjay_server_on_server_communication_error(conn_ref.server, err);
    }
}

static void on_entry_flushed(anjay_observe_connection_entry_t *conn,
                             avs_error_t err) {
    if (avs_is_ok(err)) {
        sched_flush(conn);
        return;
    }

    if (err.category == AVS_COAP_ERR_CATEGORY) {
        if (avs_coap_error_recovery_action(err)
                == AVS_COAP_ERR_RECOVERY_RECREATE_CONTEXT) {
            on_network_error(conn->conn_ref, err);
            return;
        } else if (err.code == AVS_COAP_ERR_UDP_RESET_RECEIVED
                   || err.code == AVS_COAP_ERR_EXCHANGE_CANCELED) {
            // These cases are handled by avs_coap;
            // observation has been already cancelled.
            return;
        } else {
            // All other cases are non-fatal errors that we handle by cancelling
            // the observation anyway. Fall through to outside this 'if' ladder.
        }
    } else if (err.category == AVS_ERRNO_CATEGORY
               && (err.code == AVS_EINVAL || err.code == AVS_EMSGSIZE
                   || err.code == AVS_ENOMEM)) {
        // These are socket-layer errors: AVS_EINVAL - some invalid argument has
        // been passed somewhere; AVS_EMSGISZE - truncated datagram received;
        // AVS_ENOMEM - out of memory. In each of these cases, socket is still
        // ready for further communication. We treat them as non-fatal errors -
        // fall through to outside this 'if' ladder.
    } else {
        // All other errors are treated as fatal socket errors, i.e., we assume
        // that the socket is no longer usable.
        on_network_error(conn->conn_ref, err);
        return;
    }

    // NOTE: we couldn't send the notification due to some kind of non-fatal
    // condition, but observe is not canceled on CoAP layer.
    if (!notification_storing_enabled(conn->conn_ref)) {
        remove_all_unsent_values(conn);
    }
    anjay_log(WARNING, _("Could not send Observe notification: ") "%s",
              AVS_COAP_STRERROR(err));
}

static void
cleanup_serialization_state(anjay_observation_serialization_state_t *state) {
    _anjay_output_ctx_destroy(&state->out_ctx);
    avs_stream_cleanup(&state->membuf_stream);
}

static int
initialize_serialization_state(anjay_observe_connection_entry_t *conn) {
    assert(!conn->serialization_state.membuf_stream);
    assert(!conn->serialization_state.out_ctx);
    memset(&conn->serialization_state, 0, sizeof(conn->serialization_state));

    anjay_observation_value_t *value = conn->unsent;
    const anjay_uri_path_t root_path = get_response_path(value);

    size_t item_count;
    if (!(conn->serialization_state.membuf_stream = avs_stream_membuf_create())
            || _anjay_output_dynamic_construct(
                       &conn->serialization_state.out_ctx,
                       conn->serialization_state.membuf_stream, &root_path,
                       value->details.format,
                       multiple_batches_item_count(
                               _anjay_from_server(conn->conn_ref.server),
                               value->ref->paths_count,
                               cast_to_const_batch_array(value->values),
                               &item_count)
                               ? NULL
                               : &item_count,
                       value->ref->action)) {
        return -1;
    }
    conn->serialization_state.serialization_time = avs_time_real_now();
    return 0;
}

static void
handle_notify_delivery(avs_coap_ctx_t *coap, avs_error_t err, void *conn_) {
    (void) coap;
    anjay_observe_connection_entry_t *conn =
            (anjay_observe_connection_entry_t *) conn_;

    anjay_unlocked_t *anjay = _anjay_from_server(conn->conn_ref.server);
    if (anjay->confirmable_notification_status_cb
            && (conn->unsent->reliability_hint
                        == AVS_COAP_NOTIFY_PREFER_CONFIRMABLE
                || _anjay_connection_transport(conn->conn_ref)
                           == ANJAY_SOCKET_TRANSPORT_TCP)) {
        ANJAY_MUTEX_UNLOCK_FOR_CALLBACK(anjay_locked, anjay);
        anjay->confirmable_notification_status_cb(
                anjay_locked, _anjay_server_ssid(conn->conn_ref.server),
                conn->unsent->ref->paths, conn->unsent->ref->paths_count, err);
        ANJAY_MUTEX_LOCK_AFTER_CALLBACK(anjay_locked);
    }

    bool is_error = is_error_value(conn->unsent);
    conn->notify_exchange_id = AVS_COAP_EXCHANGE_ID_INVALID;
    cleanup_serialization_state(&conn->serialization_state);
    if (avs_is_ok(err)) {
        _anjay_connection_mark_stable(conn->conn_ref);
        if (conn->unsent->reliability_hint
                == AVS_COAP_NOTIFY_PREFER_CONFIRMABLE) {
            conn->unsent->ref->last_confirmable = avs_time_real_now();
        }
        value_sent(conn);
    }
    if (!is_error || avs_is_err(err)) {
        on_entry_flushed(conn, err);
    }
}

static void flush_next_unsent(anjay_observe_connection_entry_t *conn) {
    assert(conn->unsent);
    anjay_observation_t *observation = conn->unsent->ref;
    anjay_msg_details_t details = conn->unsent->details;

    if (confirmable_required(conn)) {
        conn->unsent->reliability_hint = AVS_COAP_NOTIFY_PREFER_CONFIRMABLE;
    }

    anjay_connection_ref_t conn_ref = conn->conn_ref;
    anjay_unlocked_t *anjay = _anjay_from_server(conn_ref.server);
    avs_coap_ctx_t *coap = _anjay_connection_get_coap(conn_ref);
    assert(coap);

    // Note: if we are dealing with a non-composite Observe, we assert that the
    // observation was issued on exactly one path and we use it as the root
    // path. That way, if that path is not the leaf (e.g. it's an Object path
    // that contains Instances), the output context will be able to serialize
    // the paths as relative to the root, using basename and name SenML
    // attributes if available. For Observe-Composite, we cannot make assumption
    // that there is any common root, so we use /.
    assert(observation->action != ANJAY_ACTION_READ
           || observation->paths_count == 1);
    assert(!avs_coap_exchange_id_valid(conn->notify_exchange_id));

    avs_coap_response_header_t response = { 0 };
    avs_error_t err = _anjay_coap_fill_response_header(&response, &details);
    if (avs_is_err(err)) {
        on_entry_flushed(conn, err);
    } else {
        avs_coap_payload_writer_t *payload_writer = NULL;
        if (!is_error_value(conn->unsent)) {
            payload_writer = write_notify_payload;
            if (initialize_serialization_state(conn)) {
                err = avs_errno(AVS_ENOMEM);
            }
        }
        if (avs_is_err(err)) {
            on_entry_flushed(conn, err);
        } else {
            // NOTE: handle_notify_delivery() or _anjay_observe_cancel_handler()
            // may be called by avs_coap_notify_async(), which may invalidate
            // conn. That's also why we need this intermediate exchange_id
            avs_coap_exchange_id_t exchange_id = AVS_COAP_EXCHANGE_ID_INVALID;
            err = avs_coap_notify_async(coap, &exchange_id,
                                        (avs_coap_observe_id_t) {
                                            .token = observation->token
                                        },
                                        &response,
                                        conn->unsent->reliability_hint,
                                        payload_writer, conn,
                                        handle_notify_delivery, conn);
            if (avs_is_err(err)) {
                if (connection_exists(anjay, conn)) {
                    cleanup_serialization_state(&conn->serialization_state);
                    on_entry_flushed(conn, err);
                }
            } else {
                if (connection_exists(anjay, conn)) {
                    assert(!avs_coap_exchange_id_valid(
                            conn->notify_exchange_id));
                    conn->notify_exchange_id = exchange_id;
                }
            }
        }
    }
    avs_coap_options_cleanup(&response.options);
#    ifndef ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE
    // on_entry_flushed() may have closed the socket already,
    // so we need to check if it's still open
    if (_anjay_connection_get_online_socket(conn_ref)) {
        _anjay_connection_schedule_queue_mode_close(conn_ref);
    }
#    endif // ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE

#    ifdef ANJAY_WITH_COMMUNICATION_TIMESTAMP_API
    if (avs_is_ok(err)) {
        _anjay_server_set_last_communication_time(conn_ref.server);
    }
#    endif // ANJAY_WITH_COMMUNICATION_TIMESTAMP_API
}

void _anjay_observe_interrupt(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(ref);
    if (!conn_ptr) {
        return;
    }
    if ((*conn_ptr)->flush_task) {
        anjay_log(TRACE,
                  _("Cancelling notifications flush task for server "
                    "SSID ") "%u" _(", connection type ") "%d",
                  _anjay_server_ssid(ref.server), ref.conn_type);
        avs_sched_del(&(*conn_ptr)->flush_task);
    }
    if (avs_coap_exchange_id_valid((*conn_ptr)->notify_exchange_id)) {
        anjay_log(TRACE,
                  _("Cancelling notification attempt for server SSID ") "%u" _(
                          ", connection type ") "%d",
                  _anjay_server_ssid(ref.server), ref.conn_type);
        avs_coap_exchange_cancel(_anjay_connection_get_coap(ref),
                                 (*conn_ptr)->notify_exchange_id);
        assert(!avs_coap_exchange_id_valid((*conn_ptr)->notify_exchange_id));
    }
}

bool _anjay_observe_confirmable_in_delivery(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(ref);
    return conn_ptr
           && avs_coap_exchange_id_valid((*conn_ptr)->notify_exchange_id);
}

#    ifndef ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE
bool _anjay_observe_needs_flushing(anjay_connection_ref_t ref) {
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(ref);
    if (!conn_ptr) {
        return false;
    }
    return (*conn_ptr)->unsent && !(*conn_ptr)->flush_task
           && !avs_coap_exchange_id_valid((*conn_ptr)->notify_exchange_id);
}
#    endif // ANJAY_WITHOUT_QUEUE_MODE_AUTOCLOSE

int _anjay_observe_sched_flush(anjay_connection_ref_t ref) {
    anjay_log(TRACE,
              _("scheduling notifications flush for server SSID ") "%u" _(
                      ", connection type ") "%d",
              _anjay_server_ssid(ref.server), ref.conn_type);
    AVS_LIST(anjay_observe_connection_entry_t) *conn_ptr =
            _anjay_observe_find_connection_state(ref);
    if (!conn_ptr) {
        anjay_log(TRACE, _("skipping notification flush scheduling: no "
                           "appropriate connection found"));
        return 0;
    }
    return sched_flush(*conn_ptr);
}

static int
update_notification_value(anjay_observe_connection_entry_t *conn_state,
                          anjay_observation_t *observation) {
    if (is_error_value(newest_value(observation))) {
        return 0;
    }

    anjay_unlocked_t *anjay = _anjay_from_server(conn_state->conn_ref.server);
    anjay_ssid_t ssid = _anjay_server_ssid(conn_state->conn_ref.server);
    anjay_batch_t **batches = NULL;
    bool should_update_batch = false;
    int32_t pmax = -1;
    anjay_dm_con_attr_t con = ANJAY_DM_CON_ATTR_NONE;
#    ifdef ANJAY_WITH_LWM2M12
    int32_t hqmax = -1;
#    endif // ANJAY_WITH_LWM2M12

    if (observation->paths_count
            && !(batches = (anjay_batch_t **) avs_calloc(
                         observation->paths_count, sizeof(anjay_batch_t *)))) {
        _anjay_log_oom();
        return -1;
    }

    const avs_time_real_t timestamp = avs_time_real_now();

    int result = 0;
    for (size_t i = 0; i < observation->paths_count; ++i) {
        anjay_dm_r_attributes_t attrs;
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
        if (observation->action != ANJAY_ACTION_READ_COMPOSITE
                && !_anjay_dm_resource_attributes_empty(&observation->attrs)) {
            attrs = observation->attrs;
            // pmin and pmax values should be set to default if not defined
            _anjay_dm_read_combined_server_attrs(anjay, ssid, &attrs.common);
        } else
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
                if ((result = get_effective_attrs(
                             anjay, &attrs, &observation->paths[i], ssid))) {
            anjay_log(ERROR, _("Could not get attributes of path ") "%s",
                      ANJAY_DEBUG_MAKE_PATH(&observation->paths[i]));
            goto finish;
        }
#    ifdef ANJAY_WITH_LWM2M12
        hqmax = AVS_MAX(hqmax, attrs.common.hqmax);
#    endif // ANJAY_WITH_LWM2M12
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
        if (observation->action == ANJAY_ACTION_READ_COMPOSITE
                && !_anjay_dm_resource_attributes_empty(&observation->attrs)) {
            attrs.common = observation->attrs.common;
            // pmin and pmax values should be set to default if not defined
            _anjay_dm_read_combined_server_attrs(anjay, ssid, &attrs.common);
        }

#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES

        if (has_epmin_expired(newest_value(observation)->values[i],
                              &attrs.common)) {
            if ((result = read_observation_path(anjay, &observation->paths[i],
                                                observation->action, ssid,
                                                &timestamp, &batches[i]))) {
                anjay_log(ERROR,
                          _("Could not read path ") "%s" _(" for notifying"),
                          ANJAY_DEBUG_MAKE_PATH(&observation->paths[i]));
                goto finish;
            }
        } else {
            anjay_log(DEBUG,
                      _("epmin == ") "%" PRId32 _(" set for path ") "%s" _(
                              " caused holding from reading a new value"),
                      attrs.common.min_eval_period,
                      ANJAY_DEBUG_MAKE_PATH(&observation->paths[i]));
            // Do not even call read_handler, just copy previous value
            if (!(batches[i] = _anjay_batch_acquire(
                          newest_value(observation)->values[i]))) {
                result = -1;
                goto finish;
            }
        }

        if (!should_update_batch
                && (has_pmax_expired(newest_value(observation), &attrs.common)
                    || should_update(&observation->paths[i], &attrs,
                                     newest_value(observation)->values[i],
                                     batches[i]))) {
            should_update_batch = true;
        }

        update_batch_pmax(&pmax, &attrs);
#    ifdef ANJAY_WITH_CON_ATTR
        con = AVS_MAX(con, attrs.common.con);
#    endif // ANJAY_WITH_CON_ATTR
    }

#    ifdef ANJAY_WITH_LWM2M12
    if (observation->historical_queue_size != hqmax
            && hqmax != ANJAY_ATTRIB_INTEGER_NONE) {
        observation->historical_queue_size = hqmax;
    }
#    endif // ANJAY_WITH_LWM2M12

    if (should_update_batch) {
        if (con < 0 && anjay->observe.confirmable_notifications) {
            con = ANJAY_DM_CON_ATTR_CON;
        }

        avs_coap_notify_reliability_hint_t reliability_hint =
                (con > 0) ? AVS_COAP_NOTIFY_PREFER_CONFIRMABLE
                          : AVS_COAP_NOTIFY_PREFER_NON_CONFIRMABLE;
        result =
                insert_new_value(conn_state, observation, reliability_hint,
                                 &newest_value(observation)->details,
                                 &timestamp, cast_to_const_batch_array(batches))
                                == INSERT_NEW_VALUE_ERROR
                        ? -1
                        : 0;
    }

    if (!result && pmax >= 0) {
        schedule_trigger(conn_state, observation, pmax, SCHEDULE_PERIOD_MAX);
    }

finish:
    delete_batch_array(&batches, observation->paths_count);
    return result;
}

static void trigger_observe(avs_sched_t *sched, const void *args_) {
    anjay_t *anjay_locked = _anjay_get_from_sched(sched);
    ANJAY_MUTEX_LOCK(anjay, anjay_locked);
    const trigger_observe_args_t *args = (const trigger_observe_args_t *) args_;
    assert(args->conn_state);
    assert(args->observation);
    args->observation->next_pmax_trigger = AVS_TIME_REAL_INVALID;
    recalculate_conn_trigger_times(args->conn_state);
    bool ready_for_notifying =
            _anjay_connection_ready_for_outgoing_message(
                    args->conn_state->conn_ref)
            && _anjay_socket_transport_is_online(
                       _anjay_from_server(args->conn_state->conn_ref.server),
                       _anjay_connection_transport(args->conn_state->conn_ref));
    if (!ready_for_notifying
            && _anjay_server_registration_expired(
                       args->conn_state->conn_ref.server)) {
        // Registration expired - notifications would be cleared at the time of
        // Register anyway, so we might as well do it here to conserve memory
        _anjay_observe_invalidate(args->conn_state->conn_ref);
    } else {
        if (ready_for_notifying
                || notification_storing_enabled(args->conn_state->conn_ref)) {
            int result = update_notification_value(args->conn_state,
                                                   args->observation);
            if (result) {
                insert_error(args->conn_state, args->observation, result);
            }
        }
        if (args->conn_state->unsent) {
            if (ready_for_notifying
                    && !avs_coap_exchange_id_valid(
                               args->conn_state->notify_exchange_id)) {
                avs_sched_del(&args->conn_state->flush_task);
                assert(!args->conn_state->flush_task);
                if (_anjay_connection_get_online_socket(
                            args->conn_state->conn_ref)) {
                    flush_next_unsent(args->conn_state);
                } else if (_anjay_server_registration_info(
                                   args->conn_state->conn_ref.server)
                                   ->queue_mode) {
                    _anjay_connection_bring_online(args->conn_state->conn_ref);
                    // once the connection is up, _anjay_observe_sched_flush()
                    // will be called; we're done here
                } else if (!notification_storing_enabled(
                                   args->conn_state->conn_ref)) {
                    remove_all_unsent_values(args->conn_state);
                }
            }
#    ifdef ANJAY_WITH_LWM2M12
            else if (args->observation->historical_queue_size == 0
                     && notification_storing_enabled(
                                args->conn_state->conn_ref)) {
                remove_last_unsent_value_from_observation(args->conn_state,
                                                          args->observation);
            }
#    endif // ANJAY_WITH_LWM2M12
        }
    }
    ANJAY_MUTEX_UNLOCK(anjay_locked);
}

static anjay_dm_oi_attributes_t
get_oi_attributes(anjay_observe_connection_entry_t *connection,
                  anjay_observe_path_entry_t *path_entry) {
    anjay_dm_r_attributes_t attrs = ANJAY_DM_R_ATTRIBUTES_EMPTY;
    if (get_effective_attrs(_anjay_from_server(connection->conn_ref.server),
                            &attrs, &path_entry->path,
                            _anjay_server_ssid(connection->conn_ref.server))) {
        return ANJAY_DM_OI_ATTRIBUTES_EMPTY;
    }
    return attrs.common;
}

static int notify_path_changed(anjay_observe_connection_entry_t *connection,
                               anjay_observe_path_entry_t *path_entry,
                               void *result_ptr) {
    int32_t period = get_oi_attributes(connection, path_entry).min_period;
    period = AVS_MAX(period, 0);

    AVS_LIST(AVS_SORTED_SET_ELEM(anjay_observation_t)) ref;
    AVS_LIST_FOREACH(ref, path_entry->refs) {
        assert(ref);
        assert(*ref);
        int observation_period = period;
#    ifdef ANJAY_WITH_OBSERVATION_ATTRIBUTES
        if (!_anjay_dm_resource_attributes_empty(&(*ref)->attrs)) {
            observation_period = (*ref)->attrs.common.min_period;
            if (observation_period < 0) {
                anjay_iid_t server_iid;
                if (_anjay_find_server_iid(
                            _anjay_from_server(connection->conn_ref.server),
                            _anjay_server_ssid(connection->conn_ref.server),
                            &server_iid)) {
                    return -1;
                }

                _anjay_read_period(_anjay_from_server(
                                           connection->conn_ref.server),
                                   server_iid, ANJAY_DM_RID_SERVER_DEFAULT_PMIN,
                                   &observation_period);
                if (observation_period < 0) {
                    observation_period = ANJAY_DM_DEFAULT_PMIN_VALUE;
                }
            }
        }
#    endif // ANJAY_WITH_OBSERVATION_ATTRIBUTES
        _anjay_update_ret((int *) result_ptr,
                          schedule_trigger(connection, *ref, observation_period,
                                           SCHEDULE_PERIOD_MIN));
    }
    return 0;
}

typedef int
observe_for_each_matching_clb_t(anjay_observe_connection_entry_t *connection,
                                anjay_observe_path_entry_t *path_entry,
                                void *arg);

static int
observe_for_each_in_bounds(anjay_observe_connection_entry_t *connection,
                           const anjay_uri_path_t *lower_bound,
                           const anjay_uri_path_t *upper_bound,
                           observe_for_each_matching_clb_t *clb,
                           void *clb_arg) {
    int retval = 0;
    AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) it =
            AVS_SORTED_SET_LOWER_BOUND(connection->observed_paths,
                                       path_entry_query(lower_bound));
    AVS_SORTED_SET_ELEM(anjay_observe_path_entry_t) end =
            AVS_SORTED_SET_UPPER_BOUND(connection->observed_paths,
                                       path_entry_query(upper_bound));
    // if it == NULL, end must also be NULL
    assert(it || !end);

    for (; it != end; it = AVS_SORTED_SET_ELEM_NEXT(it)) {
        assert(it);
        if ((retval = clb(connection, it, clb_arg))) {
            return retval;
        }
    }
    return 0;
}

static int
observe_for_each_in_wildcard(anjay_observe_connection_entry_t *connection,
                             const anjay_uri_path_t *specimen_path,
                             anjay_id_type_t wildcard_level,
                             observe_for_each_matching_clb_t *clb,
                             void *clb_arg) {
    anjay_uri_path_t path = *specimen_path;
    for (int i = wildcard_level; i < _ANJAY_URI_PATH_MAX_LENGTH; ++i) {
        path.ids[i] = ANJAY_ID_INVALID;
    }
    return observe_for_each_in_bounds(connection, &path, &path, clb, clb_arg);
}

/**
 * Calls <c>clb()</c> on all registered Observe path entries that match
 * <c>path</c>.
 *
 * This is harder than may seem at the first glance, because both
 * <c>path</c> (the query) and keys of the registered Observe path entries
 * may contain wildcards.
 *
 * An observation may be registered for either of:
 * - A whole object (OID)
 * - A whole object instance (OID+IID)
 * - A specific resource (OID+IID+RID)
 * - A specific resource instance (OID+IID+RID+RIID)
 *
 * Each of these cases needs to be addressed in a slightly different manner.
 *
 * Wildcard representation
 * -----------------------
 * A wildcard for any type of ID is represented as the number 65535. The
 * registered observation entries for any given connection are stored in a
 * sorted tree, with the sort key being ((prefix), OID, IID, RID, RIID) - in
 * lexicographical order over all elements of that tuple - much like C++11's
 * <c>std::tuple</c> comparison operators.
 *
 * Example: querying for OID+IID
 * -----------------------------
 * When the queried path is only OID+IID, we actually perform three
 * searches:
 * - the entry for the root path, i.e. (U16_MAX, U16_MAX, U16_MAX, U16_MAX)
 * - the entry for the Object, i.e. (OID, U16_MAX, U16_MAX, U16_MAX)
 * - entries between (OID, IID, 0, 0) and (OID, IID, U16_MAX, U16_MAX), i.e.
 *   entries for the Instance or any Resources or Resource Instances under
 * that Object Instance
 *
 * For paths of different lengths, there will be appropriately more or less
 * wildcard searches. If the search term is the root path, only the final
 * bounded search (between (0, 0, 0, 0) and
 * (U16_MAX, U16_MAX, U16_MAX, U16_MAX)) will be performed. If the search
 * term is OID+IID+RID+RIID, there will be five searches - for parent paths
 * of all lengths up to OID+IID+RID, and the final search for the actual
 * search term path.
 */
static int
observe_for_each_matching(anjay_observe_connection_entry_t *connection,
                          const anjay_uri_path_t *path,
                          observe_for_each_matching_clb_t *clb,
                          void *clb_arg) {
    int retval = 0;
    anjay_uri_path_t lower_bound = *path;
    anjay_uri_path_t upper_bound = *path;

    size_t path_length = _anjay_uri_path_length(path);
    for (size_t i = 0; i < path_length; ++i) {
        if ((retval = observe_for_each_in_wildcard(
                     connection, path, (anjay_id_type_t) i, clb, clb_arg))) {
            goto finish;
        }
    }

    for (size_t i = path_length; i < _ANJAY_URI_PATH_MAX_LENGTH; ++i) {
        lower_bound.ids[i] = 0;
        upper_bound.ids[i] = ANJAY_ID_INVALID;
    }

    retval = observe_for_each_in_bounds(connection, &lower_bound, &upper_bound,
                                        clb, clb_arg);
finish:
    return retval == ANJAY_FOREACH_BREAK ? 0 : retval;
}

static int observe_notify_impl(anjay_unlocked_t *anjay,
                               const anjay_uri_path_t *path,
                               anjay_ssid_t ssid,
                               bool invert_server_match,
                               observe_for_each_matching_clb_t *clb) {
    // iterate through all SSIDs we have
    int result = 0;
    AVS_LIST(anjay_observe_connection_entry_t) connection;
    AVS_LIST_FOREACH(connection, anjay->observe.connection_entries) {
        /* Some compilers complain about promotion of comparison result, so
         * we're casting it to bool explicitly */
        if ((bool) (_anjay_server_ssid(connection->conn_ref.server) == ssid)
                == invert_server_match) {
            continue;
        }
        observe_for_each_matching(connection, path, clb, &result);
    }
    return result;
}

int _anjay_observe_notify(anjay_unlocked_t *anjay,
                          const anjay_uri_path_t *path,
                          anjay_ssid_t ssid,
                          bool invert_ssid_match) {
    // This extra level of indirection is required to be able to mock
    // notify_path_changed in unit tests.
    // Hopefully compilers will inline it in production builds.
    return observe_notify_impl(anjay, path, ssid, invert_ssid_match,
                               notify_path_changed);
}

#    ifdef ANJAY_WITH_OBSERVATION_STATUS
static int get_observe_status(anjay_observe_connection_entry_t *connection,
                              anjay_observe_path_entry_t *entry,
                              void *out_status_) {
    anjay_resource_observation_status_t *out_status =
            (anjay_resource_observation_status_t *) out_status_;
    anjay_dm_oi_attributes_t attrs = get_oi_attributes(connection, entry);
    out_status->is_observed = true;
    if (attrs.min_period != ANJAY_ATTRIB_INTEGER_NONE
            && (attrs.min_period < out_status->min_period
                || out_status->min_period == ANJAY_ATTRIB_INTEGER_NONE)) {
        out_status->min_period = attrs.min_period;
    }
    if (attrs.max_eval_period != ANJAY_ATTRIB_INTEGER_NONE
            && (attrs.max_eval_period < out_status->max_eval_period
                || out_status->max_eval_period == ANJAY_ATTRIB_INTEGER_NONE)) {
        out_status->max_eval_period = attrs.max_eval_period;
    }
#        if (ANJAY_MAX_OBSERVATION_SERVERS_REPORTED_NUMBER > 0)
    if (out_status->servers_number
            < ANJAY_MAX_OBSERVATION_SERVERS_REPORTED_NUMBER) {
        out_status->servers[out_status->servers_number++] =
                _anjay_server_ssid(connection->conn_ref.server);
    }
#        endif //(ANJAY_MAX_OBSERVATION_SERVERS_REPORTED_NUMBER > 0)
    return 0;
}

anjay_resource_observation_status_t
_anjay_observe_status(anjay_unlocked_t *anjay, const anjay_uri_path_t *path) {
    assert(path);
    assert(path->ids[0] != ANJAY_ID_INVALID);
    assert(path->ids[1] != ANJAY_ID_INVALID);
    assert(path->ids[2] != ANJAY_ID_INVALID);

    anjay_resource_observation_status_t result = {
        .is_observed = false,
        .min_period = ANJAY_ATTRIB_INTEGER_NONE,
        .max_eval_period = ANJAY_ATTRIB_INTEGER_NONE
    };

    AVS_LIST(anjay_observe_connection_entry_t) connection;
    AVS_LIST_FOREACH(connection, anjay->observe.connection_entries) {
        int retval = observe_for_each_matching(connection, path,
                                               get_observe_status, &result);
        assert(!retval);
        (void) retval;
    }

    result.min_period = AVS_MAX(result.min_period, 0);

    return result;
}

#    endif // ANJAY_WITH_OBSERVATION_STATUS

#    ifdef ANJAY_TEST
#        include "tests/core/observe/observe.c"
#    endif // ANJAY_TEST

#endif // ANJAY_WITH_OBSERVE
