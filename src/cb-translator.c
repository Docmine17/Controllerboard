#include "cb-translator.h"

#include <glib.h>
#include <math.h>
#include <string.h>

#define CB_MAX_TICK_DT_SEC         0.05
#define CB_TIMER_EPSILON           1e-9
#define CB_MACRO_MAX_INSTANT_STEPS 64

static void
emit_output(const CbTranslator *self, bool is_mouse, uint32_t code, bool pressed)
{
  if (is_mouse) {
    if (self->sink.send_mouse_button != NULL)
      self->sink.send_mouse_button(self->sink_user_data, code, pressed);
  } else {
    if (self->sink.send_key != NULL)
      self->sink.send_key(self->sink_user_data, code, pressed);
  }
}

static int
find_slot_output(const CbTranslator *self, CbInputId slot, bool is_mouse, uint32_t code)
{
  uint8_t count = self->slot_output_count[slot];
  for (uint8_t i = 0; i < count; i++) {
    const CbSlotOutput *out = &self->slot_outputs[slot][i];
    if (out->is_mouse == is_mouse && out->code == code)
      return (int)i;
  }
  return -1;
}

static int
count_slots_holding_output(const CbTranslator *self, bool is_mouse, uint32_t code)
{
  int total = 0;
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (find_slot_output(self, (CbInputId)i, is_mouse, code) >= 0)
      total++;
  }
  return total;
}

static void
slot_press_output(CbTranslator *self, CbInputId slot, bool is_mouse, uint32_t code)
{
  /* Deduplicate within slot so repeated KEY_DOWN in a macro is idempotent */
  if (find_slot_output(self, slot, is_mouse, code) >= 0)
    return;

  /* Never emit an untracked press if stack is full */
  if (self->slot_output_count[slot] >= CB_SLOT_MAX_HELD)
    return;

  bool was_up = (count_slots_holding_output(self, is_mouse, code) == 0);
  uint8_t idx = self->slot_output_count[slot]++;
  self->slot_outputs[slot][idx].code = code;
  self->slot_outputs[slot][idx].is_mouse = is_mouse;

  if (was_up)
    emit_output(self, is_mouse, code, true);
}

static void
slot_release_output(CbTranslator *self, CbInputId slot, bool is_mouse, uint32_t code)
{
  /* Ignore stray KEY_UP / MOUSE_UP for outputs not held by this slot */
  int idx = find_slot_output(self, slot, is_mouse, code);
  if (idx < 0)
    return;

  uint8_t last = --self->slot_output_count[slot];
  for (uint8_t i = (uint8_t)idx; i < last; i++)
    self->slot_outputs[slot][i] = self->slot_outputs[slot][i + 1];

  if (count_slots_holding_output(self, is_mouse, code) == 0)
    emit_output(self, is_mouse, code, false);
}

static void
slot_release_all_outputs(CbTranslator *self, CbInputId slot)
{
  /* True cross-device LIFO release (e.g. LShift+LMB releases LMB before LShift) */
  while (self->slot_output_count[slot] > 0) {
    uint8_t idx = --self->slot_output_count[slot];
    CbSlotOutput out = self->slot_outputs[slot][idx];
    if (count_slots_holding_output(self, out.is_mouse, out.code) == 0)
      emit_output(self, out.is_mouse, out.code, false);
  }
}

static void
clear_hold_wait(CbTranslator *self, CbInputId input)
{
  self->hold_wait_active[input] = false;
  self->hold_wait_rem[input] = 0.0;
  self->pending_press[input] = cb_action_none();
  self->pending_hold[input] = cb_action_none();
}

static void
clear_macro_state(CbTranslator *self, CbInputId input)
{
  self->macro_running[input] = false;
  self->macro_loop[input] = false;
  self->macro_step_idx[input] = 0;
  self->macro_wait_rem[input] = 0.0;
  self->macro_cycle_elapsed[input] = 0.0;
  self->macro_tap_releasing[input] = false;
  self->macro_tap_is_mouse[input] = false;
  self->macro_tap_code[input] = 0;
}

static void
release_slot(CbTranslator *self, CbInputId input)
{
  self->held_actions[input] = cb_action_none();
  self->latched[input] = false;
  self->scroll_delay_rem[input] = 0.0;
  self->scroll_accum[input] = 0.0;
  self->pulse_remaining[input] = 0.0;
  clear_hold_wait(self, input);
  clear_macro_state(self, input);
  slot_release_all_outputs(self, input);
}

