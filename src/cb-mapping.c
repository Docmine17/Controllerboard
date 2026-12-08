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
  [CB_INPUT_RSTICK_LEFT]  = "rstick_left",
  [CB_INPUT_RSTICK_RIGHT] = "rstick_right",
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
  return mode == CB_STICK_MODE_MOUSE ? "mouse" : "directional";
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
cb_action_is_valid(const CbAction *action)
{
  if (action == NULL)
    return false;

  if (!is_valid_action_mode(action->mode))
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
    case CB_INPUT_RSTICK_LEFT:  return "Right Stick Left";
    case CB_INPUT_RSTICK_RIGHT: return "Right Stick Right";
    default:                    return "Input";
  }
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
}

void
cb_stick_config_normalize(CbStickConfig *stick)
{
  g_return_if_fail(stick != NULL);

  if (stick->mode != CB_STICK_MODE_DIRECTIONAL &&
      stick->mode != CB_STICK_MODE_MOUSE)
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
}

void
cb_mapping_config_reset(CbMappingConfig *mapping)
{
  g_return_if_fail(mapping != NULL);

  for (int i = 0; i < CB_INPUT_COUNT; i++)
    mapping->bindings[i] = cb_action_none();

  for (int s = 0; s < CB_STICK_COUNT; s++)
    cb_stick_config_set_defaults(&mapping->sticks[s]);

  mapping->trigger_threshold = CB_TRIGGER_THRESHOLD_DEFAULT;
  mapping->scroll_rate = CB_SCROLL_RATE_DEFAULT;
  mapping->scroll_repeat_delay_ms = CB_SCROLL_DELAY_DEFAULT;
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

  if (action.type == CB_ACTION_NONE)
    action.mode = CB_ACTION_MODE_DEFAULT;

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
cb_mapping_config_set_stick_mode(CbMappingConfig *mapping,
                                 CbStickId stick,
                                 CbStickMode mode)
{
  if (mapping == NULL || (stick != CB_STICK_LEFT && stick != CB_STICK_RIGHT))
    return false;

  if (mode != CB_STICK_MODE_DIRECTIONAL && mode != CB_STICK_MODE_MOUSE)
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

    default:
      return true;
  }
}

CbAppConfig *
cb_app_config_new(void)
{
  CbAppConfig *cfg = g_new0(CbAppConfig, 1);
  cb_mapping_config_reset(&cfg->mapping);
  return cfg;
}

void
cb_app_config_free(CbAppConfig *cfg)
{
  if (cfg == NULL)
    return;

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

char *
cb_app_config_get_default_path(void)
{
  return g_build_filename(g_get_user_config_dir(),
                          "controllerboard",
                          "config.json",
                          NULL);
}

static void
serialize_stick(JsonBuilder *builder, const char *name, const CbStickConfig *stick)
{
  json_builder_set_member_name(builder, name);
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "mode");
  json_builder_add_string_value(builder, stick_mode_to_string(stick->mode));
  json_builder_set_member_name(builder, "deadzone");
  json_builder_add_double_value(builder, stick->deadzone);
  json_builder_set_member_name(builder, "digital_threshold");
  json_builder_add_double_value(builder, stick->digital_threshold);
  json_builder_set_member_name(builder, "mouse_speed");
  json_builder_add_double_value(builder, stick->mouse_speed);
  json_builder_set_member_name(builder, "mouse_curve");
  json_builder_add_double_value(builder, stick->mouse_curve);
  json_builder_end_object(builder);
}

