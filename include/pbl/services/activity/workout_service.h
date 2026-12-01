/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "activity.h"
#include "hr_util.h"

#include <kernel/events.h>

/**
 * @defgroup services_activity_workout_service Workout service
 * @ingroup services_activity
 * @brief Manually started and stopped activity sessions.
 *
 * Workouts are like detected activity sessions, but are started and stopped by the user and
 * update more frequently. Only one workout runs at a time, and automatic session detection is
 * disabled while it runs. Workouts of at least a minute are saved as manual
 * @ref ActivitySession entries when stopped.
 *
 * @code{.c}
 * if (workout_service_start_workout(ActivitySessionType_Run)) {
 *   int32_t steps, duration_s, distance_m, bpm;
 *   HRZone zone;
 *
 *   workout_service_get_current_workout_info(&steps, &duration_s, &distance_m, &bpm, &zone);
 *   ...
 *   workout_service_stop_workout();
 * }
 * @endcode
 * @{
 */

/** @brief Who started a workout. */
typedef enum WorkoutServiceClient {
  /** The Workout app, and phone sports apps through it. */
  WorkoutServiceClient_Workout,
  /** The Run, Walk and Bike apps (apps/system/sport), which show their own summary. */
  WorkoutServiceClient_Sport,
} WorkoutServiceClient;

/** @brief Initialize the workout service. */
void workout_service_init(void);

/**
 * @brief Signal that the workout app was opened.
 *
 * Cancels the abandoned workout reminder, and starts reading the heart rate sensor, for
 * workout_service_get_wrist_hr(), until the frontend closes (bounded to an hour, or to the
 * recovery window after a workout). Must be called from the app task.
 */
void workout_service_frontend_opened(void);

/**
 * @brief Signal that the workout app was closed.
 *
 * Arms a reminder notification for a workout left running. Must be called from the app task.
 */
void workout_service_frontend_closed(void);

/**
 * @brief Handle a health event (movement and heart rate updates).
 *
 * Called from the KernelMain event loop.
 *
 * @param event Event.
 */
void workout_service_health_event_handler(PebbleHealthEvent *event);

/**
 * @brief Handle an activity event.
 *
 * Pauses the workout when activity tracking stops. Called from the KernelMain event loop.
 *
 * @param event Event.
 */
void workout_service_activity_event_handler(PebbleActivityEvent *event);

/**
 * @brief Handle a workout event.
 *
 * Called from the KernelMain event loop.
 *
 * @param event Event.
 */
void workout_service_workout_event_handler(PebbleWorkoutEvent *event);

/**
 * @brief Check whether a workout is ongoing.
 *
 * @return true if a workout is ongoing, paused or not.
 */
bool workout_service_is_workout_ongoing(void);

/**
 * @brief Check whether a session type can be a workout.
 *
 * @param type Session type.
 * @return true for walks, runs and open workouts.
 */
bool workout_service_is_workout_type_supported(ActivitySessionType type);

/**
 * @brief Start a workout.
 *
 * Ends ongoing detected sessions and disables automatic session detection. Every started
 * workout must eventually be stopped.
 *
 * @param type Workout type.
 * @return true on success, false if the type is unsupported or a workout is already ongoing.
 */
bool workout_service_start_workout(ActivitySessionType type);

/**
 * @brief Start a workout for a client.
 *
 * As workout_service_start_workout(). Only one workout runs at a time, whichever client started
 * it: the others see it with workout_service_get_current_workout_client(). A workout of
 * @ref WorkoutServiceClient_Sport is saved without the "way to go" notification when stopped.
 *
 * @param type Workout type.
 * @param client Client starting it.
 * @return true on success, false if the type is unsupported or a workout is already ongoing.
 */
bool workout_service_start_workout_for(ActivitySessionType type, WorkoutServiceClient client);

/**
 * @brief Get the client that started the current workout.
 *
 * @param[out] client_out Client, optional.
 * @return true if a workout is ongoing.
 */
bool workout_service_get_current_workout_client(WorkoutServiceClient *client_out);

/**
 * @brief Auto-pause or auto-resume the current workout.
 *
 * Auto-paused time does not count toward the duration, as with a pause, but steps, distance and
 * heart rate are still collected, so that the client sees the movement it resumes on.
 *
 * @param auto_paused true when auto-paused.
 * @return true if a workout is ongoing.
 */
bool workout_service_set_auto_paused(bool auto_paused);

/**
 * @brief Pause or resume the current workout.
 *
 * Paused time does not count toward the workout duration.
 *
 * @param should_be_paused true to pause, false to resume.
 * @return true on success, false if no workout is ongoing.
 */
