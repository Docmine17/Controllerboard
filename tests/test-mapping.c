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

  /* Safe defaults: everything unbound */
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    const CbAction *act = cb_mapping_config_get_binding(&cfg->mapping, (CbInputId)i);
    g_assert_nonnull(act);
    g_assert_cmpint(act->type, ==, CB_ACTION_NONE);
    g_assert_null(cb_action_format_label(act));
  }

  /* Bind key, mouse button, and scroll */
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping,
                                              CB_INPUT_LSTICK_UP,
                                              cb_action_key(KEY_W)));
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping,
                                              CB_INPUT_R2,
                                              cb_action_mouse_button(BTN_LEFT)));
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping,
                                              CB_INPUT_DPAD_UP,
                                              cb_action_scroll(CB_SCROLL_UP)));

  /* Invalid payloads are rejected */
  g_assert_false(cb_mapping_config_set_binding(&cfg->mapping,
                                               CB_INPUT_SOUTH,
                                               cb_action_key(BTN_LEFT)));
  g_assert_false(cb_mapping_config_set_binding(&cfg->mapping,
                                               CB_INPUT_SOUTH,
                                               cb_action_mouse_button(KEY_SPACE)));

  g_autofree char *lbl_w = cb_action_format_label(
    cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_LSTICK_UP));
  g_autofree char *lbl_lmb = cb_action_format_label(
    cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_R2));
  g_autofree char *lbl_scr = cb_action_format_label(
    cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_DPAD_UP));

  g_assert_cmpstr(lbl_w, ==, "W");
  g_assert_cmpstr(lbl_lmb, ==, "LMB");
  g_assert_cmpstr(lbl_scr, ==, "Scr ↑");

  cb_mapping_config_clear_binding(&cfg->mapping, CB_INPUT_R2);
  g_assert_cmpint(cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_R2)->type,
                  ==,
                  CB_ACTION_NONE);
}

