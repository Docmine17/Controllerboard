#include "cb-mapping.h"
#include "cb-keycodes.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

static const char *const INPUT_NAMES[CB_INPUT_COUNT] = {
  [CB_INPUT_SOUTH]        = "south",
  [CB_INPUT_EAST]         = "east",
  [CB_INPUT_WEST]         = "west",
  [CB_INPUT_NORTH]        = "north",
  [CB_INPUT_BACK]         = "back",
  [CB_INPUT_GUIDE]        = "guide",
  [CB_INPUT_START]        = "start",
  [CB_INPUT_L1]           = "l1",
  [CB_INPUT_R1]           = "r1",
  [CB_INPUT_L2]           = "l2",
  [CB_INPUT_R2]           = "r2",
  [CB_INPUT_L3]           = "l3",
  [CB_INPUT_R3]           = "r3",
  [CB_INPUT_DPAD_UP]      = "dpad_up",
  [CB_INPUT_DPAD_DOWN]    = "dpad_down",
  [CB_INPUT_DPAD_LEFT]    = "dpad_left",
  [CB_INPUT_DPAD_RIGHT]   = "dpad_right",
  [CB_INPUT_LSTICK_UP]    = "lstick_up",
  [CB_INPUT_LSTICK_DOWN]  = "lstick_down",
  [CB_INPUT_LSTICK_LEFT]  = "lstick_left",
  [CB_INPUT_LSTICK_RIGHT] = "lstick_right",
  [CB_INPUT_RSTICK_UP]    = "rstick_up",
  [CB_INPUT_RSTICK_DOWN]  = "rstick_down",
  [CB_INPUT_RSTICK_LEFT]    = "rstick_left",
  [CB_INPUT_RSTICK_RIGHT]   = "rstick_right",
  [CB_INPUT_TOUCHPAD]       = "touchpad",
  [CB_INPUT_MISC1]          = "misc1",
  [CB_INPUT_L_PADDLE1]      = "l_paddle1",
  [CB_INPUT_R_PADDLE1]      = "r_paddle1",
  [CB_INPUT_L_PADDLE2]      = "l_paddle2",
  [CB_INPUT_R_PADDLE2]      = "r_paddle2",
  [CB_INPUT_MISC2]          = "misc2",
  [CB_INPUT_MISC3]          = "misc3",
  [CB_INPUT_MISC4]          = "misc4",
  [CB_INPUT_MISC5]          = "misc5",
  [CB_INPUT_MISC6]          = "misc6",
  [CB_INPUT_TOUCHPAD_LEFT]  = "touchpad_left",
  [CB_INPUT_TOUCHPAD_RIGHT] = "touchpad_right",
  [CB_INPUT_TILT_LEFT]      = "tilt_left",
  [CB_INPUT_TILT_RIGHT]     = "tilt_right",
  [CB_INPUT_TILT_FORWARD]   = "tilt_forward",
  [CB_INPUT_TILT_BACK]      = "tilt_back",
};

static double
sanitize_double(double value, double fallback, double min_val, double max_val)
{
  if (!isfinite(value))
    return fallback;

  return CLAMP(value, min_val, max_val);
}

static bool
is_valid_scroll_dir(CbScrollDir dir)
{
  switch (dir) {
    case CB_SCROLL_UP:
    case CB_SCROLL_DOWN:
    case CB_SCROLL_LEFT:
    case CB_SCROLL_RIGHT:
      return true;
    default:
      return false;
  }
}

static const char *
scroll_dir_to_string(CbScrollDir dir)
{
  switch (dir) {
    case CB_SCROLL_UP:    return "up";
    case CB_SCROLL_DOWN:  return "down";
    case CB_SCROLL_LEFT:  return "left";
    case CB_SCROLL_RIGHT: return "right";
    default:              return NULL;
  }
}

static bool
scroll_dir_from_string(const char *str, CbScrollDir *out_dir)
{
  if (str == NULL)
    return false;

  if (g_strcmp0(str, "up") == 0) {
    *out_dir = CB_SCROLL_UP;
    return true;
  }
  if (g_strcmp0(str, "down") == 0) {
    *out_dir = CB_SCROLL_DOWN;
    return true;
  }
  if (g_strcmp0(str, "left") == 0) {
    *out_dir = CB_SCROLL_LEFT;
    return true;
  }
  if (g_strcmp0(str, "right") == 0) {
    *out_dir = CB_SCROLL_RIGHT;
    return true;
  }
  return false;
}

static const char *
stick_mode_to_string(CbStickMode mode)
{
  switch (mode) {
    case CB_STICK_MODE_MOUSE:  return "mouse";
    case CB_STICK_MODE_SCROLL: return "scroll";
    case CB_STICK_MODE_DIRECTIONAL:
    default:                   return "directional";
  }
}

static bool
stick_mode_from_string(const char *str, CbStickMode *out_mode)
{
  if (g_strcmp0(str, "directional") == 0) {
    *out_mode = CB_STICK_MODE_DIRECTIONAL;
    return true;
  }
  if (g_strcmp0(str, "mouse") == 0) {
    *out_mode = CB_STICK_MODE_MOUSE;
    return true;
  }
  if (g_strcmp0(str, "scroll") == 0) {
    *out_mode = CB_STICK_MODE_SCROLL;
    return true;
  }
  return false;
}

CbAction
cb_action_none(void)
{
  CbAction action = {0};
  action.type = CB_ACTION_NONE;
  return action;
}

CbAction
cb_action_key(uint32_t evdev_keycode)
{
  CbAction action = {0};
  action.type = CB_ACTION_KEY;
  action.data.keycode = evdev_keycode;
  return action;
}

CbAction
cb_action_mouse_button(uint32_t evdev_button)
{
  CbAction action = {0};
  action.type = CB_ACTION_MOUSE_BUTTON;
  action.data.mouse_button = evdev_button;
  return action;
}

CbAction
cb_action_scroll(CbScrollDir dir)
{
  CbAction action = {0};
  action.type = CB_ACTION_SCROLL;
  action.data.scroll_dir = dir;
  return action;
}

CbAction
cb_action_combo(const CbComboItem *items, size_t count)
{
  CbAction action = {0};
  action.type = CB_ACTION_COMBO;
  if (items == NULL || count == 0) {
    action.data.combo.count = 0;
    return action;
  }

  action.data.combo.count = (count > UINT8_MAX) ? UINT8_MAX : (uint8_t)count;
  size_t copy_n = MIN(count, (size_t)CB_COMBO_MAX_ITEMS);
  for (size_t i = 0; i < copy_n; i++)
    action.data.combo.items[i] = items[i];
  return action;
}

CbAction
cb_action_macro(const CbMacroStep *steps, size_t count)
{
  CbAction action = {0};
  action.type = CB_ACTION_MACRO;
  if (steps == NULL || count == 0) {
    action.data.macro.count = 0;
    return action;
  }

  action.data.macro.count = (count > UINT8_MAX) ? UINT8_MAX : (uint8_t)count;
  size_t copy_n = MIN(count, (size_t)CB_MACRO_MAX_STEPS);
  for (size_t i = 0; i < copy_n; i++)
    action.data.macro.steps[i] = steps[i];
  return action;
}

CbMacroStep
cb_macro_step_key(CbMacroStepType type, uint32_t evdev_keycode)
{
  CbMacroStep step = {0};
  step.type = (uint8_t)type;
  step.code = evdev_keycode;
  return step;
}

CbMacroStep
cb_macro_step_mouse(CbMacroStepType type, uint32_t evdev_button)
{
  CbMacroStep step = {0};
  step.type = (uint8_t)type;
  step.code = evdev_button;
  return step;
}

CbMacroStep
cb_macro_step_scroll(CbScrollDir dir)
{
  CbMacroStep step = {0};
  step.type = (uint8_t)CB_MACRO_STEP_SCROLL;
  step.scroll_dir = (uint8_t)dir;
  return step;
}

CbMacroStep
cb_macro_step_delay(uint16_t delay_ms)
{
  CbMacroStep step = {0};
  step.type = (uint8_t)CB_MACRO_STEP_DELAY;
  step.delay_ms = delay_ms;
  return step;
}

static bool
is_valid_action_mode(CbActionMode mode)
{
  switch (mode) {
    case CB_ACTION_MODE_DEFAULT:
    case CB_ACTION_MODE_SINGLE_TAP:
    case CB_ACTION_MODE_TOGGLE:
      return true;
    default:
      return false;
  }
}

static const char *
action_mode_to_string(CbActionMode mode)
{
  switch (mode) {
    case CB_ACTION_MODE_SINGLE_TAP: return "single_tap";
    case CB_ACTION_MODE_TOGGLE:     return "toggle";
    case CB_ACTION_MODE_DEFAULT:
    default:                        return "default";
  }
}

static bool
action_mode_from_string(const char *str, CbActionMode *out_mode)
{
  if (str == NULL)
    return false;
  if (g_strcmp0(str, "default") == 0) {
    *out_mode = CB_ACTION_MODE_DEFAULT;
    return true;
  }
  if (g_strcmp0(str, "single_tap") == 0) {
    *out_mode = CB_ACTION_MODE_SINGLE_TAP;
    return true;
  }
  if (g_strcmp0(str, "toggle") == 0) {
    *out_mode = CB_ACTION_MODE_TOGGLE;
    return true;
  }
  return false;
}

const char *
cb_action_mode_to_display_name(CbActionMode mode)
{
  switch (mode) {
    case CB_ACTION_MODE_SINGLE_TAP: return "Single Tap";
    case CB_ACTION_MODE_TOGGLE:     return "Toggle";
    case CB_ACTION_MODE_DEFAULT:
    default:                        return "Default";
  }
}

bool
cb_haptic_strength_is_valid(CbHapticStrength strength)
{
  switch (strength) {
    case CB_HAPTIC_OFF:
    case CB_HAPTIC_SUBTLE:
    case CB_HAPTIC_MEDIUM:
    case CB_HAPTIC_STRONG:
      return true;
    default:
      return false;
  }
}

static const char *
haptic_strength_to_string(CbHapticStrength strength)
{
  switch (strength) {
    case CB_HAPTIC_SUBTLE: return "subtle";
    case CB_HAPTIC_MEDIUM: return "medium";
    case CB_HAPTIC_STRONG: return "strong";
    case CB_HAPTIC_OFF:
    default:               return "off";
  }
}

static bool
haptic_strength_from_string(const char *str, CbHapticStrength *out_strength)
{
  if (str == NULL)
    return false;
  if (g_strcmp0(str, "off") == 0) {
    *out_strength = CB_HAPTIC_OFF;
    return true;
  }
  if (g_strcmp0(str, "subtle") == 0) {
    *out_strength = CB_HAPTIC_SUBTLE;
    return true;
  }
  if (g_strcmp0(str, "medium") == 0) {
    *out_strength = CB_HAPTIC_MEDIUM;
    return true;
  }
  if (g_strcmp0(str, "strong") == 0) {
    *out_strength = CB_HAPTIC_STRONG;
    return true;
  }
  return false;
}

const char *
cb_haptic_strength_to_display_name(CbHapticStrength strength)
{
  switch (strength) {
    case CB_HAPTIC_SUBTLE: return "Subtle";
    case CB_HAPTIC_MEDIUM: return "Medium";
    case CB_HAPTIC_STRONG: return "Strong";
    case CB_HAPTIC_OFF:
    default:               return "Off";
  }
}

bool
cb_compute_rumble_params(CbHapticStrength strength,
                         CbHapticPattern pattern,
                         int global_intensity_pct,
                         uint16_t *out_low,
                         uint16_t *out_high,
                         uint32_t *out_duration_ms)
{
  /* Scale amplitude, heavy-motor weight, AND duration geometrically across
   * strength levels so Subtle / Medium / Strong are unmistakably distinct. */
  double low_scale = 0.0;
  double high_scale = 0.0;
  double dur_scale = 0.0;
  double min_low_w = 0.0;
  double min_high_w = 0.0;

  switch (strength) {
    case CB_HAPTIC_SUBTLE:
      low_scale = 0.12;
      high_scale = 0.36;
      dur_scale = 0.65;
      break;
    case CB_HAPTIC_MEDIUM:
      low_scale = 0.55;
      high_scale = 0.72;
      dur_scale = 1.50;
      break;
    case CB_HAPTIC_STRONG:
      low_scale = 1.00;
      high_scale = 1.00;
      dur_scale = 3.00;
      min_low_w = 1.00;
      min_high_w = 0.90;
      break;
    case CB_HAPTIC_OFF:
    default:
      return false;
  }

  double low_w = 0.0;
  double high_w = 0.0;
  double base_dur_ms = 0.0;

  switch (pattern) {
    case CB_HAPTIC_PATTERN_PRESS:
      low_w = 0.35; high_w = 1.00; base_dur_ms = 70.0;
      break;
    case CB_HAPTIC_PATTERN_LONG_PRESS:
      low_w = 0.85; high_w = 0.75; base_dur_ms = 95.0;
      break;
    case CB_HAPTIC_PATTERN_TOGGLE_ON:
      low_w = 0.50; high_w = 1.00; base_dur_ms = 80.0;
      break;
    case CB_HAPTIC_PATTERN_TOGGLE_OFF:
      low_w = 0.60; high_w = 0.35; base_dur_ms = 55.0;
      break;
    case CB_HAPTIC_PATTERN_GYRO_ON:
      low_w = 0.45; high_w = 0.95; base_dur_ms = 75.0;
      break;
    case CB_HAPTIC_PATTERN_GYRO_OFF:
      low_w = 0.55; high_w = 0.30; base_dur_ms = 55.0;
      break;
    case CB_HAPTIC_PATTERN_PORTAL_ACTIVE:
      low_w = 0.70; high_w = 0.85; base_dur_ms = 105.0;
      break;
    case CB_HAPTIC_PATTERN_PROFILE_SWITCH:
      low_w = 0.45; high_w = 0.90; base_dur_ms = 75.0;
      break;
    case CB_HAPTIC_PATTERN_TEST:
      low_w = 0.65; high_w = 0.90; base_dur_ms = 100.0;
      break;
    default:
      return false;
  }

  if (low_w < min_low_w)
    low_w = min_low_w;
  if (high_w < min_high_w)
    high_w = min_high_w;

  double global_scale =
    (double)CLAMP(global_intensity_pct, CB_VIBRATION_INTENSITY_MIN, CB_VIBRATION_INTENSITY_MAX) / 100.0;

  double low_f = round(low_w * low_scale * global_scale * 65535.0);
  double high_f = round(high_w * high_scale * global_scale * 65535.0);
  uint32_t dur_ms = (uint32_t)CLAMP(round(base_dur_ms * dur_scale), 30.0, 400.0);

  if (out_low != NULL)
    *out_low = (uint16_t)CLAMP(low_f, 0.0, 65535.0);
  if (out_high != NULL)
    *out_high = (uint16_t)CLAMP(high_f, 0.0, 65535.0);
  if (out_duration_ms != NULL)
    *out_duration_ms = dur_ms;
  return true;
}