static double
sanitized_scroll_delay_sec(const CbMappingConfig *mapping)
{
  double ms = (mapping != NULL && isfinite(mapping->scroll_repeat_delay_ms))
                ? CLAMP(mapping->scroll_repeat_delay_ms,
                        CB_SCROLL_DELAY_MIN,
                        CB_SCROLL_DELAY_MAX)
                : CB_SCROLL_DELAY_DEFAULT;
  return ms / 1000.0;
}

static void
advance_macro_slot(CbTranslator *self, CbInputId input, double dt)
{
  if (!self->macro_running[input] ||
      self->held_actions[input].type != CB_ACTION_MACRO) {
    return;
  }

  const CbMacroData *macro = &self->held_actions[input].data.macro;
  if (macro->count == 0 || macro->count > CB_MACRO_MAX_STEPS) {
    release_slot(self, input);
    return;
  }

  double rem_dt = dt;
  int instant_steps = 0;

  while (self->macro_running[input]) {
    if (self->macro_wait_rem[input] > 0.0) {
      bool in_cooldown = (self->macro_step_idx[input] == 0 &&
                          !self->macro_tap_releasing[input]);
      if (rem_dt + CB_TIMER_EPSILON < self->macro_wait_rem[input]) {
        self->macro_wait_rem[input] -= rem_dt;
        if (!in_cooldown)
          self->macro_cycle_elapsed[input] += rem_dt;
        return;
      }
      double consumed = self->macro_wait_rem[input];
      rem_dt = fmax(0.0, rem_dt - consumed);
      if (!in_cooldown)
        self->macro_cycle_elapsed[input] += consumed;
      self->macro_wait_rem[input] = 0.0;
    }

    if (self->macro_tap_releasing[input]) {
      slot_release_output(self,
                          input,
                          self->macro_tap_is_mouse[input],
                          self->macro_tap_code[input]);
      self->macro_tap_releasing[input] = false;
      self->macro_step_idx[input]++;
    }

    if (self->macro_step_idx[input] >= macro->count) {
      /* Clean cycle boundary: release any KEY_DOWN/MOUSE_DOWN left open */
      slot_release_all_outputs(self, input);

      if (!self->macro_loop[input]) {
        release_slot(self, input);
        return;
      }

      double elapsed = self->macro_cycle_elapsed[input];
      self->macro_step_idx[input] = 0;
      self->macro_cycle_elapsed[input] = 0.0;

      /* Prevent 0 ms looping macro floods on press or within a single tick */
      if (elapsed + CB_TIMER_EPSILON < CB_TAP_PULSE_SEC) {
        self->macro_wait_rem[input] = CB_TAP_PULSE_SEC - elapsed;
        return;
      }

      if (++instant_steps >= CB_MACRO_MAX_INSTANT_STEPS)
        return;
      continue;
    }

    if (instant_steps >= CB_MACRO_MAX_INSTANT_STEPS)
      return;

    const CbMacroStep *step = &macro->steps[self->macro_step_idx[input]];
    switch ((CbMacroStepType)step->type) {
      case CB_MACRO_STEP_KEY_DOWN:
        slot_press_output(self, input, false, step->code);
        self->macro_step_idx[input]++;
        instant_steps++;
        break;

      case CB_MACRO_STEP_KEY_UP:
        slot_release_output(self, input, false, step->code);
        self->macro_step_idx[input]++;
        instant_steps++;
        break;

      case CB_MACRO_STEP_MOUSE_DOWN:
        slot_press_output(self, input, true, step->code);
        self->macro_step_idx[input]++;
        instant_steps++;
        break;

      case CB_MACRO_STEP_MOUSE_UP:
        slot_release_output(self, input, true, step->code);
        self->macro_step_idx[input]++;
        instant_steps++;
        break;

      case CB_MACRO_STEP_SCROLL:
        if (self->sink.send_scroll != NULL)
          self->sink.send_scroll(self->sink_user_data, (CbScrollDir)step->scroll_dir, 1);
        self->macro_step_idx[input]++;
        instant_steps++;
        break;

      case CB_MACRO_STEP_KEY_TAP:
        slot_press_output(self, input, false, step->code);
        self->macro_tap_releasing[input] = true;
        self->macro_tap_is_mouse[input] = false;
        self->macro_tap_code[input] = step->code;
        self->macro_wait_rem[input] = CB_TAP_PULSE_SEC;
        if (rem_dt <= CB_TIMER_EPSILON)
          return;
        break;

      case CB_MACRO_STEP_MOUSE_TAP:
        slot_press_output(self, input, true, step->code);
        self->macro_tap_releasing[input] = true;
        self->macro_tap_is_mouse[input] = true;
        self->macro_tap_code[input] = step->code;
        self->macro_wait_rem[input] = CB_TAP_PULSE_SEC;
        if (rem_dt <= CB_TIMER_EPSILON)
          return;
        break;

      case CB_MACRO_STEP_DELAY:
        self->macro_wait_rem[input] = (double)step->delay_ms / 1000.0;
        self->macro_step_idx[input]++;
        if (rem_dt <= CB_TIMER_EPSILON)
          return;
        break;

      default:
        self->macro_step_idx[input]++;
        instant_steps++;
        break;
    }
  }
}

