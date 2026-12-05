#include "cb-input-processor.h"

#include <glib.h>
#include <math.h>
#include <string.h>

static const CbInputId PHYSICAL_DIGITAL_INPUTS[] = {
  CB_INPUT_SOUTH,
  CB_INPUT_EAST,
  CB_INPUT_WEST,
  CB_INPUT_NORTH,
  CB_INPUT_BACK,
  CB_INPUT_GUIDE,
  CB_INPUT_START,
  CB_INPUT_L1,
  CB_INPUT_R1,
  CB_INPUT_L3,
  CB_INPUT_R3,
  CB_INPUT_DPAD_UP,
  CB_INPUT_DPAD_DOWN,
  CB_INPUT_DPAD_LEFT,
  CB_INPUT_DPAD_RIGHT,
};

static double
sanitize_unit(double val, double min_val, double max_val)
{
  if (!isfinite(val))
    return 0.0;
  return CLAMP(val, min_val, max_val);
}

static bool
apply_threshold_hysteresis(double value,
                           double press_threshold,
                           double release_threshold,
                           bool was_active)
{
  if (was_active)
    return value >= release_threshold;
  return value >= press_threshold;
}

double
cb_axis_s16_to_double(int16_t raw)
{
  if (raw < 0)
    return (double)raw / 32768.0;
  return (double)raw / 32767.0;
}

double
cb_trigger_s16_to_double(int16_t raw)
{
  if (raw <= 0)
    return 0.0;
  return (double)raw / 32767.0;
}

static void
process_stick(const CbStickConfig *stick_cfg,
              double raw_x,
              double raw_y,
              CbInputId up_id,
              CbInputId down_id,
              CbInputId left_id,
              CbInputId right_id,
              const CbProcessedInputState *prev,
              CbProcessedInputState *next,
              int stick_index)
{
  CbStickConfig cfg = *stick_cfg;
  cb_stick_config_normalize(&cfg);

  double x = sanitize_unit(raw_x, -1.0, 1.0);
  double y = sanitize_unit(raw_y, -1.0, 1.0);

  double deadzone = CLAMP(cfg.deadzone, CB_DEADZONE_MIN, 0.95);
  double raw_mag = hypot(x, y);

  if (raw_mag <= deadzone) {
    next->stick_x[stick_index] = 0.0;
    next->stick_y[stick_index] = 0.0;
    return;
  }

  /* Compute unit vector from UNCLAMPED magnitude so square-gate diagonals
   * (e.g. (1.0, 1.0)) do not move sqrt(2) faster than cardinal directions. */
  double ux = x / raw_mag;
  double uy = y / raw_mag;
  double clamped_mag = fmin(1.0, raw_mag);
  double scaled = (clamped_mag - deadzone) / (1.0 - deadzone);

  double sx = ux * scaled;
  double sy = uy * scaled;

  next->stick_x[stick_index] = sx;
  next->stick_y[stick_index] = sy;

  if (cfg.mode == CB_STICK_MODE_MOUSE) {
    double speed = pow(scaled, cfg.mouse_curve) * cfg.mouse_speed;
    next->mouse_vx += ux * speed;
    next->mouse_vy += uy * speed;
    /* Directional inputs remain strictly false in whole-stick mouse mode. */
    return;
  }

  /* Directional mode operates on post-deadzone rescaled coordinates so
   * hysteresis never collapses even when digital_threshold == deadzone. */
  double press_t = cfg.digital_threshold;
  double release_t = fmax(0.0, press_t - CB_STICK_HYSTERESIS);

  bool prev_up    = prev != NULL && prev->active[up_id];
  bool prev_down  = prev != NULL && prev->active[down_id];
  bool prev_left  = prev != NULL && prev->active[left_id];
  bool prev_right = prev != NULL && prev->active[right_id];

  next->active[up_id]    = apply_threshold_hysteresis(-sy, press_t, release_t, prev_up);
  next->active[down_id]  = apply_threshold_hysteresis(sy,  press_t, release_t, prev_down);
  next->active[left_id]  = apply_threshold_hysteresis(-sx, press_t, release_t, prev_left);
  next->active[right_id] = apply_threshold_hysteresis(sx,  press_t, release_t, prev_right);
}

void
cb_input_processor_process(const CbMappingConfig *mapping,
                           const CbRawGamepadState *raw,
                           const CbProcessedInputState *prev,
                           CbProcessedInputState *out)
{
  g_return_if_fail(mapping != NULL);
  g_return_if_fail(out != NULL);

  CbProcessedInputState next;
  memset(&next, 0, sizeof(next));

  if (raw == NULL) {
    *out = next;
    return;
  }

  /* Physical digital buttons only */
  for (size_t i = 0; i < G_N_ELEMENTS(PHYSICAL_DIGITAL_INPUTS); i++) {
    CbInputId id = PHYSICAL_DIGITAL_INPUTS[i];
    next.active[id] = raw->buttons[id];
  }

  /* Triggers (L2 / R2) with defensive threshold clamping and hysteresis */
  double trig_press = isfinite(mapping->trigger_threshold)
                        ? CLAMP(mapping->trigger_threshold,
                                CB_TRIGGER_THRESHOLD_MIN,
                                CB_TRIGGER_THRESHOLD_MAX)
                        : CB_TRIGGER_THRESHOLD_DEFAULT;
  double trig_release = fmax(0.02, trig_press - CB_TRIGGER_HYSTERESIS);

  next.triggers[0] = sanitize_unit(raw->triggers[0], 0.0, 1.0);
  next.triggers[1] = sanitize_unit(raw->triggers[1], 0.0, 1.0);

  next.active[CB_INPUT_L2] = apply_threshold_hysteresis(
    next.triggers[0],
    trig_press,
    trig_release,
    prev != NULL && prev->active[CB_INPUT_L2]);

  next.active[CB_INPUT_R2] = apply_threshold_hysteresis(
    next.triggers[1],
    trig_press,
    trig_release,
    prev != NULL && prev->active[CB_INPUT_R2]);

  /* Analog sticks */
  process_stick(&mapping->sticks[CB_STICK_LEFT],
                raw->stick_x[CB_STICK_LEFT],
                raw->stick_y[CB_STICK_LEFT],
                CB_INPUT_LSTICK_UP,
                CB_INPUT_LSTICK_DOWN,
                CB_INPUT_LSTICK_LEFT,
                CB_INPUT_LSTICK_RIGHT,
                prev,
                &next,
                CB_STICK_LEFT);

  process_stick(&mapping->sticks[CB_STICK_RIGHT],
                raw->stick_x[CB_STICK_RIGHT],
                raw->stick_y[CB_STICK_RIGHT],
                CB_INPUT_RSTICK_UP,
                CB_INPUT_RSTICK_DOWN,
                CB_INPUT_RSTICK_LEFT,
                CB_INPUT_RSTICK_RIGHT,
                prev,
                &next,
                CB_STICK_RIGHT);

  *out = next;
}

size_t
cb_input_processor_diff(const CbProcessedInputState *prev,
                        const CbProcessedInputState *curr,
                        CbInputEvent *events,
                        size_t max_events)
{
  size_t count = 0;

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    bool was_active = prev != NULL && prev->active[i];
    bool is_active  = curr != NULL && curr->active[i];

    if (was_active != is_active) {
      if (events != NULL && count < max_events) {
        events[count].input = (CbInputId)i;
        events[count].pressed = is_active;
      }
      count++;
    }
  }

  return count < max_events ? count : max_events;
}