static bool
is_valid_combo(const CbComboData *combo)
{
  if (combo->count == 0 || combo->count > CB_COMBO_MAX_ITEMS)
    return false;

  for (uint8_t i = 0; i < combo->count; i++) {
    const CbComboItem *it = &combo->items[i];
    if (it->kind == CB_COMBO_ITEM_KEY) {
      if (!cb_keycode_is_valid_key(it->code))
        return false;
    } else if (it->kind == CB_COMBO_ITEM_MOUSE_BUTTON) {
      if (!cb_keycode_is_valid_mouse_button(it->code))
        return false;
    } else {
      return false;
    }

    for (uint8_t j = 0; j < i; j++) {
      if (combo->items[j].kind == it->kind && combo->items[j].code == it->code)
        return false;
    }
  }
  return true;
}

static bool
is_valid_macro_step(const CbMacroStep *step)
{
  switch ((CbMacroStepType)step->type) {
    case CB_MACRO_STEP_KEY_TAP:
    case CB_MACRO_STEP_KEY_DOWN:
    case CB_MACRO_STEP_KEY_UP:
      return cb_keycode_is_valid_key(step->code);

    case CB_MACRO_STEP_MOUSE_TAP:
    case CB_MACRO_STEP_MOUSE_DOWN:
    case CB_MACRO_STEP_MOUSE_UP:
      return cb_keycode_is_valid_mouse_button(step->code);

    case CB_MACRO_STEP_SCROLL:
      return is_valid_scroll_dir((CbScrollDir)step->scroll_dir);

    case CB_MACRO_STEP_DELAY:
      return step->delay_ms >= 1 && step->delay_ms <= CB_MACRO_STEP_DELAY_MAX_MS;

    default:
      return false;
  }
}

static bool
is_valid_macro(const CbMacroData *macro)
{
  if (macro->count == 0 || macro->count > CB_MACRO_MAX_STEPS)
    return false;

  for (uint8_t i = 0; i < macro->count; i++) {
    if (!is_valid_macro_step(&macro->steps[i]))
      return false;
  }
  return true;
}

bool
cb_action_is_valid(const CbAction *action)
{
  if (action == NULL)
    return false;

  if (!is_valid_action_mode(action->mode))
    return false;

  if (!cb_haptic_strength_is_valid(action->haptic))
    return false;

  switch (action->type) {
    case CB_ACTION_NONE:
      return true;
    case CB_ACTION_KEY:
      return cb_keycode_is_valid_key(action->data.keycode);
    case CB_ACTION_MOUSE_BUTTON:
      return cb_keycode_is_valid_mouse_button(action->data.mouse_button);
    case CB_ACTION_SCROLL:
      return is_valid_scroll_dir(action->data.scroll_dir);
    case CB_ACTION_COMBO:
      return is_valid_combo(&action->data.combo);
    case CB_ACTION_MACRO:
      return is_valid_macro(&action->data.macro);
    default:
      return false;
  }
}

char *
cb_action_format_label(const CbAction *action)
{
  if (action == NULL)
    return NULL;

  switch (action->type) {
    case CB_ACTION_NONE:
      return NULL;
    case CB_ACTION_KEY:
      return cb_keycode_format_short(action->data.keycode);
    case CB_ACTION_MOUSE_BUTTON:
      return cb_keycode_format_short(action->data.mouse_button);
    case CB_ACTION_SCROLL:
      switch (action->data.scroll_dir) {
        case CB_SCROLL_UP:    return g_strdup("Scr ↑");
        case CB_SCROLL_DOWN:  return g_strdup("Scr ↓");
        case CB_SCROLL_LEFT:  return g_strdup("Scr ←");
        case CB_SCROLL_RIGHT: return g_strdup("Scr →");
        default:              return NULL;
      }
    case CB_ACTION_COMBO: {
      if (!is_valid_combo(&action->data.combo))
        return NULL;

      GString *str = g_string_new(NULL);
      for (uint8_t i = 0; i < action->data.combo.count; i++) {
        g_autofree char *part = cb_keycode_format_short(action->data.combo.items[i].code);
        if (i > 0)
          g_string_append_c(str, '+');
        g_string_append(str, part != NULL ? part : "?");
      }
      return g_string_free(str, FALSE);
    }
    case CB_ACTION_MACRO:
      if (!is_valid_macro(&action->data.macro))
        return NULL;
      return g_strdup_printf("Macro (%u)", (unsigned)action->data.macro.count);
    default:
      return NULL;
  }
}

const char *
cb_input_id_to_string(CbInputId input)
{
  if (input < 0 || input >= CB_INPUT_COUNT)
    return NULL;

  return INPUT_NAMES[input];
}

bool
cb_input_id_from_string(const char *str, CbInputId *out_input)
{
  if (str == NULL)
    return false;

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (g_strcmp0(INPUT_NAMES[i], str) == 0) {
      if (out_input != NULL)
        *out_input = (CbInputId)i;
      return true;
    }
  }

  return false;
}

const char *
cb_input_id_get_display_name(CbControllerLayout layout, CbInputId input)
{
  switch (input) {
    case CB_INPUT_SOUTH:
      if (layout == CB_LAYOUT_XBOX)        return "A";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Cross";
      if (layout == CB_LAYOUT_NINTENDO)    return "B";
      return "South";
    case CB_INPUT_EAST:
      if (layout == CB_LAYOUT_XBOX)        return "B";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Circle";
      if (layout == CB_LAYOUT_NINTENDO)    return "A";
      return "East";
    case CB_INPUT_WEST:
      if (layout == CB_LAYOUT_XBOX)        return "X";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Square";
      if (layout == CB_LAYOUT_NINTENDO)    return "Y";
      return "West";
    case CB_INPUT_NORTH:
      if (layout == CB_LAYOUT_XBOX)        return "Y";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Triangle";
      if (layout == CB_LAYOUT_NINTENDO)    return "X";
      return "North";
    case CB_INPUT_BACK:
      if (layout == CB_LAYOUT_XBOX)        return "View";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Create";
      if (layout == CB_LAYOUT_NINTENDO)    return "Minus";
      return "Back";
    case CB_INPUT_GUIDE:
      if (layout == CB_LAYOUT_PLAYSTATION) return "PS";
      if (layout == CB_LAYOUT_NINTENDO)    return "Home";
      return "Guide";
    case CB_INPUT_START:
      if (layout == CB_LAYOUT_XBOX)        return "Menu";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Options";
      if (layout == CB_LAYOUT_NINTENDO)    return "Plus";
      return "Start";
    case CB_INPUT_L1:
      if (layout == CB_LAYOUT_XBOX)        return "LB";
      if (layout == CB_LAYOUT_NINTENDO)    return "L";
      return "L1";
    case CB_INPUT_R1:
      if (layout == CB_LAYOUT_XBOX)        return "RB";
      if (layout == CB_LAYOUT_NINTENDO)    return "R";
      return "R1";
    case CB_INPUT_L2:
      if (layout == CB_LAYOUT_XBOX)        return "LT";
      if (layout == CB_LAYOUT_NINTENDO)    return "ZL";
      return "L2";
    case CB_INPUT_R2:
      if (layout == CB_LAYOUT_XBOX)        return "RT";
      if (layout == CB_LAYOUT_NINTENDO)    return "ZR";
      return "R2";
    case CB_INPUT_L3:           return "Left Stick Click (L3)";
    case CB_INPUT_R3:           return "Right Stick Click (R3)";
    case CB_INPUT_DPAD_UP:      return "D-Pad Up";
    case CB_INPUT_DPAD_DOWN:    return "D-Pad Down";
    case CB_INPUT_DPAD_LEFT:    return "D-Pad Left";
    case CB_INPUT_DPAD_RIGHT:   return "D-Pad Right";
    case CB_INPUT_LSTICK_UP:    return "Left Stick Up";
    case CB_INPUT_LSTICK_DOWN:  return "Left Stick Down";
    case CB_INPUT_LSTICK_LEFT:  return "Left Stick Left";
    case CB_INPUT_LSTICK_RIGHT: return "Left Stick Right";
    case CB_INPUT_RSTICK_UP:    return "Right Stick Up";
    case CB_INPUT_RSTICK_DOWN:  return "Right Stick Down";
    case CB_INPUT_RSTICK_LEFT:    return "Right Stick Left";
    case CB_INPUT_RSTICK_RIGHT:   return "Right Stick Right";
    case CB_INPUT_TOUCHPAD:       return "Touchpad Click";
    case CB_INPUT_MISC1:
      if (layout == CB_LAYOUT_XBOX)        return "Share";
      if (layout == CB_LAYOUT_PLAYSTATION) return "Mute";
      if (layout == CB_LAYOUT_NINTENDO)    return "Capture";
      return "Misc 1";
    case CB_INPUT_L_PADDLE1:      return "Left Paddle 1";
    case CB_INPUT_R_PADDLE1:      return "Right Paddle 1";
    case CB_INPUT_L_PADDLE2:      return "Left Paddle 2";
    case CB_INPUT_R_PADDLE2:      return "Right Paddle 2";
    case CB_INPUT_MISC2:          return "Misc 2";
    case CB_INPUT_MISC3:          return "Misc 3";
    case CB_INPUT_MISC4:          return "Misc 4";
    case CB_INPUT_MISC5:          return "Misc 5";
    case CB_INPUT_MISC6:          return "Misc 6";
    case CB_INPUT_TOUCHPAD_LEFT:  return "Touchpad Left Click";
    case CB_INPUT_TOUCHPAD_RIGHT: return "Touchpad Right Click";
    case CB_INPUT_TILT_LEFT:      return "Tilt Left";
    case CB_INPUT_TILT_RIGHT:     return "Tilt Right";
    case CB_INPUT_TILT_FORWARD:   return "Tilt Forward";
    case CB_INPUT_TILT_BACK:      return "Tilt Back";
    default:                      return "Input";
  }
}

bool
cb_input_id_is_extra_button(CbInputId input)
{
  return input >= CB_INPUT_EXTRA_FIRST && input <= CB_INPUT_EXTRA_LAST;
}

bool
cb_input_id_is_tilt(CbInputId input)
{
  return input == CB_INPUT_TILT_LEFT ||
         input == CB_INPUT_TILT_RIGHT ||
         input == CB_INPUT_TILT_FORWARD ||
         input == CB_INPUT_TILT_BACK;
}

bool
cb_input_id_is_valid_gyro_activation(CbInputId input)
{
  if (input >= CB_INPUT_SOUTH && input <= CB_INPUT_DPAD_RIGHT)
    return true;
  return cb_input_id_is_extra_button(input);
}

const char *
cb_controller_layout_to_string(CbControllerLayout layout)
{
  switch (layout) {
    case CB_LAYOUT_XBOX:        return "Xbox";
    case CB_LAYOUT_PLAYSTATION: return "PlayStation";
    case CB_LAYOUT_NINTENDO:    return "Nintendo";
    case CB_LAYOUT_UNKNOWN:
    default:                    return "Generic";
  }
}

void
cb_stick_config_set_defaults(CbStickConfig *stick)
{
  g_return_if_fail(stick != NULL);

  stick->mode = CB_STICK_MODE_DIRECTIONAL;
  stick->deadzone = CB_DEADZONE_DEFAULT;
  stick->digital_threshold = CB_DIGITAL_THRESHOLD_DEFAULT;
  stick->mouse_speed = CB_MOUSE_SPEED_DEFAULT;
  stick->mouse_curve = CB_MOUSE_CURVE_DEFAULT;
  stick->scroll_speed = CB_STICK_SCROLL_SPEED_DEFAULT;
  stick->scroll_curve = CB_STICK_SCROLL_CURVE_DEFAULT;
  stick->scroll_invert_x = false;
  stick->scroll_invert_y = false;
}

void
cb_stick_config_normalize(CbStickConfig *stick)
{
  g_return_if_fail(stick != NULL);

  if (stick->mode != CB_STICK_MODE_DIRECTIONAL &&
      stick->mode != CB_STICK_MODE_MOUSE &&
      stick->mode != CB_STICK_MODE_SCROLL)
    stick->mode = CB_STICK_MODE_DIRECTIONAL;

  stick->deadzone = sanitize_double(stick->deadzone,
                                    CB_DEADZONE_DEFAULT,
                                    CB_DEADZONE_MIN,
                                    CB_DEADZONE_MAX);
  stick->digital_threshold = sanitize_double(stick->digital_threshold,
                                             CB_DIGITAL_THRESHOLD_DEFAULT,
                                             CB_DIGITAL_THRESHOLD_MIN,
                                             CB_DIGITAL_THRESHOLD_MAX);
  if (stick->digital_threshold < stick->deadzone)
    stick->digital_threshold = stick->deadzone;

  stick->mouse_speed = sanitize_double(stick->mouse_speed,
                                       CB_MOUSE_SPEED_DEFAULT,
                                       CB_MOUSE_SPEED_MIN,
                                       CB_MOUSE_SPEED_MAX);
  stick->mouse_curve = sanitize_double(stick->mouse_curve,
                                       CB_MOUSE_CURVE_DEFAULT,
                                       CB_MOUSE_CURVE_MIN,
                                       CB_MOUSE_CURVE_MAX);
  stick->scroll_speed = sanitize_double(stick->scroll_speed,
                                        CB_STICK_SCROLL_SPEED_DEFAULT,
                                        CB_STICK_SCROLL_SPEED_MIN,
                                        CB_STICK_SCROLL_SPEED_MAX);
  stick->scroll_curve = sanitize_double(stick->scroll_curve,
                                        CB_STICK_SCROLL_CURVE_DEFAULT,
                                        CB_STICK_SCROLL_CURVE_MIN,
                                        CB_STICK_SCROLL_CURVE_MAX);
}