static void
emit_haptic(const CbTranslator *self,
            CbHapticStrength strength,
            CbHapticPattern pattern)
{
  if (strength == CB_HAPTIC_OFF || self->haptic_cb == NULL)
    return;
  self->haptic_cb(self->haptic_user_data, strength, pattern);
}

static void
press_slot(CbTranslator *self,
           CbInputId input,
           const CbAction *action,
           const CbMappingConfig *mapping,
           bool triggered_on_release,
           bool is_long_press)
{
  if (action == NULL || action->type == CB_ACTION_NONE || !cb_action_is_valid(action))
    return;

  /* Capture haptic & mode before the switch so 0-ms one-shot macros that
   * complete synchronously inside advance_macro_slot() still trigger feedback. */
  CbHapticStrength haptic = action->haptic;
  CbActionMode mode = action->mode;

  bool toggle = (mode == CB_ACTION_MODE_TOGGLE);
  bool single_tap = (mode == CB_ACTION_MODE_SINGLE_TAP);
  bool oneshot = single_tap || (triggered_on_release && !toggle);

  switch (action->type) {
    case CB_ACTION_KEY:
      self->held_actions[input] = *action;
      self->latched[input] = toggle;
      self->pulse_remaining[input] = oneshot ? CB_TAP_PULSE_SEC : 0.0;
      slot_press_output(self, input, false, action->data.keycode);
      break;

    case CB_ACTION_MOUSE_BUTTON:
      self->held_actions[input] = *action;
      self->latched[input] = toggle;
      self->pulse_remaining[input] = oneshot ? CB_TAP_PULSE_SEC : 0.0;
      slot_press_output(self, input, true, action->data.mouse_button);
      break;

    case CB_ACTION_COMBO:
      self->held_actions[input] = *action;
      self->latched[input] = toggle;
      self->pulse_remaining[input] = oneshot ? CB_TAP_PULSE_SEC : 0.0;
      for (uint8_t i = 0; i < action->data.combo.count; i++) {
        const CbComboItem *it = &action->data.combo.items[i];
        slot_press_output(self,
                          input,
                          it->kind == CB_COMBO_ITEM_MOUSE_BUTTON,
                          it->code);
      }
      break;

    case CB_ACTION_SCROLL:
      if (self->sink.send_scroll != NULL)
        self->sink.send_scroll(self->sink_user_data, action->data.scroll_dir, 1);

      /* One-shot scroll (Single Tap, or Default fired on release after hold_wait)
       * emits its single step immediately and does not stay held. */
      if (!oneshot) {
        self->held_actions[input] = *action;
        self->latched[input] = toggle;
        self->scroll_delay_rem[input] = sanitized_scroll_delay_sec(mapping);
        self->scroll_accum[input] = 0.0;
        self->pulse_remaining[input] = 0.0;
      }
      break;

    case CB_ACTION_MACRO:
      self->held_actions[input] = *action;
      self->latched[input] = toggle;
      self->pulse_remaining[input] = 0.0;
      clear_macro_state(self, input);
      self->macro_running[input] = true;
      self->macro_loop[input] = !oneshot;
      advance_macro_slot(self, input, 0.0);
      break;

    case CB_ACTION_NONE:
    default:
      return;
  }

  if (haptic != CB_HAPTIC_OFF) {
    CbHapticPattern pat = CB_HAPTIC_PATTERN_PRESS;
    if (toggle)
      pat = CB_HAPTIC_PATTERN_TOGGLE_ON;
    else if (is_long_press)
      pat = CB_HAPTIC_PATTERN_LONG_PRESS;
    emit_haptic(self, haptic, pat);
  }
}

