#include "cb-translator.h"

#include <glib.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>

typedef enum {
  MOCK_EV_KEY = 0,
  MOCK_EV_MOUSE_BTN,
  MOCK_EV_MOTION,
  MOCK_EV_SCROLL,
  MOCK_EV_SCROLL_DELTA,
  MOCK_EV_SCROLL_STOP,
  MOCK_EV_HAPTIC,
} MockEventKind;

typedef struct {
  MockEventKind kind;
  uint32_t code;
  bool pressed;
  double dx;
  double dy;
  CbScrollDir scroll_dir;
  int scroll_steps;
  bool stop_x;
  bool stop_y;
  bool cancel;
  CbHapticStrength haptic_strength;
  CbHapticPattern haptic_pattern;
} MockEvent;

typedef struct {
  MockEvent events[256];
  size_t count;
} MockRecorder;

static void
rec_key(void *user_data, uint32_t code, bool pressed)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_KEY,
    .code = code,
    .pressed = pressed,
  };
}

static void
rec_mouse_btn(void *user_data, uint32_t btn, bool pressed)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_MOUSE_BTN,
    .code = btn,
    .pressed = pressed,
  };
}

static void
rec_motion(void *user_data, double dx, double dy)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_MOTION,
    .dx = dx,
    .dy = dy,
  };
}

static void
rec_scroll(void *user_data, CbScrollDir dir, int steps)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_SCROLL,
    .scroll_dir = dir,
    .scroll_steps = steps,
  };
}

static void
rec_scroll_delta(void *user_data, double dx, double dy)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_SCROLL_DELTA,
    .dx = dx,
    .dy = dy,
  };
}

static void
rec_scroll_stop(void *user_data, bool stop_x, bool stop_y, bool cancel)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_SCROLL_STOP,
    .stop_x = stop_x,
    .stop_y = stop_y,
    .cancel = cancel,
  };
}

static void
rec_haptic(void *user_data, CbHapticStrength strength, CbHapticPattern pattern)
{
  MockRecorder *rec = user_data;
  g_assert_cmpuint(rec->count, <, G_N_ELEMENTS(rec->events));
  rec->events[rec->count++] = (MockEvent){
    .kind = MOCK_EV_HAPTIC,
    .haptic_strength = strength,
    .haptic_pattern = pattern,
  };
}

static const CbInputSink MOCK_SINK = {
  .send_key = rec_key,
  .send_mouse_button = rec_mouse_btn,
  .send_pointer_motion = rec_motion,
  .send_scroll = rec_scroll,
  .send_scroll_delta = rec_scroll_delta,
  .send_scroll_stop = rec_scroll_stop,
};

static void
test_basic_key_and_mouse_button(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, cb_action_key(KEY_SPACE)));
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_R2, cb_action_mouse_button(BTN_LEFT)));

  CbProcessedInputState st = {0};
  st.active[CB_INPUT_SOUTH] = true;
  st.active[CB_INPUT_R2] = true;
  cb_translator_update(&tr, &mapping, &st);

  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_KEY);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_SPACE);
  g_assert_true(rec.events[0].pressed);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_cmpuint(rec.events[1].code, ==, BTN_LEFT);
  g_assert_true(rec.events[1].pressed);

  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 3);
  g_assert_cmpint(rec.events[2].kind, ==, MOCK_EV_KEY);
  g_assert_cmpuint(rec.events[2].code, ==, KEY_SPACE);
  g_assert_false(rec.events[2].pressed);
}

static void
test_shared_key_refcounting(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, cb_action_key(KEY_SPACE)));
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_R1, cb_action_key(KEY_SPACE)));

  CbProcessedInputState st = {0};

  /* Press SOUTH -> 1 key down */
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_true(rec.events[0].pressed);

  /* Also press R1 (same key) -> no duplicate down */
  st.active[CB_INPUT_R1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Release SOUTH while R1 still held -> stays down */
  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Release R1 -> single key up */
  st.active[CB_INPUT_R1] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_SPACE);
  g_assert_false(rec.events[1].pressed);
}

static void
test_mid_hold_remap_safety(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_WEST, cb_action_key(KEY_W)));

  CbProcessedInputState st = {0};
  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_W);
  g_assert_true(rec.events[0].pressed);

  /* Remap WEST to KEY_E while WEST is still held */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_WEST, cb_action_key(KEY_E)));

  /* Release WEST -> MUST release original KEY_W, not KEY_E */
  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_W);
  g_assert_false(rec.events[1].pressed);
}