void
cb_gyro_config_set_defaults(CbGyroConfig *gyro)
{
  g_return_if_fail(gyro != NULL);

  gyro->mode = CB_GYRO_MODE_OFF;
  gyro->activation_input = CB_INPUT_L2;
  gyro->hold_delay_override_ms = 0.0;
  gyro->h_axis = CB_GYRO_AXIS_COMBINED;
  gyro->sensitivity = CB_GYRO_SENSITIVITY_DEFAULT;
  gyro->deadzone_dps = CB_GYRO_DEADZONE_DEFAULT;
  gyro->invert_x = false;
  gyro->invert_y = false;
  gyro->haptic = CB_HAPTIC_OFF;
}

void
cb_gyro_config_normalize(CbGyroConfig *gyro)
{
  g_return_if_fail(gyro != NULL);

  if (gyro->mode != CB_GYRO_MODE_OFF &&
      gyro->mode != CB_GYRO_MODE_ALWAYS &&
      gyro->mode != CB_GYRO_MODE_HOLD &&
      gyro->mode != CB_GYRO_MODE_LONG_PRESS &&
      gyro->mode != CB_GYRO_MODE_TOGGLE) {
    gyro->mode = CB_GYRO_MODE_OFF;
  }

  if (!cb_input_id_is_valid_gyro_activation(gyro->activation_input))
    gyro->activation_input = CB_INPUT_L2;

  if (!isfinite(gyro->hold_delay_override_ms) || gyro->hold_delay_override_ms <= 0.0) {
    gyro->hold_delay_override_ms = 0.0;
  } else {
    gyro->hold_delay_override_ms = CLAMP(gyro->hold_delay_override_ms,
                                         CB_HOLD_DELAY_MIN,
                                         CB_HOLD_DELAY_MAX);
  }

  if (gyro->h_axis != CB_GYRO_AXIS_COMBINED &&
      gyro->h_axis != CB_GYRO_AXIS_YAW &&
      gyro->h_axis != CB_GYRO_AXIS_ROLL) {
    gyro->h_axis = CB_GYRO_AXIS_COMBINED;
  }

  gyro->sensitivity = sanitize_double(gyro->sensitivity,
                                      CB_GYRO_SENSITIVITY_DEFAULT,
                                      CB_GYRO_SENSITIVITY_MIN,
                                      CB_GYRO_SENSITIVITY_MAX);
  gyro->deadzone_dps = sanitize_double(gyro->deadzone_dps,
                                       CB_GYRO_DEADZONE_DEFAULT,
                                       CB_GYRO_DEADZONE_MIN,
                                       CB_GYRO_DEADZONE_MAX);
  if (!cb_haptic_strength_is_valid(gyro->haptic))
    gyro->haptic = CB_HAPTIC_OFF;
}

double
cb_mapping_config_get_effective_gyro_hold_delay_ms(const CbMappingConfig *mapping)
{
  if (mapping == NULL)
    return CB_HOLD_DELAY_DEFAULT;

  double ov = mapping->gyro.hold_delay_override_ms;
  if (isfinite(ov) && ov > 0.0)
    return CLAMP(ov, CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX);

  return sanitize_double(mapping->hold_delay_ms,
                         CB_HOLD_DELAY_DEFAULT,
                         CB_HOLD_DELAY_MIN,
                         CB_HOLD_DELAY_MAX);
}

void
cb_tilt_config_set_defaults(CbTiltConfig *tilt)
{
  g_return_if_fail(tilt != NULL);

  tilt->activation = CB_TILT_ACTIVATION_OFF;
  tilt->activation_input = CB_INPUT_L1;
  tilt->hold_delay_override_ms = 0.0;
  tilt->style = CB_TILT_STYLE_CONTINUOUS;
  tilt->threshold_deg = CB_TILT_THRESHOLD_DEFAULT;
  tilt->flick_speed_dps = CB_TILT_FLICK_SPEED_DEFAULT;
  tilt->neutral[0] = 0.0;
  tilt->neutral[1] = 1.0;
  tilt->neutral[2] = 0.0;
}

void
cb_tilt_config_normalize(CbTiltConfig *tilt)
{
  g_return_if_fail(tilt != NULL);

  if (tilt->activation != CB_TILT_ACTIVATION_OFF &&
      tilt->activation != CB_TILT_ACTIVATION_ALWAYS &&
      tilt->activation != CB_TILT_ACTIVATION_HOLD &&
      tilt->activation != CB_TILT_ACTIVATION_LONG_PRESS &&
      tilt->activation != CB_TILT_ACTIVATION_TOGGLE) {
    tilt->activation = CB_TILT_ACTIVATION_OFF;
  }

  if (!cb_input_id_is_valid_gyro_activation(tilt->activation_input))
    tilt->activation_input = CB_INPUT_L1;

  if (!isfinite(tilt->hold_delay_override_ms) || tilt->hold_delay_override_ms <= 0.0) {
    tilt->hold_delay_override_ms = 0.0;
  } else {
    tilt->hold_delay_override_ms = CLAMP(tilt->hold_delay_override_ms,
                                         CB_HOLD_DELAY_MIN,
                                         CB_HOLD_DELAY_MAX);
  }

  if (tilt->style != CB_TILT_STYLE_CONTINUOUS &&
      tilt->style != CB_TILT_STYLE_FLICK) {
    tilt->style = CB_TILT_STYLE_CONTINUOUS;
  }

  tilt->threshold_deg = sanitize_double(tilt->threshold_deg,
                                        CB_TILT_THRESHOLD_DEFAULT,
                                        CB_TILT_THRESHOLD_MIN,
                                        CB_TILT_THRESHOLD_MAX);
  tilt->flick_speed_dps = sanitize_double(tilt->flick_speed_dps,
                                          CB_TILT_FLICK_SPEED_DEFAULT,
                                          CB_TILT_FLICK_SPEED_MIN,
                                          CB_TILT_FLICK_SPEED_MAX);

  bool finite = isfinite(tilt->neutral[0]) &&
                isfinite(tilt->neutral[1]) &&
                isfinite(tilt->neutral[2]);
  double norm = finite ? sqrt(tilt->neutral[0] * tilt->neutral[0] +
                              tilt->neutral[1] * tilt->neutral[1] +
                              tilt->neutral[2] * tilt->neutral[2])
                       : 0.0;
  if (!finite || norm < 0.1) {
    tilt->neutral[0] = 0.0;
    tilt->neutral[1] = 1.0;
    tilt->neutral[2] = 0.0;
  } else {
    tilt->neutral[0] /= norm;
    tilt->neutral[1] /= norm;
    tilt->neutral[2] /= norm;
  }
}

void
cb_tilt_config_set_neutral(CbTiltConfig *tilt, const double vec[3])
{
  g_return_if_fail(tilt != NULL);
  if (vec == NULL) {
    tilt->neutral[0] = 0.0;
    tilt->neutral[1] = 1.0;
    tilt->neutral[2] = 0.0;
    return;
  }

  tilt->neutral[0] = vec[0];
  tilt->neutral[1] = vec[1];
  tilt->neutral[2] = vec[2];
  cb_tilt_config_normalize(tilt);
}

bool
cb_tilt_config_is_enabled(const CbTiltConfig *tilt)
{
  return tilt != NULL && tilt->activation != CB_TILT_ACTIVATION_OFF;
}

double
cb_mapping_config_get_effective_tilt_hold_delay_ms(const CbMappingConfig *mapping)
{
  if (mapping == NULL)
    return CB_HOLD_DELAY_DEFAULT;

  double ov = mapping->tilt.hold_delay_override_ms;
  if (isfinite(ov) && ov > 0.0)
    return CLAMP(ov, CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX);

  return sanitize_double(mapping->hold_delay_ms,
                         CB_HOLD_DELAY_DEFAULT,
                         CB_HOLD_DELAY_MIN,
                         CB_HOLD_DELAY_MAX);
}

void
cb_touchpad_config_set_defaults(CbTouchpadConfig *touchpad)
{
  g_return_if_fail(touchpad != NULL);

  touchpad->mode = CB_TOUCHPAD_MODE_OFF;
  touchpad->sensitivity = CB_TOUCHPAD_SENSITIVITY_DEFAULT;
  touchpad->invert_x = false;
  touchpad->invert_y = false;
}

void
cb_touchpad_config_normalize(CbTouchpadConfig *touchpad)
{
  g_return_if_fail(touchpad != NULL);

  if (touchpad->mode != CB_TOUCHPAD_MODE_OFF &&
      touchpad->mode != CB_TOUCHPAD_MODE_MOUSE &&
      touchpad->mode != CB_TOUCHPAD_MODE_SPLIT_CLICK) {
    touchpad->mode = CB_TOUCHPAD_MODE_OFF;
  }

  touchpad->sensitivity = sanitize_double(touchpad->sensitivity,
                                          CB_TOUCHPAD_SENSITIVITY_DEFAULT,
                                          CB_TOUCHPAD_SENSITIVITY_MIN,
                                          CB_TOUCHPAD_SENSITIVITY_MAX);
}

void
cb_mapping_config_reset(CbMappingConfig *mapping)
{
  g_return_if_fail(mapping != NULL);

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    mapping->bindings[i] = cb_action_none();
    mapping->hold_bindings[i] = cb_action_none();
    mapping->hold_delay_overrides_ms[i] = 0.0;
  }

  for (int s = 0; s < CB_STICK_COUNT; s++)
    cb_stick_config_set_defaults(&mapping->sticks[s]);

  cb_gyro_config_set_defaults(&mapping->gyro);
  cb_tilt_config_set_defaults(&mapping->tilt);
  cb_touchpad_config_set_defaults(&mapping->touchpad);

  mapping->trigger_threshold = CB_TRIGGER_THRESHOLD_DEFAULT;
  mapping->scroll_rate = CB_SCROLL_RATE_DEFAULT;
  mapping->scroll_repeat_delay_ms = CB_SCROLL_DELAY_DEFAULT;
  mapping->hold_delay_ms = CB_HOLD_DELAY_DEFAULT;
}

bool
cb_mapping_config_set_binding(CbMappingConfig *mapping,
                              CbInputId input,
                              CbAction action)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return false;

  if (!cb_action_is_valid(&action))
    return false;

  if (action.type == CB_ACTION_NONE) {
    action.mode = CB_ACTION_MODE_DEFAULT;
    action.haptic = CB_HAPTIC_OFF;
  }

  mapping->bindings[input] = action;
  return true;
}

void
cb_mapping_config_clear_binding(CbMappingConfig *mapping, CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return;

  mapping->bindings[input] = cb_action_none();
}

const CbAction *
cb_mapping_config_get_binding(const CbMappingConfig *mapping, CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return NULL;

  return &mapping->bindings[input];
}

bool
cb_mapping_config_set_hold_binding(CbMappingConfig *mapping,
                                   CbInputId input,
                                   CbAction action)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return false;

  if (!cb_action_is_valid(&action))
    return false;

  if (action.type == CB_ACTION_NONE) {
    action.mode = CB_ACTION_MODE_DEFAULT;
    action.haptic = CB_HAPTIC_OFF;
  }

  mapping->hold_bindings[input] = action;
  return true;
}

void
cb_mapping_config_clear_hold_binding(CbMappingConfig *mapping, CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return;

  mapping->hold_bindings[input] = cb_action_none();
}

const CbAction *
cb_mapping_config_get_hold_binding(const CbMappingConfig *mapping,
                                   CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return NULL;

  return &mapping->hold_bindings[input];
}

void
cb_mapping_config_set_global_hold_delay_ms(CbMappingConfig *mapping,
                                           double delay_ms)
{
  g_return_if_fail(mapping != NULL);

  mapping->hold_delay_ms = sanitize_double(delay_ms,
                                           CB_HOLD_DELAY_DEFAULT,
                                           CB_HOLD_DELAY_MIN,
                                           CB_HOLD_DELAY_MAX);
}

void
cb_mapping_config_set_hold_delay_override_ms(CbMappingConfig *mapping,
                                             CbInputId input,
                                             double delay_ms)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return;

  if (!isfinite(delay_ms) || delay_ms <= 0.0) {
    mapping->hold_delay_overrides_ms[input] = 0.0;
    return;
  }

  mapping->hold_delay_overrides_ms[input] = CLAMP(delay_ms,
                                                  CB_HOLD_DELAY_MIN,
                                                  CB_HOLD_DELAY_MAX);
}

void
cb_mapping_config_clear_hold_delay_override(CbMappingConfig *mapping,
                                            CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return;

  mapping->hold_delay_overrides_ms[input] = 0.0;
}

bool
cb_mapping_config_has_hold_delay_override(const CbMappingConfig *mapping,
                                          CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return false;

  double ov = mapping->hold_delay_overrides_ms[input];
  return isfinite(ov) && ov > 0.0;
}

double
cb_mapping_config_get_effective_hold_delay_ms(const CbMappingConfig *mapping,
                                              CbInputId input)
{
  if (mapping == NULL)
    return CB_HOLD_DELAY_DEFAULT;

  if (input >= 0 && input < CB_INPUT_COUNT) {
    double ov = mapping->hold_delay_overrides_ms[input];
    if (isfinite(ov) && ov > 0.0)
      return CLAMP(ov, CB_HOLD_DELAY_MIN, CB_HOLD_DELAY_MAX);
  }

  return sanitize_double(mapping->hold_delay_ms,
                         CB_HOLD_DELAY_DEFAULT,
                         CB_HOLD_DELAY_MIN,
                         CB_HOLD_DELAY_MAX);
}

