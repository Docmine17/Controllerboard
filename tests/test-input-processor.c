#include "cb-input-processor.h"

#include <glib.h>
#include <math.h>
#include <string.h>

static void
test_axis_conversion(void)
{
  g_assert_cmpfloat_with_epsilon(cb_axis_s16_to_double(-32768), -1.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(cb_axis_s16_to_double(0), 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(cb_axis_s16_to_double(32767), 1.0, 1e-6);

  g_assert_cmpfloat_with_epsilon(cb_trigger_s16_to_double(-100), 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(cb_trigger_s16_to_double(0), 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(cb_trigger_s16_to_double(32767), 1.0, 1e-6);
}

static void
test_radial_deadzone_and_mouse_mode(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_stick_mode(&mapping, CB_STICK_RIGHT, CB_STICK_MODE_MOUSE));
  g_assert_true(cb_mapping_config_set_stick_params(&mapping, CB_STICK_RIGHT, 0.20, 0.50, 1000.0, 2.0));

  CbRawGamepadState raw = {0};
  CbProcessedInputState out = {0};

  /* Inside radial deadzone -> zero velocity & zero stick output */
  raw.stick_x[CB_STICK_RIGHT] = 0.14;
  raw.stick_y[CB_STICK_RIGHT] = 0.14; /* hypot = 0.1979 < 0.20 */
  cb_input_processor_process(&mapping, &raw, NULL, &out);
  g_assert_cmpfloat_with_epsilon(out.mouse_vx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(out.mouse_vy, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(out.stick_x[CB_STICK_RIGHT], 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(out.stick_y[CB_STICK_RIGHT], 0.0, 1e-6);

  /* Halfway beyond deadzone: mag = 0.60 -> scaled = (0.60 - 0.20) / 0.80 = 0.50
   * speed = 0.50^2 * 1000 = 250 px/s */
  raw.stick_x[CB_STICK_RIGHT] = 0.60;
  raw.stick_y[CB_STICK_RIGHT] = 0.0;
  cb_input_processor_process(&mapping, &raw, NULL, &out);
  g_assert_cmpfloat_with_epsilon(out.mouse_vx, 250.0, 1e-4);
  g_assert_cmpfloat_with_epsilon(out.mouse_vy, 0.0, 1e-4);

  /* Square-gate diagonal (1.0, 1.0): magnitude must be normalized to mouse_speed (1000),
   * NOT sqrt(2) * 1000, and directional inputs must remain strictly false. */
  raw.stick_x[CB_STICK_RIGHT] = 1.0;
  raw.stick_y[CB_STICK_RIGHT] = 1.0;
  cb_input_processor_process(&mapping, &raw, NULL, &out);

  double diag_speed = hypot(out.mouse_vx, out.mouse_vy);
  g_assert_cmpfloat_with_epsilon(diag_speed, 1000.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(out.mouse_vx, 1000.0 / M_SQRT2, 1e-3);
  g_assert_cmpfloat_with_epsilon(out.mouse_vy, 1000.0 / M_SQRT2, 1e-3);

  g_assert_false(out.active[CB_INPUT_RSTICK_UP]);
  g_assert_false(out.active[CB_INPUT_RSTICK_DOWN]);
  g_assert_false(out.active[CB_INPUT_RSTICK_LEFT]);
  g_assert_false(out.active[CB_INPUT_RSTICK_RIGHT]);
}

static void
test_directional_stick_and_hysteresis(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  /* Explicitly test digital_threshold == deadzone: hysteresis must still work
   * because directional mode compares post-deadzone rescaled coordinates. */
  g_assert_true(cb_mapping_config_set_stick_params(&mapping, CB_STICK_LEFT, 0.40, 0.40, 900.0, 2.0));

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};

  /* Rescaled sy = -0.35 (raw_y = -(0.40 + 0.35 * 0.60) = -0.61) -> below 0.40 press threshold */
  raw.stick_y[CB_STICK_LEFT] = -0.61;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_LSTICK_UP]);

  /* Rescaled sy = -0.45 (raw_y = -(0.40 + 0.45 * 0.60) = -0.67) -> presses UP */
  raw.stick_y[CB_STICK_LEFT] = -0.67;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_LSTICK_UP]);
  g_assert_false(state.active[CB_INPUT_LSTICK_DOWN]);

  /* Drop slightly to rescaled -0.37 (between 0.35 release and 0.40 press) -> stays pressed */
  raw.stick_y[CB_STICK_LEFT] = -(0.40 + 0.37 * 0.60);
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_LSTICK_UP]);

  /* Drop below release threshold (rescaled -0.32 < 0.35) -> releases UP */
  raw.stick_y[CB_STICK_LEFT] = -(0.40 + 0.32 * 0.60);
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_LSTICK_UP]);
}