static void
test_scroll_repeat_delay_and_pointer_tick(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  cb_mapping_config_set_scroll_rate(&mapping, 10.0); /* 0.10s per step */
  cb_mapping_config_set_scroll_repeat_delay_ms(&mapping, 200.0); /* 0.20s initial delay */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_DPAD_UP, cb_action_scroll(CB_SCROLL_UP)));

  CbProcessedInputState st = {0};
  st.active[CB_INPUT_DPAD_UP] = true;
  st.mouse_vx = 1000.0;
  st.mouse_vy = -500.0;
  cb_translator_update(&tr, &mapping, &st);

  /* Immediate 1 scroll step on press */
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_SCROLL);
  g_assert_cmpint(rec.events[0].scroll_dir, ==, CB_SCROLL_UP);
  g_assert_cmpint(rec.events[0].scroll_steps, ==, 1);

  /* 150 ms quick tap (3 x 0.05s): motion fires, but NO second scroll yet! */
  for (int i = 0; i < 3; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 4); /* 1 scroll + 3 motion */
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_MOTION);
  g_assert_cmpfloat_with_epsilon(rec.events[1].dx, 50.0, 1e-4);
  g_assert_cmpfloat_with_epsilon(rec.events[1].dy, -25.0, 1e-4);

  /* Tick another 0.50s (clamped to 0.05s) -> reaches 200ms delay (still 0 accum) */
  cb_translator_tick(&tr, 0.50, &mapping);
  g_assert_cmpuint(rec.count, ==, 5); /* +1 motion */
  g_assert_cmpfloat_with_epsilon(rec.events[4].dx, 50.0, 1e-4);

  /* Tick 2 x 0.05s (= 0.10s past delay) -> emits 1 repeated scroll step */
  cb_translator_tick(&tr, 0.05, &mapping);
  cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 8); /* +2 motion + 1 scroll */
  g_assert_cmpint(rec.events[7].kind, ==, MOCK_EV_SCROLL);
  g_assert_cmpint(rec.events[7].scroll_steps, ==, 1);

  /* Idle tick produces zero events */
  st.active[CB_INPUT_DPAD_UP] = false;
  st.mouse_vx = 0.0;
  st.mouse_vy = 0.0;
  cb_translator_update(&tr, &mapping, &st);
  size_t before_idle = rec.count;
  cb_translator_tick(&tr, 0.01, &mapping);
  g_assert_cmpuint(rec.count, ==, before_idle);
}

static void
test_no_repeat_scroll_and_zero_rate(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  cb_mapping_config_set_scroll_repeat_delay_ms(&mapping, 0.0);
  cb_mapping_config_set_scroll_rate(&mapping, 20.0);

  /* Per-action Single Tap -> strictly 1 step even when held 500 ms */
  CbAction nr_scroll = cb_action_scroll(CB_SCROLL_DOWN);
  nr_scroll.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_L1, nr_scroll));

  CbProcessedInputState st = {0};
  st.active[CB_INPUT_L1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);

  for (int i = 0; i < 10; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Global scroll_rate = 0.0 (no division-by-zero!) -> normal scroll also never repeats */
  st.active[CB_INPUT_L1] = false;
  cb_translator_update(&tr, &mapping, &st);
  cb_mapping_config_set_scroll_rate(&mapping, 0.0);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_R1, cb_action_scroll(CB_SCROLL_UP)));

  st.active[CB_INPUT_R1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);

  for (int i = 0; i < 10; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 2);
}

static void
test_no_repeat_single_tap_pulse(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);

  CbAction tap_e = cb_action_key(KEY_E);
  tap_e.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_NORTH, tap_e));
  /* Also bind SOUTH as normal hold KEY_E to verify mixed refcounting */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, cb_action_key(KEY_E)));

  CbAction tap_lmb = cb_action_mouse_button(BTN_LEFT);
  tap_lmb.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_EAST, tap_lmb));

  CbProcessedInputState st = {0};

  /* Press NORTH (no_repeat KEY_E) and hold it -> emits down, then auto-up at 25 ms
   * even across 5 x 0.005s ticks (tests IEEE-754 epsilon safety). */
  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_true(rec.events[0].pressed);

  for (int i = 0; i < 4; i++)
    cb_translator_tick(&tr, 0.005, &mapping);
  g_assert_cmpuint(rec.count, ==, 1); /* 20 ms -> still down */

  cb_translator_tick(&tr, 0.005, &mapping); /* 25 ms -> releases */
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_E);
  g_assert_false(rec.events[1].pressed);

  /* Physical release later must NOT double-release */
  st.active[CB_INPUT_NORTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);

  /* Rapid re-tap before 25 ms expires: press -> release at 8 ms -> re-press at 10 ms
   * must cleanly finish first pulse and emit second down! */
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 3);
  g_assert_true(rec.events[2].pressed);

  cb_translator_tick(&tr, 0.008, &mapping);
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 3); /* Pulse still active */

  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 5); /* Previous pulse up + new pulse down */
  g_assert_false(rec.events[3].pressed);
  g_assert_true(rec.events[4].pressed);

  /* release_all() immediately releases active pulse */
  cb_translator_release_all(&tr);
  g_assert_cmpuint(rec.count, ==, 6);
  g_assert_false(rec.events[5].pressed);

  /* Mixed refcounting: hold SOUTH (KEY_E) + tap NORTH (no_repeat KEY_E) ->
   * pulse expiry at 25 ms must NOT release KEY_E while SOUTH is still held. */
  memset(&st, 0, sizeof(st));
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 7);
  g_assert_true(rec.events[6].pressed);

  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 7); /* Already down */

  cb_translator_tick(&tr, 0.030, &mapping); /* NORTH pulse expires */
  g_assert_cmpuint(rec.count, ==, 7);       /* Still held by SOUTH */

  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 8);
  g_assert_false(rec.events[7].pressed);
}