void
cb_translator_init(CbTranslator *self,
                   const CbInputSink *sink,
                   void *sink_user_data)
{
  g_return_if_fail(self != NULL);

  memset(self, 0, sizeof(*self));
  if (sink != NULL)
    self->sink = *sink;
  self->sink_user_data = sink_user_data;
}

void
cb_translator_set_haptic_callback(CbTranslator *self,
                                  CbHapticCallback cb,
                                  void *user_data)
{
  g_return_if_fail(self != NULL);
  self->haptic_cb = cb;
  self->haptic_user_data = user_data;
}

void
cb_translator_update(CbTranslator *self,
                     const CbMappingConfig *mapping,
                     const CbProcessedInputState *state)
{
  g_return_if_fail(self != NULL);
  g_return_if_fail(mapping != NULL);

  if (state == NULL) {
    cb_translator_release_all(self);
    return;
  }

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    CbInputId id = (CbInputId)i;

    /* If an input became inactive (e.g. stick switched to Mouse mode), cancel
     * any pending hold_wait and release held/latched outputs without firing Press. */
    if (!cb_mapping_config_is_input_active(mapping, id)) {
      if (self->hold_wait_active[i] ||
          self->held_actions[i].type != CB_ACTION_NONE ||
          self->latched[i] ||
          self->macro_running[i] ||
          self->slot_output_count[i] > 0) {
        release_slot(self, id);
      }
      self->prev_active[i] = false;
      continue;
    }

    bool was_active = self->prev_active[i];
    bool is_active = state->active[i];

    if (was_active && !is_active) {
      if (self->hold_wait_active[i]) {
        /* Released before hold delay expired -> execute snapshotted Press action */
        CbAction press_act = self->pending_press[i];
        clear_hold_wait(self, id);
        press_slot(self, id, &press_act, mapping, true, false);
      } else {
        /* Latched Toggles, Single Tap pulses, and one-shot Macros run until
         * unlatched / completed without premature release. */
        bool oneshot_macro = (self->macro_running[i] && !self->macro_loop[i]);
        if (!self->latched[i] &&
            self->pulse_remaining[i] <= 0.0 &&
            !oneshot_macro &&
            self->held_actions[i].type != CB_ACTION_NONE) {
          release_slot(self, id);
        }
      }
    } else if (!was_active && is_active) {
      if (self->latched[i]) {
        /* Second press unlatches / stops the toggled action */
        CbHapticStrength unlatch_haptic = self->held_actions[i].haptic;
        release_slot(self, id);
        if (unlatch_haptic != CB_HAPTIC_OFF)
          emit_haptic(self, unlatch_haptic, CB_HAPTIC_PATTERN_TOGGLE_OFF);
      } else {
        /* Abort any previous still-pulsing / one-shot macro before re-pressing */
        if (self->held_actions[i].type != CB_ACTION_NONE ||
            self->hold_wait_active[i] ||
            self->macro_running[i] ||
            self->slot_output_count[i] > 0) {
          release_slot(self, id);
        }

        const CbAction *press_act = cb_mapping_config_get_binding(mapping, id);
        const CbAction *hold_act = cb_mapping_config_get_hold_binding(mapping, id);

        if (hold_act != NULL &&
            hold_act->type != CB_ACTION_NONE &&
            cb_action_is_valid(hold_act)) {
          self->hold_wait_active[i] = true;
          self->hold_wait_rem[i] =
            cb_mapping_config_get_effective_hold_delay_ms(mapping, id) / 1000.0;
          self->pending_press[i] = (press_act != NULL) ? *press_act : cb_action_none();
          self->pending_hold[i] = *hold_act;
        } else {
          press_slot(self, id, press_act, mapping, false, false);
        }
      }
    }

    self->prev_active[i] = is_active;
  }

  self->mouse_vx = isfinite(state->mouse_vx) ? state->mouse_vx : 0.0;
  self->mouse_vy = isfinite(state->mouse_vy) ? state->mouse_vy : 0.0;
  self->scroll_vx = isfinite(state->scroll_vx) ? state->scroll_vx : 0.0;
  self->scroll_vy = isfinite(state->scroll_vy) ? state->scroll_vy : 0.0;

  /* Immediate relative pointer delta (e.g. Trackpad Mouse finger movement) */
  double pdx = isfinite(state->pointer_dx) ? state->pointer_dx : 0.0;
  double pdy = isfinite(state->pointer_dy) ? state->pointer_dy : 0.0;
  if ((fabs(pdx) > 1e-4 || fabs(pdy) > 1e-4) &&
      self->sink.send_pointer_motion != NULL) {
    self->sink.send_pointer_motion(self->sink_user_data, pdx, pdy);
  }
}

