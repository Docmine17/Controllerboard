#include "cb-keycodes.h"
#include "cb-mapping.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <sys/stat.h>

static void
test_keycode_validation_and_xkb(void)
{
  /* Keyboard keys */
  g_assert_true(cb_keycode_is_valid_key(KEY_W));
  g_assert_true(cb_keycode_is_valid_key(KEY_SPACE));
  g_assert_true(cb_keycode_is_valid_key(KEY_ESC));

  /* Rejected as keyboard keys */
  g_assert_false(cb_keycode_is_valid_key(KEY_RESERVED));
  g_assert_false(cb_keycode_is_valid_key(BTN_LEFT));
  g_assert_false(cb_keycode_is_valid_key(BTN_SOUTH));
  g_assert_false(cb_keycode_is_valid_key(KEY_MAX + 1));

  /* Supported mouse buttons */
  g_assert_true(cb_keycode_is_valid_mouse_button(BTN_LEFT));
  g_assert_true(cb_keycode_is_valid_mouse_button(BTN_RIGHT));
  g_assert_true(cb_keycode_is_valid_mouse_button(BTN_MIDDLE));
  g_assert_true(cb_keycode_is_valid_mouse_button(BTN_SIDE));
  g_assert_true(cb_keycode_is_valid_mouse_button(BTN_EXTRA));

  /* Rejected as mouse buttons */
  g_assert_false(cb_keycode_is_valid_mouse_button(KEY_W));
  g_assert_false(cb_keycode_is_valid_mouse_button(BTN_SOUTH));
  g_assert_false(cb_keycode_is_valid_mouse_button(KEY_RESERVED));

  /* XKB (+8) conversion */
  uint32_t evdev = 0;
  g_assert_false(cb_keycode_from_xkb(0, &evdev));
  g_assert_false(cb_keycode_from_xkb(7, &evdev));
  g_assert_false(cb_keycode_from_xkb(8, &evdev)); /* KEY_RESERVED */

  uint32_t xkb_w = cb_keycode_to_xkb(KEY_W);
  g_assert_cmpuint(xkb_w, ==, KEY_W + 8);
  g_assert_true(cb_keycode_from_xkb(xkb_w, &evdev));
  g_assert_cmpuint(evdev, ==, KEY_W);
  g_assert_cmpuint(cb_keycode_to_xkb(BTN_LEFT), ==, 0);

  /* Name round-trip */
  g_assert_cmpstr(cb_keycode_to_name(KEY_W), ==, "KEY_W");
  g_assert_cmpstr(cb_keycode_to_name(BTN_LEFT), ==, "BTN_LEFT");
  g_assert_null(cb_keycode_to_name(BTN_SOUTH));

  uint32_t parsed = 0;
  g_assert_true(cb_keycode_from_name("KEY_W", &parsed));
  g_assert_cmpuint(parsed, ==, KEY_W);
  g_assert_true(cb_keycode_from_name("BTN_RIGHT", &parsed));
  g_assert_cmpuint(parsed, ==, BTN_RIGHT);
  g_assert_false(cb_keycode_from_name("KEY_RESERVED", &parsed));
  g_assert_false(cb_keycode_from_name("BTN_SOUTH", &parsed));
  g_assert_false(cb_keycode_from_name("NOT_A_KEY", &parsed));
}

static void
test_action_labels_and_bindings(void)
{
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();
  CbMappingConfig *m = cb_app_config_get_active_mapping(cfg);

  /* Safe defaults: everything unbound */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    const CbAction *act = cb_mapping_config_get_binding(m, (CbInputId)i);
    g_assert_nonnull(act);
    g_assert_cmpint(act->type, ==, CB_ACTION_NONE);
    g_assert_null(cb_action_format_label(act));
  }

  /* Bind key, mouse button, and scroll */
  g_assert_true(cb_mapping_config_set_binding(m,
                                              CB_INPUT_LSTICK_UP,
                                              cb_action_key(KEY_W)));
  g_assert_true(cb_mapping_config_set_binding(m,
                                              CB_INPUT_R2,
                                              cb_action_mouse_button(BTN_LEFT)));
  g_assert_true(cb_mapping_config_set_binding(m,
                                              CB_INPUT_DPAD_UP,
                                              cb_action_scroll(CB_SCROLL_UP)));

  /* Invalid payloads are rejected */
  g_assert_false(cb_mapping_config_set_binding(m,
                                               CB_INPUT_SOUTH,
                                               cb_action_key(BTN_LEFT)));
  g_assert_false(cb_mapping_config_set_binding(m,
                                               CB_INPUT_SOUTH,
                                               cb_action_mouse_button(KEY_SPACE)));

  g_autofree char *lbl_w = cb_action_format_label(
    cb_mapping_config_get_binding(m, CB_INPUT_LSTICK_UP));
  g_autofree char *lbl_lmb = cb_action_format_label(
    cb_mapping_config_get_binding(m, CB_INPUT_R2));
  g_autofree char *lbl_scr = cb_action_format_label(
    cb_mapping_config_get_binding(m, CB_INPUT_DPAD_UP));

  g_assert_cmpstr(lbl_w, ==, "W");
  g_assert_cmpstr(lbl_lmb, ==, "LMB");
  g_assert_cmpstr(lbl_scr, ==, "Scr ↑");

  cb_mapping_config_clear_binding(m, CB_INPUT_R2);
  g_assert_cmpint(cb_mapping_config_get_binding(m, CB_INPUT_R2)->type,
                  ==,
                  CB_ACTION_NONE);
}

static void
test_stick_modes_and_clamping(void)
{
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();
  CbMappingConfig *m = cb_app_config_get_active_mapping(cfg);

  /* Default directional mode: all stick directions active */
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_UP));
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_RSTICK_RIGHT));

  /* Bind LSTICK_UP, switch left stick to mouse mode -> directional inputs become inactive,
   * while stored binding is preserved if user switches back. */
  g_assert_true(cb_mapping_config_set_binding(m,
                                              CB_INPUT_LSTICK_UP,
                                              cb_action_key(KEY_W)));
  g_assert_true(cb_mapping_config_set_stick_mode(m,
                                                 CB_STICK_LEFT,
                                                 CB_STICK_MODE_MOUSE));

  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_UP));
  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_DOWN));
  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_RIGHT));
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_L3));
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_RSTICK_UP));

  /* Switch back -> binding preserved */
  g_assert_true(cb_mapping_config_set_stick_mode(m,
                                                 CB_STICK_LEFT,
                                                 CB_STICK_MODE_DIRECTIONAL));
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_LSTICK_UP));
  g_assert_cmpuint(cb_mapping_config_get_binding(m, CB_INPUT_LSTICK_UP)->data.keycode,
                   ==,
                   KEY_W);

  /* Enforce digital_threshold >= deadzone and NaN safety */
  g_assert_true(cb_mapping_config_set_stick_params(m,
                                                   CB_STICK_RIGHT,
                                                   0.45,
                                                   0.25,
                                                   99999.0,
                                                   NAN));
  const CbStickConfig *rstick = &m->sticks[CB_STICK_RIGHT];
  g_assert_cmpfloat_with_epsilon(rstick->deadzone, 0.45, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->digital_threshold, 0.45, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->mouse_speed, CB_MOUSE_SPEED_MAX, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->mouse_curve, CB_MOUSE_CURVE_DEFAULT, 1e-6);

  cb_mapping_config_set_trigger_threshold(m, INFINITY);
  g_assert_cmpfloat_with_epsilon(m->trigger_threshold,
                                 CB_TRIGGER_THRESHOLD_DEFAULT,
                                 1e-6);
  cb_mapping_config_set_scroll_rate(m, -5.0);
  g_assert_cmpfloat_with_epsilon(m->scroll_rate,
                                 CB_SCROLL_RATE_MIN,
                                 1e-6);
  cb_mapping_config_set_scroll_repeat_delay_ms(m, NAN);
  g_assert_cmpfloat_with_epsilon(m->scroll_repeat_delay_ms,
                                 CB_SCROLL_DELAY_DEFAULT,
                                 1e-6);
  cb_mapping_config_set_scroll_repeat_delay_ms(m, 5000.0);
  g_assert_cmpfloat_with_epsilon(m->scroll_repeat_delay_ms,
                                 CB_SCROLL_DELAY_MAX,
                                 1e-6);

  /* CB_ACTION_NONE normalizes mode to CB_ACTION_MODE_DEFAULT */
  CbAction none_nr = cb_action_none();
  none_nr.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(m, CB_INPUT_NORTH, none_nr));
  g_assert_cmpint(cb_mapping_config_get_binding(m, CB_INPUT_NORTH)->mode,
                  ==,
                  CB_ACTION_MODE_DEFAULT);
}