static void
test_toggle_latch_mode(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  cb_mapping_config_set_scroll_repeat_delay_ms(&mapping, 100.0);
  cb_mapping_config_set_scroll_rate(&mapping, 10.0); /* 0.10s per step */

  CbAction toggle_shift = cb_action_key(KEY_LEFTSHIFT);
  toggle_shift.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_L3, toggle_shift));

  CbAction toggle_scroll = cb_action_scroll(CB_SCROLL_DOWN);
  toggle_scroll.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_R3, toggle_scroll));

  CbProcessedInputState st = {0};
  bool latched[CB_INPUT_COUNT] = {0};

  /* Tap L3 once -> KEY_LEFTSHIFT down, stays held after physical release */
  st.active[CB_INPUT_L3] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_LEFTSHIFT);
  g_assert_true(rec.events[0].pressed);

  cb_translator_get_latched(&tr, latched);
  g_assert_true(latched[CB_INPUT_L3]);

  st.active[CB_INPUT_L3] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* Still latched down */

  /* Tap L3 a second time -> unlatches and releases KEY_LEFTSHIFT */
  st.active[CB_INPUT_L3] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_LEFTSHIFT);
  g_assert_false(rec.events[1].pressed);

  cb_translator_get_latched(&tr, latched);
  g_assert_false(latched[CB_INPUT_L3]);

  st.active[CB_INPUT_L3] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);

  /* Toggle scroll on R3: tap once -> repeats while released; tap again -> stops */
  st.active[CB_INPUT_R3] = true;
  cb_translator_update(&tr, &mapping, &st);
  st.active[CB_INPUT_R3] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 3); /* Immediate step */

  /* Advance 200 ms (100ms delay + 100ms interval) -> emits repeated step while released */
  for (int i = 0; i < 4; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpint(rec.events[3].kind, ==, MOCK_EV_SCROLL);

  /* Tap R3 again -> stops repeating */
  st.active[CB_INPUT_R3] = true;
  cb_translator_update(&tr, &mapping, &st);
  st.active[CB_INPUT_R3] = false;
  cb_translator_update(&tr, &mapping, &st);
  for (int i = 0; i < 4; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 4);

  /* release_all() clears latched keys cleanly */
  st.active[CB_INPUT_L3] = true;
  cb_translator_update(&tr, &mapping, &st);
  st.active[CB_INPUT_L3] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 5);
  cb_translator_release_all(&tr);
  g_assert_cmpuint(rec.count, ==, 6);
  g_assert_false(rec.events[5].pressed);
  cb_translator_get_latched(&tr, latched);
  g_assert_false(latched[CB_INPUT_L3]);
}

static void
test_release_all_and_sync_without_emitting(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, cb_action_key(KEY_A)));
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_EAST, cb_action_mouse_button(BTN_RIGHT)));

  CbProcessedInputState st = {0};
  st.active[CB_INPUT_SOUTH] = true;
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);

  /* Release all emits both releases */
  cb_translator_release_all(&tr);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_false(rec.events[2].pressed);
  g_assert_false(rec.events[3].pressed);

  /* Sync while SOUTH is already held emits nothing on subsequent same-state update */
  cb_translator_sync_without_emitting(&tr, &st);
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);
}