void
cb_translator_tick(CbTranslator *self,
                   double dt_sec,
                   const CbMappingConfig *mapping)
{
  g_return_if_fail(self != NULL);
  g_return_if_fail(mapping != NULL);

  if (!isfinite(dt_sec) || dt_sec <= 0.0)
    return;

  double dt = CLAMP(dt_sec, 0.0, CB_MAX_TICK_DT_SEC);

  /* 1. Expire already-active Single Tap pulses */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->pulse_remaining[i] > 0.0) {
      self->pulse_remaining[i] -= dt;
      if (self->pulse_remaining[i] <= CB_TIMER_EPSILON) {
        self->pulse_remaining[i] = 0.0;
        release_slot(self, (CbInputId)i);
      }
    }
  }

  /* 2. Advance already-running Macros */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->macro_running[i])
      advance_macro_slot(self, (CbInputId)i, dt);
  }

  /* 3. Continuous analog-stick pointer movement */
  double dx = self->mouse_vx * dt;
  double dy = self->mouse_vy * dt;
  if ((fabs(dx) > 1e-4 || fabs(dy) > 1e-4) && self->sink.send_pointer_motion != NULL)
    self->sink.send_pointer_motion(self->sink_user_data, dx, dy);

  /* 3b. Continuous analog-stick precision scroll (smooth X/Y delta + stop) */
  double sdx = self->scroll_vx * dt;
  double sdy = self->scroll_vy * dt;
  bool emit_sx = fabs(sdx) > 1e-4;
  bool emit_sy = fabs(sdy) > 1e-4;
  if (emit_sx || emit_sy) {
    if (self->sink.send_scroll_delta != NULL) {
      self->sink.send_scroll_delta(self->sink_user_data,
                                   emit_sx ? sdx : 0.0,
                                   emit_sy ? sdy : 0.0);
    }
    if (emit_sx)
      self->smooth_scroll_active_x = true;
    if (emit_sy)
      self->smooth_scroll_active_y = true;
  }

  /* Stop only when velocity itself drops to zero (never on tiny dt while tilted) */
  bool stop_sx = self->smooth_scroll_active_x && fabs(self->scroll_vx) <= 1e-4;
  bool stop_sy = self->smooth_scroll_active_y && fabs(self->scroll_vy) <= 1e-4;
  if (stop_sx || stop_sy) {
    if (stop_sx)
      self->smooth_scroll_active_x = false;
    if (stop_sy)
      self->smooth_scroll_active_y = false;
    if (self->sink.send_scroll_stop != NULL)
      self->sink.send_scroll_stop(self->sink_user_data, stop_sx, stop_sy, false);
  }

  /* 4. Delayed scroll repeat (Default and latched Toggle; never Single Tap or rate == 0) */
  double rate = isfinite(mapping->scroll_rate)
                  ? CLAMP(mapping->scroll_rate, CB_SCROLL_RATE_MIN, CB_SCROLL_RATE_MAX)
                  : CB_SCROLL_RATE_DEFAULT;
  if (rate > 0.0) {
    double interval = 1.0 / rate;

    for (int i = 0; i < CB_INPUT_COUNT; i++) {
      if (self->held_actions[i].type != CB_ACTION_SCROLL ||
          self->held_actions[i].mode == CB_ACTION_MODE_SINGLE_TAP) {
        continue;
      }

      double rem_dt = dt;
      if (self->scroll_delay_rem[i] > 0.0) {
        if (rem_dt + CB_TIMER_EPSILON < self->scroll_delay_rem[i]) {
          self->scroll_delay_rem[i] -= rem_dt;
          continue;
        }
        rem_dt -= self->scroll_delay_rem[i];
        self->scroll_delay_rem[i] = 0.0;
        if (rem_dt < 0.0)
          rem_dt = 0.0;
      }

      self->scroll_accum[i] += rem_dt;
      if (self->scroll_accum[i] + CB_TIMER_EPSILON >= interval) {
        int steps = (int)floor((self->scroll_accum[i] + CB_TIMER_EPSILON) / interval);
        self->scroll_accum[i] = fmax(0.0, self->scroll_accum[i] - (double)steps * interval);
        if (steps > 0 && self->sink.send_scroll != NULL) {
          self->sink.send_scroll(self->sink_user_data,
                                 self->held_actions[i].data.scroll_dir,
                                 steps);
        }
      }
    }
  }

  /* 5. Advance Long Press timers LAST so newly triggered Hold actions do not
   * lose their first tick immediately in the same frame */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (!self->hold_wait_active[i])
      continue;

    self->hold_wait_rem[i] -= dt;
    if (self->hold_wait_rem[i] <= CB_TIMER_EPSILON) {
      CbAction hold_act = self->pending_hold[i];
      clear_hold_wait(self, (CbInputId)i);
      press_slot(self, (CbInputId)i, &hold_act, mapping, false, true);
    }
  }
}