static void
test_triggers_and_strict_ownership(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  cb_mapping_config_set_trigger_threshold(&mapping, 0.35);

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};

  /* Stale bits in raw.buttons for L2/LSTICK_UP must be ignored */
  raw.buttons[CB_INPUT_L2] = true;
  raw.buttons[CB_INPUT_LSTICK_UP] = true;
  raw.buttons[CB_INPUT_SOUTH] = true;
  raw.triggers[0] = 0.10;

  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.active[CB_INPUT_SOUTH]);
  g_assert_false(state.active[CB_INPUT_L2]);
  g_assert_false(state.active[CB_INPUT_LSTICK_UP]);

  /* Pull L2 past threshold (0.40 >= 0.35) -> activates */
  raw.triggers[0] = 0.40;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_L2]);

  /* Release slightly to 0.32 (>= 0.30 hysteresis) -> stays active */
  raw.triggers[0] = 0.32;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_L2]);

  /* Drop below 0.30 -> deactivates */
  raw.triggers[0] = 0.25;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_L2]);
}

static void
test_diff_transitions(void)
{
  CbProcessedInputState prev = {0};
  CbProcessedInputState curr = {0};
  CbInputEvent events[CB_INPUT_COUNT];

  curr.active[CB_INPUT_SOUTH] = true;
  curr.active[CB_INPUT_R2] = true;

  /* prev == NULL -> emits presses */
  size_t n = cb_input_processor_diff(NULL, &curr, events, G_N_ELEMENTS(events));
  g_assert_cmpuint(n, ==, 2);
  g_assert_cmpint(events[0].input, ==, CB_INPUT_SOUTH);
  g_assert_true(events[0].pressed);
  g_assert_cmpint(events[1].input, ==, CB_INPUT_R2);
  g_assert_true(events[1].pressed);

  /* Switch SOUTH off, L1 on */
  prev = curr;
  curr.active[CB_INPUT_SOUTH] = false;
  curr.active[CB_INPUT_L1] = true;

  n = cb_input_processor_diff(&prev, &curr, events, G_N_ELEMENTS(events));
  g_assert_cmpuint(n, ==, 2);
  g_assert_cmpint(events[0].input, ==, CB_INPUT_SOUTH);
  g_assert_false(events[0].pressed);
  g_assert_cmpint(events[1].input, ==, CB_INPUT_L1);
  g_assert_true(events[1].pressed);

  /* curr == NULL -> releases everything held */
  n = cb_input_processor_diff(&curr, NULL, events, G_N_ELEMENTS(events));
  g_assert_cmpuint(n, ==, 2);
  g_assert_false(events[0].pressed);
  g_assert_false(events[1].pressed);
}