static void
test_long_press_and_hold_delay(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  /* Set scroll_rate = 0 to prove Long Press never breaks when scroll repeat is off */
  cb_mapping_config_set_scroll_rate(&mapping, 0.0);
  cb_mapping_config_set_global_hold_delay_ms(&mapping, 300.0);

  /* NORTH: Press = E, Hold = Tab */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_NORTH, cb_action_key(KEY_E)));
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_NORTH, cb_action_key(KEY_TAB)));

  /* EAST: Press = none, Hold = Esc (custom override 150 ms) */
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_EAST, cb_action_key(KEY_ESC)));
  cb_mapping_config_set_hold_delay_override_ms(&mapping, CB_INPUT_EAST, 150.0);

  /* WEST: Press = Scroll Up (DEFAULT), Hold = Toggle Tab (override 100 ms) */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_WEST, cb_action_scroll(CB_SCROLL_UP)));
  CbAction hold_toggle = cb_action_key(KEY_TAB);
  hold_toggle.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_WEST, hold_toggle));
  cb_mapping_config_set_hold_delay_override_ms(&mapping, CB_INPUT_WEST, 100.0);

  /* SOUTH: Press = none, Hold = Single Tap Space (override 100 ms) */
  CbAction hold_tap = cb_action_key(KEY_SPACE);
  hold_tap.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_SOUTH, hold_tap));
  cb_mapping_config_set_hold_delay_override_ms(&mapping, CB_INPUT_SOUTH, 100.0);

  CbProcessedInputState st = {0};

  /* 1. Short press on NORTH (< 300 ms): emits nothing on press, fires E pulse on release */
  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 0);
  cb_translator_tick(&tr, 0.05, &mapping);
  cb_translator_tick(&tr, 0.05, &mapping); /* 100 ms */
  g_assert_cmpuint(rec.count, ==, 0);

  st.active[CB_INPUT_NORTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_E);
  g_assert_true(rec.events[0].pressed);

  /* 25 ms pulse finishes cleanly */
  cb_translator_tick(&tr, 0.025, &mapping);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_E);
  g_assert_false(rec.events[1].pressed);

  /* 2. Long press on NORTH (>= 300 ms): fires TAB on expiry, releases on physical release */
  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  for (int i = 0; i < 5; i++)
    cb_translator_tick(&tr, 0.05, &mapping); /* 250 ms */
  g_assert_cmpuint(rec.count, ==, 2);

  cb_translator_tick(&tr, 0.05, &mapping); /* 300 ms -> TAB down */
  g_assert_cmpuint(rec.count, ==, 3);
  g_assert_cmpuint(rec.events[2].code, ==, KEY_TAB);
  g_assert_true(rec.events[2].pressed);

  st.active[CB_INPUT_NORTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpuint(rec.events[3].code, ==, KEY_TAB);
  g_assert_false(rec.events[3].pressed);

  /* 3. Hold-only on EAST (150 ms override): short tap emits nothing; hold emits Esc */
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.05, &mapping);
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);

  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  for (int i = 0; i < 3; i++)
    cb_translator_tick(&tr, 0.05, &mapping); /* 150 ms */
  g_assert_cmpuint(rec.count, ==, 5);
  g_assert_cmpuint(rec.events[4].code, ==, KEY_ESC);
  g_assert_true(rec.events[4].pressed);
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 6);
  g_assert_false(rec.events[5].pressed);

  /* 4. Short-press SCROLL (DEFAULT) with Hold set must emit 1 step and NEVER repeat */
  cb_mapping_config_set_scroll_rate(&mapping, 20.0);
  cb_mapping_config_set_scroll_repeat_delay_ms(&mapping, 0.0);
  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.05, &mapping);
  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 7);
  g_assert_cmpint(rec.events[6].kind, ==, MOCK_EV_SCROLL);
  for (int i = 0; i < 6; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 7); /* Did NOT repeat! */

  /* 5. Hold TOGGLE on WEST latches after 100 ms and unlatches on next press */
  bool latched[CB_INPUT_COUNT] = {0};
  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.05, &mapping);
  cb_translator_tick(&tr, 0.05, &mapping); /* 100 ms -> latched TAB down */
  g_assert_cmpuint(rec.count, ==, 8);
  g_assert_cmpuint(rec.events[7].code, ==, KEY_TAB);
  g_assert_true(rec.events[7].pressed);
  cb_translator_get_latched(&tr, latched);
  g_assert_true(latched[CB_INPUT_WEST]);

  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 8); /* Still latched */

  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 9);
  g_assert_false(rec.events[8].pressed);
  cb_translator_get_latched(&tr, latched);
  g_assert_false(latched[CB_INPUT_WEST]);
  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);

  /* 6. Hold SINGLE_TAP expiring on a 50 ms tick MUST NOT expire in the same tick! */
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.05, &mapping);
  cb_translator_tick(&tr, 0.05, &mapping); /* 100 ms -> Space DOWN only, NOT up yet */
  g_assert_cmpuint(rec.count, ==, 10);
  g_assert_cmpuint(rec.events[9].code, ==, KEY_SPACE);
  g_assert_true(rec.events[9].pressed);

  cb_translator_tick(&tr, 0.025, &mapping); /* Next tick expires 25 ms pulse -> Space UP */
  g_assert_cmpuint(rec.count, ==, 11);
  g_assert_cmpuint(rec.events[10].code, ==, KEY_SPACE);
  g_assert_false(rec.events[10].pressed);
}

static void
test_combo_lifo_and_refcounting(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);

  /* Mixed combo: LShift + LMB on SOUTH */
  const CbComboItem shift_lmb[] = {
    { CB_COMBO_ITEM_KEY, KEY_LEFTSHIFT },
    { CB_COMBO_ITEM_MOUSE_BUTTON, BTN_LEFT },
  };
  g_assert_true(cb_mapping_config_set_binding(
    &mapping, CB_INPUT_SOUTH, cb_action_combo(shift_lmb, G_N_ELEMENTS(shift_lmb))));
  /* Separate LShift on L1 to test cross-slot refcounting */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_L1, cb_action_key(KEY_LEFTSHIFT)));

  CbProcessedInputState st = {0};

  /* Press SOUTH -> LShift down, then LMB down */
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_KEY);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_LEFTSHIFT);
  g_assert_true(rec.events[0].pressed);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_cmpuint(rec.events[1].code, ==, BTN_LEFT);
  g_assert_true(rec.events[1].pressed);

  /* Release SOUTH -> true cross-device LIFO: LMB up BEFORE LShift up */
  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpint(rec.events[2].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_cmpuint(rec.events[2].code, ==, BTN_LEFT);
  g_assert_false(rec.events[2].pressed);
  g_assert_cmpint(rec.events[3].kind, ==, MOCK_EV_KEY);
  g_assert_cmpuint(rec.events[3].code, ==, KEY_LEFTSHIFT);
  g_assert_false(rec.events[3].pressed);

  /* Shared refcount: hold L1 (LShift), press & release SOUTH (LShift+LMB) ->
   * LMB releases, LShift stays held until L1 releases. */
  st.active[CB_INPUT_L1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 5); /* LShift down */

  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 6); /* Only LMB down (LShift already down) */
  g_assert_cmpint(rec.events[5].kind, ==, MOCK_EV_MOUSE_BTN);

  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 7); /* Only LMB up (LShift still held by L1) */
  g_assert_cmpint(rec.events[6].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_false(rec.events[6].pressed);

  st.active[CB_INPUT_L1] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 8); /* LShift up */
  g_assert_cmpint(rec.events[7].kind, ==, MOCK_EV_KEY);
  g_assert_false(rec.events[7].pressed);
}