bool
cb_app_config_save_to_file(const CbAppConfig *cfg,
                           const char *path,
                           GError **error)
{
  g_return_val_if_fail(cfg != NULL, false);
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

  /* Portal section (kept independent from mappings) */
  json_builder_set_member_name(builder, "portal");
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "restore_token");
  if (cfg->portal_restore_token != NULL)
    json_builder_add_string_value(builder, cfg->portal_restore_token);
  else
    json_builder_add_null_value(builder);
  json_builder_end_object(builder);

  /* Mapping section */
  json_builder_set_member_name(builder, "mapping");
  json_builder_begin_object(builder);

  json_builder_set_member_name(builder, "trigger_threshold");
  json_builder_add_double_value(builder, cfg->mapping.trigger_threshold);
  json_builder_set_member_name(builder, "scroll_rate");
  json_builder_add_double_value(builder, cfg->mapping.scroll_rate);
  json_builder_set_member_name(builder, "scroll_repeat_delay_ms");
  json_builder_add_double_value(builder, cfg->mapping.scroll_repeat_delay_ms);

  json_builder_set_member_name(builder, "sticks");
  json_builder_begin_object(builder);
  serialize_stick(builder, "left", &cfg->mapping.sticks[CB_STICK_LEFT]);
  serialize_stick(builder, "right", &cfg->mapping.sticks[CB_STICK_RIGHT]);
  json_builder_end_object(builder);

  json_builder_set_member_name(builder, "bindings");
  json_builder_begin_object(builder);
  for (int i = 0; i < CB_INPUT_COUNT; i++) {
    const CbAction *action = &cfg->mapping.bindings[i];
    if (action->type == CB_ACTION_NONE || !cb_action_is_valid(action))
      continue;

    json_builder_set_member_name(builder, INPUT_NAMES[i]);
    json_builder_begin_object(builder);
    switch (action->type) {
      case CB_ACTION_KEY:
        json_builder_set_member_name(builder, "type");
        json_builder_add_string_value(builder, "key");
        json_builder_set_member_name(builder, "code");
        json_builder_add_string_value(builder,
                                      cb_keycode_to_name(action->data.keycode));
        break;
      case CB_ACTION_MOUSE_BUTTON:
        json_builder_set_member_name(builder, "type");
        json_builder_add_string_value(builder, "mouse_button");
        json_builder_set_member_name(builder, "code");
        json_builder_add_string_value(builder,
                                      cb_keycode_to_name(action->data.mouse_button));
        break;
      case CB_ACTION_SCROLL:
        json_builder_set_member_name(builder, "type");
        json_builder_add_string_value(builder, "scroll");
        json_builder_set_member_name(builder, "direction");
        json_builder_add_string_value(builder,
                                      scroll_dir_to_string(action->data.scroll_dir));
        break;
      case CB_ACTION_NONE:
      default:
        break;
    }
    if (action->mode != CB_ACTION_MODE_DEFAULT) {
      json_builder_set_member_name(builder, "mode");
      json_builder_add_string_value(builder, action_mode_to_string(action->mode));
    }
    json_builder_end_object(builder);
  }
  json_builder_end_object(builder);

  json_builder_end_object(builder); /* mapping */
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

static bool
json_object_get_safe_double(JsonObject *obj, const char *member, double *out_val)
{
  if (!json_object_has_member(obj, member))
    return false;

  JsonNode *node = json_object_get_member(obj, member);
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

  cb_stick_config_normalize(stick);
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

  JsonObject *mapping_obj = json_object_get_safe_object(root_obj, "mapping");
  if (mapping_obj != NULL) {
    double val;
    if (json_object_get_safe_double(mapping_obj, "trigger_threshold", &val))
      cb_mapping_config_set_trigger_threshold(&tmp->mapping, val);
    if (json_object_get_safe_double(mapping_obj, "scroll_rate", &val))
      cb_mapping_config_set_scroll_rate(&tmp->mapping, val);
    if (json_object_get_safe_double(mapping_obj, "scroll_repeat_delay_ms", &val))
      cb_mapping_config_set_scroll_repeat_delay_ms(&tmp->mapping, val);

    JsonObject *sticks_obj = json_object_get_safe_object(mapping_obj, "sticks");
    if (sticks_obj != NULL) {
      deserialize_stick(sticks_obj, "left", &tmp->mapping.sticks[CB_STICK_LEFT]);
      deserialize_stick(sticks_obj, "right", &tmp->mapping.sticks[CB_STICK_RIGHT]);
    }

    JsonObject *bindings_obj = json_object_get_safe_object(mapping_obj, "bindings");
    if (bindings_obj != NULL) {
      g_autoptr(GList) members = json_object_get_members(bindings_obj);
      for (GList *l = members; l != NULL; l = l->next) {
        const char *input_name = (const char *)l->data;
        CbInputId input_id;
        if (!cb_input_id_from_string(input_name, &input_id))
          continue;

        JsonObject *act_obj = json_object_get_safe_object(bindings_obj, input_name);
        if (act_obj == NULL)
          continue;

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
        if (g_strcmp0(type_str, "key") == 0) {
          const char *code_str = json_object_get_safe_string(act_obj, "code");
          uint32_t code = 0;
          if (cb_keycode_from_name(code_str, &code) &&
              cb_keycode_is_valid_key(code)) {
            CbAction act = cb_action_key(code);
            act.mode = action_mode;
            cb_mapping_config_set_binding(&tmp->mapping, input_id, act);
          }
        } else if (g_strcmp0(type_str, "mouse_button") == 0) {
          const char *code_str = json_object_get_safe_string(act_obj, "code");
          uint32_t code = 0;
          if (cb_keycode_from_name(code_str, &code) &&
              cb_keycode_is_valid_mouse_button(code)) {
            CbAction act = cb_action_mouse_button(code);
            act.mode = action_mode;
            cb_mapping_config_set_binding(&tmp->mapping, input_id, act);
          }
        } else if (g_strcmp0(type_str, "scroll") == 0) {
          const char *dir_str = json_object_get_safe_string(act_obj, "direction");
          CbScrollDir dir;
          if (scroll_dir_from_string(dir_str, &dir)) {
            CbAction act = cb_action_scroll(dir);
            act.mode = action_mode;
            cb_mapping_config_set_binding(&tmp->mapping, input_id, act);
          }
        }
      }
    }
  }

  /* Commit parsed config */
  cfg->mapping = tmp->mapping;
  cb_app_config_set_portal_restore_token(cfg, tmp->portal_restore_token);
  return true;
}
