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
} MockEventKind;

typedef struct {
  MockEventKind kind;
  uint32_t code;
  bool pressed;
  double dx;
  double dy;
  CbScrollDir scroll_dir;
  int scroll_steps;
} MockEvent;

typedef struct {
  MockEvent events[64];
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

static const CbInputSink MOCK_SINK = {
  .send_key = rec_key,
  .send_mouse_button = rec_mouse_btn,
  .send_pointer_motion = rec_motion,
  .send_scroll = rec_scroll,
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

  return g_test_run();
}