static void
test_extra_buttons_and_touchpad_modes(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};

  /* Extra physical buttons pass through */
  raw.buttons[CB_INPUT_MISC1] = true;
  raw.buttons[CB_INPUT_L_PADDLE1] = true;
  raw.buttons[CB_INPUT_TOUCHPAD] = true;
  raw.touch_down = true;
  raw.touch_x = 0.25;
  raw.touch_y = 0.50;

  /* Default Touchpad OFF: single click works, zero pointer_dx/dy */
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.active[CB_INPUT_MISC1]);
  g_assert_true(state.active[CB_INPUT_L_PADDLE1]);
  g_assert_true(state.active[CB_INPUT_TOUCHPAD]);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD_LEFT]);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, 0.0, 1e-6);

  /* Touchpad MOUSE mode: first touch produces zero jump, movement produces exact delta */
  mapping.touchpad.mode = CB_TOUCHPAD_MODE_MOUSE;
  mapping.touchpad.sensitivity = 1000.0;
  memset(&state, 0, sizeof(state));
  raw.touch_x = 0.20;
  raw.touch_y = 0.30;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(state.pointer_dy, 0.0, 1e-6);

  raw.touch_x = 0.35;
  raw.touch_y = 0.20;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, 150.0, 1e-4);
  g_assert_cmpfloat_with_epsilon(state.pointer_dy, -100.0, 1e-4);

  /* Huge jump is clamped to CB_TOUCHPAD_MAX_DELTA_PX */
  raw.touch_x = 0.99;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, CB_TOUCHPAD_MAX_DELTA_PX, 1e-4);

  /* Lift finger -> no jump when touching down again at new position */
  raw.touch_down = false;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, 0.0, 1e-6);

  raw.touch_down = true;
  raw.touch_x = 0.10;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.pointer_dx, 0.0, 1e-6);

  /* Split Click mode: left half click stays locked even if finger slides right */
  mapping.touchpad.mode = CB_TOUCHPAD_MODE_SPLIT_CLICK;
  memset(&state, 0, sizeof(state));
  raw.buttons[CB_INPUT_TOUCHPAD] = true;
  raw.touch_down = true;
  raw.touch_x = 0.20;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD]);
  g_assert_true(state.active[CB_INPUT_TOUCHPAD_LEFT]);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD_RIGHT]);

  /* Slide finger across center while still holding click -> stays LEFT */
  raw.touch_x = 0.85;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_TOUCHPAD_LEFT]);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD_RIGHT]);

  /* Release and click again on right half -> activates RIGHT */
  raw.buttons[CB_INPUT_TOUCHPAD] = false;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD_LEFT]);

  raw.buttons[CB_INPUT_TOUCHPAD] = true;
  raw.touch_x = 0.75;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TOUCHPAD_LEFT]);
  g_assert_true(state.active[CB_INPUT_TOUCHPAD_RIGHT]);
}