static void
test_json_roundtrip_and_security(void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-test-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *path = g_build_filename(tmp_dir, "nested", "config.json", NULL);

  g_autoptr(CbAppConfig) orig = cb_app_config_new();
  CbMappingConfig *orig_m = cb_app_config_get_active_mapping(orig);
  cb_app_config_set_portal_restore_token(orig, "secret-restore-token-123");
  CbAction south_act = cb_action_key(KEY_SPACE);
  south_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(orig_m,
                                              CB_INPUT_SOUTH,
                                              south_act));
  CbAction r2_act = cb_action_mouse_button(BTN_LEFT);
  r2_act.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(orig_m,
                                              CB_INPUT_R2,
                                              r2_act));
  CbAction scr_act = cb_action_scroll(CB_SCROLL_DOWN);
  scr_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(orig_m,
                                              CB_INPUT_DPAD_DOWN,
                                              scr_act));
  g_assert_true(cb_mapping_config_set_stick_mode(orig_m,
                                                 CB_STICK_RIGHT,
                                                 CB_STICK_MODE_MOUSE));
  g_assert_true(cb_mapping_config_set_stick_params(orig_m,
                                                   CB_STICK_RIGHT,
                                                   0.20,
                                                   0.55,
                                                   1200.0,
                                                   1.8));
  cb_mapping_config_set_trigger_threshold(orig_m, 0.42);
  cb_mapping_config_set_scroll_rate(orig_m, 18.0);
  cb_mapping_config_set_scroll_repeat_delay_ms(orig_m, 320.0);

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, path, &error));
  g_assert_no_error(error);

  /* Verify 0600 file permissions */
  struct stat st;
  g_assert_cmpint(g_stat(path, &st), ==, 0);
  g_assert_cmpuint(st.st_mode & 0777, ==, 0600);

  /* Load into fresh config */
  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, path, &error));
  g_assert_no_error(error);

  CbMappingConfig *lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpstr(loaded->portal_restore_token, ==, "secret-restore-token-123");
  g_assert_cmpint(lm->bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_KEY);
  g_assert_cmpuint(lm->bindings[CB_INPUT_SOUTH].data.keycode, ==, KEY_SPACE);
  g_assert_cmpint(lm->bindings[CB_INPUT_SOUTH].mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpint(lm->bindings[CB_INPUT_R2].type, ==, CB_ACTION_MOUSE_BUTTON);
  g_assert_cmpuint(lm->bindings[CB_INPUT_R2].data.mouse_button, ==, BTN_LEFT);
  g_assert_cmpint(lm->bindings[CB_INPUT_R2].mode, ==, CB_ACTION_MODE_TOGGLE);
  g_assert_cmpint(lm->bindings[CB_INPUT_DPAD_DOWN].type, ==, CB_ACTION_SCROLL);
  g_assert_cmpint(lm->bindings[CB_INPUT_DPAD_DOWN].data.scroll_dir,
                  ==,
                  CB_SCROLL_DOWN);
  g_assert_cmpint(lm->bindings[CB_INPUT_DPAD_DOWN].mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpint(lm->sticks[CB_STICK_RIGHT].mode, ==, CB_STICK_MODE_MOUSE);
  g_assert_cmpfloat_with_epsilon(lm->sticks[CB_STICK_RIGHT].mouse_speed,
                                 1200.0,
                                 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->trigger_threshold, 0.42, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->scroll_rate, 18.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->scroll_repeat_delay_ms, 320.0, 1e-6);

  /* Resetting mapping must NOT clear portal_restore_token */
  cb_mapping_config_reset(lm);
  g_assert_cmpstr(loaded->portal_restore_token, ==, "secret-restore-token-123");
  g_assert_cmpint(lm->bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_NONE);

  /* Corrupt JSON must fail without mutating existing config */
  g_autofree char *corrupt_path = g_build_filename(tmp_dir, "corrupt.json", NULL);
  g_assert_true(g_file_set_contents(corrupt_path, "{ not valid json", -1, NULL));
  g_assert_false(cb_app_config_load_from_file(loaded, corrupt_path, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);
  g_assert_cmpstr(loaded->portal_restore_token, ==, "secret-restore-token-123");

  /* Missing file returns G_FILE_ERROR_NOENT */
  g_autofree char *missing_path = g_build_filename(tmp_dir, "missing.json", NULL);
  g_assert_false(cb_app_config_load_from_file(loaded, missing_path, &error));
  g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
  g_clear_error(&error);

  /* Legacy JSON with "no_repeat": true loads as CB_ACTION_MODE_SINGLE_TAP */
  g_autofree char *legacy_path = g_build_filename(tmp_dir, "legacy.json", NULL);
  const char *legacy_json =
    "{\"version\":1,\"mapping\":{\"bindings\":{\"west\":{\"type\":\"key\",\"code\":\"KEY_E\",\"no_repeat\":true}}}}";
  g_assert_true(g_file_set_contents(legacy_path, legacy_json, -1, NULL));
  g_assert_true(cb_app_config_load_from_file(loaded, legacy_path, &error));
  g_assert_no_error(error);
  lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpint(lm->bindings[CB_INPUT_WEST].type, ==, CB_ACTION_KEY);
  g_assert_cmpuint(lm->bindings[CB_INPUT_WEST].data.keycode, ==, KEY_E);
  g_assert_cmpint(lm->bindings[CB_INPUT_WEST].mode, ==, CB_ACTION_MODE_SINGLE_TAP);

  /* Cleanup temp files */
  g_unlink(legacy_path);
  g_unlink(path);
  g_unlink(corrupt_path);
  g_autofree char *nested_dir = g_build_filename(tmp_dir, "nested", NULL);
  g_rmdir(nested_dir);
  g_rmdir(tmp_dir);
}

static void
test_input_display_names(void)
{
  const CbControllerLayout layouts[] = {
    CB_LAYOUT_UNKNOWN,
    CB_LAYOUT_XBOX,
    CB_LAYOUT_PLAYSTATION,
    CB_LAYOUT_NINTENDO,
  };

  for (size_t l = 0; l < G_N_ELEMENTS(layouts); l++) {
    for (int i = 0; i < CB_INPUT_COUNT; i++) {
      const char *name = cb_input_id_get_display_name(layouts[l], (CbInputId)i);
      g_assert_nonnull(name);
      g_assert_cmpuint(strlen(name), >, 0);
    }
  }

  /* Layout-specific face, center, and shoulder names */
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_SOUTH), ==, "South");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_EAST), ==, "East");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_WEST), ==, "West");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_NORTH), ==, "North");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_BACK), ==, "Back");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_GUIDE), ==, "Guide");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_START), ==, "Start");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_L1), ==, "L1");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_L2), ==, "L2");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_XBOX, CB_INPUT_SOUTH), ==, "A");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_SOUTH), ==, "Cross");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_NINTENDO, CB_INPUT_SOUTH), ==, "B");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_NINTENDO, CB_INPUT_EAST), ==, "A");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_NINTENDO, CB_INPUT_L2), ==, "ZL");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_L2), ==, "L2");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_XBOX, CB_INPUT_L2), ==, "LT");

  /* Extra buttons & sensors names */
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_XBOX, CB_INPUT_MISC1), ==, "Share");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_MISC1), ==, "Mute");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_NINTENDO, CB_INPUT_MISC1), ==, "Capture");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_UNKNOWN, CB_INPUT_MISC1), ==, "Misc 1");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_TOUCHPAD), ==, "Touchpad Click");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_TOUCHPAD_LEFT), ==, "Touchpad Left Click");
  g_assert_cmpstr(cb_input_id_get_display_name(CB_LAYOUT_PLAYSTATION, CB_INPUT_TILT_LEFT), ==, "Tilt Left");
}