static void
test_macro_runner_and_safety(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  /* scroll_rate = 0 must NOT block macros */
  cb_mapping_config_set_scroll_rate(&mapping, 0.0);

  /* 1. SINGLE_TAP macro: KEY_TAP E -> DELAY 50 -> MOUSE_TAP LMB -> SCROLL UP */
  const CbMacroStep seq[] = {
    cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_E),
    cb_macro_step_delay(50),
    cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_TAP, BTN_LEFT),
    cb_macro_step_scroll(CB_SCROLL_UP),
  };
  CbAction m_tap = cb_action_macro(seq, G_N_ELEMENTS(seq));
  m_tap.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_NORTH, m_tap));

  /* 2. DEFAULT looping macro with dangling KEY_DOWN (no KEY_UP!) + duplicate KEY_DOWN */
  const CbMacroStep hold_seq[] = {
    cb_macro_step_key(CB_MACRO_STEP_KEY_DOWN, KEY_LEFTSHIFT),
    cb_macro_step_key(CB_MACRO_STEP_KEY_DOWN, KEY_LEFTSHIFT), /* idempotent */
    cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_A),
  };
  CbAction m_hold = cb_action_macro(hold_seq, G_N_ELEMENTS(hold_seq));
  m_hold.mode = CB_ACTION_MODE_DEFAULT;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, m_hold));

  /* 3. 0 ms looping macro: [SCROLL_DOWN] must NOT flood on press */
  const CbMacroStep zero_seq[] = { cb_macro_step_scroll(CB_SCROLL_DOWN) };
  CbAction m_zero = cb_action_macro(zero_seq, G_N_ELEMENTS(zero_seq));
  m_zero.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_EAST, m_zero));

  /* 4. Macro with stray KEY_UP(KEY_SPACE) while L1 holds KEY_SPACE */
  const CbMacroStep stray_seq[] = { cb_macro_step_key(CB_MACRO_STEP_KEY_UP, KEY_SPACE) };
  CbAction m_stray = cb_action_macro(stray_seq, G_N_ELEMENTS(stray_seq));
  m_stray.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_WEST, m_stray));
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_L1, cb_action_key(KEY_SPACE)));

  CbProcessedInputState st = {0};

  /* Press & immediately release NORTH (SINGLE_TAP macro survives early release) */
  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* KEY_E down immediately */
  g_assert_cmpuint(rec.events[0].code, ==, KEY_E);
  g_assert_true(rec.events[0].pressed);

  st.active[CB_INPUT_NORTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* Still running! */

  cb_translator_tick(&tr, 0.025, &mapping); /* 25 ms -> KEY_E up, enters DELAY 50 ms */
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_false(rec.events[1].pressed);

  cb_translator_tick(&tr, 0.050, &mapping); /* 50 ms delay ends -> LMB down */
  g_assert_cmpuint(rec.count, ==, 3);
  g_assert_cmpint(rec.events[2].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_true(rec.events[2].pressed);

  cb_translator_tick(&tr, 0.025, &mapping); /* 25 ms -> LMB up + immediate SCROLL UP */
  g_assert_cmpuint(rec.count, ==, 5);
  g_assert_cmpint(rec.events[3].kind, ==, MOCK_EV_MOUSE_BTN);
  g_assert_false(rec.events[3].pressed);
  g_assert_cmpint(rec.events[4].kind, ==, MOCK_EV_SCROLL);

  /* Subsequent ticks emit nothing (one-shot finished) */
  cb_translator_tick(&tr, 0.050, &mapping);
  g_assert_cmpuint(rec.count, ==, 5);

  /* DEFAULT looping macro on SOUTH: releases dangling LSHIFT at cycle end & on release */
  rec.count = 0;
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  /* LShift down ONCE (deduplicated) + A down */
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_LEFTSHIFT);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_A);

  /* Abort mid-cycle by releasing SOUTH -> LIFO release A then LShift */
  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpuint(rec.events[2].code, ==, KEY_A);
  g_assert_false(rec.events[2].pressed);
  g_assert_cmpuint(rec.events[3].code, ==, KEY_LEFTSHIFT);
  g_assert_false(rec.events[3].pressed);

  /* 0 ms TOGGLE macro on EAST: 1 scroll on press, 1 more after 25 ms cooldown, stops on 2nd press */
  rec.count = 0;
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* No flood! */
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);

  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_cmpuint(rec.count, ==, 1); /* Cooldown active */
  cb_translator_tick(&tr, 0.015, &mapping); /* 25 ms reached -> 2nd cycle fires once */
  g_assert_cmpuint(rec.count, ==, 2);

  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st); /* Unlatches */
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.050, &mapping);
  g_assert_cmpuint(rec.count, ==, 2);

  /* Stray KEY_UP in WEST macro must NOT release KEY_SPACE held by L1 */
  rec.count = 0;
  st.active[CB_INPUT_L1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);

  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* KEY_SPACE still held by L1! */

  st.active[CB_INPUT_L1] = false;
  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_SPACE);
  g_assert_false(rec.events[1].pressed);
}

