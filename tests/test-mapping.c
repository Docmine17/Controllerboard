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

  return g_test_run();
}