static void
test_stick_modes_and_clamping(void)
{
  g_autoptr(CbAppConfig) cfg = cb_app_config_new();

  /* Default directional mode: all stick directions active */
  g_assert_true(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_UP));
  g_assert_true(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_RSTICK_RIGHT));

  /* Bind LSTICK_UP, switch left stick to mouse mode -> directional inputs become inactive,
   * while stored binding is preserved if user switches back. */
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping,
                                              CB_INPUT_LSTICK_UP,
                                              cb_action_key(KEY_W)));
  g_assert_true(cb_mapping_config_set_stick_mode(&cfg->mapping,
                                                 CB_STICK_LEFT,
                                                 CB_STICK_MODE_MOUSE));

  g_assert_false(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_UP));
  g_assert_false(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_DOWN));
  g_assert_false(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_RIGHT));
  g_assert_true(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_L3));
  g_assert_true(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_RSTICK_UP));

  /* Switch back -> binding preserved */
  g_assert_true(cb_mapping_config_set_stick_mode(&cfg->mapping,
                                                 CB_STICK_LEFT,
                                                 CB_STICK_MODE_DIRECTIONAL));
  g_assert_true(cb_mapping_config_is_input_active(&cfg->mapping, CB_INPUT_LSTICK_UP));
  g_assert_cmpuint(cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_LSTICK_UP)->data.keycode,
                   ==,
                   KEY_W);

  /* Enforce digital_threshold >= deadzone and NaN safety */
  g_assert_true(cb_mapping_config_set_stick_params(&cfg->mapping,
                                                   CB_STICK_RIGHT,
                                                   0.45,
                                                   0.25,
                                                   99999.0,
                                                   NAN));
  const CbStickConfig *rstick = &cfg->mapping.sticks[CB_STICK_RIGHT];
  g_assert_cmpfloat_with_epsilon(rstick->deadzone, 0.45, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->digital_threshold, 0.45, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->mouse_speed, CB_MOUSE_SPEED_MAX, 1e-6);
  g_assert_cmpfloat_with_epsilon(rstick->mouse_curve, CB_MOUSE_CURVE_DEFAULT, 1e-6);

  cb_mapping_config_set_trigger_threshold(&cfg->mapping, INFINITY);
  g_assert_cmpfloat_with_epsilon(cfg->mapping.trigger_threshold,
                                 CB_TRIGGER_THRESHOLD_DEFAULT,
                                 1e-6);
  cb_mapping_config_set_scroll_rate(&cfg->mapping, -5.0);
  g_assert_cmpfloat_with_epsilon(cfg->mapping.scroll_rate,
                                 CB_SCROLL_RATE_MIN,
                                 1e-6);
  cb_mapping_config_set_scroll_repeat_delay_ms(&cfg->mapping, NAN);
  g_assert_cmpfloat_with_epsilon(cfg->mapping.scroll_repeat_delay_ms,
                                 CB_SCROLL_DELAY_DEFAULT,
                                 1e-6);
  cb_mapping_config_set_scroll_repeat_delay_ms(&cfg->mapping, 5000.0);
  g_assert_cmpfloat_with_epsilon(cfg->mapping.scroll_repeat_delay_ms,
                                 CB_SCROLL_DELAY_MAX,
                                 1e-6);

  /* CB_ACTION_NONE normalizes mode to CB_ACTION_MODE_DEFAULT */
  CbAction none_nr = cb_action_none();
  none_nr.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping, CB_INPUT_NORTH, none_nr));
  g_assert_cmpint(cb_mapping_config_get_binding(&cfg->mapping, CB_INPUT_NORTH)->mode,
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
  cb_app_config_set_portal_restore_token(orig, "secret-restore-token-123");
  CbAction south_act = cb_action_key(KEY_SPACE);
  south_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping,
                                              CB_INPUT_SOUTH,
                                              south_act));
  CbAction r2_act = cb_action_mouse_button(BTN_LEFT);
  r2_act.mode = CB_ACTION_MODE_TOGGLE;
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping,
                                              CB_INPUT_R2,
                                              r2_act));
  CbAction scr_act = cb_action_scroll(CB_SCROLL_DOWN);
  scr_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping,
                                              CB_INPUT_DPAD_DOWN,
                                              scr_act));
  g_assert_true(cb_mapping_config_set_stick_mode(&orig->mapping,
                                                 CB_STICK_RIGHT,
                                                 CB_STICK_MODE_MOUSE));
  g_assert_true(cb_mapping_config_set_stick_params(&orig->mapping,
                                                   CB_STICK_RIGHT,
                                                   0.20,
                                                   0.55,
                                                   1200.0,
                                                   1.8));
  cb_mapping_config_set_trigger_threshold(&orig->mapping, 0.42);
  cb_mapping_config_set_scroll_rate(&orig->mapping, 18.0);
  cb_mapping_config_set_scroll_repeat_delay_ms(&orig->mapping, 320.0);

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

  g_assert_cmpstr(loaded->portal_restore_token, ==, "secret-restore-token-123");
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_KEY);
  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_SOUTH].data.keycode, ==, KEY_SPACE);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_SOUTH].mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_R2].type, ==, CB_ACTION_MOUSE_BUTTON);
  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_R2].data.mouse_button, ==, BTN_LEFT);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_R2].mode, ==, CB_ACTION_MODE_TOGGLE);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_DPAD_DOWN].type, ==, CB_ACTION_SCROLL);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_DPAD_DOWN].data.scroll_dir,
                  ==,
                  CB_SCROLL_DOWN);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_DPAD_DOWN].mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpint(loaded->mapping.sticks[CB_STICK_RIGHT].mode, ==, CB_STICK_MODE_MOUSE);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.sticks[CB_STICK_RIGHT].mouse_speed,
                                 1200.0,
                                 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.trigger_threshold, 0.42, 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.scroll_rate, 18.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.scroll_repeat_delay_ms, 320.0, 1e-6);

  /* Resetting mapping must NOT clear portal_restore_token */
  cb_mapping_config_reset(&loaded->mapping);
  g_assert_cmpstr(loaded->portal_restore_token, ==, "secret-restore-token-123");
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_NONE);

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
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_WEST].type, ==, CB_ACTION_KEY);
  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_WEST].data.keycode, ==, KEY_E);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_WEST].mode, ==, CB_ACTION_MODE_SINGLE_TAP);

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
  g_assert_cmpfloat_with_epsilon(cfg->mapping.hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);
  g_assert_false(cb_mapping_config_has_hold_delay_override(&cfg->mapping, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(&cfg->mapping, CB_INPUT_NORTH),
    CB_HOLD_DELAY_DEFAULT,
    1e-6);

  cb_mapping_config_set_global_hold_delay_ms(&cfg->mapping, 450.0);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(&cfg->mapping, CB_INPUT_NORTH),
    450.0,
    1e-6);

  cb_mapping_config_set_hold_delay_override_ms(&cfg->mapping, CB_INPUT_NORTH, 180.0);
  g_assert_true(cb_mapping_config_has_hold_delay_override(&cfg->mapping, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(&cfg->mapping, CB_INPUT_NORTH),
    180.0,
    1e-6);

  /* <= 0 or NaN clears override back to global */
  cb_mapping_config_set_hold_delay_override_ms(&cfg->mapping, CB_INPUT_NORTH, 0.0);
  g_assert_false(cb_mapping_config_has_hold_delay_override(&cfg->mapping, CB_INPUT_NORTH));
  cb_mapping_config_set_hold_delay_override_ms(&cfg->mapping, CB_INPUT_NORTH, 600.0);
  cb_mapping_config_set_hold_delay_override_ms(&cfg->mapping, CB_INPUT_NORTH, NAN);
  g_assert_false(cb_mapping_config_has_hold_delay_override(&cfg->mapping, CB_INPUT_NORTH));

  /* Dual labels: unmapped, Press only, Hold only, Press + Hold */
  g_assert_null(cb_mapping_config_format_input_label(&cfg->mapping, CB_INPUT_NORTH));
  g_assert_true(cb_mapping_config_set_binding(&cfg->mapping, CB_INPUT_NORTH, cb_action_key(KEY_E)));
  g_autofree char *lbl_p = cb_mapping_config_format_input_label(&cfg->mapping, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_p, ==, "E");

  g_assert_true(cb_mapping_config_set_hold_binding(&cfg->mapping, CB_INPUT_NORTH, cb_action_key(KEY_TAB)));
  g_autofree char *lbl_ph = cb_mapping_config_format_input_label(&cfg->mapping, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_ph, ==, "E · Tab");

  cb_mapping_config_clear_binding(&cfg->mapping, CB_INPUT_NORTH);
  g_autofree char *lbl_h = cb_mapping_config_format_input_label(&cfg->mapping, CB_INPUT_NORTH);
  g_assert_cmpstr(lbl_h, ==, "· Tab");

  /* Reset clears hold bindings, overrides, and restores global hold delay */
  cb_mapping_config_set_hold_delay_override_ms(&cfg->mapping, CB_INPUT_NORTH, 500.0);
  cb_mapping_config_reset(&cfg->mapping);
  g_assert_cmpint(cb_mapping_config_get_hold_binding(&cfg->mapping, CB_INPUT_NORTH)->type,
                  ==,
                  CB_ACTION_NONE);
  g_assert_false(cb_mapping_config_has_hold_delay_override(&cfg->mapping, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(cfg->mapping.hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);
}

static void
test_phase8_json_roundtrip_and_migration(void)
{
  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p8-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *path = g_build_filename(tmp_dir, "config.json", NULL);

  g_autoptr(CbAppConfig) orig = cb_app_config_new();
  cb_mapping_config_set_global_hold_delay_ms(&orig->mapping, 420.0);
  cb_mapping_config_set_hold_delay_override_ms(&orig->mapping, CB_INPUT_NORTH, 220.0);

  const CbComboItem cc[] = {
    { CB_COMBO_ITEM_KEY, KEY_LEFTCTRL },
    { CB_COMBO_ITEM_KEY, KEY_C },
  };
  CbAction combo_act = cb_action_combo(cc, G_N_ELEMENTS(cc));
  combo_act.mode = CB_ACTION_MODE_SINGLE_TAP;
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping, CB_INPUT_NORTH, combo_act));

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
  g_assert_true(cb_mapping_config_set_hold_binding(&orig->mapping, CB_INPUT_NORTH, macro_act));

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, path, &error));
  g_assert_no_error(error);

  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, path, &error));
  g_assert_no_error(error);

  g_assert_cmpfloat_with_epsilon(loaded->mapping.hold_delay_ms, 420.0, 1e-6);
  g_assert_true(cb_mapping_config_has_hold_delay_override(&loaded->mapping, CB_INPUT_NORTH));
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_hold_delay_ms(&loaded->mapping, CB_INPUT_NORTH),
    220.0,
    1e-6);

  const CbAction *p = cb_mapping_config_get_binding(&loaded->mapping, CB_INPUT_NORTH);
  g_assert_cmpint(p->type, ==, CB_ACTION_COMBO);
  g_assert_cmpint(p->mode, ==, CB_ACTION_MODE_SINGLE_TAP);
  g_assert_cmpuint(p->data.combo.count, ==, 2);
  g_assert_cmpuint(p->data.combo.items[0].code, ==, KEY_LEFTCTRL);
  g_assert_cmpuint(p->data.combo.items[1].code, ==, KEY_C);

  const CbAction *h = cb_mapping_config_get_hold_binding(&loaded->mapping, CB_INPUT_NORTH);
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
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_SOUTH].type, ==, CB_ACTION_KEY);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_EAST].type, ==, CB_ACTION_NONE);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_WEST].type, ==, CB_ACTION_NONE);
  g_assert_cmpint(loaded->mapping.bindings[CB_INPUT_NORTH].type, ==, CB_ACTION_NONE);
  /* v1 JSON without hold_delay_ms defaults cleanly to 350 ms */
  g_assert_cmpfloat_with_epsilon(loaded->mapping.hold_delay_ms, CB_HOLD_DELAY_DEFAULT, 1e-6);

  g_unlink(path);
  g_unlink(bad_path);
  g_rmdir(tmp_dir);
}