static void
test_stick_mode_switch_cancels_hold_and_latch(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_LSTICK_UP, cb_action_key(KEY_W)));
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_LSTICK_UP, cb_action_key(KEY_LEFTSHIFT)));

  CbAction toggle_s = cb_action_key(KEY_S);
  toggle_s.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_LSTICK_DOWN, toggle_s));

  CbProcessedInputState st = {0};
  /* Enter hold_wait on LSTICK_UP and latch Toggle on LSTICK_DOWN */
  st.active[CB_INPUT_LSTICK_UP] = true;
  st.active[CB_INPUT_LSTICK_DOWN] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1); /* KEY_S down (latched) */

  st.active[CB_INPUT_LSTICK_DOWN] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Switch Left Stick to Mouse mode -> cancels hold_wait WITHOUT firing stray KEY_W
   * and immediately releases latched KEY_S! */
  g_assert_true(cb_mapping_config_set_stick_mode(&mapping, CB_STICK_LEFT, CB_STICK_MODE_MOUSE));
  st.active[CB_INPUT_LSTICK_UP] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpuint(rec.events[1].code, ==, KEY_S);
  g_assert_false(rec.events[1].pressed);

  bool latched[CB_INPUT_COUNT] = {0};
  cb_translator_get_latched(&tr, latched);
  g_assert_false(latched[CB_INPUT_LSTICK_DOWN]);

  /* Ticking further emits nothing */
  for (int i = 0; i < 10; i++)
    cb_translator_tick(&tr, 0.05, &mapping);
  g_assert_cmpuint(rec.count, ==, 2);
}

static void
test_touchpad_delta_and_sensor_disable_cleanup(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  mapping.tilt.activation = CB_TILT_ACTIVATION_ALWAYS;
  mapping.touchpad.mode = CB_TOUCHPAD_MODE_SPLIT_CLICK;

  CbAction toggle_q = cb_action_key(KEY_Q);
  toggle_q.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_TILT_LEFT, toggle_q));
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_TOUCHPAD_RIGHT, cb_action_mouse_button(BTN_RIGHT)));

  /* sync_without_emitting must NOT emit pointer_dx/dy */
  CbProcessedInputState st = {0};
  st.pointer_dx = 42.0;
  st.pointer_dy = -18.0;
  cb_translator_sync_without_emitting(&tr, &st);
  g_assert_cmpuint(rec.count, ==, 0);

  /* cb_translator_update emits pointer_dx/dy once; ticks do NOT repeat it */
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_MOTION);
  g_assert_cmpfloat_with_epsilon(rec.events[0].dx, 42.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(rec.events[0].dy, -18.0, 1e-6);

  cb_translator_tick(&tr, 0.016, &mapping);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Latch Tilt Left and hold Touchpad Right Click */
  memset(&st, 0, sizeof(st));
  st.active[CB_INPUT_TILT_LEFT] = true;
  st.active[CB_INPUT_TOUCHPAD_RIGHT] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 3); /* KEY_Q down + BTN_RIGHT down */

  /* Disable Tilt and switch Touchpad back to Off -> both outputs release cleanly */
  mapping.tilt.activation = CB_TILT_ACTIVATION_OFF;
  mapping.touchpad.mode = CB_TOUCHPAD_MODE_OFF;
  st.active[CB_INPUT_TILT_LEFT] = false;
  st.active[CB_INPUT_TOUCHPAD_RIGHT] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 5);
  g_assert_false(rec.events[3].pressed);
  g_assert_false(rec.events[4].pressed);

  bool latched[CB_INPUT_COUNT] = {0};
  cb_translator_get_latched(&tr, latched);
  g_assert_false(latched[CB_INPUT_TILT_LEFT]);
}