static void
test_combos_macros_and_hold_bindings(void)
{
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();

  /* Valid combos: LCtrl+C and LShift+LMB */
  const CbComboItem ctrl_c_items[] = {
    { CB_COMBO_ITEM_KEY, KEY_LEFTCTRL },
    { CB_COMBO_ITEM_KEY, KEY_C },
  };
  CbAction ctrl_c = cb_action_combo(ctrl_c_items, G_N_ELEMENTS(ctrl_c_items));
  g_assert_true(cb_action_is_valid(&ctrl_c));
  g_autofree char *lbl_cc = cb_action_format_label(&ctrl_c);
  g_assert_cmpstr(lbl_cc, ==, "LCtrl+C");

  const CbComboItem shift_lmb_items[] = {
    { CB_COMBO_ITEM_KEY, KEY_LEFTSHIFT },
    { CB_COMBO_ITEM_MOUSE_BUTTON, BTN_LEFT },
  };
  CbAction shift_lmb = cb_action_combo(shift_lmb_items, G_N_ELEMENTS(shift_lmb_items));
  g_assert_true(cb_action_is_valid(&shift_lmb));
  g_autofree char *lbl_sl = cb_action_format_label(&shift_lmb);
  g_assert_cmpstr(lbl_sl, ==, "LShift+LMB");

  /* Invalid combos rejected (empty, duplicate, invalid code, oversized without overflow) */
  CbAction empty_combo = cb_action_combo(NULL, 0);
  g_assert_false(cb_action_is_valid(&empty_combo));

  const CbComboItem dup_items[] = {
    { CB_COMBO_ITEM_KEY, KEY_A },
    { CB_COMBO_ITEM_KEY, KEY_A },
  };
  CbAction dup_combo = cb_action_combo(dup_items, G_N_ELEMENTS(dup_items));
  g_assert_false(cb_action_is_valid(&dup_combo));

  CbComboItem too_many_combo[CB_COMBO_MAX_ITEMS + 2];
  for (size_t i = 0; i < G_N_ELEMENTS(too_many_combo); i++) {
    too_many_combo[i].kind = CB_COMBO_ITEM_KEY;
    too_many_combo[i].code = (uint32_t)(KEY_1 + i);
  }
  CbAction big_combo = cb_action_combo(too_many_combo, G_N_ELEMENTS(too_many_combo));
  g_assert_false(cb_action_is_valid(&big_combo));

  /* Valid & invalid macros */
  const CbMacroStep valid_steps[] = {
    cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_E),
    cb_macro_step_delay(50),
    cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_TAP, BTN_LEFT),
    cb_macro_step_scroll(CB_SCROLL_UP),
  };
  CbAction macro = cb_action_macro(valid_steps, G_N_ELEMENTS(valid_steps));
  g_assert_true(cb_action_is_valid(&macro));
  g_autofree char *lbl_macro = cb_action_format_label(&macro);
  g_assert_cmpstr(lbl_macro, ==, "Macro (4)");

  CbAction empty_macro = cb_action_macro(NULL, 0);
  g_assert_false(cb_action_is_valid(&empty_macro));

  const CbMacroStep zero_delay[] = { cb_macro_step_delay(0) };
  CbAction bad_delay0 = cb_action_macro(zero_delay, 1);
  g_assert_false(cb_action_is_valid(&bad_delay0));

  const CbMacroStep huge_delay[] = { cb_macro_step_delay(CB_MACRO_STEP_DELAY_MAX_MS + 1) };
  CbAction bad_delay_big = cb_action_macro(huge_delay, 1);
  g_assert_false(cb_action_is_valid(&bad_delay_big));

  CbMacroStep too_many_steps[CB_MACRO_MAX_STEPS + 2];
  for (size_t i = 0; i < G_N_ELEMENTS(too_many_steps); i++)
    too_many_steps[i] = cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_A);
  CbAction big_macro = cb_action_macro(too_many_steps, G_N_ELEMENTS(too_many_steps));
  g_assert_false(cb_action_is_valid(&big_macro));

  /* Hold bindings, global/per-input delay & formatted dual labels */
  CbMappingConfig *m = cb_app_config_get_active_mapping(cfg);
  g_assert_cmpfloat_with_epsilon(m->hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);
  g_assert_false(cb_mapping_config_has_hold_delay_override(m, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(m, CB_INPUT_NORTH),
    CB_HOLD_DELAY_DEFAULT,
    1e-6);

  cb_mapping_config_set_global_hold_delay_ms(m, 450.0);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(m, CB_INPUT_NORTH),
    450.0,
    1e-6);

  cb_mapping_config_set_hold_delay_override_ms(m, CB_INPUT_NORTH, 180.0);
  g_assert_true(cb_mapping_config_has_hold_delay_override(m, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(m, CB_INPUT_NORTH),
    180.0,
    1e-6);

  /* <= 0 or NaN clears override back to global */
  cb_mapping_config_set_hold_delay_override_ms(m, CB_INPUT_NORTH, 0.0);
  g_assert_false(cb_mapping_config_has_hold_delay_override(m, CB_INPUT_NORTH));
  cb_mapping_config_set_hold_delay_override_ms(m, CB_INPUT_NORTH, 600.0);
  cb_mapping_config_set_hold_delay_override_ms(m, CB_INPUT_NORTH, NAN);
  g_assert_false(cb_mapping_config_has_hold_delay_override(m, CB_INPUT_NORTH));

  /* Dual labels: unmapped, Press only, Hold only, Press + Hold */
  g_assert_null(cb_mapping_config_format_input_label(m, CB_INPUT_NORTH));
  g_assert_true(cb_mapping_config_set_binding(m, CB_INPUT_NORTH, cb_action_key(KEY_E)));
  g_autofree char *lbl_p = cb_mapping_config_format_input_label(m, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_p, ==, "E");

  g_assert_true(cb_mapping_config_set_hold_binding(m, CB_INPUT_NORTH, cb_action_key(KEY_TAB)));
  g_autofree char *lbl_ph = cb_mapping_config_format_input_label(m, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_ph, ==, "E · Tab");

  cb_mapping_config_clear_binding(m, CB_INPUT_NORTH);
  g_autofree char *lbl_h = cb_mapping_config_format_input_label(m, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_h, ==, "· Tab");

  /* Reset clears hold bindings, overrides, and restores global hold delay */
  cb_mapping_config_set_hold_delay_override_ms(m, CB_INPUT_NORTH, 500.0);
  cb_mapping_config_reset(m);
  g_assert_cmpint(cb_mapping_config_get_hold_binding(m, CB_INPUT_NORTH)->type,
                  ==,
                  CB_ACTION_NONE);
  g_assert_false(cb_mapping_config_has_hold_delay_override(m, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(m->hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);
}

static void
test_phase8_json_roundtrip_and_migration(void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p8-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *path = g_build_filename(tmp_dir, "config.json", NULL);

  g_autoptr(CbAppConfig) orig = cb_app_config_new();
  CbMappingConfig *orig_m = cb_app_config_get_active_mapping(orig);
  cb_mapping_config_set_global_hold_delay_ms(orig_m, 420.0);
  cb_mapping_config_set_hold_delay_override_ms(orig_m, CB_INPUT_NORTH, 220.0);

  const CbComboItem cc[] = {
    { CB_COMBO_ITEM_KEY, KEY_LEFTCTRL },
    { CB_COMBO_ITEM_KEY, KEY_C },
  };
  CbAction combo_act = cb_action_combo(cc, G_N_ELEMENTS(cc));
  combo_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(orig_m, CB_INPUT_NORTH, combo_act));

  const CbMacroStep msteps[] = {
    cb_macro_step_key(CB_MACRO_STEP_KEY_DOWN, KEY_LEFTSHIFT),
    cb_macro_step_key(CB_MACRO_STEP_KEY_TAP, KEY_E),
    cb_macro_step_delay(75),
    cb_macro_step_mouse(CB_MACRO_STEP_MOUSE_TAP, BTN_RIGHT),
    cb_macro_step_scroll(CB_SCROLL_DOWN),
    cb_macro_step_key(CB_MACRO_STEP_KEY_UP, KEY_LEFTSHIFT),
  };
  CbAction macro_act = cb_action_macro(msteps, G_N_ELEMENTS(msteps));
  macro_act.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_hold_binding(orig_m, CB_INPUT_NORTH, macro_act));

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, path, &error));
  g_assert_no_error(error);

  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, path, &error));
  g_assert_no_error(error);

  CbMappingConfig *lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpfloat_with_epsilon(lm->hold_delay_ms, 420.0, 1e-6);
  g_assert_true(cb_mapping_config_has_hold_delay_override(lm, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(lm, CB_INPUT_NORTH),
    220.0,
    1e-6);

  const CbAction *p = cb_mapping_config_get_binding(lm, CB_INPUT_NORTH);
  g_assert_cmpint(p->type, ==, CB_ACTION_COMBO);
  g_assert_cmpint(p->mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpuint(p->data.combo.count, ==, 2);
  g_assert_cmpuint(p->data.combo.items[0].code, ==, KEY_LEFTCTRL);
  g_assert_cmpuint(p->data.combo.items[1].code, ==, KEY_C);

  const CbAction *h = cb_mapping_config_get_hold_binding(lm, CB_INPUT_NORTH);
  g_assert_cmpint(h->type, ==, CB_ACTION_MACRO);
  g_assert_cmpint(h->mode, ==, CB_ACTION_MODE_TOGGLE);
  g_assert_cmpuint(h->data.macro.count, ==, 6);
  g_assert_cmpuint(h->data.macro.steps[2].type, ==, CB_MACRO_STEP_DELAY);
  g_assert_cmpuint(h->data.macro.steps[2].delay_ms, ==, 75);
  g_assert_cmpuint(h->data.macro.steps[3].code, ==, BTN_RIGHT);
  g_assert_cmpuint(h->data.macro.steps[4].scroll_dir, ==, CB_SCROLL_DOWN);

  /* Malformed arrays & out-of-range delays are ignored without breaking valid bindings */
  g_autofree char *bad_path = g_build_filename(tmp_dir, "malformed.json", NULL);
  const char *bad_json =
    "{"
    "  \"version\": 1,"
    "  \"mapping\": {"
    "    \"bindings\": {"
    "      \"south\": {\"type\": \"key\", \"code\": \"KEY_SPACE\"},"
    "      \"east\": {\"type\": \"combo\", \"items\": [123, \"not_obj\"]},"
    "      \"west\": {\"type\": \"macro\", \"steps\": [{\"type\": \"delay\", \"ms\": 99999}]},"
    "      \"north\": {\"type\": \"macro\", \"steps\": [{\"type\": \"delay\", \"ms\": 0}]}"
    "    }"
    "  }"
    "}";
  g_assert_true(g_file_set_contents(bad_path, bad_json, -1, NULL));
  g_assert_true(cb_app_config_load_from_file(loaded, bad_path, &error));
  g_assert_no_error(error);
  lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpint(lm->bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_KEY);
  g_assert_cmpint(lm->bindings[CB_INPUT_EAST].type, ==, CB_ACTION_NONE);
  g_assert_cmpint(lm->bindings[CB_INPUT_WEST].type, ==, CB_ACTION_NONE);
  g_assert_cmpint(lm->bindings[CB_INPUT_NORTH].type, ==, CB_ACTION_NONE);
  /* v1 JSON without hold_delay_ms defaults cleanly to 350 ms */
  g_assert_cmpfloat_with_epsilon(lm->hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);

  g_unlink(path);
  g_unlink(bad_path);
  g_rmdir(tmp_dir);
}

static void
test_phase10_sensor_configs_and_json(void)
{
  g_autoptr(CbAppConfig) orig = cb_app_config_new();
  CbMappingConfig *om = cb_app_config_get_active_mapping(orig);

  /* Safe defaults */
  g_assert_cmpint(om->gyro.mode, ==, CB_GYRO_MODE_OFF);
  g_assert_cmpint(om->gyro.activation_input, ==, CB_INPUT_L2);
  g_assert_cmpint(om->gyro.h_axis, ==, CB_GYRO_AXIS_COMBINED);
  g_assert_cmpfloat_with_epsilon(om->gyro.sensitivity, CB_GYRO_SENSITIVITY_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->gyro.deadzone_dps, CB_GYRO_DEADZONE_DEFAULT, 1e-6);
  g_assert_false(cb_tilt_config_is_enabled(&om->tilt));
  g_assert_cmpint(om->tilt.activation, ==, CB_TILT_ACTIVATION_OFF);
  g_assert_cmpint(om->tilt.style, ==, CB_TILT_STYLE_CONTINUOUS);
  g_assert_cmpfloat_with_epsilon(om->tilt.threshold_deg, CB_TILT_THRESHOLD_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->tilt.flick_speed_dps, CB_TILT_FLICK_SPEED_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpint(om->touchpad.mode, ==, CB_TOUCHPAD_MODE_OFF);
  g_assert_cmpfloat_with_epsilon(om->touchpad.sensitivity, CB_TOUCHPAD_SENSITIVITY_DEFAULT, 1e-6);

  /* Input active state gating */
  g_assert_false(cb_mapping_config_is_input_active(om, CB_INPUT_TILT_LEFT));
  g_assert_true(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD));
  g_assert_false(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD_RIGHT));

  om->tilt.activation = CB_TILT_ACTIVATION_LONG_PRESS;
  om->tilt.activation_input = CB_INPUT_R1;
  om->tilt.hold_delay_override_ms = 275.0;
  om->tilt.style = CB_TILT_STYLE_FLICK;
  om->tilt.flick_speed_dps = 220.0;
  om->touchpad.mode = CB_TOUCHPAD_MODE_SPLIT_CLICK;
  g_assert_true(cb_mapping_config_is_input_active(om, CB_INPUT_TILT_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD));
  g_assert_true(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD_LEFT));
  g_assert_true(cb_mapping_config_is_input_active(om, CB_INPUT_TOUCHPAD_RIGHT));

  /* Normalization & invalid activation rejection */
  om->gyro.activation_input = CB_INPUT_TILT_LEFT;
  om->gyro.sensitivity = 999.0;
  om->gyro.deadzone_dps = -5.0;
  cb_gyro_config_normalize(&om->gyro);
  g_assert_cmpint(om->gyro.activation_input, ==, CB_INPUT_L2);
  g_assert_cmpfloat_with_epsilon(om->gyro.sensitivity, CB_GYRO_SENSITIVITY_MAX, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->gyro.deadzone_dps, CB_GYRO_DEADZONE_MIN, 1e-6);

  /* Invalid neutral vector falls back to flat {0, 1, 0} */
  const double zero_vec[3] = { 0.0, 0.0, 0.0 };
  cb_tilt_config_set_neutral(&om->tilt, zero_vec);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[0], 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[2], 0.0, 1e-6);

  /* Valid non-unit neutral vector gets normalized */
  const double tilted_vec[3] = { 0.0, 7.0, -7.0 };
  cb_tilt_config_set_neutral(&om->tilt, tilted_vec);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[1], M_SQRT1_2, 1e-5);
  g_assert_cmpfloat_with_epsilon(om->tilt.neutral[2], -M_SQRT1_2, 1e-5);

  /* Configure all Phase 10 fields and test JSON round-trip */
  om->gyro.mode = CB_GYRO_MODE_LONG_PRESS;
  om->gyro.activation_input = CB_INPUT_TOUCHPAD;
  om->gyro.hold_delay_override_ms = 225.0;
  om->gyro.h_axis = CB_GYRO_AXIS_YAW;
  om->gyro.sensitivity = 8.5;
  om->gyro.deadzone_dps = 3.5;
  om->gyro.invert_x = true;
  om->gyro.invert_y = true;
  om->tilt.threshold_deg = 32.0;
  om->touchpad.mode = CB_TOUCHPAD_MODE_MOUSE;
  om->touchpad.sensitivity = 1800.0;
  om->touchpad.invert_x = true;
  g_assert_true(cb_mapping_config_set_binding(om, CB_INPUT_MISC1, cb_action_key(KEY_M)));
  g_assert_true(cb_mapping_config_set_binding(om, CB_INPUT_TILT_LEFT, cb_action_key(KEY_Q)));
  g_assert_true(cb_mapping_config_set_binding(om, CB_INPUT_TOUCHPAD_RIGHT, cb_action_mouse_button(BTN_RIGHT)));

  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p10-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *path = g_build_filename(tmp_dir, "config.json", NULL);

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, path, &error));
  g_assert_no_error(error);

  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, path, &error));
  g_assert_no_error(error);

  CbMappingConfig *lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpint(lm->gyro.mode, ==, CB_GYRO_MODE_LONG_PRESS);
  g_assert_cmpint(lm->gyro.activation_input, ==, CB_INPUT_TOUCHPAD);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_gyro_hold_delay_ms(lm), 225.0, 1e-6);
  g_assert_cmpint(lm->gyro.h_axis, ==, CB_GYRO_AXIS_YAW);
  g_assert_cmpfloat_with_epsilon(lm->gyro.sensitivity, 8.5, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->gyro.deadzone_dps, 3.5, 1e-6);
  g_assert_true(lm->gyro.invert_x);
  g_assert_true(lm->gyro.invert_y);

  g_assert_true(cb_tilt_config_is_enabled(&lm->tilt));
  g_assert_cmpint(lm->tilt.activation, ==, CB_TILT_ACTIVATION_LONG_PRESS);
  g_assert_cmpint(lm->tilt.activation_input, ==, CB_INPUT_R1);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_tilt_hold_delay_ms(lm), 275.0, 1e-6);
  g_assert_cmpint(lm->tilt.style, ==, CB_TILT_STYLE_FLICK);
  g_assert_cmpfloat_with_epsilon(lm->tilt.threshold_deg, 32.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->tilt.flick_speed_dps, 220.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->tilt.neutral[1], M_SQRT1_2, 1e-5);
  g_assert_cmpfloat_with_epsilon(lm->tilt.neutral[2], -M_SQRT1_2, 1e-5);

  g_assert_cmpint(lm->touchpad.mode, ==, CB_TOUCHPAD_MODE_MOUSE);
  g_assert_cmpfloat_with_epsilon(lm->touchpad.sensitivity, 1800.0, 1e-6);
  g_assert_true(lm->touchpad.invert_x);
  g_assert_false(lm->touchpad.invert_y);

  g_assert_cmpuint(lm->bindings[CB_INPUT_MISC1].data.keycode, ==, KEY_M);
  g_assert_cmpuint(lm->bindings[CB_INPUT_TILT_LEFT].data.keycode, ==, KEY_Q);
  g_assert_cmpuint(lm->bindings[CB_INPUT_TOUCHPAD_RIGHT].data.mouse_button, ==, BTN_RIGHT);

  /* Legacy boolean "enabled": true + integer literals inside tilt.neutral array parse cleanly */
  g_autofree char *int_path = g_build_filename(tmp_dir, "int_neutral.json", NULL);
  const char *int_json =
    "{"
    "  \"version\": 1,"
    "  \"mapping\": {"
    "    \"tilt\": {\"enabled\": true, \"threshold_deg\": 20, \"neutral\": [0, 1, 0]}"
    "  }"
    "}";
  g_assert_true(g_file_set_contents(int_path, int_json, -1, NULL));
  g_assert_true(cb_app_config_load_from_file(loaded, int_path, &error));
  g_assert_no_error(error);
  lm = cb_app_config_get_active_mapping(loaded);
  g_assert_cmpint(lm->tilt.activation, ==, CB_TILT_ACTIVATION_ALWAYS);
  g_assert_cmpfloat_with_epsilon(lm->tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpint(lm->gyro.mode, ==, CB_GYRO_MODE_OFF);
  g_assert_cmpint(lm->touchpad.mode, ==, CB_TOUCHPAD_MODE_OFF);

  g_unlink(path);
  g_unlink(int_path);
  g_rmdir(tmp_dir);
}