char *
cb_mapping_config_format_input_label(const CbMappingConfig *mapping,
                                     CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return NULL;

  g_autofree char *press_lbl = cb_action_format_label(&mapping->bindings[input]);
  g_autofree char *hold_lbl = cb_action_format_label(&mapping->hold_bindings[input]);

  if (press_lbl != NULL && hold_lbl != NULL)
    return g_strdup_printf("%s · %s", press_lbl, hold_lbl);
  if (press_lbl != NULL)
    return g_steal_pointer(&press_lbl);
  if (hold_lbl != NULL)
    return g_strdup_printf("· %s", hold_lbl);

  return NULL;
}

bool
cb_mapping_config_set_stick_mode(CbMappingConfig *mapping,
                                 CbStickId stick,
                                 CbStickMode mode)
{
  if (mapping == NULL || (stick != CB_STICK_LEFT && stick != CB_STICK_RIGHT))
    return false;

  if (mode != CB_STICK_MODE_DIRECTIONAL &&
      mode != CB_STICK_MODE_MOUSE &&
      mode != CB_STICK_MODE_SCROLL)
    return false;

  mapping->sticks[stick].mode = mode;
  return true;
}

bool
cb_mapping_config_set_stick_params(CbMappingConfig *mapping,
                                   CbStickId stick,
                                   double deadzone,
                                   double digital_threshold,
                                   double mouse_speed,
                                   double mouse_curve)
{
  if (mapping == NULL || (stick != CB_STICK_LEFT && stick != CB_STICK_RIGHT))
    return false;

  mapping->sticks[stick].deadzone = deadzone;
  mapping->sticks[stick].digital_threshold = digital_threshold;
  mapping->sticks[stick].mouse_speed = mouse_speed;
  mapping->sticks[stick].mouse_curve = mouse_curve;
  cb_stick_config_normalize(&mapping->sticks[stick]);
  return true;
}

bool
cb_mapping_config_set_stick_scroll_params(CbMappingConfig *mapping,
                                          CbStickId stick,
                                          double scroll_speed,
                                          double scroll_curve,
                                          bool invert_x,
                                          bool invert_y)
{
  if (mapping == NULL || (stick != CB_STICK_LEFT && stick != CB_STICK_RIGHT))
    return false;

  mapping->sticks[stick].scroll_speed = scroll_speed;
  mapping->sticks[stick].scroll_curve = scroll_curve;
  mapping->sticks[stick].scroll_invert_x = invert_x;
  mapping->sticks[stick].scroll_invert_y = invert_y;
  cb_stick_config_normalize(&mapping->sticks[stick]);
  return true;
}

void
cb_mapping_config_set_trigger_threshold(CbMappingConfig *mapping,
                                        double threshold)
{
  g_return_if_fail(mapping != NULL);

  mapping->trigger_threshold = sanitize_double(threshold,
                                               CB_TRIGGER_THRESHOLD_DEFAULT,
                                               CB_TRIGGER_THRESHOLD_MIN,
                                               CB_TRIGGER_THRESHOLD_MAX);
}

void
cb_mapping_config_set_scroll_rate(CbMappingConfig *mapping, double rate)
{
  g_return_if_fail(mapping != NULL);

  mapping->scroll_rate = sanitize_double(rate,
                                         CB_SCROLL_RATE_DEFAULT,
                                         CB_SCROLL_RATE_MIN,
                                         CB_SCROLL_RATE_MAX);
}

void
cb_mapping_config_set_scroll_repeat_delay_ms(CbMappingConfig *mapping,
                                             double delay_ms)
{
  g_return_if_fail(mapping != NULL);

  mapping->scroll_repeat_delay_ms = sanitize_double(delay_ms,
                                                    CB_SCROLL_DELAY_DEFAULT,
                                                    CB_SCROLL_DELAY_MIN,
                                                    CB_SCROLL_DELAY_MAX);
}

bool
cb_mapping_config_is_input_active(const CbMappingConfig *mapping,
                                  CbInputId input)
{
  if (mapping == NULL || input < 0 || input >= CB_INPUT_COUNT)
    return false;

  switch (input) {
    case CB_INPUT_LSTICK_UP:
    case CB_INPUT_LSTICK_DOWN:
    case CB_INPUT_LSTICK_LEFT:
    case CB_INPUT_LSTICK_RIGHT:
      return mapping->sticks[CB_STICK_LEFT].mode == CB_STICK_MODE_DIRECTIONAL;

    case CB_INPUT_RSTICK_UP:
    case CB_INPUT_RSTICK_DOWN:
    case CB_INPUT_RSTICK_LEFT:
    case CB_INPUT_RSTICK_RIGHT:
      return mapping->sticks[CB_STICK_RIGHT].mode == CB_STICK_MODE_DIRECTIONAL;

    case CB_INPUT_TILT_LEFT:
    case CB_INPUT_TILT_RIGHT:
    case CB_INPUT_TILT_FORWARD:
    case CB_INPUT_TILT_BACK:
      return cb_tilt_config_is_enabled(&mapping->tilt);

    case CB_INPUT_TOUCHPAD:
      return mapping->touchpad.mode != CB_TOUCHPAD_MODE_SPLIT_CLICK;

    case CB_INPUT_TOUCHPAD_LEFT:
    case CB_INPUT_TOUCHPAD_RIGHT:
      return mapping->touchpad.mode == CB_TOUCHPAD_MODE_SPLIT_CLICK;

    default:
      return true;
  }
}

static void
cb_profile_free(gpointer data)
{
  CbProfile *p = (CbProfile *)data;
  if (p == NULL)
    return;
  g_clear_pointer(&p->name, g_free);
  g_free(p);
}

static CbProfile *
cb_profile_new(const char *name, const CbMappingConfig *template_mapping)
{
  CbProfile *p = g_new0(CbProfile, 1);
  p->name = g_strdup(name);
  if (template_mapping != NULL)
    p->mapping = *template_mapping;
  else
    cb_mapping_config_reset(&p->mapping);
  return p;
}

static char *
truncate_utf8_chars(const char *str, size_t max_chars)
{
  if (str == NULL)
    return g_strdup("");

  glong len = g_utf8_strlen(str, -1);
  if ((size_t)len <= max_chars)
    return g_strdup(str);

  const char *end = g_utf8_offset_to_pointer(str, (glong)max_chars);
  return g_strndup(str, (gsize)(end - str));
}

static char *
normalize_profile_name(const char *raw_name, bool allow_truncate)
{
  if (raw_name == NULL)
    return NULL;

  if (!g_utf8_validate(raw_name, -1, NULL))
    return NULL;

  g_autofree char *trimmed = g_strstrip(g_strdup(raw_name));
  if (*trimmed == '\0')
    return NULL;

  for (const char *p = trimmed; *p != '\0'; p = g_utf8_next_char(p)) {
    gunichar ch = g_utf8_get_char(p);
    if (g_unichar_iscntrl(ch))
      return NULL;
  }

  glong char_len = g_utf8_strlen(trimmed, -1);
  if (char_len <= 0)
    return NULL;

  if ((size_t)char_len > CB_PROFILE_NAME_MAX_LEN) {
    if (!allow_truncate)
      return NULL;
    g_autofree char *cut = truncate_utf8_chars(trimmed, CB_PROFILE_NAME_MAX_LEN);
    g_strstrip(cut);
    if (*cut == '\0')
      return NULL;
    return g_steal_pointer(&cut);
  }

  return g_steal_pointer(&trimmed);
}

static bool
profile_name_exists_ci(const CbAppConfig *cfg,
                       const char *normalized_name,
                       ssize_t ignore_index)
{
  if (cfg == NULL || cfg->profiles == NULL || normalized_name == NULL)
    return false;

  g_autofree char *needle = g_utf8_casefold(normalized_name, -1);
  for (guint i = 0; i < cfg->profiles->len; i++) {
    if (ignore_index >= 0 && (guint)ignore_index == i)
      continue;
    const CbProfile *p = g_ptr_array_index(cfg->profiles, i);
    if (p == NULL || p->name == NULL)
      continue;
    g_autofree char *folded = g_utf8_casefold(p->name, -1);
    if (g_strcmp0(needle, folded) == 0)
      return true;
  }
  return false;
}

CbAppConfig *
cb_app_config_new(void)
{
  CbAppConfig *cfg = g_new0(CbAppConfig, 1);
  cfg->profiles = g_ptr_array_new_with_free_func(cb_profile_free);
  g_ptr_array_add(cfg->profiles, cb_profile_new(CB_PROFILE_DEFAULT_NAME, NULL));
  cfg->active_profile_idx = 0;
  cfg->run_in_background = false;
  cfg->vibration_enabled = true;
  cfg->vibration_intensity = CB_VIBRATION_INTENSITY_DEFAULT;
  cfg->vibration_system_feedback = true;
  return cfg;
}

void
cb_app_config_free(CbAppConfig *cfg)
{
  if (cfg == NULL)
    return;

  g_clear_pointer(&cfg->profiles, g_ptr_array_unref);
  g_clear_pointer(&cfg->portal_restore_token, g_free);
  g_free(cfg);
}

void
cb_app_config_set_portal_restore_token(CbAppConfig *cfg, const char *token)
{
  g_return_if_fail(cfg != NULL);

  g_clear_pointer(&cfg->portal_restore_token, g_free);
  if (token != NULL && *token != '\0')
    cfg->portal_restore_token = g_strdup(token);
}

void
cb_app_config_set_run_in_background(CbAppConfig *cfg, bool enabled)
{
  g_return_if_fail(cfg != NULL);
  cfg->run_in_background = enabled;
}

void
cb_app_config_set_vibration_enabled(CbAppConfig *cfg, bool enabled)
{
  g_return_if_fail(cfg != NULL);
  cfg->vibration_enabled = enabled;
}

void
cb_app_config_set_vibration_intensity(CbAppConfig *cfg, int intensity_pct)
{
  g_return_if_fail(cfg != NULL);
  cfg->vibration_intensity =
    CLAMP(intensity_pct, CB_VIBRATION_INTENSITY_MIN, CB_VIBRATION_INTENSITY_MAX);
}

void
cb_app_config_set_vibration_system_feedback(CbAppConfig *cfg, bool enabled)
{
  g_return_if_fail(cfg != NULL);
  cfg->vibration_system_feedback = enabled;
}

CbMappingConfig *
cb_app_config_get_active_mapping(CbAppConfig *cfg)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL && cfg->profiles->len > 0, NULL);
  size_t idx = (cfg->active_profile_idx < cfg->profiles->len) ? cfg->active_profile_idx : 0;
  CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)idx);
  return &p->mapping;
}

const CbMappingConfig *
cb_app_config_get_active_mapping_const(const CbAppConfig *cfg)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL && cfg->profiles->len > 0, NULL);
  size_t idx = (cfg->active_profile_idx < cfg->profiles->len) ? cfg->active_profile_idx : 0;
  const CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)idx);
  return &p->mapping;
}

const CbMappingConfig *
cb_app_config_get_profile_mapping_const(const CbAppConfig *cfg, size_t index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, NULL);
  if (index >= cfg->profiles->len)
    return NULL;
  const CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)index);
  return &p->mapping;
}

size_t
cb_app_config_get_profile_count(const CbAppConfig *cfg)
{
  if (cfg == NULL || cfg->profiles == NULL)
    return 0;
  return cfg->profiles->len;
}

size_t
cb_app_config_get_active_profile_index(const CbAppConfig *cfg)
{
  if (cfg == NULL || cfg->profiles == NULL || cfg->profiles->len == 0)
    return 0;
  return (cfg->active_profile_idx < cfg->profiles->len) ? cfg->active_profile_idx : 0;
}

const char *
cb_app_config_get_profile_name(const CbAppConfig *cfg, size_t index)
{
  if (cfg == NULL || cfg->profiles == NULL || index >= cfg->profiles->len)
    return NULL;
  const CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)index);
  return p != NULL ? p->name : NULL;
}

const char *
cb_app_config_get_active_profile_name(const CbAppConfig *cfg)
{
  return cb_app_config_get_profile_name(cfg, cb_app_config_get_active_profile_index(cfg));
}

bool
cb_app_config_find_profile_by_name(const CbAppConfig *cfg,
                                   const char *name,
                                   size_t *out_index)
{
  if (cfg == NULL || cfg->profiles == NULL || name == NULL || *name == '\0')
    return false;

  if (!g_utf8_validate(name, -1, NULL))
    return false;

  /* Exact match first */
  for (guint i = 0; i < cfg->profiles->len; i++) {
    const CbProfile *p = g_ptr_array_index(cfg->profiles, i);
    if (p != NULL && g_strcmp0(p->name, name) == 0) {
      if (out_index != NULL)
        *out_index = i;
      return true;
    }
  }

  /* Case-insensitive fallback */
  g_autofree char *needle = g_utf8_casefold(name, -1);
  for (guint i = 0; i < cfg->profiles->len; i++) {
    const CbProfile *p = g_ptr_array_index(cfg->profiles, i);
    if (p == NULL || p->name == NULL)
      continue;
    g_autofree char *folded = g_utf8_casefold(p->name, -1);
    if (g_strcmp0(needle, folded) == 0) {
      if (out_index != NULL)
        *out_index = i;
      return true;
    }
  }

  return false;
}

bool
cb_app_config_set_active_profile_index(CbAppConfig *cfg, size_t index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  if (index >= cfg->profiles->len)
    return false;
  cfg->active_profile_idx = index;
  return true;
}

bool
cb_app_config_can_use_profile_name(const CbAppConfig *cfg,
                                   const char *name,
                                   ssize_t ignore_index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  g_autofree char *norm = normalize_profile_name(name, false);
  if (norm == NULL)
    return false;
  return !profile_name_exists_ci(cfg, norm, ignore_index);
}