static void
test_smooth_scroll_delta_and_stop(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);

  /* Diagonal smooth scroll */
  CbProcessedInputState st = {0};
  st.scroll_vx = 200.0;
  st.scroll_vy = 500.0;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.010, &mapping); /* dx=2.0, dy=5.0 */
  g_assert_cmpuint(rec.count, ==, 1);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_SCROLL_DELTA);
  g_assert_cmpfloat_with_epsilon(rec.events[0].dx, 2.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(rec.events[0].dy, 5.0, 1e-6);

  /* Tiny dt while still tilted must NOT emit scroll_stop */
  cb_translator_tick(&tr, 1e-8, &mapping);
  g_assert_cmpuint(rec.count, ==, 1);

  /* Straighten to vertical only -> emits delta(0, dy) and stops X only */
  st.scroll_vx = 0.0;
  st.scroll_vy = 500.0;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_cmpuint(rec.count, ==, 3);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_SCROLL_DELTA);
  g_assert_cmpfloat_with_epsilon(rec.events[1].dx, 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(rec.events[1].dy, 5.0, 1e-6);
  g_assert_cmpint(rec.events[2].kind, ==, MOCK_EV_SCROLL_STOP);
  g_assert_true(rec.events[2].stop_x);
  g_assert_false(rec.events[2].stop_y);
  g_assert_false(rec.events[2].cancel);

  /* Return stick to center -> stops Y once, subsequent ticks emit nothing */
  st.scroll_vy = 0.0;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpint(rec.events[3].kind, ==, MOCK_EV_SCROLL_STOP);
  g_assert_false(rec.events[3].stop_x);
  g_assert_true(rec.events[3].stop_y);
  g_assert_false(rec.events[3].cancel);

  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_cmpuint(rec.count, ==, 4);

  /* release_all while actively scrolling emits stop with cancel=true */
  st.scroll_vx = -100.0;
  st.scroll_vy = 100.0;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_cmpuint(rec.count, ==, 5);

  cb_translator_release_all(&tr);
  g_assert_cmpuint(rec.count, ==, 6);
  g_assert_cmpint(rec.events[5].kind, ==, MOCK_EV_SCROLL_STOP);
  g_assert_true(rec.events[5].stop_x);
  g_assert_true(rec.events[5].stop_y);
  g_assert_true(rec.events[5].cancel);
}

static void
test_haptic_callbacks_press_hold_toggle_and_macro(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);
  cb_translator_set_haptic_callback(&tr, rec_haptic, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  cb_mapping_config_set_global_hold_delay_ms(&mapping, 200.0);

  /* 1. Press + Long Press with different strengths */
  CbAction p_act = cb_action_key(KEY_E);
  p_act.haptic = CB_HAPTIC_SUBTLE;
  CbAction h_act = cb_action_key(KEY_TAB);
  h_act.haptic = CB_HAPTIC_STRONG;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, p_act));
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_SOUTH, h_act));

  /* Short press -> releases before 200 ms -> fires PRESS haptic */
  CbProcessedInputState st = {0};
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.050, &mapping);
  g_assert_cmpuint(rec.count, ==, 0);

  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  /* Expect KEY_E down + HAPTIC(SUBTLE, PRESS) */
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_HAPTIC);
  g_assert_cmpint(rec.events[1].haptic_strength, ==, CB_HAPTIC_SUBTLE);
  g_assert_cmpint(rec.events[1].haptic_pattern, ==, CB_HAPTIC_PATTERN_PRESS);
  cb_translator_tick(&tr, 0.030, &mapping); /* expires pulse */

  /* Long press -> held past 200 ms -> fires LONG_PRESS haptic */
  rec.count = 0;
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  for (int i = 0; i < 5; i++)
    cb_translator_tick(&tr, 0.045, &mapping);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_KEY);
  g_assert_cmpuint(rec.events[0].code, ==, KEY_TAB);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_HAPTIC);
  g_assert_cmpint(rec.events[1].haptic_strength, ==, CB_HAPTIC_STRONG);
  g_assert_cmpint(rec.events[1].haptic_pattern, ==, CB_HAPTIC_PATTERN_LONG_PRESS);
  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);

  /* 2. Toggle ON and OFF haptics, and NO TOGGLE_OFF on release_all */
  CbAction tog = cb_action_key(KEY_LEFTSHIFT);
  tog.mode = CB_ACTION_MODE_TOGGLE;
  tog.haptic = CB_HAPTIC_MEDIUM;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_EAST, tog));

  rec.count = 0;
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_HAPTIC);
  g_assert_cmpint(rec.events[1].haptic_pattern, ==, CB_HAPTIC_PATTERN_TOGGLE_ON);

  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);

  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 4);
  g_assert_cmpint(rec.events[3].kind, ==, MOCK_EV_HAPTIC);
  g_assert_cmpint(rec.events[3].haptic_pattern, ==, CB_HAPTIC_PATTERN_TOGGLE_OFF);

  /* Latch again, then release_all -> must NOT fire TOGGLE_OFF */
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  rec.count = 0;
  cb_translator_release_all(&tr);
  g_assert_cmpuint(rec.count, ==, 1); /* only KEY_LEFTSHIFT release */
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_KEY);

  /* 3. 0-ms one-shot scroll macro still emits PRESS haptic once */
  CbMacroStep steps[1] = { cb_macro_step_scroll(CB_SCROLL_UP) };
  CbAction m_act = cb_action_macro(steps, 1);
  m_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  m_act.haptic = CB_HAPTIC_SUBTLE;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_WEST, m_act));

  /* Reset state preserves haptic callback */
  cb_translator_reset_state(&tr);
  rec.count = 0;
  memset(&st, 0, sizeof(st));
  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_cmpuint(rec.count, ==, 2);
  g_assert_cmpint(rec.events[0].kind, ==, MOCK_EV_SCROLL);
  g_assert_cmpint(rec.events[1].kind, ==, MOCK_EV_HAPTIC);
  g_assert_cmpint(rec.events[1].haptic_strength, ==, CB_HAPTIC_SUBTLE);
  g_assert_cmpint(rec.events[1].haptic_pattern, ==, CB_HAPTIC_PATTERN_PRESS);
}

