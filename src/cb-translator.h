#pragma once

#include "cb-input-processor.h"
#include "cb-mapping.h"

#include <stdbool.h>
#include <stdint.h>

#define CB_TAP_PULSE_SEC 0.025 /* 25 ms one-shot pulse for Single Tap keys/buttons */
#define CB_SLOT_MAX_HELD CB_MACRO_MAX_STEPS

typedef struct {
  void (*send_key)(void *user_data, uint32_t evdev_keycode, bool pressed);
  void (*send_mouse_button)(void *user_data, uint32_t evdev_button, bool pressed);
  void (*send_pointer_motion)(void *user_data, double dx, double dy);
  void (*send_scroll)(void *user_data, CbScrollDir dir, int steps);
  void (*send_scroll_delta)(void *user_data, double dx, double dy);
  void (*send_scroll_stop)(void *user_data, bool stop_x, bool stop_y, bool cancel);
} CbInputSink;

typedef void (*CbHapticCallback)(void *user_data,
                                 CbHapticStrength strength,
                                 CbHapticPattern pattern);

typedef struct {
  uint32_t code;
  bool is_mouse;
} CbSlotOutput;

typedef struct {
  CbInputSink sink;
  void *sink_user_data;

  CbHapticCallback haptic_cb;
  void *haptic_user_data;

  bool prev_active[CB_INPUT_COUNT];
  bool latched[CB_INPUT_COUNT];
  CbAction held_actions[CB_INPUT_COUNT];

  /* Unified per-slot LIFO output stack for refcounted keys & mouse buttons */
  CbSlotOutput slot_outputs[CB_INPUT_COUNT][CB_SLOT_MAX_HELD];
  uint8_t slot_output_count[CB_INPUT_COUNT];

  /* Long Press wait state */
  bool hold_wait_active[CB_INPUT_COUNT];
  double hold_wait_rem[CB_INPUT_COUNT];
  CbAction pending_press[CB_INPUT_COUNT];
  CbAction pending_hold[CB_INPUT_COUNT];

  /* Macro runner state */
  bool macro_running[CB_INPUT_COUNT];
  bool macro_loop[CB_INPUT_COUNT];
  uint8_t macro_step_idx[CB_INPUT_COUNT];
  double macro_wait_rem[CB_INPUT_COUNT];
  double macro_cycle_elapsed[CB_INPUT_COUNT];
  bool macro_tap_releasing[CB_INPUT_COUNT];
  bool macro_tap_is_mouse[CB_INPUT_COUNT];
  uint32_t macro_tap_code[CB_INPUT_COUNT];

  double scroll_delay_rem[CB_INPUT_COUNT];
  double scroll_accum[CB_INPUT_COUNT];
  double pulse_remaining[CB_INPUT_COUNT];

  double mouse_vx;
  double mouse_vy;
  double scroll_vx;
  double scroll_vy;
  bool smooth_scroll_active_x;
  bool smooth_scroll_active_y;
} CbTranslator;

void cb_translator_init(CbTranslator *self,
                        const CbInputSink *sink,
                        void *sink_user_data);
void cb_translator_set_haptic_callback(CbTranslator *self,
                                       CbHapticCallback cb,
                                       void *user_data);

/**
 * Process a new logical input state snapshot against the active mapping,
 * emitting press/release events (with refcounting for shared keys/buttons,
 * Long Press discrimination, Combos, Macros, Single Tap pulses, and Toggle
 * latching) and updating continuous pointer velocity.
 */
void cb_translator_update(CbTranslator *self,
                          const CbMappingConfig *mapping,
                          const CbProcessedInputState *state);

/**
 * Advance time-based outputs (Single Tap pulses, Macro stepping, smooth
 * analog-stick pointer motion, delayed scroll repeat, and Long Press timers).
 * dt_sec is clamped to [0.0, 0.05].
 */
void cb_translator_tick(CbTranslator *self,
                        double dt_sec,
                        const CbMappingConfig *mapping);

/**
 * Release every currently held or latched virtual keyboard key and mouse button
 * cleanly, and clear hold-wait, macro, scroll, and velocity state.
 */
void cb_translator_release_all(CbTranslator *self);

/**
 * Clear internal state without emitting events (used when the server/compositor
 * has already reset virtual input state, e.g. on EI pause/disconnect).
 */
void cb_translator_reset_state(CbTranslator *self);

/**
 * Synchronize prev_active[] from state without emitting any presses (used when
 * resuming translation after a temporary pause such as the binding dialog).
 */
void cb_translator_sync_without_emitting(CbTranslator *self,
                                         const CbProcessedInputState *state);

/**
 * Return true if the translator currently has any time-dependent work pending
 * (Single Tap pulses, running Macros, continuous mouse/scroll velocity or
 * active smooth-scroll stop, delayed scroll repeat, or Long Press hold waits).
 */
bool cb_translator_needs_tick(const CbTranslator *self);

/**
 * Copy currently latched Toggle input flags into out_latched[CB_INPUT_COUNT].
 */
void cb_translator_get_latched(const CbTranslator *self,
                               bool out_latched[CB_INPUT_COUNT]);
