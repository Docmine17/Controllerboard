#include "cb-translator.h"

#include <glib.h>
#include <math.h>
#include <string.h>

#define CB_MAX_TICK_DT_SEC 0.05
#define CB_TIMER_EPSILON   1e-9

static int
count_held_key(const CbTranslator *self, uint32_t keycode)
{
  int count = 0;
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->held_actions[i].type == CB_ACTION_KEY &&
        self->held_actions[i].data.keycode == keycode) {
      count++;
    }
  }
  return count;
}

static int
count_held_mouse_button(const CbTranslator *self, uint32_t button)
{
  int count = 0;
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->held_actions[i].type == CB_ACTION_MOUSE_BUTTON &&
        self->held_actions[i].data.mouse_button == button) {
      count++;
    }
  }
  return count;
}

static void
release_slot(CbTranslator *self, CbInputId input)
{
  CbAction prev_act = self->held_actions[input];
  self->held_actions[input] = cb_action_none();
  self->scroll_delay_rem[input] = 0.0;
  self->scroll_accum[input] = 0.0;
  self->pulse_remaining[input] = 0.0;

  switch (prev_act.type) {
    case CB_ACTION_KEY:
      if (count_held_key(self, prev_act.data.keycode) == 0 &&
          self->sink.send_key != NULL) {
        self->sink.send_key(self->sink_user_data, prev_act.data.keycode, false);
      }
      break;

    case CB_ACTION_MOUSE_BUTTON:
      if (count_held_mouse_button(self, prev_act.data.mouse_button) == 0 &&
          self->sink.send_mouse_button != NULL) {
        self->sink.send_mouse_button(self->sink_user_data,
                                     prev_act.data.mouse_button,
                                     false);
      }
      break;

    case CB_ACTION_SCROLL:
    case CB_ACTION_NONE:
    default:
      break;
  }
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
press_slot(CbTranslator *self,
           CbInputId input,
           const CbAction *action,
           const CbMappingConfig *mapping)
{
  if (action == NULL || action->type == CB_ACTION_NONE || !cb_action_is_valid(action))
    return;

  switch (action->type) {
    case CB_ACTION_KEY: {
      bool was_up = (count_held_key(self, action->data.keycode) == 0);
      self->held_actions[input] = *action;
      self->pulse_remaining[input] = action->no_repeat ? CB_TAP_PULSE_SEC : 0.0;
      if (was_up && self->sink.send_key != NULL)
        self->sink.send_key(self->sink_user_data, action->data.keycode, true);
      break;
    }

    case CB_ACTION_MOUSE_BUTTON: {
      bool was_up = (count_held_mouse_button(self, action->data.mouse_button) == 0);
      self->held_actions[input] = *action;
      self->pulse_remaining[input] = action->no_repeat ? CB_TAP_PULSE_SEC : 0.0;
      if (was_up && self->sink.send_mouse_button != NULL) {
        self->sink.send_mouse_button(self->sink_user_data,
                                     action->data.mouse_button,
                                     true);
      }
      break;
    }

    case CB_ACTION_SCROLL:
      self->held_actions[input] = *action;
      self->scroll_delay_rem[input] = action->no_repeat
                                        ? 0.0
                                        : sanitized_scroll_delay_sec(mapping);
      self->scroll_accum[input] = 0.0;
      self->pulse_remaining[input] = 0.0;
      if (self->sink.send_scroll != NULL)
        self->sink.send_scroll(self->sink_user_data, action->data.scroll_dir, 1);
      break;

    case CB_ACTION_NONE:
    default:
      break;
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
    bool was_active = self->prev_active[i];
    bool is_active = state->active[i];

    if (was_active && !is_active) {
      /* Leave active one-shot pulses running to completion; avoid double-release */
      if (self->pulse_remaining[i] <= 0.0 &&
          self->held_actions[i].type != CB_ACTION_NONE) {
        release_slot(self, (CbInputId)i);
      }
    } else if (!was_active && is_active) {
      /* Finish any previous still-pulsing slot before re-pressing on rapid re-tap */
      if (self->held_actions[i].type != CB_ACTION_NONE)
        release_slot(self, (CbInputId)i);

      if (cb_mapping_config_is_input_active(mapping, (CbInputId)i)) {
        const CbAction *act = cb_mapping_config_get_binding(mapping, (CbInputId)i);
        press_slot(self, (CbInputId)i, act, mapping);
      }
    }

    self->prev_active[i] = is_active;
  }

  self->mouse_vx = isfinite(state->mouse_vx) ? state->mouse_vx : 0.0;
  self->mouse_vy = isfinite(state->mouse_vy) ? state->mouse_vy : 0.0;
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

  /* 1. Expire active one-shot no_repeat pulses */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->pulse_remaining[i] > 0.0) {
      self->pulse_remaining[i] -= dt;
      if (self->pulse_remaining[i] <= CB_TIMER_EPSILON) {
        self->pulse_remaining[i] = 0.0;
        release_slot(self, (CbInputId)i);
      }
    }
  }

  /* 2. Continuous analog-stick pointer movement */
  double dx = self->mouse_vx * dt;
  double dy = self->mouse_vy * dt;
  if ((fabs(dx) > 1e-4 || fabs(dy) > 1e-4) && self->sink.send_pointer_motion != NULL)
    self->sink.send_pointer_motion(self->sink_user_data, dx, dy);

  /* 3. Delayed scroll repeat (skipped when global scroll_rate == 0 or per-action no_repeat) */
  double rate = isfinite(mapping->scroll_rate)
                  ? CLAMP(mapping->scroll_rate, CB_SCROLL_RATE_MIN, CB_SCROLL_RATE_MAX)
                  : CB_SCROLL_RATE_DEFAULT;
  if (rate <= 0.0)
    return;

  double interval = 1.0 / rate;

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->held_actions[i].type != CB_ACTION_SCROLL ||
        self->held_actions[i].no_repeat) {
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

void
cb_translator_release_all(CbTranslator *self)
{
  g_return_if_fail(self != NULL);

  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    if (self->held_actions[i].type != CB_ACTION_NONE)
      release_slot(self, (CbInputId)i);
    self->prev_active[i] = false;
    self->scroll_delay_rem[i] = 0.0;
    self->scroll_accum[i] = 0.0;
    self->pulse_remaining[i] = 0.0;
  }

  self->mouse_vx = 0.0;
  self->mouse_vy = 0.0;
}

void
cb_translator_reset_state(CbTranslator *self)
{
  g_return_if_fail(self != NULL);

  memset(self->prev_active, 0, sizeof(self->prev_active));
  memset(self->held_actions, 0, sizeof(self->held_actions));
  memset(self->scroll_delay_rem, 0, sizeof(self->scroll_delay_rem));
  memset(self->scroll_accum, 0, sizeof(self->scroll_accum));
  memset(self->pulse_remaining, 0, sizeof(self->pulse_remaining));
  self->mouse_vx = 0.0;
  self->mouse_vy = 0.0;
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
}