static void
test_phase10_sensor_configs_and_json(void)
{
  g_autoptr(CbAppConfig) orig = cb_app_config_new();

  /* Safe defaults */
  g_assert_cmpint(orig->mapping.gyro.mode, ==, CB_GYRO_MODE_OFF);
  g_assert_cmpint(orig->mapping.gyro.activation_input, ==, CB_INPUT_L2);
  g_assert_cmpint(orig->mapping.gyro.h_axis, ==, CB_GYRO_AXIS_COMBINED);
  g_assert_cmpfloat_with_epsilon(orig->mapping.gyro.sensitivity, CB_GYRO_SENSITIVITY_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.gyro.deadzone_dps, CB_GYRO_DEADZONE_DEFAULT, 1e-6);
  g_assert_false(cb_tilt_config_is_enabled(&orig->mapping.tilt));
  g_assert_cmpint(orig->mapping.tilt.activation, ==, CB_TILT_ACTIVATION_OFF);
  g_assert_cmpint(orig->mapping.tilt.style, ==, CB_TILT_STYLE_CONTINUOUS);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.threshold_deg, CB_TILT_THRESHOLD_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.flick_speed_dps, CB_TILT_FLICK_SPEED_DEFAULT, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpint(orig->mapping.touchpad.mode, ==, CB_TOUCHPAD_MODE_OFF);
  g_assert_cmpfloat_with_epsilon(orig->mapping.touchpad.sensitivity, CB_TOUCHPAD_SENSITIVITY_DEFAULT, 1e-6);

  /* Input active state gating */
  g_assert_false(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TILT_LEFT));
  g_assert_true(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD));
  g_assert_false(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD_RIGHT));

  orig->mapping.tilt.activation = CB_TILT_ACTIVATION_LONG_PRESS;
  orig->mapping.tilt.activation_input = CB_INPUT_R1;
  orig->mapping.tilt.hold_delay_override_ms = 275.0;
  orig->mapping.tilt.style = CB_TILT_STYLE_FLICK;
  orig->mapping.tilt.flick_speed_dps = 220.0;
  orig->mapping.touchpad.mode = CB_TOUCHPAD_MODE_SPLIT_CLICK;
  g_assert_true(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TILT_LEFT));
  g_assert_false(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD));
  g_assert_true(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD_LEFT));
  g_assert_true(cb_mapping_config_is_input_active(&orig->mapping, CB_INPUT_TOUCHPAD_RIGHT));

  /* Normalization & invalid activation rejection */
  orig->mapping.gyro.activation_input = CB_INPUT_TILT_LEFT;
  orig->mapping.gyro.sensitivity = 999.0;
  orig->mapping.gyro.deadzone_dps = -5.0;
  cb_gyro_config_normalize(&orig->mapping.gyro);
  g_assert_cmpint(orig->mapping.gyro.activation_input, ==, CB_INPUT_L2);
  g_assert_cmpfloat_with_epsilon(orig->mapping.gyro.sensitivity, CB_GYRO_SENSITIVITY_MAX, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.gyro.deadzone_dps, CB_GYRO_DEADZONE_MIN, 1e-6);

  /* Invalid neutral vector falls back to flat {0, 1, 0} */
  const double zero_vec[3] = { 0.0, 0.0, 0.0 };
  cb_tilt_config_set_neutral(&orig->mapping.tilt, zero_vec);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[0], 0.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[2], 0.0, 1e-6);

  /* Valid non-unit neutral vector gets normalized */
  const double tilted_vec[3] = { 0.0, 7.0, -7.0 };
  cb_tilt_config_set_neutral(&orig->mapping.tilt, tilted_vec);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[1], M_SQRT1_2, 1e-5);
  g_assert_cmpfloat_with_epsilon(orig->mapping.tilt.neutral[2], -M_SQRT1_2, 1e-5);

  /* Configure all Phase 10 fields and test JSON round-trip */
  orig->mapping.gyro.mode = CB_GYRO_MODE_LONG_PRESS;
  orig->mapping.gyro.activation_input = CB_INPUT_TOUCHPAD;
  orig->mapping.gyro.hold_delay_override_ms = 225.0;
  orig->mapping.gyro.h_axis = CB_GYRO_AXIS_YAW;
  orig->mapping.gyro.sensitivity = 8.5;
  orig->mapping.gyro.deadzone_dps = 3.5;
  orig->mapping.gyro.invert_x = true;
  orig->mapping.gyro.invert_y = true;
  orig->mapping.tilt.threshold_deg = 32.0;
  orig->mapping.touchpad.mode = CB_TOUCHPAD_MODE_MOUSE;
  orig->mapping.touchpad.sensitivity = 1800.0;
  orig->mapping.touchpad.invert_x = true;
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping, CB_INPUT_MISC1, cb_action_key(KEY_M)));
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping, CB_INPUT_TILT_LEFT, cb_action_key(KEY_Q)));
  g_assert_true(cb_mapping_config_set_binding(&orig->mapping, CB_INPUT_TOUCHPAD_RIGHT, cb_action_mouse_button(BTN_RIGHT)));

  g_autofree char *tmp_dir = g_dir_make_tmp("controllerboard-p10-XXXXXX", NULL);
  g_assert_nonnull(tmp_dir);
  g_autofree char *path = g_build_filename(tmp_dir, "config.json", NULL);

  g_autoptr(GError) error = NULL;
  g_assert_true(cb_app_config_save_to_file(orig, path, &error));
  g_assert_no_error(error);

  g_autoptr(CbAppConfig) loaded = cb_app_config_new();
  g_assert_true(cb_app_config_load_from_file(loaded, path, &error));
  g_assert_no_error(error);

  g_assert_cmpint(loaded->mapping.gyro.mode, ==, CB_GYRO_MODE_LONG_PRESS);
  g_assert_cmpint(loaded->mapping.gyro.activation_input, ==, CB_INPUT_TOUCHPAD);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_gyro_hold_delay_ms(&loaded->mapping), 225.0, 1e-6);
  g_assert_cmpint(loaded->mapping.gyro.h_axis, ==, CB_GYRO_AXIS_YAW);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.gyro.sensitivity, 8.5, 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.gyro.deadzone_dps, 3.5, 1e-6);
  g_assert_true(loaded->mapping.gyro.invert_x);
  g_assert_true(loaded->mapping.gyro.invert_y);

  g_assert_true(cb_tilt_config_is_enabled(&loaded->mapping.tilt));
  g_assert_cmpint(loaded->mapping.tilt.activation, ==, CB_TILT_ACTIVATION_LONG_PRESS);
  g_assert_cmpint(loaded->mapping.tilt.activation_input, ==, CB_INPUT_R1);
  g_assert_cmpfloat_with_epsilon(
    cb_mapping_config_get_effective_tilt_hold_delay_ms(&loaded->mapping), 275.0, 1e-6);
  g_assert_cmpint(loaded->mapping.tilt.style, ==, CB_TILT_STYLE_FLICK);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.tilt.threshold_deg, 32.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.tilt.flick_speed_dps, 220.0, 1e-6);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.tilt.neutral[1], M_SQRT1_2, 1e-5);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.tilt.neutral[2], -M_SQRT1_2, 1e-5);

  g_assert_cmpint(loaded->mapping.touchpad.mode, ==, CB_TOUCHPAD_MODE_MOUSE);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.touchpad.sensitivity, 1800.0, 1e-6);
  g_assert_true(loaded->mapping.touchpad.invert_x);
  g_assert_false(loaded->mapping.touchpad.invert_y);

  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_MISC1].data.keycode, ==, KEY_M);
  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_TILT_LEFT].data.keycode, ==, KEY_Q);
  g_assert_cmpuint(loaded->mapping.bindings[CB_INPUT_TOUCHPAD_RIGHT].data.mouse_button, ==, BTN_RIGHT);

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
  g_assert_cmpint(loaded->mapping.tilt.activation, ==, CB_TILT_ACTIVATION_ALWAYS);
  g_assert_cmpfloat_with_epsilon(loaded->mapping.tilt.neutral[1], 1.0, 1e-6);
  g_assert_cmpint(loaded->mapping.gyro.mode, ==, CB_GYRO_MODE_OFF);
  g_assert_cmpint(loaded->mapping.touchpad.mode, ==, CB_TOUCHPAD_MODE_OFF);

  g_unlink(path);
  g_unlink(int_path);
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

  return g_test_run();
}