static void
test_phase12_profiles_crud_and_validation(void)
{
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();
  g_assert_cmpuint(cb_app_config_get_profile_count(cfg), ==, 1);
  g_assert_cmpuint(cb_app_config_get_active_profile_index(cfg), ==, 0);
  g_assert_cmpstr(cb_app_config_get_active_profile_name(cfg), ==, "Default");

  /* Cannot delete the last remaining profile */
  g_assert_false(cb_app_config_delete_profile(cfg, 0));

  /* Configure Default profile and create a new profile */
  CbMappingConfig *def_m = cb_app_config_get_active_mapping(cfg);
  g_assert_true(cb_mapping_config_set_binding(def_m, CB_INPUT_SOUTH, cb_action_key(KEY_SPACE)));
  cb_mapping_config_set_trigger_threshold(def_m, 0.55);

  size_t fps_idx = 0;
  g_assert_true(cb_app_config_create_profile(cfg, "  fps  ", &fps_idx));
  g_assert_cmpuint(fps_idx, ==, 1);
  g_assert_cmpstr(cb_app_config_get_profile_name(cfg, fps_idx), ==, "fps");

  /* Duplicate rejection (case-insensitive) & invalid names */
  g_assert_false(cb_app_config_create_profile(cfg, "FPS", NULL));
  g_assert_false(cb_app_config_create_profile(cfg, "", NULL));
  g_assert_false(cb_app_config_create_profile(cfg, "   ", NULL));
  g_assert_false(cb_app_config_create_profile(cfg, "Bad\nName", NULL));
  g_assert_false(cb_app_config_create_profile(cfg, "\xFF\xFE", NULL));

  /* Case-only rename on the same profile succeeds */
  g_assert_true(cb_app_config_can_use_profile_name(cfg, "FPS", (ssize_t)fps_idx));
  g_assert_false(cb_app_config_can_use_profile_name(cfg, "FPS", -1));
  g_assert_true(cb_app_config_rename_profile(cfg, fps_idx, "FPS"));
  g_assert_cmpstr(cb_app_config_get_profile_name(cfg, fps_idx), ==, "FPS");

  /* Lookup exact & case-insensitive */
  size_t found = 99;
  g_assert_true(cb_app_config_find_profile_by_name(cfg, "fps", &found));
  g_assert_cmpuint(found, ==, 1);

  /* Deep duplication copies bindings & thresholds independently */
  size_t dup_idx = 0;
  g_assert_true(cb_app_config_duplicate_profile(cfg, 0, NULL, &dup_idx));
  g_assert_cmpstr(cb_app_config_get_profile_name(cfg, dup_idx), ==, "Default (2)");
  const CbMappingConfig *dup_m = cb_app_config_get_profile_mapping_const(cfg, dup_idx);
  g_assert_cmpuint(dup_m->bindings[CB_INPUT_SOUTH].data.keycode, ==, KEY_SPACE);
  g_assert_cmpfloat_with_epsilon(dup_m->trigger_threshold, 0.55, 1e-6);

  /* Mutating duplicated profile does not mutate Default */
  g_assert_true(cb_app_config_set_active_profile_index(cfg, dup_idx));
  cb_mapping_config_set_trigger_threshold(cb_app_config_get_active_mapping(cfg), 0.25);
  g_assert_cmpfloat_with_epsilon(
    cb_app_config_get_profile_mapping_const(cfg, 0)->trigger_threshold, 0.55, 1e-6);

  /* Deleting active profile adjusts active_profile_idx safely */
  g_assert_true(cb_app_config_delete_profile(cfg, dup_idx));
  g_assert_cmpuint(cb_app_config_get_profile_count(cfg), ==, 2);
  g_assert_cmpuint(cb_app_config_get_active_profile_index(cfg), ==, 1);

  /* Multibyte UTF-8 truncation respects char boundary & max length with unique suffix */
  g_autoptr(GString) long_utf8 = g_string_new(NULL);
  for (int i = 0; i < 70; i++)
    g_string_append(long_utf8, "é");
  g_autofree char *u1 = cb_app_config_make_unique_profile_name(cfg, long_utf8->str);
  g_assert_true(g_utf8_validate(u1, -1, NULL));
  g_assert_cmpint(g_utf8_strlen(u1, -1), ==, CB_PROFILE_NAME_MAX_LEN);
  g_assert_true(cb_app_config_create_profile(cfg, u1, NULL));

  g_autofree char *u2 = cb_app_config_make_unique_profile_name(cfg, u1);
  g_assert_true(g_utf8_validate(u2, -1, NULL));
  g_assert_cmpint(g_utf8_strlen(u2, -1), <=, CB_PROFILE_NAME_MAX_LEN);
  g_assert_true(g_str_has_suffix(u2, " (2)"));

  /* Filename sanitization */
  g_autofree char *f1 = cb_app_config_sanitize_export_filename("FPS / Aim: <Pro>");
  g_assert_cmpstr(f1, ==, "FPS - Aim- -Pro-.json");
  g_autofree char *f2 = cb_app_config_sanitize_export_filename("...  ");
  g_assert_cmpstr(f2, ==, "profile.json");
}

