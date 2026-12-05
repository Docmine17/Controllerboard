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

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/input/axis_conversion", test_axis_conversion);
  g_test_add_func("/input/radial_deadzone_and_mouse_mode", test_radial_deadzone_and_mouse_mode);
  g_test_add_func("/input/directional_stick_and_hysteresis", test_directional_stick_and_hysteresis);
  g_test_add_func("/input/triggers_and_strict_ownership", test_triggers_and_strict_ownership);
  g_test_add_func("/input/diff_transitions", test_diff_transitions);

  return g_test_run();
}