void
cb_translator_release_all(CbTranslator *self)
{
  g_return_if_fail(self != NULL);

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    release_slot(self, (CbInputId)i);
    self->prev_active[i] = false;
  }

  if (self->smooth_scroll_active_x || self->smooth_scroll_active_y) {
    bool stop_x = self->smooth_scroll_active_x;
    bool stop_y = self->smooth_scroll_active_y;
    self->smooth_scroll_active_x = false;
    self->smooth_scroll_active_y = false;
    if (self->sink.send_scroll_stop != NULL)
      self->sink.send_scroll_stop(self->sink_user_data, stop_x, stop_y, true);
  }

  self->mouse_vx = 0.0;
  self->mouse_vy = 0.0;
  self->scroll_vx = 0.0;
  self->scroll_vy = 0.0;
}

void
cb_translator_reset_state(CbTranslator *self)
{
  g_return_if_fail(self != NULL);

  CbInputSink saved_sink = self->sink;
  void *saved_ud = self->sink_user_data;
  CbHapticCallback saved_haptic_cb = self->haptic_cb;
  void *saved_haptic_ud = self->haptic_user_data;
  memset(self, 0, sizeof(*self));
  self->sink = saved_sink;
  self->sink_user_data = saved_ud;
  self->haptic_cb = saved_haptic_cb;
  self->haptic_user_data = saved_haptic_ud;
}

void
cb_translator_sync_without_emitting(CbTranslator *self,
                                    const CbProcessedInputState *state)
{
  g_return_if_fail(self != NULL);

  cb_translator_reset_state(self);
  if (state == NULL)
    return;

  for (int i = 0; i < CB_INPUT_COUNT; i++)
    self->prev_active[i] = state->active[i];

  self->mouse_vx = isfinite(state->mouse_vx) ? state->mouse_vx : 0.0;
  self->mouse_vy = isfinite(state->mouse_vy) ? state->mouse_vy : 0.0;
  self->scroll_vx = isfinite(state->scroll_vx) ? state->scroll_vx : 0.0;
  self->scroll_vy = isfinite(state->scroll_vy) ? state->scroll_vy : 0.0;
}

bool
cb_translator_needs_tick(const CbTranslator *self)
{
  if (self == NULL)
    return false;

  if (fabs(self->mouse_vx) > 1e-4 || fabs(self->mouse_vy) > 1e-4)
    return true;

  if (fabs(self->scroll_vx) > 1e-4 || fabs(self->scroll_vy) > 1e-4 ||
      self->smooth_scroll_active_x || self->smooth_scroll_active_y) {
    return true;
  }

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->pulse_remaining[i] > 0.0 ||
        self->macro_running[i] ||
        self->hold_wait_active[i] ||
        (self->held_actions[i].type == CB_ACTION_SCROLL &&
         self->held_actions[i].mode != CB_ACTION_MODE_SINGLE_TAP)) {
      return true;
    }
  }

  return false;
}

void
cb_translator_get_latched(const CbTranslator *self,
                          bool out_latched[CB_INPUT_COUNT])
{
  g_return_if_fail(self != NULL);
  g_return_if_fail(out_latched != NULL);
  memcpy(out_latched, self->latched, sizeof(self->latched));
}