bool workout_service_pause_workout(bool should_be_paused);

/**
 * @brief Stop the current workout.
 *
 * Saves it as a session and notifies the user if it lasted at least a minute, and re-enables
 * automatic session detection.
 *
 * @return true on success, false if no workout is ongoing.
 */
bool workout_service_stop_workout(void);

/**
 * @brief Turn a detected activity session into a workout.
 *
 * The session is removed and a workout starts with its start time, duration, steps, distance and
 * calories.
 *
 * @param session Session to take over.
 * @return true on success.
 */
bool workout_service_takeover_activity_session(ActivitySession *session);

/**
 * @brief Check whether the current workout is paused.
 *
 * @return true if a workout is ongoing and paused.
 */
bool workout_service_is_paused(void);

/**
 * @brief Get the type of the current workout.
 *
 * @param[out] type_out Workout type.
 * @return true if a workout is ongoing.
 */
bool workout_service_get_current_workout_type(ActivitySessionType *type_out);

/**
 * @brief Get the current workout metrics.
 *
 * Each output is optional.
 *
 * @param[out] steps_out Steps.
 * @param[out] duration_s_out Duration excluding pauses, in seconds.
 * @param[out] distance_m_out Distance, in meters.
 * @param[out] current_bpm_out Current heart rate, in beats per minute.
 * @param[out] current_hr_zone_out Current heart rate zone.
 * @return true if a workout is ongoing.
 */
bool workout_service_get_current_workout_info(int32_t *steps_out, int32_t *duration_s_out,
                                              int32_t *distance_m_out, int32_t *current_bpm_out,
                                              HRZone *current_hr_zone_out);

/**
 * @brief Set the distance of the current workout, measured by the client.
 *
 * For clients with a better measure than steps, such as GNSS: the distance is then no longer
 * estimated from steps until the workout stops.
 *
 * @param distance_m Distance, in meters.
 * @return true if a workout is ongoing.
 */
bool workout_service_set_distance(int32_t distance_m);

/** @brief Metrics of the current workout, taken at one instant. */
typedef struct WorkoutServiceMetrics {
  /** Steps. */
  int32_t steps;
  /** Duration excluding pauses, in seconds. */
  int32_t duration_s;
  /** Distance, in meters. */
  int32_t distance_m;
  /** Current heart rate, in beats per minute. */
  int32_t current_bpm;
  /** Current heart rate zone. */
  HRZone current_hr_zone;
  /** Valid heart rate samples while not paused, grows with every new reading. */
  int32_t hr_samples;
  /** Average of the valid heart rate samples, in beats per minute. */
  int32_t avg_bpm;
  /** Estimated active kilocalories. */
  int32_t active_kcal;
  /** Seconds spent in each heart rate zone, indexed by HRZone. */
  int32_t hr_zone_time_s[HRZoneCount];
} WorkoutServiceMetrics;

/**
 * @brief Get all metrics of the current workout at once.
 *
 * @param[out] metrics_out Metrics, left untouched without a workout.
 * @return true if a workout is ongoing.
 */
bool workout_service_get_current_workout_metrics(WorkoutServiceMetrics *metrics_out);

/** @brief What the wrist's heart rate sensor gives, see workout_service_get_wrist_hr(). */
typedef enum WorkoutServiceWristHrState {
  /** Not read: no frontend open and no workout, heart rate off in the settings, or no sensor. */
  WorkoutServiceWristHr_Off,
  /** Read, but no pulse in the last few seconds. */
  WorkoutServiceWristHr_NoPulse,
  /** The sensor says the watch is off the wrist. */
  WorkoutServiceWristHr_OffWrist,
  /** A pulse. */
  WorkoutServiceWristHr_Pulse,
} WorkoutServiceWristHrState;

/** @brief The wrist's heart rate. */
typedef struct WorkoutServiceWristHr {
  WorkoutServiceWristHrState state;
  /** Beats per minute, with @ref WorkoutServiceWristHr_Pulse. */
  uint8_t bpm;
} WorkoutServiceWristHr;

/**
 * @brief Get the wrist's last heart rate reading.
 *
 * The workout service reads the sensor itself while a workout runs and while a frontend is open,
 * so that a ready screen can show the pulse before the workout starts; it feeds the workout's
 * heart rate whether or not Health's activity tracking runs. The reading is the sensor's, not
 * smoothed as the workout's current_bpm is.
 *
 * @return The reading.
 */
WorkoutServiceWristHr workout_service_get_wrist_hr(void);

/** @} */