static void
test_needs_tick_demand_detection(void)
{
  MockRecorder rec = {0};
  CbTranslator tr;
  cb_translator_init(&tr, &MOCK_SINK, &rec);

  CbMappingConfig mapping;
  cb_mapping_config_reset(&mapping);
  g_assert_false(cb_translator_needs_tick(&tr));
  g_assert_false(cb_translator_needs_tick(NULL));

  /* Regular held key does NOT need ticking */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_SOUTH, cb_action_key(KEY_SPACE)));
  CbProcessedInputState st = {0};
  st.active[CB_INPUT_SOUTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_false(cb_translator_needs_tick(&tr));
  st.active[CB_INPUT_SOUTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_false(cb_translator_needs_tick(&tr));

  /* Mouse velocity needs ticking until back to zero */
  st.mouse_vx = 120.0;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  st.mouse_vx = 0.0;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_false(cb_translator_needs_tick(&tr));

  /* Smooth scroll velocity needs ticking AND keeps needing one more tick to emit scroll_stop */
  st.scroll_vy = 200.0;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_true(tr.smooth_scroll_active_y);
  st.scroll_vy = 0.0;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr)); /* still needs tick for scroll_stop */
  cb_translator_tick(&tr, 0.010, &mapping);
  g_assert_false(cb_translator_needs_tick(&tr));

  /* Single Tap pulse needs ticking until expired */
  CbAction tap = cb_action_key(KEY_E);
  tap.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_EAST, tap));
  st.active[CB_INPUT_EAST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  cb_translator_tick(&tr, 0.030, &mapping);
  g_assert_false(cb_translator_needs_tick(&tr));
  st.active[CB_INPUT_EAST] = false;
  cb_translator_update(&tr, &mapping, &st);

  /* Long Press hold wait needs ticking */
  g_assert_true(cb_mapping_config_set_hold_binding(&mapping, CB_INPUT_WEST, cb_action_key(KEY_TAB)));
  st.active[CB_INPUT_WEST] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  st.active[CB_INPUT_WEST] = false;
  cb_translator_update(&tr, &mapping, &st);
  cb_translator_tick(&tr, 0.030, &mapping);
  g_assert_false(cb_translator_needs_tick(&tr));

  /* Held repeating scroll needs ticking */
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_NORTH, cb_action_scroll(CB_SCROLL_UP)));
  st.active[CB_INPUT_NORTH] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  st.active[CB_INPUT_NORTH] = false;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_false(cb_translator_needs_tick(&tr));

  /* Running macro needs ticking */
  CbMacroStep steps[2] = { cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_A), cb_macro_step_delay(50) };
  CbAction mac = cb_action_macro(steps, 2);
  mac.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&mapping, CB_INPUT_L1, mac));
  st.active[CB_INPUT_L1] = true;
  cb_translator_update(&tr, &mapping, &st);
  g_assert_true(cb_translator_needs_tick(&tr));
  cb_translator_release_all(&tr);
  g_assert_false(cb_translator_needs_tick(&tr));
}

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/translator/basic_key_and_mouse_button", test_basic_key_and_mouse_button);
  g_test_add_func("/translator/shared_key_refcounting", test_shared_key_refcounting);
  g_test_add_func("/translator/mid_hold_remap_safety", test_mid_hold_remap_safety);
  g_test_add_func("/translator/scroll_repeat_delay_and_pointer_tick", test_scroll_repeat_delay_and_pointer_tick);
  g_test_add_func("/translator/no_repeat_scroll_and_zero_rate", test_no_repeat_scroll_and_zero_rate);
  g_test_add_func("/translator/no_repeat_single_tap_pulse", test_no_repeat_single_tap_pulse);
  g_test_add_func("/translator/toggle_latch_mode", test_toggle_latch_mode);
  g_test_add_func("/translator/release_all_and_sync_without_emitting", test_release_all_and_sync_without_emitting);
  g_test_add_func("/translator/long_press_and_hold_delay", test_long_press_and_hold_delay);
  g_test_add_func("/translator/combo_lifo_and_refcounting", test_combo_lifo_and_refcounting);
  g_test_add_func("/translator/macro_runner_and_safety", test_macro_runner_and_safety);
  g_test_add_func("/translator/stick_mode_switch_cancels_hold_and_latch", test_stick_mode_switch_cancels_hold_and_latch);
  g_test_add_func("/translator/touchpad_delta_and_sensor_disable_cleanup",
                  test_touchpad_delta_and_sensor_disable_cleanup);
  g_test_add_func("/translator/smooth_scroll_delta_and_stop",
                  test_smooth_scroll_delta_and_stop);
  g_test_add_func("/translator/haptic_callbacks_press_hold_toggle_and_macro",
                  test_haptic_callbacks_press_hold_toggle_and_macro);
  g_test_add_func("/translator/needs_tick_demand_detection",
                  test_needs_tick_demand_detection);

  return g_test_run();
}