static void
test_gyro_modes_axes_and_deadzone(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  mapping.gyro.mode = CB_GYRO_MODE_ALWAYS;
  mapping.gyro.h_axis = CB_GYRO_AXIS_YAW;
  mapping.gyro.sensitivity = 5.0; /* 500 px/rad */
  mapping.gyro.deadzone_dps = 0.0;

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};

  /* Turning right = negative gyro Y -> positive mouse_vx; raising nose = +X -> negative mouse_vy */
  raw.gyro_valid = true;
  raw.gyro[0] = 1.0;  /* +1 rad/s pitch up -> -500 px/s */
  raw.gyro[1] = -2.0; /* -2 rad/s yaw right -> +1000 px/s */
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 1000.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(state.mouse_vy, -500.0, 1e-3);

  /* Invert X and Y */
  mapping.gyro.invert_x = true;
  mapping.gyro.invert_y = true;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, -1000.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(state.mouse_vy, 500.0, 1e-3);
  mapping.gyro.invert_x = false;
  mapping.gyro.invert_y = false;

  /* Radial tremor deadzone (10 deg/s = ~0.1745 rad/s) swallows small drift */
  mapping.gyro.deadzone_dps = 10.0;
  raw.gyro[0] = 0.05;
  raw.gyro[1] = -0.05;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(state.mouse_vy, 0.0, 1e-6);

  /* Combined (Player Space) at 45 deg posture: gravity = {0, +0.707, -0.707} */
  mapping.gyro.deadzone_dps = 0.0;
  mapping.gyro.h_axis = CB_GYRO_AXIS_COMBINED;
  raw.accel_valid = true;
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81 * M_SQRT1_2;
  raw.accel[2] = -9.81 * M_SQRT1_2;
  /* Rotating right around world vertical at 45 deg: omega = -1 * g_hat -> gyro = (0, -0.707, +0.707) */
  raw.gyro[0] = 0.0;
  raw.gyro[1] = -M_SQRT1_2;
  raw.gyro[2] = M_SQRT1_2;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.gravity_valid);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 500.0, 1e-2);

  /* Transient high-G shake (30 m/s^2) preserves cached gravity without flipping sign */
  raw.accel[0] = 0.0;
  raw.accel[1] = -30.0;
  raw.accel[2] = 0.0;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gravity_valid);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 500.0, 1e-2);

  /* Hold mode with Touchpad button works even when Touchpad is in Split Click mode */
  mapping.touchpad.mode = CB_TOUCHPAD_MODE_SPLIT_CLICK;
  mapping.gyro.mode = CB_GYRO_MODE_HOLD;
  mapping.gyro.activation_input = CB_INPUT_TOUCHPAD;
  raw.buttons[CB_INPUT_TOUCHPAD] = false;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 0.0, 1e-6);

  raw.buttons[CB_INPUT_TOUCHPAD] = true;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 500.0, 1e-2);

  /* Toggle mode: prev == NULL never spuriously toggles even if button held */
  mapping.gyro.mode = CB_GYRO_MODE_TOGGLE;
  mapping.gyro.activation_input = CB_INPUT_L3;
  raw.buttons[CB_INPUT_L3] = true;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_false(state.gyro_toggled);
  g_assert_false(state.gyro_active);

  /* Release then press -> toggles ON */
  raw.buttons[CB_INPUT_L3] = false;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  raw.buttons[CB_INPUT_L3] = true;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gyro_toggled);
  g_assert_true(state.gyro_active);

  /* Release stays ON; second press toggles OFF */
  raw.buttons[CB_INPUT_L3] = false;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gyro_toggled);
  raw.buttons[CB_INPUT_L3] = true;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_toggled);
  g_assert_false(state.gyro_active);

  /* Long Press mode: short tap does NOT activate gyro; holding >= hold_delay activates */
  mapping.gyro.mode = CB_GYRO_MODE_LONG_PRESS;
  mapping.gyro.activation_input = CB_INPUT_L2;
  mapping.gyro.hold_delay_override_ms = 0.0; /* inherit global 350 ms */
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81 * M_SQRT1_2;
  raw.accel[2] = -9.81 * M_SQRT1_2;
  raw.triggers[0] = 0.0;
  raw.timestamp_us = 1000000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);

  /* Press L2 at t=1000 ms -> inactive at 0 ms and at 200 ms */
  raw.triggers[0] = 0.8;
  raw.timestamp_us = 1000000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 0.0, 1e-6);

  raw.timestamp_us = 1200000; /* +200 ms (< 350 ms) */
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);

  /* Still held at +350 ms -> gyro activates! */
  raw.timestamp_us = 1350000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 500.0, 1e-2);

  /* Releasing immediately deactivates & resets timer */
  raw.triggers[0] = 0.0;
  raw.timestamp_us = 1400000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);
  g_assert_cmpfloat_with_epsilon(state.mouse_vx, 0.0, 1e-6);

  /* Custom override (150 ms) activates earlier */
  mapping.gyro.hold_delay_override_ms = 150.0;
  raw.triggers[0] = 0.8;
  raw.timestamp_us = 2000000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.gyro_active);

  raw.timestamp_us = 2150000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.gyro_active);
}