bool
cb_app_config_create_profile(CbAppConfig *cfg,
                             const char *name,
                             size_t *out_index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  if (cfg->profiles->len >= CB_PROFILE_MAX_COUNT)
    return false;

  g_autofree char *norm = normalize_profile_name(name, false);
  if (norm == NULL || profile_name_exists_ci(cfg, norm, -1))
    return false;

  g_ptr_array_add(cfg->profiles, cb_profile_new(norm, NULL));
  if (out_index != NULL)
    *out_index = cfg->profiles->len - 1;
  return true;
}

bool
cb_app_config_duplicate_profile(CbAppConfig *cfg,
                                size_t source_index,
                                const char *new_name,
                                size_t *out_index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  if (source_index >= cfg->profiles->len || cfg->profiles->len >= CB_PROFILE_MAX_COUNT)
    return false;

  const CbProfile *src = g_ptr_array_index(cfg->profiles, (guint)source_index);
  g_autofree char *norm = NULL;
  if (new_name != NULL && *new_name != '\0') {
    norm = normalize_profile_name(new_name, false);
    if (norm == NULL || profile_name_exists_ci(cfg, norm, -1))
      return false;
  } else {
    norm = cb_app_config_make_unique_profile_name(cfg, src->name);
  }

  g_ptr_array_add(cfg->profiles, cb_profile_new(norm, &src->mapping));
  if (out_index != NULL)
    *out_index = cfg->profiles->len - 1;
  return true;
}

bool
cb_app_config_rename_profile(CbAppConfig *cfg,
                             size_t index,
                             const char *new_name)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  if (index >= cfg->profiles->len)
    return false;

  g_autofree char *norm = normalize_profile_name(new_name, false);
  if (norm == NULL || profile_name_exists_ci(cfg, norm, (ssize_t)index))
    return false;

  CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)index);
  g_free(p->name);
  p->name = g_steal_pointer(&norm);
  return true;
}

bool
cb_app_config_delete_profile(CbAppConfig *cfg, size_t index)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  if (cfg->profiles->len <= 1 || index >= cfg->profiles->len)
    return false;

  g_ptr_array_remove_index(cfg->profiles, (guint)index);

  if (cfg->active_profile_idx > index)
    cfg->active_profile_idx--;
  else if (cfg->active_profile_idx >= cfg->profiles->len)
    cfg->active_profile_idx = cfg->profiles->len - 1;

  return true;
}

char *
cb_app_config_make_unique_profile_name(const CbAppConfig *cfg,
                                       const char *base_name)
{
  g_autofree char *base = normalize_profile_name(base_name, true);
  if (base == NULL)
    base = g_strdup(CB_PROFILE_DEFAULT_NAME);

  if (cfg == NULL || !profile_name_exists_ci(cfg, base, -1))
    return g_steal_pointer(&base);

  for (unsigned int n = 2; n < 10000; n++) {
    g_autofree char *suffix = g_strdup_printf(" (%u)", n);
    size_t suffix_chars = (size_t)g_utf8_strlen(suffix, -1);
    size_t max_base_chars = (CB_PROFILE_NAME_MAX_LEN > suffix_chars)
                              ? (CB_PROFILE_NAME_MAX_LEN - suffix_chars)
                              : 1;
    g_autofree char *cut_base = truncate_utf8_chars(base, max_base_chars);
    g_strstrip(cut_base);
    if (*cut_base == '\0') {
      g_free(cut_base);
      cut_base = g_strdup("Profile");
    }
    g_autofree char *candidate = g_strconcat(cut_base, suffix, NULL);
    if (!profile_name_exists_ci(cfg, candidate, -1))
      return g_steal_pointer(&candidate);
  }

  return g_strdup("Profile");
}

char *
cb_app_config_sanitize_export_filename(const char *profile_name)
{
  g_autoptr(GString) out = g_string_new(NULL);

  if (profile_name != NULL && g_utf8_validate(profile_name, -1, NULL)) {
    for (const char *p = profile_name; *p != '\0'; p = g_utf8_next_char(p)) {
      gunichar ch = g_utf8_get_char(p);
      if (g_unichar_iscntrl(ch))
        continue;
      switch (ch) {
        case '/':
        case '\\':
        case ':':
        case '*':
        case '?':
        case '"':
        case '<':
        case '>':
        case '|':
          g_string_append_c(out, '-');
          break;
        default:
          g_string_append_unichar(out, ch);
          break;
      }
    }
  }

  g_strstrip(out->str);
  /* Strip leading dots/spaces to prevent hidden files or ".." */
  const char *start = out->str;
  while (*start == '.' || *start == ' ')
    start++;

  g_autofree char *stem = (*start != '\0') ? g_strdup(start) : g_strdup("profile");
  g_strstrip(stem);
  if (*stem == '\0') {
    g_free(stem);
    stem = g_strdup("profile");
  }

  return g_strconcat(stem, ".json", NULL);
}

char *
cb_format_background_status_message(CbBgStatusKind kind,
                                    const char *profile_name)
{
  const char *prefix = "Idle — ";
  if (kind == CB_BG_STATUS_ACTIVE)
    prefix = "Active — ";
  else if (kind == CB_BG_STATUS_CONNECTING)
    prefix = "Connecting — ";

  g_autofree char *valid_name =
    (profile_name != NULL && *profile_name != '\0')
      ? g_utf8_make_valid(profile_name, -1)
      : g_strdup(CB_PROFILE_DEFAULT_NAME);

  g_autoptr(GString) clean_name = g_string_new(NULL);
  for (const char *p = valid_name; *p != '\0'; p = g_utf8_next_char(p)) {
    gunichar ch = g_utf8_get_char(p);
    if (g_unichar_iscntrl(ch))
      g_string_append_c(clean_name, ' ');
    else
      g_string_append_unichar(clean_name, ch);
  }
  g_strstrip(clean_name->str);

  const char *final_name =
    (clean_name->str[0] != '\0') ? clean_name->str : CB_PROFILE_DEFAULT_NAME;

  g_autofree char *full = g_strconcat(prefix, final_name, NULL);

  /* XDG Background portal SetStatus requires < 96 characters; capping at <= 95
   * UTF-8 bytes satisfies both byte and character limits safely. */
  const size_t max_bytes = 95;
  if (strlen(full) <= max_bytes)
    return g_steal_pointer(&full);

  /* Reserve 3 bytes for UTF-8 ellipsis "…" (U+2026) */
  const size_t target_bytes = max_bytes - 3;
  const char *p = full;
  const char *cut = full;
  while (*p != '\0') {
    const char *next = g_utf8_next_char(p);
    if ((size_t)(next - full) > target_bytes)
      break;
    cut = next;
    p = next;
  }

  g_autofree char *head = g_strndup(full, (gsize)(cut - full));
  g_strchomp(head);
  return g_strconcat(head, "…", NULL);
}

char *
cb_app_config_get_default_path(void)
{
  return g_build_filename(g_get_user_config_dir(),
                          "controllerboard",
                          "config.json",
                          NULL);
}

static const char *
macro_step_type_to_string(CbMacroStepType type)
{
  switch (type) {
    case CB_MACRO_STEP_KEY_TAP:    return "key_tap";
    case CB_MACRO_STEP_KEY_DOWN:   return "key_down";
    case CB_MACRO_STEP_KEY_UP:     return "key_up";
    case CB_MACRO_STEP_MOUSE_TAP:  return "mouse_tap";
    case CB_MACRO_STEP_MOUSE_DOWN: return "mouse_down";
    case CB_MACRO_STEP_MOUSE_UP:   return "mouse_up";
    case CB_MACRO_STEP_SCROLL:     return "scroll";
    case CB_MACRO_STEP_DELAY:      return "delay";
    default:                       return NULL;
  }
}

static bool
macro_step_type_from_string(const char *str, CbMacroStepType *out_type)
{
  if (str == NULL)
    return false;
  if (g_strcmp0(str, "key_tap") == 0)    { *out_type = CB_MACRO_STEP_KEY_TAP;    return true; }
  if (g_strcmp0(str, "key_down") == 0)   { *out_type = CB_MACRO_STEP_KEY_DOWN;   return true; }
  if (g_strcmp0(str, "key_up") == 0)     { *out_type = CB_MACRO_STEP_KEY_UP;     return true; }
  if (g_strcmp0(str, "mouse_tap") == 0)  { *out_type = CB_MACRO_STEP_MOUSE_TAP;  return true; }
  if (g_strcmp0(str, "mouse_down") == 0) { *out_type = CB_MACRO_STEP_MOUSE_DOWN; return true; }
  if (g_strcmp0(str, "mouse_up") == 0)   { *out_type = CB_MACRO_STEP_MOUSE_UP;   return true; }
  if (g_strcmp0(str, "scroll") == 0)     { *out_type = CB_MACRO_STEP_SCROLL;     return true; }
  if (g_strcmp0(str, "delay") == 0)      { *out_type = CB_MACRO_STEP_DELAY;      return true; }
  return false;
}

static void
serialize_action(JsonBuilder *builder, const CbAction *action)
{
  json_builder_begin_object(builder);
  switch (action->type) {
    case CB_ACTION_KEY:
      json_builder_set_member_name(builder, "type");
      json_builder_add_string_value(builder, "key");
      json_builder_set_member_name(builder, "code");
      json_builder_add_string_value(builder, cb_keycode_to_name(action->data.keycode));
      break;

    case CB_ACTION_MOUSE_BUTTON:
      json_builder_set_member_name(builder, "type");
      json_builder_add_string_value(builder, "mouse_button");
      json_builder_set_member_name(builder, "code");
      json_builder_add_string_value(builder, cb_keycode_to_name(action->data.mouse_button));
      break;

    case CB_ACTION_SCROLL:
      json_builder_set_member_name(builder, "type");
      json_builder_add_string_value(builder, "scroll");
      json_builder_set_member_name(builder, "direction");
      json_builder_add_string_value(builder, scroll_dir_to_string(action->data.scroll_dir));
      break;

    case CB_ACTION_COMBO:
      json_builder_set_member_name(builder, "type");
      json_builder_add_string_value(builder, "combo");
      json_builder_set_member_name(builder, "items");
      json_builder_begin_array(builder);
      for (uint8_t i = 0; i < action->data.combo.count; i++) {
        const CbComboItem *it = &action->data.combo.items[i];
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "type");
        json_builder_add_string_value(builder,
                                      it->kind == CB_COMBO_ITEM_MOUSE_BUTTON
                                        ? "mouse_button"
                                        : "key");
        json_builder_set_member_name(builder, "code");
        json_builder_add_string_value(builder, cb_keycode_to_name(it->code));
        json_builder_end_object(builder);
      }
      json_builder_end_array(builder);
      break;

    case CB_ACTION_MACRO:
      json_builder_set_member_name(builder, "type");
      json_builder_add_string_value(builder, "macro");
      json_builder_set_member_name(builder, "steps");
      json_builder_begin_array(builder);
      for (uint8_t i = 0; i < action->data.macro.count; i++) {
        const CbMacroStep *st = &action->data.macro.steps[i];
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "type");
        json_builder_add_string_value(builder,
                                      macro_step_type_to_string((CbMacroStepType)st->type));
        switch ((CbMacroStepType)st->type) {
          case CB_MACRO_STEP_KEY_TAP:
          case CB_MACRO_STEP_KEY_DOWN:
          case CB_MACRO_STEP_KEY_UP:
          case CB_MACRO_STEP_MOUSE_TAP:
          case CB_MACRO_STEP_MOUSE_DOWN:
          case CB_MACRO_STEP_MOUSE_UP:
            json_builder_set_member_name(builder, "code");
            json_builder_add_string_value(builder, cb_keycode_to_name(st->code));
            break;
          case CB_MACRO_STEP_SCROLL:
            json_builder_set_member_name(builder, "direction");
            json_builder_add_string_value(builder,
                                          scroll_dir_to_string((CbScrollDir)st->scroll_dir));
            break;
          case CB_MACRO_STEP_DELAY:
            json_builder_set_member_name(builder, "ms");
            json_builder_add_int_value(builder, (gint64)st->delay_ms);
            break;
          default:
            break;
        }
        json_builder_end_object(builder);
      }
      json_builder_end_array(builder);
      break;

    case CB_ACTION_NONE:
    default:
      break;
  }

  if (action->mode != CB_ACTION_MODE_DEFAULT) {
    json_builder_set_member_name(builder, "mode");
    json_builder_add_string_value(builder, action_mode_to_string(action->mode));
  }
  if (action->haptic != CB_HAPTIC_OFF && cb_haptic_strength_is_valid(action->haptic)) {
    json_builder_set_member_name(builder, "haptic");
    json_builder_add_string_value(builder, haptic_strength_to_string(action->haptic));
  }
  json_builder_end_object(builder);
}

static const char *
gyro_mode_to_string(CbGyroMode mode)
{
  switch (mode) {
    case CB_GYRO_MODE_ALWAYS:     return "always";
    case CB_GYRO_MODE_HOLD:       return "hold";
    case CB_GYRO_MODE_LONG_PRESS: return "long_press";
    case CB_GYRO_MODE_TOGGLE:     return "toggle";
    case CB_GYRO_MODE_OFF:
    default:                      return "off";
  }
}

static bool
gyro_mode_from_string(const char *str, CbGyroMode *out_mode)
{
  if (str == NULL) return false;
  if (g_strcmp0(str, "off") == 0)        { *out_mode = CB_GYRO_MODE_OFF;        return true; }
  if (g_strcmp0(str, "always") == 0)     { *out_mode = CB_GYRO_MODE_ALWAYS;     return true; }
  if (g_strcmp0(str, "hold") == 0)       { *out_mode = CB_GYRO_MODE_HOLD;       return true; }
  if (g_strcmp0(str, "long_press") == 0) { *out_mode = CB_GYRO_MODE_LONG_PRESS; return true; }
  if (g_strcmp0(str, "toggle") == 0)     { *out_mode = CB_GYRO_MODE_TOGGLE;     return true; }
  return false;
}