static void
test_phase12_json_v2_and_v1_migration(void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p12-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *v2_path = g_build_filename(tmp_dir, "v2.json", NULL);
  g_autofree char *v1_path = g_build_filename(tmp_dir, "v1.json", NULL);

  g_autoptr(CbAppConfig) orig = cb_app_config_new();
  cb_app_config_set_portal_restore_token(orig, "tok-v2-xyz");
  cb_app_config_set_run_in_background(orig, true);
  g_assert_true(cb_app_config_rename_profile(orig, 0, "Work & Browse"));
  g_assert_true(cb_mapping_config_set_binding(
    cb_app_config_get_active_mapping(orig), CB_INPUT_SOUTH, cb_action_key(KEY_ENTER)));

  size_t mc_idx = 0;
  g_assert_true(cb_app_config_create_profile(orig, "Minecraft", &mc_idx));
  g_assert_true(cb_app_config_set_active_profile_index(orig, mc_idx));
  CbMappingConfig *mc_m = cb_app_config_get_active_mapping(orig);
  g_assert_true(cb_mapping_config_set_binding(mc_m, CB_INPUT_SOUTH, cb_action_key(KEY_SPACE)));
  cb_mapping_config_set_global_hold_delay_ms(mc_m, 500.0);

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, v2_path, &error));
  g_assert_no_error(error);

  /* Load v2 into fresh config — verify no stray "Default" remains */
  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, v2_path, &error));
  g_assert_no_error(error);

  g_assert_cmpuint(cb_app_config_get_profile_count(loaded), ==, 2);
  g_assert_cmpstr(cb_app_config_get_profile_name(loaded, 0), ==, "Work & Browse");
  g_assert_cmpstr(cb_app_config_get_profile_name(loaded, 1), ==, "Minecraft");
  g_assert_cmpuint(cb_app_config_get_active_profile_index(loaded), ==, 1);
  g_assert_cmpstr(cb_app_config_get_active_profile_name(loaded), ==, "Minecraft");
  g_assert_cmpstr(loaded->portal_restore_token, ==, "tok-v2-xyz");
  g_assert_true(loaded->run_in_background);
  g_assert_cmpuint(cb_app_config_get_active_mapping_const(loaded)->bindings[CB_INPUT_SOUTH].data.keycode,
                   ==, KEY_SPACE);
  g_assert_cmpfloat_with_epsilon(cb_app_config_get_active_mapping_const(loaded)->hold_delay_ms,
                                 500.0, 1e-6);
  g_assert_cmpuint(cb_app_config_get_profile_mapping_const(loaded, 0)->bindings[CB_INPUT_SOUTH].data.keycode,
                   ==, KEY_ENTER);

  /* Legacy v1 migration -> creates single "Default" profile preserving token & mapping */
  const char *v1_json =
    "{"
    "  \"version\": 1,"
    "  \"portal\": {\"restore_token\": \"legacy-tok-99\"},"
    "  \"mapping\": {"
    "    \"trigger_threshold\": 0.60,"
    "    \"bindings\": {\"north\": {\"type\": \"key\", \"code\": \"KEY_E\"}}"
    "  }"
    "}";
  g_assert_true(g_file_set_contents(v1_path, v1_json, -1, NULL));
  g_assert_true(cb_app_config_load_from_file(loaded, v1_path, &error));
  g_assert_no_error(error);
  g_assert_cmpuint(cb_app_config_get_profile_count(loaded), ==, 1);
  g_assert_cmpstr(cb_app_config_get_active_profile_name(loaded), ==, "Default");
  g_assert_cmpstr(loaded->portal_restore_token, ==, "legacy-tok-99");
  g_assert_false(loaded->run_in_background);
  g_assert_cmpfloat_with_epsilon(cb_app_config_get_active_mapping_const(loaded)->trigger_threshold,
                                 0.60, 1e-6);
  g_assert_cmpuint(cb_app_config_get_active_mapping_const(loaded)->bindings[CB_INPUT_NORTH].data.keycode,
                   ==, KEY_E);

  g_unlink(v2_path);
  g_unlink(v1_path);
  g_rmdir(tmp_dir);
}