static void
test_tilt_calibration_spherical_and_hysteresis(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  mapping.tilt.activation = CB_TILT_ACTIVATION_ALWAYS;
  mapping.tilt.style = CB_TILT_STYLE_CONTINUOUS;
  mapping.tilt.threshold_deg = 25.0;

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};
  raw.accel_valid = true;

  /* Flat posture: neutral {0, 1, 0} -> 0 deg roll/pitch */
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81;
  raw.accel[2] = 0.0;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.tilt_valid);
  g_assert_cmpfloat_with_epsilon(state.tilt_roll_deg, 0.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(state.tilt_pitch_deg, 0.0, 1e-3);
  g_assert_false(state.active[CB_INPUT_TILT_LEFT]);
  g_assert_false(state.active[CB_INPUT_TILT_RIGHT]);

  /* Tilt right 30 deg -> a_hat = (-sin30, cos30, 0) */
  double rad30 = 30.0 * (G_PI / 180.0);
  raw.accel[0] = -9.81 * sin(rad30);
  raw.accel[1] = 9.81 * cos(rad30);
  raw.accel[2] = 0.0;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.tilt_roll_deg, 30.0, 1e-2);
  g_assert_true(state.active[CB_INPUT_TILT_RIGHT]);

  /* Drop to 23 deg (between 22 release and 25 press) -> hysteresis holds RIGHT */
  double rad23 = 23.0 * (G_PI / 180.0);
  raw.accel[0] = -9.81 * sin(rad23);
  raw.accel[1] = 9.81 * cos(rad23);
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_TILT_RIGHT]);

  /* Drop to 20 deg (< 22) -> releases RIGHT */
  double rad20 = 20.0 * (G_PI / 180.0);
  raw.accel[0] = -9.81 * sin(rad20);
  raw.accel[1] = 9.81 * cos(rad20);
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TILT_RIGHT]);

  /* Steep 80 deg forward pitch + 5 deg roll -> must NOT falsely trigger TILT_RIGHT */
  double rad80 = 80.0 * (G_PI / 180.0);
  double rad5 = 5.0 * (G_PI / 180.0);
  raw.accel[0] = -9.81 * sin(rad5);
  raw.accel[1] = 9.81 * cos(rad80) * cos(rad5);
  raw.accel[2] = 9.81 * sin(rad80) * cos(rad5);
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_true(state.active[CB_INPUT_TILT_FORWARD]);
  g_assert_false(state.active[CB_INPUT_TILT_RIGHT]);
  g_assert_cmpfloat(fabs(state.tilt_roll_deg), <, 10.0);

  /* Upside-down with small noise -> spherical angle decays toward 0 deg, zero flicker */
  raw.accel[0] = -0.15;
  raw.accel[1] = -9.80;
  raw.accel[2] = 0.15;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_false(state.active[CB_INPUT_TILT_LEFT]);
  g_assert_false(state.active[CB_INPUT_TILT_RIGHT]);
  g_assert_false(state.active[CB_INPUT_TILT_FORWARD]);
  g_assert_false(state.active[CB_INPUT_TILT_BACK]);

  /* Recentered to 45 deg posture: flat controller reads +45 deg Forward */
  const double neutral45[3] = { 0.0, M_SQRT1_2, -M_SQRT1_2 };
  cb_tilt_config_set_neutral(&mapping.tilt, neutral45);
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81;
  raw.accel[2] = 0.0;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_cmpfloat_with_epsilon(state.tilt_pitch_deg, 45.0, 1e-2);
  g_assert_true(state.active[CB_INPUT_TILT_FORWARD]);

  /* Low-pass filter dampens a single 8 ms button-click shock without false trigger */
  cb_tilt_config_set_neutral(&mapping.tilt, NULL); /* flat */
  memset(&state, 0, sizeof(state));
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81;
  raw.accel[2] = 0.0;
  raw.timestamp_us = 1000000;
  cb_input_processor_process(&mapping, &raw, NULL, &state);

  raw.accel[0] = -25.0; /* sharp 8 ms sideways jolt (norm > 18 -> heavy damping) */
  raw.accel[1] = 9.81;
  raw.timestamp_us = 1008000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TILT_RIGHT]);

  /* Hold activation auto-recenters on press even if controller is tilted 45 deg */
  mapping.tilt.activation = CB_TILT_ACTIVATION_HOLD;
  mapping.tilt.activation_input = CB_INPUT_L1;
  memset(&state, 0, sizeof(state));
  raw.buttons[CB_INPUT_L1] = false;
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81 * M_SQRT1_2;
  raw.accel[2] = -9.81 * M_SQRT1_2;
  raw.timestamp_us = 2000000;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_false(state.tilt_active);
  g_assert_false(state.active[CB_INPUT_TILT_BACK]);

  /* Press L1 while held at 45 deg -> auto-recenters to ~0 deg, no false trigger */
  raw.buttons[CB_INPUT_L1] = true;
  raw.timestamp_us = 2010000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.tilt_active);
  g_assert_cmpfloat(fabs(state.tilt_pitch_deg), <, 1.0);
  g_assert_false(state.active[CB_INPUT_TILT_FORWARD]);
  g_assert_false(state.active[CB_INPUT_TILT_BACK]);

  /* Quick Flick mode: slow turn ignored; fast forward flick fires pulse & locks out return swing */
  mapping.tilt.activation = CB_TILT_ACTIVATION_ALWAYS;
  mapping.tilt.style = CB_TILT_STYLE_FLICK;
  mapping.tilt.flick_speed_dps = 180.0;
  memset(&state, 0, sizeof(state));
  raw.gyro_valid = true;
  raw.gyro[0] = -0.5; /* ~29 deg/s slow pitch forward -> ignored */
  raw.gyro[1] = 0.0;
  raw.gyro[2] = 0.0;
  raw.timestamp_us = 3000000;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_false(state.active[CB_INPUT_TILT_FORWARD]);

  /* Fast forward flick (-4.0 rad/s = +229 deg/s forward) -> triggers TILT_FORWARD */
  raw.gyro[0] = -4.0;
  raw.timestamp_us = 3010000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_TILT_FORWARD]);
  g_assert_false(state.active[CB_INPUT_TILT_BACK]);

  /* 20 ms later -> pulse still held */
  raw.gyro[0] = 0.0;
  raw.timestamp_us = 3030000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_TILT_FORWARD]);

  /* Expire pulse at +45 ms via helper -> releases cleanly */
  g_assert_true(cb_input_processor_expire_pulses(&state, 3055000));
  g_assert_false(state.active[CB_INPUT_TILT_FORWARD]);

  /* Return swing backward (+4.0 rad/s) inside 350 ms cooldown -> ignored! */
  raw.gyro[0] = 4.0;
  raw.timestamp_us = 3150000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.active[CB_INPUT_TILT_BACK]);

  /* After 350 ms cooldown -> new flick triggers again */
  raw.gyro[0] = 4.0;
  raw.timestamp_us = 3400000;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.active[CB_INPUT_TILT_BACK]);

  /* Long Press activation on Tilt: arms only after hold_delay and auto-recenters */
  mapping.tilt.activation = CB_TILT_ACTIVATION_LONG_PRESS;
  mapping.tilt.activation_input = CB_INPUT_L1;
  mapping.tilt.hold_delay_override_ms = 200.0;
  mapping.tilt.style = CB_TILT_STYLE_CONTINUOUS;
  memset(&state, 0, sizeof(state));
  raw.buttons[CB_INPUT_L1] = true;
  raw.accel[0] = 0.0;
  raw.accel[1] = 9.81 * M_SQRT1_2;
  raw.accel[2] = -9.81 * M_SQRT1_2;
  raw.timestamp_us = 4000000;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_false(state.tilt_active);

  raw.timestamp_us = 4150000; /* +150 ms < 200 ms */
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_false(state.tilt_active);

  raw.timestamp_us = 4200000; /* +200 ms -> armed & auto-recentered to 0 deg */
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_true(state.tilt_active);
  g_assert_cmpfloat(fabs(state.tilt_pitch_deg), <, 1.0);
}