static const char *
gyro_axis_to_string(CbGyroHorizontalAxis axis)
{
  switch (axis) {
    case CB_GYRO_AXIS_YAW:      return "yaw";
    case CB_GYRO_AXIS_ROLL:     return "roll";
    case CB_GYRO_AXIS_COMBINED:
    default:                    return "combined";
  }
}

static bool
gyro_axis_from_string(const char *str, CbGyroHorizontalAxis *out_axis)
{
  if (str == NULL) return false;
  if (g_strcmp0(str, "combined") == 0) { *out_axis = CB_GYRO_AXIS_COMBINED; return true; }
  if (g_strcmp0(str, "yaw") == 0)      { *out_axis = CB_GYRO_AXIS_YAW;      return true; }
  if (g_strcmp0(str, "roll") == 0)     { *out_axis = CB_GYRO_AXIS_ROLL;     return true; }
  return false;
}

static const char *
touchpad_mode_to_string(CbTouchpadMode mode)
{
  switch (mode) {
    case CB_TOUCHPAD_MODE_MOUSE:       return "mouse";
    case CB_TOUCHPAD_MODE_SPLIT_CLICK: return "split_click";
    case CB_TOUCHPAD_MODE_OFF:
    default:                           return "off";
  }
}

static bool
touchpad_mode_from_string(const char *str, CbTouchpadMode *out_mode)
{
  if (str == NULL) return false;
  if (g_strcmp0(str, "off") == 0)         { *out_mode = CB_TOUCHPAD_MODE_OFF;         return true; }
  if (g_strcmp0(str, "mouse") == 0)       { *out_mode = CB_TOUCHPAD_MODE_MOUSE;       return true; }
  if (g_strcmp0(str, "split_click") == 0) { *out_mode = CB_TOUCHPAD_MODE_SPLIT_CLICK; return true; }
  return false;
}

static void
serialize_gyro(JsonBuilder *builder, const CbGyroConfig *gyro)
{
  CbGyroConfig norm = *gyro;
  cb_gyro_config_normalize(&norm);

  json_builder_set_member_name(builder, "gyro");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "mode");
  json_builder_add_string_value(builder, gyro_mode_to_string(norm.mode));
  json_builder_set_member_name(builder, "activation_input");
  json_builder_add_string_value(builder, INPUT_NAMES[norm.activation_input]);
  if (norm.hold_delay_override_ms > 0.0) {
    json_builder_set_member_name(builder, "hold_delay_override_ms");
    json_builder_add_double_value(builder, norm.hold_delay_override_ms);
  }
  json_builder_set_member_name(builder, "h_axis");
  json_builder_add_string_value(builder, gyro_axis_to_string(norm.h_axis));
  json_builder_set_member_name(builder, "sensitivity");
  json_builder_add_double_value(builder, norm.sensitivity);
  json_builder_set_member_name(builder, "deadzone_dps");
  json_builder_add_double_value(builder, norm.deadzone_dps);
  json_builder_set_member_name(builder, "invert_x");
  json_builder_add_boolean_value(builder, norm.invert_x);
  json_builder_set_member_name(builder, "invert_y");
  json_builder_add_boolean_value(builder, norm.invert_y);
  if (norm.haptic != CB_HAPTIC_OFF) {
    json_builder_set_member_name(builder, "haptic");
    json_builder_add_string_value(builder, haptic_strength_to_string(norm.haptic));
  }
  json_builder_end_object(builder);
}

static const char *
tilt_activation_to_string(CbTiltActivation act)
{
  switch (act) {
    case CB_TILT_ACTIVATION_ALWAYS:     return "always";
    case CB_TILT_ACTIVATION_HOLD:       return "hold";
    case CB_TILT_ACTIVATION_LONG_PRESS: return "long_press";
    case CB_TILT_ACTIVATION_TOGGLE:     return "toggle";
    case CB_TILT_ACTIVATION_OFF:
    default:                            return "off";
  }
}

static bool
tilt_activation_from_string(const char *str, CbTiltActivation *out_act)
{
  if (str == NULL) return false;
  if (g_strcmp0(str, "off") == 0)        { *out_act = CB_TILT_ACTIVATION_OFF;        return true; }
  if (g_strcmp0(str, "always") == 0)     { *out_act = CB_TILT_ACTIVATION_ALWAYS;     return true; }
  if (g_strcmp0(str, "hold") == 0)       { *out_act = CB_TILT_ACTIVATION_HOLD;       return true; }
  if (g_strcmp0(str, "long_press") == 0) { *out_act = CB_TILT_ACTIVATION_LONG_PRESS; return true; }
  if (g_strcmp0(str, "toggle") == 0)     { *out_act = CB_TILT_ACTIVATION_TOGGLE;     return true; }
  return false;
}

static const char *
tilt_style_to_string(CbTiltStyle style)
{
  return style == CB_TILT_STYLE_FLICK ? "flick" : "continuous";
}

static bool
tilt_style_from_string(const char *str, CbTiltStyle *out_style)
{
  if (str == NULL) return false;
  if (g_strcmp0(str, "continuous") == 0) { *out_style = CB_TILT_STYLE_CONTINUOUS; return true; }
  if (g_strcmp0(str, "flick") == 0)      { *out_style = CB_TILT_STYLE_FLICK;      return true; }
  return false;
}

static void
serialize_tilt(JsonBuilder *builder, const CbTiltConfig *tilt)
{
  CbTiltConfig norm = *tilt;
  cb_tilt_config_normalize(&norm);

  json_builder_set_member_name(builder, "tilt");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "activation");
  json_builder_add_string_value(builder, tilt_activation_to_string(norm.activation));
  json_builder_set_member_name(builder, "activation_input");
  json_builder_add_string_value(builder, INPUT_NAMES[norm.activation_input]);
  if (norm.hold_delay_override_ms > 0.0) {
    json_builder_set_member_name(builder, "hold_delay_override_ms");
    json_builder_add_double_value(builder, norm.hold_delay_override_ms);
  }
  json_builder_set_member_name(builder, "style");
  json_builder_add_string_value(builder, tilt_style_to_string(norm.style));
  json_builder_set_member_name(builder, "threshold_deg");
  json_builder_add_double_value(builder, norm.threshold_deg);
  json_builder_set_member_name(builder, "flick_speed_dps");
  json_builder_add_double_value(builder, norm.flick_speed_dps);
  json_builder_set_member_name(builder, "neutral");
  json_builder_begin_array(builder);
  json_builder_add_double_value(builder, norm.neutral[0]);
  json_builder_add_double_value(builder, norm.neutral[1]);
  json_builder_add_double_value(builder, norm.neutral[2]);
  json_builder_end_array(builder);
  json_builder_end_object(builder);
}

static void
serialize_touchpad(JsonBuilder *builder, const CbTouchpadConfig *tp)
{
  CbTouchpadConfig norm = *tp;
  cb_touchpad_config_normalize(&norm);

  json_builder_set_member_name(builder, "touchpad");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "mode");
  json_builder_add_string_value(builder, touchpad_mode_to_string(norm.mode));
  json_builder_set_member_name(builder, "sensitivity");
  json_builder_add_double_value(builder, norm.sensitivity);
  json_builder_set_member_name(builder, "invert_x");
  json_builder_add_boolean_value(builder, norm.invert_x);
  json_builder_set_member_name(builder, "invert_y");
  json_builder_add_boolean_value(builder, norm.invert_y);
  json_builder_end_object(builder);
}

static void
serialize_stick(JsonBuilder *builder, const char *name, const CbStickConfig *stick)
{
  CbStickConfig norm = *stick;
  cb_stick_config_normalize(&norm);

  json_builder_set_member_name(builder, name);
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "mode");
  json_builder_add_string_value(builder, stick_mode_to_string(norm.mode));
  json_builder_set_member_name(builder, "deadzone");
  json_builder_add_double_value(builder, norm.deadzone);
  json_builder_set_member_name(builder, "digital_threshold");
  json_builder_add_double_value(builder, norm.digital_threshold);
  json_builder_set_member_name(builder, "mouse_speed");
  json_builder_add_double_value(builder, norm.mouse_speed);
  json_builder_set_member_name(builder, "mouse_curve");
  json_builder_add_double_value(builder, norm.mouse_curve);
  json_builder_set_member_name(builder, "scroll_speed");
  json_builder_add_double_value(builder, norm.scroll_speed);
  json_builder_set_member_name(builder, "scroll_curve");
  json_builder_add_double_value(builder, norm.scroll_curve);
  json_builder_set_member_name(builder, "scroll_invert_x");
  json_builder_add_boolean_value(builder, norm.scroll_invert_x);
  json_builder_set_member_name(builder, "scroll_invert_y");
  json_builder_add_boolean_value(builder, norm.scroll_invert_y);
  json_builder_end_object(builder);
}

static void
serialize_mapping_object(JsonBuilder *builder, const CbMappingConfig *mapping)
{
  json_builder_begin_object(builder);

  json_builder_set_member_name(builder, "trigger_threshold");
  json_builder_add_double_value(builder, mapping->trigger_threshold);
  json_builder_set_member_name(builder, "scroll_rate");
  json_builder_add_double_value(builder, mapping->scroll_rate);
  json_builder_set_member_name(builder, "scroll_repeat_delay_ms");
  json_builder_add_double_value(builder, mapping->scroll_repeat_delay_ms);
  json_builder_set_member_name(builder, "hold_delay_ms");
  json_builder_add_double_value(builder, mapping->hold_delay_ms);

  json_builder_set_member_name(builder, "sticks");
  json_builder_begin_object(builder);
  serialize_stick(builder, "left", &mapping->sticks[CB_STICK_LEFT]);
  serialize_stick(builder, "right", &mapping->sticks[CB_STICK_RIGHT]);
  json_builder_end_object(builder);

  serialize_gyro(builder, &mapping->gyro);
  serialize_tilt(builder, &mapping->tilt);
  serialize_touchpad(builder, &mapping->touchpad);

  json_builder_set_member_name(builder, "bindings");
  json_builder_begin_object(builder);
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    const CbAction *action = &mapping->bindings[i];
    if (action->type == CB_ACTION_NONE || !cb_action_is_valid(action))
      continue;

    json_builder_set_member_name(builder, INPUT_NAMES[i]);
    serialize_action(builder, action);
  }
  json_builder_end_object(builder);

  json_builder_set_member_name(builder, "hold_bindings");
  json_builder_begin_object(builder);
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    const CbAction *action = &mapping->hold_bindings[i];
    if (action->type == CB_ACTION_NONE || !cb_action_is_valid(action))
      continue;

    json_builder_set_member_name(builder, INPUT_NAMES[i]);
    serialize_action(builder, action);
  }
  json_builder_end_object(builder);

  json_builder_set_member_name(builder, "hold_delay_overrides");
  json_builder_begin_object(builder);
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (!cb_mapping_config_has_hold_delay_override(mapping, (CbInputId)i))
      continue;

    json_builder_set_member_name(builder, INPUT_NAMES[i]);
    json_builder_add_double_value(builder, mapping->hold_delay_overrides_ms[i]);
  }
  json_builder_end_object(builder);

  json_builder_end_object(builder);
}

bool
cb_app_config_save_to_file(const CbAppConfig *cfg,
                           const char *path,
                           GError **error)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL && cfg->profiles->len > 0, false);
  g_return_val_if_fail(path != NULL && *path != '\0', false);

  g_autofree char *dir = g_path_get_dirname(path);
  if (g_mkdir_with_parents(dir, 0700) != 0) {
    g_set_error(error,
                G_FILE_ERROR,
                G_FILE_ERROR_FAILED,
                "Failed to create config directory '%s'",
                dir);
    return false;
  }

  g_autoptr(JsonBuilder) builder = json_builder_new();
  json_builder_begin_object(builder);

  json_builder_set_member_name(builder, "version");
  json_builder_add_int_value(builder, CB_CONFIG_SCHEMA_VERSION);

  /* Portal section (kept independent from profiles) */
  json_builder_set_member_name(builder, "portal");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "restore_token");
  if (cfg->portal_restore_token != NULL)
    json_builder_add_string_value(builder, cfg->portal_restore_token);
  else
    json_builder_add_null_value(builder);
  json_builder_end_object(builder);

  /* General app settings */
  json_builder_set_member_name(builder, "general");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "run_in_background");
  json_builder_add_boolean_value(builder, cfg->run_in_background);
  json_builder_end_object(builder);

  /* Global vibration / haptic settings (never exported in profile files) */
  json_builder_set_member_name(builder, "vibration");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "enabled");
  json_builder_add_boolean_value(builder, cfg->vibration_enabled);
  json_builder_set_member_name(builder, "intensity");
  json_builder_add_int_value(builder,
                             CLAMP(cfg->vibration_intensity,
                                   CB_VIBRATION_INTENSITY_MIN,
                                   CB_VIBRATION_INTENSITY_MAX));
  json_builder_set_member_name(builder, "system_feedback");
  json_builder_add_boolean_value(builder, cfg->vibration_system_feedback);
  json_builder_end_object(builder);

  /* Named profiles */
  const char *active_name = cb_app_config_get_active_profile_name(cfg);
  json_builder_set_member_name(builder, "active_profile");
  json_builder_add_string_value(builder, active_name ? active_name : CB_PROFILE_DEFAULT_NAME);

  json_builder_set_member_name(builder, "profiles");
  json_builder_begin_array(builder);
  for (guint i = 0; i < cfg->profiles->len; i++) {
    const CbProfile *p = g_ptr_array_index(cfg->profiles, i);
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "name");
    json_builder_add_string_value(builder, p->name);
    json_builder_set_member_name(builder, "mapping");
    serialize_mapping_object(builder, &p->mapping);
    json_builder_end_object(builder);
  }
  json_builder_end_array(builder);

  json_builder_end_object(builder); /* root */

  g_autoptr(JsonNode) root = json_builder_get_root(builder);
  g_autoptr(JsonGenerator) gen = json_generator_new();
  json_generator_set_pretty(gen, TRUE);
  json_generator_set_indent(gen, 2);
  json_generator_set_root(gen, root);

  gsize len = 0;
  g_autofree char *data = json_generator_to_data(gen, &len);

  return g_file_set_contents_full(path,
                                  data,
                                  (gssize)len,
                                  G_FILE_SET_CONTENTS_CONSISTENT,
                                  0600,
                                  error);
}