static void
test_phase12_profile_export_and_import(void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p12-exp-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *exp_path = g_build_filename(tmp_dir, "minecraft.json", NULL);
  g_autofree char *bad_path = g_build_filename(tmp_dir, "not_a_profile.json", NULL);

  g_autoptr(CbAppConfig) src = cb_app_config_new();
  cb_app_config_set_portal_restore_token(src, "super-secret-token");
  cb_app_config_set_run_in_background(src, true);

  size_t idx = 0;
  g_assert_true(cb_app_config_create_profile(src, "Minecraft", &idx));
  g_assert_true(cb_app_config_set_active_profile_index(src, idx));
  CbMappingConfig *m = cb_app_config_get_active_mapping(src);
  g_assert_true(cb_mapping_config_set_binding(m, CB_INPUT_EAST, cb_action_key(KEY_Q)));
  cb_mapping_config_set_scroll_rate(m, 24.0);

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_export_profile_to_file(src, idx, exp_path, &error));
  g_assert_no_error(error);

  /* Exported profile must NEVER leak portal_restore_token or run_in_background */
  g_autofree char *raw_text = NULL;
  g_assert_true(g_file_get_contents(exp_path, &raw_text, NULL, &error));
  g_assert_no_error(error);
  g_assert_null(strstr(raw_text, "super-secret-token"));
  g_assert_null(strstr(raw_text, "restore_token"));
  g_assert_null(strstr(raw_text, "run_in_background"));

  /* Import into fresh config */
  g_autoptr(CbAppConfig) dst = cb_app_config_new();
  size_t imp1 = 0;
  g_assert_true(cb_app_config_import_profile_from_file(dst, exp_path, &imp1, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(cb_app_config_get_profile_name(dst, imp1), ==, "Minecraft");
  const CbMappingConfig *imp_m = cb_app_config_get_profile_mapping_const(dst, imp1);
  g_assert_cmpuint(imp_m->bindings[CB_INPUT_EAST].data.keycode, ==, KEY_Q);
  g_assert_cmpfloat_with_epsilon(imp_m->scroll_rate, 24.0, 1e-6);

  /* Re-importing deduplicates name automatically */
  size_t imp2 = 0;
  g_assert_true(cb_app_config_import_profile_from_file(dst, exp_path, &imp2, &error));
  g_assert_no_error(error);
  g_assert_cmpstr(cb_app_config_get_profile_name(dst, imp2), ==, "Minecraft (2)");

  /* Reject non-profile JSON */
  g_assert_true(g_file_set_contents(bad_path, "{\"version\": 2, \"profiles\": []}", -1, NULL));
  g_assert_false(cb_app_config_import_profile_from_file(dst, bad_path, NULL, &error));
  g_assert_nonnull(error);
  g_clear_error(&error);

  g_unlink(exp_path);
  g_unlink(bad_path);
  g_rmdir(tmp_dir);
}

static void
test_phase13_background_status_formatting(void)
{
  g_autofree char *s_active = cb_format_background_status_message(CB_BG_STATUS_ACTIVE, "Minecraft");
  g_assert_cmpstr(s_active, ==, "Active — Minecraft");

  g_autofree char *s_conn = cb_format_background_status_message(CB_BG_STATUS_CONNECTING, "FPS");
  g_assert_cmpstr(s_conn, ==, "Connecting — FPS");

  g_autofree char *s_idle = cb_format_background_status_message(CB_BG_STATUS_IDLE, NULL);
  g_assert_cmpstr(s_idle, ==, "Idle — Default");

  /* Control chars & newlines stripped to single line */
  g_autofree char *s_ctrl = cb_format_background_status_message(CB_BG_STATUS_ACTIVE, "Line1\nLine2\tTest");
  g_assert_cmpstr(s_ctrl, ==, "Active — Line1 Line2 Test");

  /* Invalid UTF-8 sanitized */
  g_autofree char *s_bad = cb_format_background_status_message(CB_BG_STATUS_IDLE, "Bad\xFFName");
  g_assert_true(g_utf8_validate(s_bad, -1, NULL));

  /* Long multibyte UTF-8 clamped <= 95 bytes on valid UTF-8 boundary with ellipsis */
  g_autoptr(GString) long_name = g_string_new(NULL);
  for (int i = 0; i < 60; i++)
    g_string_append(long_name, "é");
  g_autofree char *s_long = cb_format_background_status_message(CB_BG_STATUS_CONNECTING, long_name->str);
  g_assert_true(g_utf8_validate(s_long, -1, NULL));
  g_assert_cmpuint(strlen(s_long), <=, 95);
  g_assert_cmpint(g_utf8_strlen(s_long, -1), <, 96);
  g_assert_true(g_str_has_suffix(s_long, "…"));
}

static void
test_phase16_stick_scroll_and_haptics(void)
{
  /* 1. CB_STICK_MODE_SCROLL defaults, clamping, and active-input deactivation */
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();
  g_assert_true(cfg->vibration_enabled);
  g_assert_cmpint(cfg->vibration_intensity, ==, CB_VIBRATION_INTENSITY_DEFAULT);
  g_assert_true(cfg->vibration_system_feedback);

  CbMappingConfig *m = cb_app_config_get_active_mapping(cfg);
  g_assert_cmpfloat_with_epsilon(m->sticks[CB_STICK_RIGHT].scroll_speed,
                                 CB_STICK_SCROLL_SPEED_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(m->sticks[CB_STICK_RIGHT].scroll_curve,
                                 CB_STICK_SCROLL_CURVE_DEFAULT, 1e-6);
  g_assert_false(m->sticks[CB_STICK_RIGHT].scroll_invert_x);
  g_assert_false(m->sticks[CB_STICK_RIGHT].scroll_invert_y);

  g_assert_true(cb_mapping_config_set_stick_mode(m, CB_STICK_RIGHT, CB_STICK_MODE_SCROLL));
  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_RSTICK_UP));
  g_assert_false(cb_mapping_config_is_input_active(m, CB_INPUT_RSTICK_LEFT));
  g_assert_true(cb_mapping_config_is_input_active(m, CB_INPUT_R3));
  g_assert_false(cb_mapping_config_set_stick_mode(m, CB_STICK_RIGHT, (CbStickMode)99));

  g_assert_true(cb_mapping_config_set_stick_scroll_params(
    m, CB_STICK_RIGHT, 9999.0, 0.1, true, true));
  g_assert_cmpfloat_with_epsilon(m->sticks[CB_STICK_RIGHT].scroll_speed,
                                 CB_STICK_SCROLL_SPEED_MAX, 1e-6);
  g_assert_cmpfloat_with_epsilon(m->sticks[CB_STICK_RIGHT].scroll_curve,
                                 CB_STICK_SCROLL_CURVE_MIN, 1e-6);
  g_assert_true(m->sticks[CB_STICK_RIGHT].scroll_invert_x);
  g_assert_true(m->sticks[CB_STICK_RIGHT].scroll_invert_y);

  g_assert_true(cb_mapping_config_set_stick_scroll_params(
    m, CB_STICK_RIGHT, 750.0, 1.8, false, true));

  /* 2. Action haptic validation, CB_ACTION_NONE reset, and Gyro haptic */
  CbAction press_a = cb_action_key(KEY_E);
  press_a.haptic = CB_HAPTIC_SUBTLE;
  g_assert_true(cb_action_is_valid(&press_a));
  g_assert_true(cb_mapping_config_set_binding(m, CB_INPUT_SOUTH, press_a));

  CbAction hold_a = cb_action_key(KEY_TAB);
  hold_a.haptic = CB_HAPTIC_STRONG;
  g_assert_true(cb_mapping_config_set_hold_binding(m, CB_INPUT_SOUTH, hold_a));

  CbAction bad_h = cb_action_key(KEY_A);
  bad_h.haptic = (CbHapticStrength)42;
  g_assert_false(cb_action_is_valid(&bad_h));
  g_assert_false(cb_mapping_config_set_binding(m, CB_INPUT_NORTH, bad_h));

  CbAction none_with_h = cb_action_none();
  none_with_h.haptic = CB_HAPTIC_STRONG;
  g_assert_true(cb_mapping_config_set_binding(m, CB_INPUT_WEST, none_with_h));
  g_assert_cmpint(cb_mapping_config_get_binding(m, CB_INPUT_WEST)->haptic, ==, CB_HAPTIC_OFF);

  m->gyro.mode = CB_GYRO_MODE_LONG_PRESS;
  m->gyro.haptic = CB_HAPTIC_MEDIUM;

  /* 3. Global vibration config setters & clamping */
  cb_app_config_set_vibration_enabled(cfg, false);
  cb_app_config_set_vibration_intensity(cfg, 250);
  g_assert_cmpint(cfg->vibration_intensity, ==, CB_VIBRATION_INTENSITY_MAX);
  cb_app_config_set_vibration_intensity(cfg, -5);
  g_assert_cmpint(cfg->vibration_intensity, ==, CB_VIBRATION_INTENSITY_MIN);
  cb_app_config_set_vibration_intensity(cfg, 80);
  cb_app_config_set_vibration_system_feedback(cfg, false);

  /* 4. JSON round-trip (config.json) */
  g_autofree char *tmp_dir = g_dir_make_tmp("cb-p16-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *cfg_path = g_build_filename(tmp_dir, "config.json", NULL);
  g_autoptr(GError) err = NULL;
  g_assert_true(cb_app_config_save_to_file(cfg, cfg_path, &err));
  g_assert_no_error(err);

  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, cfg_path, &err));
  g_assert_no_error(err);

  g_assert_false(loaded->vibration_enabled);
  g_assert_cmpint(loaded->vibration_intensity, ==, 80);
  g_assert_false(loaded->vibration_system_feedback);

  const CbMappingConfig *lm = cb_app_config_get_active_mapping_const(loaded);
  g_assert_cmpint(lm->sticks[CB_STICK_RIGHT].mode, ==, CB_STICK_MODE_SCROLL);
  g_assert_cmpfloat_with_epsilon(lm->sticks[CB_STICK_RIGHT].scroll_speed, 750.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(lm->sticks[CB_STICK_RIGHT].scroll_curve, 1.8, 1e-6);
  g_assert_false(lm->sticks[CB_STICK_RIGHT].scroll_invert_x);
  g_assert_true(lm->sticks[CB_STICK_RIGHT].scroll_invert_y);
  g_assert_cmpint(cb_mapping_config_get_binding(lm, CB_INPUT_SOUTH)->haptic, ==, CB_HAPTIC_SUBTLE);
  g_assert_cmpint(cb_mapping_config_get_hold_binding(lm, CB_INPUT_SOUTH)->haptic, ==, CB_HAPTIC_STRONG);
  g_assert_cmpint(lm->gyro.haptic, ==, CB_HAPTIC_MEDIUM);

  /* 5. Profile export preserves scroll & haptic, never leaks global vibration */
  g_autofree char *exp_path = g_build_filename(tmp_dir, "export.json", NULL);
  g_assert_true(cb_app_config_export_profile_to_file(cfg, 0, exp_path, &err));
  g_assert_no_error(err);
  g_autofree char *exp_json = NULL;
  g_assert_true(g_file_get_contents(exp_path, &exp_json, NULL, &err));
  g_assert_null(strstr(exp_json, "\"vibration\""));
  g_assert_nonnull(strstr(exp_json, "\"scroll\""));
  g_assert_nonnull(strstr(exp_json, "\"strong\""));

  g_autoptr(CbAppConfig) dst = cb_app_config_new();
  size_t imp_idx = 0;
  g_assert_true(cb_app_config_import_profile_from_file(dst, exp_path, &imp_idx, &err));
  g_assert_no_error(err);
  const CbMappingConfig *im = cb_app_config_get_profile_mapping_const(dst, imp_idx);
  g_assert_cmpint(im->sticks[CB_STICK_RIGHT].mode, ==, CB_STICK_MODE_SCROLL);
  g_assert_cmpint(cb_mapping_config_get_hold_binding(im, CB_INPUT_SOUTH)->haptic, ==, CB_HAPTIC_STRONG);
  g_assert_cmpint(im->gyro.haptic, ==, CB_HAPTIC_MEDIUM);
  g_assert_true(dst->vibration_enabled);
  g_assert_cmpint(dst->vibration_intensity, ==, CB_VIBRATION_INTENSITY_DEFAULT);

  /* 6. cb_compute_rumble_params() validation & scaling */
  uint16_t low = 0, high = 0;
  uint32_t dur = 0;
  g_assert_false(cb_compute_rumble_params(CB_HAPTIC_OFF, CB_HAPTIC_PATTERN_PRESS, 60, &low, &high, &dur));
  g_assert_false(cb_compute_rumble_params((CbHapticStrength)9, CB_HAPTIC_PATTERN_PRESS, 60, &low, &high, &dur));
  g_assert_false(cb_compute_rumble_params(CB_HAPTIC_MEDIUM, (CbHapticPattern)99, 60, &low, &high, &dur));
  g_assert_true(cb_compute_rumble_params(CB_HAPTIC_STRONG, CB_HAPTIC_PATTERN_PRESS, 100, NULL, NULL, NULL));

  uint16_t low_sub = 0, high_sub = 0, low_med = 0, high_med = 0, low_str = 0, high_str = 0;
  uint32_t dur_sub = 0, dur_med = 0, dur_str = 0, dur_lp = 0;
  g_assert_true(cb_compute_rumble_params(CB_HAPTIC_SUBTLE, CB_HAPTIC_PATTERN_PRESS, 75, &low_sub, &high_sub, &dur_sub));
  g_assert_true(cb_compute_rumble_params(CB_HAPTIC_MEDIUM, CB_HAPTIC_PATTERN_PRESS, 75, &low_med, &high_med, &dur_med));
  g_assert_true(cb_compute_rumble_params(CB_HAPTIC_STRONG, CB_HAPTIC_PATTERN_PRESS, 75, &low_str, &high_str, &dur_str));
  g_assert_true(cb_compute_rumble_params(CB_HAPTIC_STRONG, CB_HAPTIC_PATTERN_LONG_PRESS, 75, NULL, NULL, &dur_lp));
  g_assert_cmpuint(low_sub, >, 0);
  g_assert_cmpuint(high_sub, >, low_sub);
  g_assert_cmpuint(high_med, >, high_sub);
  g_assert_cmpuint(high_str, >, high_med);
  g_assert_cmpuint(low_str, >, low_med);
  g_assert_cmpuint(dur_med, >, dur_sub);
  g_assert_cmpuint(dur_str, >, dur_med);
  g_assert_cmpuint(dur_lp, >, dur_str);

  g_remove(cfg_path);
  g_remove(exp_path);
  g_rmdir(tmp_dir);
}

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/keycodes/validation_and_xkb", test_keycode_validation_and_xkb);
  g_test_add_func("/mapping/action_labels_and_bindings", test_action_labels_and_bindings);
  g_test_add_func("/mapping/stick_modes_and_clamping", test_stick_modes_and_clamping);
  g_test_add_func("/mapping/json_roundtrip_and_security", test_json_roundtrip_and_security);
  g_test_add_func("/mapping/input_display_names", test_input_display_names);
  g_test_add_func("/mapping/combos_macros_and_hold_bindings",
                  test_combos_macros_and_hold_bindings);
  g_test_add_func("/mapping/phase8_json_roundtrip_and_migration",
                  test_phase8_json_roundtrip_and_migration);
  g_test_add_func("/mapping/phase10_sensor_configs_and_json",
                  test_phase10_sensor_configs_and_json);
  g_test_add_func("/mapping/phase12_profiles_crud_and_validation",
                  test_phase12_profiles_crud_and_validation);
  g_test_add_func("/mapping/phase12_json_v2_and_v1_migration",
                  test_phase12_json_v2_and_v1_migration);
  g_test_add_func("/mapping/phase12_profile_export_and_import",
                  test_phase12_profile_export_and_import);
  g_test_add_func("/mapping/phase13_background_status_formatting",
                  test_phase13_background_status_formatting);
  g_test_add_func("/mapping/phase16_stick_scroll_and_haptics",
                  test_phase16_stick_scroll_and_haptics);

  return g_test_run();
}