static void
test_precision_scroll_stick_mode(void)
{
  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_stick_mode(&mapping, CB_STICK_RIGHT, CB_STICK_MODE_SCROLL));
  g_assert_true(cb_mapping_config_set_stick_params(&mapping, CB_STICK_RIGHT, 0.20, 0.50, 900.0, 2.0));
  g_assert_true(cb_mapping_config_set_stick_scroll_params(&mapping, CB_STICK_RIGHT, 800.0, 2.0, false, false));

  CbRawGamepadState raw = {0};
  CbProcessedInputState state = {0};

  /* Inside deadzone -> zero scroll velocity and no directional activations */
  raw.stick_x[1] = 0.12;
  raw.stick_y[1] = -0.10;
  cb_input_processor_process(&mapping, &raw, NULL, &state);
  g_assert_cmpfloat_with_epsilon(state.scroll_vx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(state.scroll_vy, 0.0, 1e-6);
  g_assert_false(state.active[CB_INPUT_RSTICK_UP]);
  g_assert_false(state.active[CB_INPUT_RSTICK_DOWN]);

  /* Full deflection down (+Y) -> +800 px/s vertical, 0 horizontal, directional stays false */
  raw.stick_x[1] = 0.0;
  raw.stick_y[1] = 1.0;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.scroll_vx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(state.scroll_vy, 800.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(state.mouse_vy, 0.0, 1e-6);
  g_assert_false(state.active[CB_INPUT_RSTICK_DOWN]);

  /* Halfway beyond deadzone (0.60 -> scaled = 0.5, curve 2.0 -> 0.25 * 800 = 200 px/s) */
  raw.stick_x[1] = 0.60;
  raw.stick_y[1] = 0.0;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(state.scroll_vx, 200.0, 1e-3);
  g_assert_cmpfloat_with_epsilon(state.scroll_vy, 0.0, 1e-6);

  /* Square-gate diagonal (1.0, 1.0) normalized so total speed == 800 px/s */
  raw.stick_x[1] = 1.0;
  raw.stick_y[1] = 1.0;
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat_with_epsilon(hypot(state.scroll_vx, state.scroll_vy), 800.0, 1e-3);

  /* Invert X and Y flips both signs */
  g_assert_true(cb_mapping_config_set_stick_scroll_params(&mapping, CB_STICK_RIGHT, 800.0, 2.0, true, true));
  cb_input_processor_process(&mapping, &raw, &state, &state);
  g_assert_cmpfloat(state.scroll_vx, <, -500.0);
  g_assert_cmpfloat(state.scroll_vy, <, -500.0);
}

static void
test_has_active_pulses_safety(void)
{
  /* Zero-initialized state (flick_active_dir == 0 == CB_INPUT_SOUTH) must be false */
  CbProcessedInputState zero = {0};
  g_assert_false(cb_input_processor_has_active_pulses(NULL));
  g_assert_false(cb_input_processor_has_active_pulses(&zero));

  zero.flick_pulse_until_us = 50000;
  g_assert_false(cb_input_processor_has_active_pulses(&zero));

  /* Real tilt pulse is detected and clears cleanly upon expiration */
  zero.flick_active_dir = CB_INPUT_TILT_LEFT;
  zero.active[CB_INPUT_TILT_LEFT] = true;
  g_assert_true(cb_input_processor_has_active_pulses(&zero));

  g_assert_false(cb_input_processor_expire_pulses(&zero, 40000));
  g_assert_true(cb_input_processor_has_active_pulses(&zero));

  g_assert_true(cb_input_processor_expire_pulses(&zero, 60000));
  g_assert_false(cb_input_processor_has_active_pulses(&zero));
}

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/input/axis_conversion", test_axis_conversion);
  g_test_add_func("/input/radial_deadzone_and_mouse_mode", test_radial_deadzone_and_mouse_mode);
  g_test_add_func("/input/directional_stick_and_hysteresis", test_directional_stick_and_hysteresis);
  g_test_add_func("/input/triggers_and_strict_ownership", test_triggers_and_strict_ownership);
  g_test_add_func("/input/diff_transitions", test_diff_transitions);
  g_test_add_func("/input/extra_buttons_and_touchpad_modes", test_extra_buttons_and_touchpad_modes);
  g_test_add_func("/input/gyro_modes_axes_and_deadzone", test_gyro_modes_axes_and_deadzone);
  g_test_add_func("/input/tilt_calibration_spherical_and_hysteresis",
                  test_tilt_calibration_spherical_and_hysteresis);
  g_test_add_func("/input/precision_scroll_stick_mode", test_precision_scroll_stick_mode);
  g_test_add_func("/input/has_active_pulses_safety", test_has_active_pulses_safety);

  return g_test_run();
}