bool
cb_app_config_export_profile_to_file(const CbAppConfig *cfg,
                                     size_t index,
                                     const char *path,
                                     GError **error)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  g_return_val_if_fail(path != NULL && *path != '\0', false);

  if (index >= cfg->profiles->len) {
    g_set_error_literal(error,
                        G_FILE_ERROR,
                        G_FILE_ERROR_INVAL,
                        "Profile index out of range");
    return false;
  }

  const CbProfile *p = g_ptr_array_index(cfg->profiles, (guint)index);

  g_autoptr(JsonBuilder) builder = json_builder_new();
  json_builder_begin_object(builder);

  json_builder_set_member_name(builder, "format");
  json_builder_add_string_value(builder, CB_PROFILE_EXPORT_FORMAT);

  json_builder_set_member_name(builder, "version");
  json_builder_add_int_value(builder, CB_PROFILE_EXPORT_VERSION);

  json_builder_set_member_name(builder, "name");
  json_builder_add_string_value(builder, p->name);

  json_builder_set_member_name(builder, "mapping");
  serialize_mapping_object(builder, &p->mapping);

  json_builder_end_object(builder);

  g_autoptr(JsonNode) root = json_builder_get_root(builder);
  g_autoptr(JsonGenerator) gen = json_generator_new();
  json_generator_set_pretty(gen, TRUE);
  json_generator_set_indent(gen, 2);
  json_generator_set_root(gen, root);

  gsize len = 0;
  g_autofree char *data = json_generator_to_data(gen, &len);

  return g_file_set_contents_full(path,
                                  data,
                                  (gssize)len,
                                  G_FILE_SET_CONTENTS_CONSISTENT,
                                  0644,
                                  error);
}

static bool
json_node_get_safe_double(JsonNode *node, double *out_val)
{
  if (node == NULL || !JSON_NODE_HOLDS_VALUE(node))
    return false;

  GType value_type = json_node_get_value_type(node);
  double val;
  if (value_type == G_TYPE_DOUBLE)
    val = json_node_get_double(node);
  else if (value_type == G_TYPE_INT64)
    val = (double)json_node_get_int(node);
  else
    return false;

  if (!isfinite(val))
    return false;

  *out_val = val;
  return true;
}

static bool
json_object_get_safe_double(JsonObject *obj, const char *member, double *out_val)
{
  if (!json_object_has_member(obj, member))
    return false;

  return json_node_get_safe_double(json_object_get_member(obj, member), out_val);
}

static bool
json_object_get_safe_bool(JsonObject *obj, const char *member, bool *out_val)
{
  if (!json_object_has_member(obj, member))
    return false;

  JsonNode *node = json_object_get_member(obj, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE(node))
    return false;

  if (json_node_get_value_type(node) != G_TYPE_BOOLEAN)
    return false;

  *out_val = json_node_get_boolean(node) != FALSE;
  return true;
}

static const char *
json_object_get_safe_string(JsonObject *obj, const char *member)
{
  if (!json_object_has_member(obj, member))
    return NULL;

  JsonNode *node = json_object_get_member(obj, member);
  if (node == NULL || !JSON_NODE_HOLDS_VALUE(node))
    return NULL;

  if (json_node_get_value_type(node) != G_TYPE_STRING)
    return NULL;

  return json_node_get_string(node);
}

static JsonObject *
json_object_get_safe_object(JsonObject *obj, const char *member)
{
  if (!json_object_has_member(obj, member))
    return NULL;

  JsonNode *node = json_object_get_member(obj, member);
  if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node))
    return NULL;

  return json_node_get_object(node);
}

static JsonArray *
json_object_get_safe_array(JsonObject *obj, const char *member)
{
  if (!json_object_has_member(obj, member))
    return NULL;

  JsonNode *node = json_object_get_member(obj, member);
  if (node == NULL || !JSON_NODE_HOLDS_ARRAY(node))
    return NULL;

  return json_node_get_array(node);
}

static bool
deserialize_action(JsonObject *act_obj, CbAction *out_action)
{
  if (act_obj == NULL || out_action == NULL)
    return false;

  CbActionMode action_mode = CB_ACTION_MODE_DEFAULT;
  const char *mode_str = json_object_get_safe_string(act_obj, "mode");
  if (mode_str != NULL) {
    action_mode_from_string(mode_str, &action_mode);
  } else {
    /* Backwards compatibility with legacy "no_repeat": true */
    bool legacy_no_repeat = false;
    if (json_object_get_safe_bool(act_obj, "no_repeat", &legacy_no_repeat) &&
        legacy_no_repeat) {
      action_mode = CB_ACTION_MODE_SINGLE_TAP;
    }
  }

  const char *type_str = json_object_get_safe_string(act_obj, "type");
  CbAction act = cb_action_none();

  if (g_strcmp0(type_str, "key") == 0) {
    const char *code_str = json_object_get_safe_string(act_obj, "code");
    uint32_t code = 0;
    if (!cb_keycode_from_name(code_str, &code) || !cb_keycode_is_valid_key(code))
      return false;
    act = cb_action_key(code);
  } else if (g_strcmp0(type_str, "mouse_button") == 0) {
    const char *code_str = json_object_get_safe_string(act_obj, "code");
    uint32_t code = 0;
    if (!cb_keycode_from_name(code_str, &code) || !cb_keycode_is_valid_mouse_button(code))
      return false;
    act = cb_action_mouse_button(code);
  } else if (g_strcmp0(type_str, "scroll") == 0) {
    const char *dir_str = json_object_get_safe_string(act_obj, "direction");
    CbScrollDir dir;
    if (!scroll_dir_from_string(dir_str, &dir))
      return false;
    act = cb_action_scroll(dir);
  } else if (g_strcmp0(type_str, "combo") == 0) {
    JsonArray *arr = json_object_get_safe_array(act_obj, "items");
    if (arr == NULL)
      return false;

    guint len = json_array_get_length(arr);
    if (len == 0 || len > CB_COMBO_MAX_ITEMS)
      return false;

    CbComboItem items[CB_COMBO_MAX_ITEMS];
    for (guint i = 0; i < len; i++) {
      JsonNode *elem = json_array_get_element(arr, i);
      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT(elem))
        return false;

      JsonObject *item_obj = json_node_get_object(elem);
      const char *it_type = json_object_get_safe_string(item_obj, "type");
      const char *code_str = json_object_get_safe_string(item_obj, "code");
      uint32_t code = 0;
      if (!cb_keycode_from_name(code_str, &code))
        return false;

      if (g_strcmp0(it_type, "key") == 0) {
        if (!cb_keycode_is_valid_key(code))
          return false;
        items[i].kind = CB_COMBO_ITEM_KEY;
        items[i].code = code;
      } else if (g_strcmp0(it_type, "mouse_button") == 0) {
        if (!cb_keycode_is_valid_mouse_button(code))
          return false;
        items[i].kind = CB_COMBO_ITEM_MOUSE_BUTTON;
        items[i].code = code;
      } else {
        return false;
      }
    }
    act = cb_action_combo(items, len);
  } else if (g_strcmp0(type_str, "macro") == 0) {
    JsonArray *arr = json_object_get_safe_array(act_obj, "steps");
    if (arr == NULL)
      return false;

    guint len = json_array_get_length(arr);
    if (len == 0 || len > CB_MACRO_MAX_STEPS)
      return false;

    CbMacroStep steps[CB_MACRO_MAX_STEPS];
    for (guint i = 0; i < len; i++) {
      JsonNode *elem = json_array_get_element(arr, i);
      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT(elem))
        return false;

      JsonObject *st_obj = json_node_get_object(elem);
      const char *st_type_str = json_object_get_safe_string(st_obj, "type");
      CbMacroStepType st_type;
      if (!macro_step_type_from_string(st_type_str, &st_type))
        return false;

      switch (st_type) {
        case CB_MACRO_STEP_KEY_TAP:
        case CB_MACRO_STEP_KEY_DOWN:
        case CB_MACRO_STEP_KEY_UP: {
          const char *code_str = json_object_get_safe_string(st_obj, "code");
          uint32_t code = 0;
          if (!cb_keycode_from_name(code_str, &code) || !cb_keycode_is_valid_key(code))
            return false;
          steps[i] = cb_macro_step_key(st_type, code);
          break;
        }
        case CB_MACRO_STEP_MOUSE_TAP:
        case CB_MACRO_STEP_MOUSE_DOWN:
        case CB_MACRO_STEP_MOUSE_UP: {
          const char *code_str = json_object_get_safe_string(st_obj, "code");
          uint32_t code = 0;
          if (!cb_keycode_from_name(code_str, &code) || !cb_keycode_is_valid_mouse_button(code))
            return false;
          steps[i] = cb_macro_step_mouse(st_type, code);
          break;
        }
        case CB_MACRO_STEP_SCROLL: {
          const char *dir_str = json_object_get_safe_string(st_obj, "direction");
          CbScrollDir dir;
          if (!scroll_dir_from_string(dir_str, &dir))
            return false;
          steps[i] = cb_macro_step_scroll(dir);
          break;
        }
        case CB_MACRO_STEP_DELAY: {
          double ms = 0.0;
          if (!json_object_get_safe_double(st_obj, "ms", &ms))
            return false;
          double rounded = round(ms);
          if (rounded < 1.0 || rounded > (double)CB_MACRO_STEP_DELAY_MAX_MS)
            return false;
          steps[i] = cb_macro_step_delay((uint16_t)rounded);
          break;
        }
        default:
          return false;
      }
    }
    act = cb_action_macro(steps, len);
  } else {
    return false;
  }

  act.mode = action_mode;

  const char *haptic_str = json_object_get_safe_string(act_obj, "haptic");
  CbHapticStrength haptic = CB_HAPTIC_OFF;
  if (haptic_str != NULL && haptic_strength_from_string(haptic_str, &haptic))
    act.haptic = haptic;

  if (!cb_action_is_valid(&act))
    return false;

  *out_action = act;
  return true;
}

static void
deserialize_gyro(JsonObject *mapping_obj, CbGyroConfig *gyro)
{
  JsonObject *obj = json_object_get_safe_object(mapping_obj, "gyro");
  if (obj == NULL)
    return;

  const char *mode_str = json_object_get_safe_string(obj, "mode");
  CbGyroMode mode;
  if (mode_str != NULL && gyro_mode_from_string(mode_str, &mode))
    gyro->mode = mode;

  const char *act_str = json_object_get_safe_string(obj, "activation_input");
  CbInputId act_id;
  if (act_str != NULL && cb_input_id_from_string(act_str, &act_id) &&
      cb_input_id_is_valid_gyro_activation(act_id)) {
    gyro->activation_input = act_id;
  }

  const char *axis_str = json_object_get_safe_string(obj, "h_axis");
  CbGyroHorizontalAxis axis;
  if (axis_str != NULL && gyro_axis_from_string(axis_str, &axis))
    gyro->h_axis = axis;

  double val;
  if (json_object_get_safe_double(obj, "hold_delay_override_ms", &val) && val > 0.0)
    gyro->hold_delay_override_ms = val;
  if (json_object_get_safe_double(obj, "sensitivity", &val))
    gyro->sensitivity = val;
  if (json_object_get_safe_double(obj, "deadzone_dps", &val))
    gyro->deadzone_dps = val;

  bool bval;
  if (json_object_get_safe_bool(obj, "invert_x", &bval))
    gyro->invert_x = bval;
  if (json_object_get_safe_bool(obj, "invert_y", &bval))
    gyro->invert_y = bval;

  const char *haptic_str = json_object_get_safe_string(obj, "haptic");
  CbHapticStrength haptic = CB_HAPTIC_OFF;
  if (haptic_str != NULL && haptic_strength_from_string(haptic_str, &haptic))
    gyro->haptic = haptic;

  cb_gyro_config_normalize(gyro);
}

static void
deserialize_tilt(JsonObject *mapping_obj, CbTiltConfig *tilt)
{
  JsonObject *obj = json_object_get_safe_object(mapping_obj, "tilt");
  if (obj == NULL)
    return;

  const char *act_str = json_object_get_safe_string(obj, "activation");
  CbTiltActivation act;
  if (act_str != NULL && tilt_activation_from_string(act_str, &act)) {
    tilt->activation = act;
  } else {
    /* Legacy boolean "enabled" fallback */
    bool bval = false;
    if (json_object_get_safe_bool(obj, "enabled", &bval))
      tilt->activation = bval ? CB_TILT_ACTIVATION_ALWAYS : CB_TILT_ACTIVATION_OFF;
  }

  const char *btn_str = json_object_get_safe_string(obj, "activation_input");
  CbInputId btn_id;
  if (btn_str != NULL && cb_input_id_from_string(btn_str, &btn_id) &&
      cb_input_id_is_valid_gyro_activation(btn_id)) {
    tilt->activation_input = btn_id;
  }

  const char *style_str = json_object_get_safe_string(obj, "style");
  CbTiltStyle style;
  if (style_str != NULL && tilt_style_from_string(style_str, &style))
    tilt->style = style;

  double val;
  if (json_object_get_safe_double(obj, "hold_delay_override_ms", &val) && val > 0.0)
    tilt->hold_delay_override_ms = val;
  if (json_object_get_safe_double(obj, "threshold_deg", &val))
    tilt->threshold_deg = val;
  if (json_object_get_safe_double(obj, "flick_speed_dps", &val))
    tilt->flick_speed_dps = val;

  JsonArray *arr = json_object_get_safe_array(obj, "neutral");
  if (arr != NULL && json_array_get_length(arr) == 3) {
    double vec[3];
    if (json_node_get_safe_double(json_array_get_element(arr, 0), &vec[0]) &&
        json_node_get_safe_double(json_array_get_element(arr, 1), &vec[1]) &&
        json_node_get_safe_double(json_array_get_element(arr, 2), &vec[2])) {
      tilt->neutral[0] = vec[0];
      tilt->neutral[1] = vec[1];
      tilt->neutral[2] = vec[2];
    }
  }

  cb_tilt_config_normalize(tilt);
}

