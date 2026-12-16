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
  /* SDL3 extra buttons (CB_INPUT_TOUCHPAD is handled separately by Touchpad mode) */
  CB_INPUT_MISC1,
  CB_INPUT_L_PADDLE1,
  CB_INPUT_R_PADDLE1,
  CB_INPUT_L_PADDLE2,
  CB_INPUT_R_PADDLE2,
  CB_INPUT_MISC2,
  CB_INPUT_MISC3,
  CB_INPUT_MISC4,
  CB_INPUT_MISC5,
  CB_INPUT_MISC6,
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

  if (cfg.mode == CB_STICK_MODE_SCROLL) {
    double speed = pow(scaled, cfg.scroll_curve) * cfg.scroll_speed;
    double vx = ux * speed;
    double vy = uy * speed;
    if (cfg.scroll_invert_x)
      vx = -vx;
    if (cfg.scroll_invert_y)
      vy = -vy;
    next->scroll_vx += vx;
    next->scroll_vy += vy;
    /* Directional inputs remain strictly false in whole-stick scroll mode. */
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

static void
process_gravity(const CbRawGamepadState *raw,
                const CbProcessedInputState *prev,
                CbProcessedInputState *next)
{
  if (!raw->accel_valid)
    return;

  double ax = raw->accel[0];
  double ay = raw->accel[1];
  double az = raw->accel[2];
  if (!isfinite(ax) || !isfinite(ay) || !isfinite(az))
    return;

  double norm = sqrt(ax * ax + ay * ay + az * az);
  if (norm >= 4.0 && norm <= 20.0) {
    next->gravity[0] = ax / norm;
    next->gravity[1] = ay / norm;
    next->gravity[2] = az / norm;
    next->gravity_valid = true;
  } else if (prev != NULL && prev->gravity_valid) {
    /* Carry previous stable gravity vector through transient high-G shakes */
    next->gravity[0] = prev->gravity[0];
    next->gravity[1] = prev->gravity[1];
    next->gravity[2] = prev->gravity[2];
    next->gravity_valid = true;
  }
}

static void
process_gyro(const CbMappingConfig *mapping,
             const CbRawGamepadState *raw,
             const CbProcessedInputState *prev,
             CbProcessedInputState *next)
{
  CbGyroConfig cfg = mapping->gyro;
  cb_gyro_config_normalize(&cfg);

  double gx = (raw->gyro_valid && isfinite(raw->gyro[0])) ? raw->gyro[0] : 0.0;
  double gy = (raw->gyro_valid && isfinite(raw->gyro[1])) ? raw->gyro[1] : 0.0;
  double gz = (raw->gyro_valid && isfinite(raw->gyro[2])) ? raw->gyro[2] : 0.0;

  if (raw->gyro_valid) {
    double rad_to_deg = 180.0 / G_PI;
    next->gyro_dps[0] = gx * rad_to_deg;
    next->gyro_dps[1] = gy * rad_to_deg;
    next->gyro_dps[2] = gz * rad_to_deg;
  }

  CbInputId act_btn = cfg.activation_input;
  bool act_down = (act_btn == CB_INPUT_L2 || act_btn == CB_INPUT_R2)
                    ? next->active[act_btn]
                    : raw->buttons[act_btn];
  next->gyro_act_down = act_down;

  if (act_down) {
    if (prev != NULL && prev->gyro_act_down)
      next->gyro_act_press_us = prev->gyro_act_press_us;
    else
      next->gyro_act_press_us = raw->timestamp_us;
  } else {
    next->gyro_act_press_us = 0;
  }

  if (cfg.mode == CB_GYRO_MODE_TOGGLE) {
    next->gyro_toggled = (prev != NULL) ? prev->gyro_toggled : false;
    if (prev != NULL && !prev->gyro_act_down && act_down)
      next->gyro_toggled = !next->gyro_toggled;
  } else {
    next->gyro_toggled = false;
  }

  bool active = false;
  switch (cfg.mode) {
    case CB_GYRO_MODE_ALWAYS:
      active = raw->gyro_valid;
      break;
    case CB_GYRO_MODE_HOLD:
      active = raw->gyro_valid && act_down;
      break;
    case CB_GYRO_MODE_LONG_PRESS: {
      double delay_ms = cb_mapping_config_get_effective_gyro_hold_delay_ms(mapping);
      double held_ms = (act_down && raw->timestamp_us >= next->gyro_act_press_us)
                         ? (double)(raw->timestamp_us - next->gyro_act_press_us) / 1000.0
                         : 0.0;
      active = raw->gyro_valid && act_down && (held_ms + 1e-3 >= delay_ms);
      break;
    }
    case CB_GYRO_MODE_TOGGLE:
      active = raw->gyro_valid && next->gyro_toggled;
      break;
    case CB_GYRO_MODE_OFF:
    default:
      active = false;
      break;
  }

  next->gyro_active = active;
  if (!active)
    return;

  /* SDL3 axes: +X right, +Y up, +Z toward player (right-hand rule) */
  double wy = -gx; /* Raising controller front (pitch +X) moves cursor up (-Y) */
  double wx = 0.0;
  switch (cfg.h_axis) {
    case CB_GYRO_AXIS_YAW:
      wx = -gy;
      break;
    case CB_GYRO_AXIS_ROLL:
      wx = -gz;
      break;
    case CB_GYRO_AXIS_COMBINED:
    default:
      if (next->gravity_valid) {
        /* Player Space: project angular velocity onto cached unit gravity vector */
        wx = -(gx * next->gravity[0] +
               gy * next->gravity[1] +
               gz * next->gravity[2]);
      } else {
        wx = -gy;
      }
      break;
  }

  double dz_rad = cfg.deadzone_dps * (G_PI / 180.0);
  double mag = hypot(wx, wy);
  if (mag <= dz_rad || mag <= 1e-9)
    return;

  double scale = (mag - dz_rad) / mag;
  wx *= scale;
  wy *= scale;

  if (cfg.invert_x)
    wx = -wx;
  if (cfg.invert_y)
    wy = -wy;

  double px_per_rad = cfg.sensitivity * CB_GYRO_PX_PER_RAD_UNIT;
  next->mouse_vx += wx * px_per_rad;
  next->mouse_vy += wy * px_per_rad;
}

static void
process_tilt(const CbMappingConfig *mapping,
             const CbRawGamepadState *raw,
             const CbProcessedInputState *prev,
             CbProcessedInputState *next)
{
  CbTiltConfig cfg = mapping->tilt;
  cb_tilt_config_normalize(&cfg);

  next->flick_active_dir = CB_INPUT_COUNT;
  next->last_timestamp_us = raw->timestamp_us;

  /* 1. Low-pass filter accelerometer to suppress button-click jolts & linear spikes */
  double dt_s = 0.0;
  if (prev != NULL &&
      raw->timestamp_us > 0 &&
      prev->last_timestamp_us > 0 &&
      raw->timestamp_us > prev->last_timestamp_us) {
    dt_s = (double)(raw->timestamp_us - prev->last_timestamp_us) / 1e6;
    if (dt_s > 0.2)
      dt_s = 0.2;
  }

  double filt[3] = {0.0, 0.0, 0.0};
  double filt_norm = 0.0;
  if (raw->accel_valid &&
      isfinite(raw->accel[0]) && isfinite(raw->accel[1]) && isfinite(raw->accel[2])) {
    double raw_norm = sqrt(raw->accel[0] * raw->accel[0] +
                           raw->accel[1] * raw->accel[1] +
                           raw->accel[2] * raw->accel[2]);
    if (raw_norm >= 2.0) {
      if (prev != NULL && prev->filtered_accel_valid && dt_s > 0.0) {
        /* 40 ms smoothing in normal gravity; heavier 160 ms damping during linear shocks */
        double tau = (raw_norm >= 4.0 && raw_norm <= 18.0) ? 0.04 : 0.16;
        double alpha = 1.0 - exp(-dt_s / tau);
        for (int i = 0; i < 3; i++)
          filt[i] = prev->filtered_accel[i] + alpha * (raw->accel[i] - prev->filtered_accel[i]);
      } else {
        filt[0] = raw->accel[0];
        filt[1] = raw->accel[1];
        filt[2] = raw->accel[2];
      }
      filt_norm = sqrt(filt[0] * filt[0] + filt[1] * filt[1] + filt[2] * filt[2]);
      if (filt_norm >= 2.0) {
        next->filtered_accel[0] = filt[0];
        next->filtered_accel[1] = filt[1];
        next->filtered_accel[2] = filt[2];
        next->filtered_accel_valid = true;
      }
    }
  }

  /* 2. Activation button state (Off / Always / Hold / Long Press / Toggle) */
  CbInputId act_btn = cfg.activation_input;
  bool act_down = (act_btn == CB_INPUT_L2 || act_btn == CB_INPUT_R2)
                    ? next->active[act_btn]
                    : raw->buttons[act_btn];
  next->tilt_act_down = act_down;

  if (act_down) {
    if (prev != NULL && prev->tilt_act_down)
      next->tilt_act_press_us = prev->tilt_act_press_us;
    else
      next->tilt_act_press_us = raw->timestamp_us;
  } else {
    next->tilt_act_press_us = 0;
  }

  if (cfg.activation == CB_TILT_ACTIVATION_TOGGLE) {
    next->tilt_toggled = (prev != NULL) ? prev->tilt_toggled : false;
    if (prev != NULL && !prev->tilt_act_down && act_down)
      next->tilt_toggled = !next->tilt_toggled;
  } else {
    next->tilt_toggled = false;
  }

  bool armed = false;
  switch (cfg.activation) {
    case CB_TILT_ACTIVATION_ALWAYS:
      armed = true;
      break;
    case CB_TILT_ACTIVATION_HOLD:
      armed = act_down;
      break;
    case CB_TILT_ACTIVATION_LONG_PRESS: {
      double delay_ms = cb_mapping_config_get_effective_tilt_hold_delay_ms(mapping);
      double held_ms = (act_down && raw->timestamp_us >= next->tilt_act_press_us)
                         ? (double)(raw->timestamp_us - next->tilt_act_press_us) / 1000.0
                         : 0.0;
      armed = act_down && (held_ms + 1e-3 >= delay_ms);
      break;
    }
    case CB_TILT_ACTIVATION_TOGGLE:
      armed = next->tilt_toggled;
      break;
    case CB_TILT_ACTIVATION_OFF:
    default:
      armed = false;
      break;
  }
  next->tilt_active = armed;

  /* 3. Dynamic auto-recenter neutral when Hold/Long Press/Toggle engages */
  bool use_dynamic_neutral = (cfg.activation == CB_TILT_ACTIVATION_HOLD ||
                              cfg.activation == CB_TILT_ACTIVATION_LONG_PRESS ||
                              cfg.activation == CB_TILT_ACTIVATION_TOGGLE);
  if (use_dynamic_neutral && armed) {
    bool was_armed = (prev != NULL && prev->tilt_active);
    if ((!was_armed || (prev != NULL && !prev->tilt_dynamic_neutral_valid)) &&
        next->filtered_accel_valid) {
      next->tilt_dynamic_neutral[0] = filt[0] / filt_norm;
      next->tilt_dynamic_neutral[1] = filt[1] / filt_norm;
      next->tilt_dynamic_neutral[2] = filt[2] / filt_norm;
      next->tilt_dynamic_neutral_valid = true;
    } else if (prev != NULL && prev->tilt_dynamic_neutral_valid) {
      next->tilt_dynamic_neutral[0] = prev->tilt_dynamic_neutral[0];
      next->tilt_dynamic_neutral[1] = prev->tilt_dynamic_neutral[1];
      next->tilt_dynamic_neutral[2] = prev->tilt_dynamic_neutral[2];
      next->tilt_dynamic_neutral_valid = true;
    }
  }

  /* 4. Compute spherical roll/pitch angles from filtered gravity vector */
  if (next->filtered_accel_valid) {
    double a_hat[3] = { filt[0] / filt_norm, filt[1] / filt_norm, filt[2] / filt_norm };
    const double *neutral_vec = (use_dynamic_neutral && next->tilt_dynamic_neutral_valid)
                                  ? next->tilt_dynamic_neutral
                                  : cfg.neutral;
    double up0[3] = { neutral_vec[0], neutral_vec[1], neutral_vec[2] };

    /* Gram-Schmidt orthogonalize reference +X (or fallback -Z) against up0 */
    double ref[3] = { 1.0, 0.0, 0.0 };
    double dot_ru = ref[0] * up0[0] + ref[1] * up0[1] + ref[2] * up0[2];
    double right0[3] = {
      ref[0] - dot_ru * up0[0],
      ref[1] - dot_ru * up0[1],
      ref[2] - dot_ru * up0[2],
    };
    double r_norm = sqrt(right0[0] * right0[0] +
                         right0[1] * right0[1] +
                         right0[2] * right0[2]);
    if (r_norm < 1e-3) {
      double alt[3] = { 0.0, 0.0, -1.0 };
      dot_ru = alt[0] * up0[0] + alt[1] * up0[1] + alt[2] * up0[2];
      right0[0] = alt[0] - dot_ru * up0[0];
      right0[1] = alt[1] - dot_ru * up0[1];
      right0[2] = alt[2] - dot_ru * up0[2];
      r_norm = sqrt(right0[0] * right0[0] +
                    right0[1] * right0[1] +
                    right0[2] * right0[2]);
    }
    right0[0] /= r_norm;
    right0[1] /= r_norm;
    right0[2] /= r_norm;

    double back0[3] = {
      right0[1] * up0[2] - right0[2] * up0[1],
      right0[2] * up0[0] - right0[0] * up0[2],
      right0[0] * up0[1] - right0[1] * up0[0],
    };

    double proj_up    = a_hat[0] * up0[0]    + a_hat[1] * up0[1]    + a_hat[2] * up0[2];
    double proj_right = a_hat[0] * right0[0] + a_hat[1] * right0[1] + a_hat[2] * right0[2];
    double proj_back  = a_hat[0] * back0[0]  + a_hat[1] * back0[1]  + a_hat[2] * back0[2];

    double rad_to_deg = 180.0 / G_PI;
    next->tilt_roll_deg  = atan2(-proj_right, hypot(proj_up, proj_back))  * rad_to_deg;
    next->tilt_pitch_deg = atan2(proj_back,   hypot(proj_up, proj_right)) * rad_to_deg;
    next->tilt_valid = true;
  }

  /* 5. Carry / expire any active Quick Flick pulse & cooldown */
  if (prev != NULL) {
    next->flick_cooldown_until_us = prev->flick_cooldown_until_us;
    if (cb_input_id_is_tilt(prev->flick_active_dir)) {
      if (raw->timestamp_us > 0 && raw->timestamp_us < prev->flick_pulse_until_us) {
        next->flick_active_dir = prev->flick_active_dir;
        next->flick_pulse_until_us = prev->flick_pulse_until_us;
      }
    }
  }

  if (!armed)
    return;

  if (cfg.style == CB_TILT_STYLE_CONTINUOUS) {
    if (!next->tilt_valid)
      return;

    double press_deg = cfg.threshold_deg;
    double release_deg = fmax(2.0, press_deg - CB_TILT_HYSTERESIS_DEG);

    next->active[CB_INPUT_TILT_RIGHT] = apply_threshold_hysteresis(
      next->tilt_roll_deg, press_deg, release_deg,
      prev != NULL && prev->active[CB_INPUT_TILT_RIGHT]);
    next->active[CB_INPUT_TILT_LEFT] = apply_threshold_hysteresis(
      -next->tilt_roll_deg, press_deg, release_deg,
      prev != NULL && prev->active[CB_INPUT_TILT_LEFT]);
    next->active[CB_INPUT_TILT_FORWARD] = apply_threshold_hysteresis(
      next->tilt_pitch_deg, press_deg, release_deg,
      prev != NULL && prev->active[CB_INPUT_TILT_FORWARD]);
    next->active[CB_INPUT_TILT_BACK] = apply_threshold_hysteresis(
      -next->tilt_pitch_deg, press_deg, release_deg,
      prev != NULL && prev->active[CB_INPUT_TILT_BACK]);
    return;
  }

  /* CB_TILT_STYLE_FLICK: detect quick intentional rotation with return-swing lockout */
  if (cb_input_id_is_tilt(next->flick_active_dir)) {
    next->active[next->flick_active_dir] = true;
    return;
  }

  if (raw->timestamp_us > 0 && raw->timestamp_us < next->flick_cooldown_until_us)
    return;

  double roll_dps = 0.0;
  double pitch_dps = 0.0;
  bool have_rate = false;

  if (raw->gyro_valid &&
      isfinite(raw->gyro[0]) && isfinite(raw->gyro[2])) {
    /* SDL3 right-hand rule: -gyro[2] = roll right, -gyro[0] = pitch forward */
    double rad_to_deg = 180.0 / G_PI;
    roll_dps = -raw->gyro[2] * rad_to_deg;
    pitch_dps = -raw->gyro[0] * rad_to_deg;
    have_rate = true;
  } else if (next->tilt_valid &&
             prev != NULL && prev->tilt_valid &&
             dt_s >= 0.001 && dt_s <= 0.1) {
    roll_dps = (next->tilt_roll_deg - prev->tilt_roll_deg) / dt_s;
    pitch_dps = (next->tilt_pitch_deg - prev->tilt_pitch_deg) / dt_s;
    have_rate = true;
  }

  if (!have_rate)
    return;

  double abs_roll = fabs(roll_dps);
  double abs_pitch = fabs(pitch_dps);
  CbInputId triggered = CB_INPUT_COUNT;

  if (abs_roll >= abs_pitch && abs_roll >= cfg.flick_speed_dps)
    triggered = (roll_dps > 0.0) ? CB_INPUT_TILT_RIGHT : CB_INPUT_TILT_LEFT;
  else if (abs_pitch > abs_roll && abs_pitch >= cfg.flick_speed_dps)
    triggered = (pitch_dps > 0.0) ? CB_INPUT_TILT_FORWARD : CB_INPUT_TILT_BACK;

  if (cb_input_id_is_tilt(triggered)) {
    next->active[triggered] = true;
    next->flick_active_dir = triggered;
    next->flick_pulse_until_us = raw->timestamp_us + CB_TILT_FLICK_PULSE_US;
    next->flick_cooldown_until_us = raw->timestamp_us + CB_TILT_FLICK_COOLDOWN_US;
  }
}

static void
process_touchpad(const CbMappingConfig *mapping,
                 const CbRawGamepadState *raw,
                 const CbProcessedInputState *prev,
                 CbProcessedInputState *next)
{
  CbTouchpadConfig cfg = mapping->touchpad;
  cb_touchpad_config_normalize(&cfg);

  next->touch_down = raw->touch_down;
  next->touch_x = raw->touch_down ? sanitize_unit(raw->touch_x, 0.0, 1.0) : 0.0;
  next->touch_y = raw->touch_down ? sanitize_unit(raw->touch_y, 0.0, 1.0) : 0.0;

  bool click_down = raw->buttons[CB_INPUT_TOUCHPAD];

  switch (cfg.mode) {
    case CB_TOUCHPAD_MODE_MOUSE:
      if (prev != NULL && prev->touch_down && next->touch_down) {
        double dx = (next->touch_x - prev->touch_x) * cfg.sensitivity;
        double dy = (next->touch_y - prev->touch_y) * cfg.sensitivity;
        if (cfg.invert_x)
          dx = -dx;
        if (cfg.invert_y)
          dy = -dy;
        next->pointer_dx = CLAMP(dx, -CB_TOUCHPAD_MAX_DELTA_PX, CB_TOUCHPAD_MAX_DELTA_PX);
        next->pointer_dy = CLAMP(dy, -CB_TOUCHPAD_MAX_DELTA_PX, CB_TOUCHPAD_MAX_DELTA_PX);
      }
      next->active[CB_INPUT_TOUCHPAD] = click_down;
      break;

    case CB_TOUCHPAD_MODE_SPLIT_CLICK:
      next->active[CB_INPUT_TOUCHPAD] = false;
      if (click_down) {
        /* Lock chosen side while the touchpad click remains held */
        if (prev != NULL && prev->active[CB_INPUT_TOUCHPAD_LEFT]) {
          next->active[CB_INPUT_TOUCHPAD_LEFT] = true;
        } else if (prev != NULL && prev->active[CB_INPUT_TOUCHPAD_RIGHT]) {
          next->active[CB_INPUT_TOUCHPAD_RIGHT] = true;
        } else if (next->touch_down && next->touch_x >= 0.5) {
          next->active[CB_INPUT_TOUCHPAD_RIGHT] = true;
        } else {
          next->active[CB_INPUT_TOUCHPAD_LEFT] = true;
        }
      }
      break;

    case CB_TOUCHPAD_MODE_OFF:
    default:
      next->active[CB_INPUT_TOUCHPAD] = click_down;
      break;
  }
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
    next.flick_active_dir = CB_INPUT_COUNT;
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

  /* Motion sensors & touchpad */
  process_gravity(raw, prev, &next);
  process_gyro(mapping, raw, prev, &next);
  process_tilt(mapping, raw, prev, &next);
  process_touchpad(mapping, raw, prev, &next);

  *out = next;
}

bool
cb_input_processor_has_active_pulses(const CbProcessedInputState *state)
{
  return state != NULL &&
         cb_input_id_is_tilt(state->flick_active_dir) &&
         state->flick_pulse_until_us > 0;
}

bool
cb_input_processor_expire_pulses(CbProcessedInputState *state, int64_t now_us)
{
  if (state == NULL || !cb_input_id_is_tilt(state->flick_active_dir))
    return false;

  if (now_us < state->flick_pulse_until_us)
    return false;

  bool changed = state->active[state->flick_active_dir];
  state->active[state->flick_active_dir] = false;
  state->flick_active_dir = CB_INPUT_COUNT;
  return changed;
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
