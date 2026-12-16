#pragma once

#include "cb-mapping.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CB_STICK_HYSTERESIS 0.05
#define CB_TRIGGER_HYSTERESIS 0.05
#define CB_TILT_HYSTERESIS_DEG 3.0
#define CB_TILT_FLICK_PULSE_US 45000     /* 45 ms gesture pulse */
#define CB_TILT_FLICK_COOLDOWN_US 350000 /* 350 ms return-swing lockout */
#define CB_TOUCHPAD_MAX_DELTA_PX 400.0

/**
 * Raw normalized snapshot from a single physical gamepad.
 * Physical digital buttons (standard + SDL3 extra buttons) are read from
 * buttons[]; triggers[] and stick_x/y[] drive L2/R2 and stick directions/mouse
 * velocity; gyro/accel/touch fields drive motion and touchpad features.
 */
typedef struct {
  bool buttons[CB_INPUT_COUNT];
  double triggers[2]; /* 0 = Left (L2), 1 = Right (R2), range [0.0, 1.0] */
  double stick_x[2];  /* 0 = Left, 1 = Right, range [-1.0, 1.0] */
  double stick_y[2];  /* 0 = Left, 1 = Right, range [-1.0, 1.0] (-Y = up) */

  double gyro[3];     /* SDL3 gyro angular velocity in rad/s (X=pitch, Y=yaw, Z=roll) */
  bool gyro_valid;
  double accel[3];    /* SDL3 accelerometer in m/s^2 */
  bool accel_valid;

  bool touch_down;    /* Primary touchpad finger 0 touching */
  double touch_x;     /* Normalized [0.0, 1.0] left..right */
  double touch_y;     /* Normalized [0.0, 1.0] top..bottom */

  int64_t timestamp_us; /* Monotonic sample timestamp in microseconds */
} CbRawGamepadState;

/**
 * Processed logical input state ready for both UI highlights and portal output.
 */
typedef struct {
  bool active[CB_INPUT_COUNT];
  double mouse_vx;    /* Combined pointer velocity X in px/s (sticks + gyro) */
  double mouse_vy;    /* Combined pointer velocity Y in px/s (sticks + gyro) */
  double scroll_vx;   /* Combined smooth scroll velocity X in logical px/s (sticks) */
  double scroll_vy;   /* Combined smooth scroll velocity Y in logical px/s (sticks) */
  double pointer_dx;  /* Immediate relative pointer delta X in px (touchpad) */
  double pointer_dy;  /* Immediate relative pointer delta Y in px (touchpad) */
  double stick_x[2];  /* Post-deadzone rescaled X in [-1.0, 1.0] */
  double stick_y[2];  /* Post-deadzone rescaled Y in [-1.0, 1.0] */
  double triggers[2]; /* Clamped trigger values in [0.0, 1.0] */

  /* Sensor & touchpad runtime state (carried across frames via prev) */
  bool gyro_active;
  bool gyro_toggled;
  bool gyro_act_down;
  int64_t gyro_act_press_us;
  double gyro_dps[3]; /* Angular velocity in deg/s for live UI monitor */

  double gravity[3];  /* Cached unit gravity vector (for Player Space + Recenter) */
  bool gravity_valid;

  double filtered_accel[3]; /* Low-pass filtered accelerometer vector */
  bool filtered_accel_valid;

  bool tilt_active;
  bool tilt_toggled;
  bool tilt_act_down;
  int64_t tilt_act_press_us;
  double tilt_dynamic_neutral[3]; /* Auto-recentered neutral on Hold/Long Press/Toggle engage */
  bool tilt_dynamic_neutral_valid;
  double tilt_roll_deg;
  double tilt_pitch_deg;
  bool tilt_valid;

  int64_t last_timestamp_us;
  CbInputId flick_active_dir; /* CB_INPUT_TILT_* while pulsing, or CB_INPUT_COUNT */
  int64_t flick_pulse_until_us;
  int64_t flick_cooldown_until_us;

  bool touch_down;
  double touch_x;
  double touch_y;
} CbProcessedInputState;

typedef struct {
  CbInputId input;
  bool pressed;
} CbInputEvent;

double cb_axis_s16_to_double(int16_t raw);
double cb_trigger_s16_to_double(int16_t raw);

/**
 * Process raw gamepad inputs against the active mapping configuration.
 * Safe for in-place updates (prev == out) and when prev == NULL.
 */
void cb_input_processor_process(const CbMappingConfig *mapping,
                                const CbRawGamepadState *raw,
                                const CbProcessedInputState *prev,
                                CbProcessedInputState *out);

/**
 * Return true if any time-limited gesture pulse (e.g. Quick Flick) is
 * currently active and awaiting expiration.
 */
bool cb_input_processor_has_active_pulses(const CbProcessedInputState *state);

/**
 * Expire any active Quick Flick gesture pulse once now_us reaches its end time.
 * Returns true if any active[] flag changed.
 */
bool cb_input_processor_expire_pulses(CbProcessedInputState *state,
                                      int64_t now_us);

/**
 * Emit press/release edge transitions between prev and curr.
 * Either prev or curr may be NULL (treated as all-inactive).
 * Returns the number of events written (up to max_events).
 */
size_t cb_input_processor_diff(const CbProcessedInputState *prev,
                               const CbProcessedInputState *curr,
                               CbInputEvent *events,
                               size_t max_events);