static void
deserialize_touchpad(JsonObject *mapping_obj, CbTouchpadConfig *tp)
{
  JsonObject *obj = json_object_get_safe_object(mapping_obj, "touchpad");
  if (obj == NULL)
    return;

  const char *mode_str = json_object_get_safe_string(obj, "mode");
  CbTouchpadMode mode;
  if (mode_str != NULL && touchpad_mode_from_string(mode_str, &mode))
    tp->mode = mode;

  double val;
  if (json_object_get_safe_double(obj, "sensitivity", &val))
    tp->sensitivity = val;

  bool bval;
  if (json_object_get_safe_bool(obj, "invert_x", &bval))
    tp->invert_x = bval;
  if (json_object_get_safe_bool(obj, "invert_y", &bval))
    tp->invert_y = bval;

  cb_touchpad_config_normalize(tp);
}

static void
deserialize_stick(JsonObject *sticks_obj, const char *member, CbStickConfig *stick)
{
  JsonObject *obj = json_object_get_safe_object(sticks_obj, member);
  if (obj == NULL)
    return;

  const char *mode_str = json_object_get_safe_string(obj, "mode");
  CbStickMode mode;
  if (mode_str != NULL && stick_mode_from_string(mode_str, &mode))
    stick->mode = mode;

  double val;
  if (json_object_get_safe_double(obj, "deadzone", &val))
    stick->deadzone = val;
  if (json_object_get_safe_double(obj, "digital_threshold", &val))
    stick->digital_threshold = val;
  if (json_object_get_safe_double(obj, "mouse_speed", &val))
    stick->mouse_speed = val;
  if (json_object_get_safe_double(obj, "mouse_curve", &val))
    stick->mouse_curve = val;
  if (json_object_get_safe_double(obj, "scroll_speed", &val))
    stick->scroll_speed = val;
  if (json_object_get_safe_double(obj, "scroll_curve", &val))
    stick->scroll_curve = val;

  bool bval;
  if (json_object_get_safe_bool(obj, "scroll_invert_x", &bval))
    stick->scroll_invert_x = bval;
  if (json_object_get_safe_bool(obj, "scroll_invert_y", &bval))
    stick->scroll_invert_y = bval;

  cb_stick_config_normalize(stick);
}

static void
deserialize_mapping_object(JsonObject *mapping_obj, CbMappingConfig *mapping)
{
  if (mapping_obj == NULL || mapping == NULL)
    return;

  double val;
  if (json_object_get_safe_double(mapping_obj, "trigger_threshold", &val))
    cb_mapping_config_set_trigger_threshold(mapping, val);
  if (json_object_get_safe_double(mapping_obj, "scroll_rate", &val))
    cb_mapping_config_set_scroll_rate(mapping, val);
  if (json_object_get_safe_double(mapping_obj, "scroll_repeat_delay_ms", &val))
    cb_mapping_config_set_scroll_repeat_delay_ms(mapping, val);
  if (json_object_get_safe_double(mapping_obj, "hold_delay_ms", &val))
    cb_mapping_config_set_global_hold_delay_ms(mapping, val);

  JsonObject *sticks_obj = json_object_get_safe_object(mapping_obj, "sticks");
  if (sticks_obj != NULL) {
    deserialize_stick(sticks_obj, "left", &mapping->sticks[CB_STICK_LEFT]);
    deserialize_stick(sticks_obj, "right", &mapping->sticks[CB_STICK_RIGHT]);
  }

  deserialize_gyro(mapping_obj, &mapping->gyro);
  deserialize_tilt(mapping_obj, &mapping->tilt);
  deserialize_touchpad(mapping_obj, &mapping->touchpad);

  JsonObject *bindings_obj = json_object_get_safe_object(mapping_obj, "bindings");
  if (bindings_obj != NULL) {
    g_autoptr(GList) members = json_object_get_members(bindings_obj);
    for (GList *l = members; l != NULL; l = l->next) {
      const char *input_name = (const char *)l->data;
      CbInputId input_id;
      if (!cb_input_id_from_string(input_name, &input_id))
        continue;

      JsonObject *act_obj = json_object_get_safe_object(bindings_obj, input_name);
      CbAction act;
      if (deserialize_action(act_obj, &act))
        cb_mapping_config_set_binding(mapping, input_id, act);
    }
  }

  JsonObject *hold_bindings_obj = json_object_get_safe_object(mapping_obj, "hold_bindings");
  if (hold_bindings_obj != NULL) {
    g_autoptr(GList) members = json_object_get_members(hold_bindings_obj);
    for (GList *l = members; l != NULL; l = l->next) {
      const char *input_name = (const char *)l->data;
      CbInputId input_id;
      if (!cb_input_id_from_string(input_name, &input_id))
        continue;

      JsonObject *act_obj = json_object_get_safe_object(hold_bindings_obj, input_name);
      CbAction act;
      if (deserialize_action(act_obj, &act))
        cb_mapping_config_set_hold_binding(mapping, input_id, act);
    }
  }

  JsonObject *hold_overrides_obj =
    json_object_get_safe_object(mapping_obj, "hold_delay_overrides");
  if (hold_overrides_obj != NULL) {
    g_autoptr(GList) members = json_object_get_members(hold_overrides_obj);
    for (GList *l = members; l != NULL; l = l->next) {
      const char *input_name = (const char *)l->data;
      CbInputId input_id;
      if (!cb_input_id_from_string(input_name, &input_id))
        continue;

      double ov_ms = 0.0;
      if (json_object_get_safe_double(hold_overrides_obj, input_name, &ov_ms) &&
          ov_ms > 0.0) {
        cb_mapping_config_set_hold_delay_override_ms(mapping, input_id, ov_ms);
      }
    }
  }
}

bool
cb_app_config_load_from_file(CbAppConfig *cfg,
                             const char *path,
                             GError **error)
{
  g_return_val_if_fail(cfg != NULL, false);
  g_return_val_if_fail(path != NULL && *path != '\0', false);

  g_autoptr(JsonParser) parser = json_parser_new();
  if (!json_parser_load_from_file(parser, path, error))
    return false;

  JsonNode *root = json_parser_get_root(parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root)) {
    g_set_error_literal(error,
                        JSON_PARSER_ERROR,
                        JSON_PARSER_ERROR_INVALID_DATA,
                        "Config root must be a JSON object");
    return false;
  }

  JsonObject *root_obj = json_node_get_object(root);

  /* Parse into temporary struct so errors never leave cfg half-mutated */
  g_autoptr(CbAppConfig) tmp = cb_app_config_new();

  JsonObject *portal_obj = json_object_get_safe_object(root_obj, "portal");
  if (portal_obj != NULL) {
    const char *token = json_object_get_safe_string(portal_obj, "restore_token");
    if (token != NULL)
      cb_app_config_set_portal_restore_token(tmp, token);
  }

  JsonObject *general_obj = json_object_get_safe_object(root_obj, "general");
  if (general_obj != NULL) {
    bool run_bg = false;
    if (json_object_get_safe_bool(general_obj, "run_in_background", &run_bg))
      cb_app_config_set_run_in_background(tmp, run_bg);
  }

  JsonObject *vib_obj = json_object_get_safe_object(root_obj, "vibration");
  if (vib_obj != NULL) {
    bool bval = false;
    if (json_object_get_safe_bool(vib_obj, "enabled", &bval))
      cb_app_config_set_vibration_enabled(tmp, bval);
    double dval = 0.0;
    if (json_object_get_safe_double(vib_obj, "intensity", &dval))
      cb_app_config_set_vibration_intensity(tmp, (int)llround(dval));
    if (json_object_get_safe_bool(vib_obj, "system_feedback", &bval))
      cb_app_config_set_vibration_system_feedback(tmp, bval);
  }

  /* v2 profiles array (takes precedence over legacy v1 root "mapping") */
  JsonArray *profiles_arr = json_object_get_safe_array(root_obj, "profiles");
  bool loaded_v2_profiles = false;
  if (profiles_arr != NULL) {
    guint len = json_array_get_length(profiles_arr);
    g_ptr_array_set_size(tmp->profiles, 0);

    for (guint i = 0; i < len && tmp->profiles->len < CB_PROFILE_MAX_COUNT; i++) {
      JsonNode *elem = json_array_get_element(profiles_arr, i);
      if (elem == NULL || !JSON_NODE_HOLDS_OBJECT(elem))
        continue;

      JsonObject *p_obj = json_node_get_object(elem);
      const char *raw_name = json_object_get_safe_string(p_obj, "name");
      g_autofree char *unique_name =
        cb_app_config_make_unique_profile_name(tmp, raw_name ? raw_name : "Profile");

      CbProfile *prof = cb_profile_new(unique_name, NULL);
      JsonObject *mapping_obj = json_object_get_safe_object(p_obj, "mapping");
      if (mapping_obj != NULL)
        deserialize_mapping_object(mapping_obj, &prof->mapping);

      g_ptr_array_add(tmp->profiles, prof);
    }

    if (tmp->profiles->len > 0) {
      loaded_v2_profiles = true;
      const char *active_name = json_object_get_safe_string(root_obj, "active_profile");
      size_t active_idx = 0;
      if (active_name != NULL &&
          cb_app_config_find_profile_by_name(tmp, active_name, &active_idx)) {
        tmp->active_profile_idx = active_idx;
      } else {
        tmp->active_profile_idx = 0;
      }
    } else {
      /* Restore default profile before checking legacy fallback */
      g_ptr_array_add(tmp->profiles, cb_profile_new(CB_PROFILE_DEFAULT_NAME, NULL));
      tmp->active_profile_idx = 0;
    }
  }

  /* v1 legacy migration: single root "mapping" object -> "Default" profile */
  if (!loaded_v2_profiles) {
    JsonObject *mapping_obj = json_object_get_safe_object(root_obj, "mapping");
    if (mapping_obj != NULL)
      deserialize_mapping_object(mapping_obj, cb_app_config_get_active_mapping(tmp));
  }

  /* Commit parsed config cleanly by swapping profiles array */
  GPtrArray *old_profiles = cfg->profiles;
  cfg->profiles = g_steal_pointer(&tmp->profiles);
  cfg->active_profile_idx = tmp->active_profile_idx;
  cfg->run_in_background = tmp->run_in_background;
  cfg->vibration_enabled = tmp->vibration_enabled;
  cfg->vibration_intensity = tmp->vibration_intensity;
  cfg->vibration_system_feedback = tmp->vibration_system_feedback;
  cb_app_config_set_portal_restore_token(cfg, tmp->portal_restore_token);
  g_clear_pointer(&old_profiles, g_ptr_array_unref);

  return true;
}

static char *
derive_profile_name_from_path(const char *path)
{
  g_autofree char *base = g_path_get_basename(path);
  if (base == NULL || *base == '\0')
    return g_strdup("Imported Profile");

  size_t len = strlen(base);
  if (len > 5 && g_ascii_strcasecmp(base + len - 5, ".json") == 0)
    base[len - 5] = '\0';

  g_autofree char *norm = normalize_profile_name(base, true);
  if (norm == NULL)
    return g_strdup("Imported Profile");

  return g_steal_pointer(&norm);
}

bool
cb_app_config_import_profile_from_file(CbAppConfig *cfg,
                                       const char *path,
                                       size_t *out_index,
                                       GError **error)
{
  g_return_val_if_fail(cfg != NULL && cfg->profiles != NULL, false);
  g_return_val_if_fail(path != NULL && *path != '\0', false);

  if (cfg->profiles->len >= CB_PROFILE_MAX_COUNT) {
    g_set_error(error,
                G_FILE_ERROR,
                G_FILE_ERROR_NOSPC,
                "Maximum number of profiles (%d) reached",
                CB_PROFILE_MAX_COUNT);
    return false;
  }

  g_autoptr(JsonParser) parser = json_parser_new();
  if (!json_parser_load_from_file(parser, path, error))
    return false;

  JsonNode *root = json_parser_get_root(parser);
  if (root == NULL || !JSON_NODE_HOLDS_OBJECT(root)) {
    g_set_error_literal(error,
                        JSON_PARSER_ERROR,
                        JSON_PARSER_ERROR_INVALID_DATA,
                        "Profile file root must be a JSON object");
    return false;
  }

  JsonObject *root_obj = json_node_get_object(root);
  const char *fmt = json_object_get_safe_string(root_obj, "format");
  if (g_strcmp0(fmt, CB_PROFILE_EXPORT_FORMAT) != 0) {
    g_set_error_literal(error,
                        JSON_PARSER_ERROR,
                        JSON_PARSER_ERROR_INVALID_DATA,
                        "Not a valid Controllerboard profile file");
    return false;
  }

  JsonObject *mapping_obj = json_object_get_safe_object(root_obj, "mapping");
  if (mapping_obj == NULL) {
    g_set_error_literal(error,
                        JSON_PARSER_ERROR,
                        JSON_PARSER_ERROR_INVALID_DATA,
                        "Profile file is missing a valid mapping object");
    return false;
  }

  const char *raw_name = json_object_get_safe_string(root_obj, "name");
  g_autofree char *base_name = normalize_profile_name(raw_name, true);
  if (base_name == NULL)
    base_name = derive_profile_name_from_path(path);

  g_autofree char *unique_name =
    cb_app_config_make_unique_profile_name(cfg, base_name);

  CbProfile *prof = cb_profile_new(unique_name, NULL);
  deserialize_mapping_object(mapping_obj, &prof->mapping);
  g_ptr_array_add(cfg->profiles, prof);

  if (out_index != NULL)
    *out_index = cfg->profiles->len - 1;
  return true;
}
