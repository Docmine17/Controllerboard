#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define CB_CONFIG_SCHEMA_VERSION 1

#define CB_DEADZONE_MIN 0.05
#define CB_DEADZONE_MAX 0.50
#define CB_DEADZONE_DEFAULT 0.15

#define CB_DIGITAL_THRESHOLD_MIN 0.20
#define CB_DIGITAL_THRESHOLD_MAX 0.90
#define CB_DIGITAL_THRESHOLD_DEFAULT 0.50

#define CB_MOUSE_SPEED_MIN 100.0
#define CB_MOUSE_SPEED_MAX 3000.0
#define CB_MOUSE_SPEED_DEFAULT 900.0

#define CB_MOUSE_CURVE_MIN 1.0
#define CB_MOUSE_CURVE_MAX 3.5
#define CB_MOUSE_CURVE_DEFAULT 2.0

#define CB_TRIGGER_THRESHOLD_MIN 0.05
#define CB_TRIGGER_THRESHOLD_MAX 0.95
#define CB_TRIGGER_THRESHOLD_DEFAULT 0.35

#define CB_SCROLL_RATE_MIN 0.0
#define CB_SCROLL_RATE_MAX 60.0
#define CB_SCROLL_RATE_DEFAULT 12.0

#define CB_SCROLL_DELAY_MIN 0.0
#define CB_SCROLL_DELAY_MAX 1000.0
#define CB_SCROLL_DELAY_DEFAULT 280.0

typedef enum {
  CB_LAYOUT_UNKNOWN = 0,
  CB_LAYOUT_XBOX,
  CB_LAYOUT_PLAYSTATION,
  CB_LAYOUT_NINTENDO,
} CbControllerLayout;

/**
 * Individually mappable gamepad inputs (physical positions aligned with SDL3).
 */
typedef enum {
  CB_INPUT_SOUTH = 0,
  CB_INPUT_EAST,
  CB_INPUT_WEST,
  CB_INPUT_NORTH,
  CB_INPUT_BACK,
  CB_INPUT_GUIDE,
  CB_INPUT_START,
  CB_INPUT_L1,
  CB_INPUT_R1,
  CB_INPUT_L2,
  CB_INPUT_R2,
  CB_INPUT_L3,
  CB_INPUT_R3,
  CB_INPUT_DPAD_UP,
  CB_INPUT_DPAD_DOWN,
  CB_INPUT_DPAD_LEFT,
  CB_INPUT_DPAD_RIGHT,
  CB_INPUT_LSTICK_UP,
  CB_INPUT_LSTICK_DOWN,
  CB_INPUT_LSTICK_LEFT,
  CB_INPUT_LSTICK_RIGHT,
  CB_INPUT_RSTICK_UP,
  CB_INPUT_RSTICK_DOWN,
  CB_INPUT_RSTICK_LEFT,
  CB_INPUT_RSTICK_RIGHT,
  CB_INPUT_COUNT,
} CbInputId;

typedef enum {
  CB_STICK_LEFT = 0,
  CB_STICK_RIGHT = 1,
  CB_STICK_COUNT = 2,
} CbStickId;

/**
 * Analog stick behavior mode. Mouse movement can only be assigned at the
 * whole-stick level (never to individual directions or buttons).
 */
typedef enum {
  CB_STICK_MODE_DIRECTIONAL = 0,
  CB_STICK_MODE_MOUSE,
} CbStickMode;

typedef enum {
  CB_SCROLL_UP = 0,
  CB_SCROLL_DOWN,
  CB_SCROLL_LEFT,
  CB_SCROLL_RIGHT,
} CbScrollDir;

typedef enum {
  CB_ACTION_NONE = 0,
  CB_ACTION_KEY,
  CB_ACTION_MOUSE_BUTTON,
  CB_ACTION_SCROLL,
} CbActionType;

typedef enum {
  CB_ACTION_MODE_DEFAULT = 0,
  CB_ACTION_MODE_SINGLE_TAP,
  CB_ACTION_MODE_TOGGLE,
} CbActionMode;

typedef struct {
  CbActionType type;
  CbActionMode mode; /* Default (hold/repeat), Single Tap (pulse/1-step), or Toggle (latch) */
  union {
    uint32_t keycode;
    uint32_t mouse_button;
    CbScrollDir scroll_dir;
  } data;
} CbAction;

typedef struct {
  CbStickMode mode;
  double deadzone;
  double digital_threshold;
  double mouse_speed;
  double mouse_curve;
} CbStickConfig;

typedef struct {
  CbAction bindings[CB_INPUT_COUNT];
  CbStickConfig sticks[CB_STICK_COUNT];
  double trigger_threshold;
  double scroll_rate;
  double scroll_repeat_delay_ms;
} CbMappingConfig;

/**
 * Top-level persisted application config, keeping portal authorization state
 * separated from controller mappings.
 */
typedef struct {
  CbMappingConfig mapping;
  char *portal_restore_token;
} CbAppConfig;

/* Action constructors and helpers */
CbAction cb_action_none(void);
CbAction cb_action_key(uint32_t evdev_keycode);
CbAction cb_action_mouse_button(uint32_t evdev_button);
CbAction cb_action_scroll(CbScrollDir dir);
bool cb_action_is_valid(const CbAction *action);
char *cb_action_format_label(const CbAction *action);
const char *cb_action_mode_to_display_name(CbActionMode mode);

/* Input metadata helpers */
const char *cb_input_id_to_string(CbInputId input);
bool cb_input_id_from_string(const char *str, CbInputId *out_input);
const char *cb_input_id_get_display_name(CbControllerLayout layout, CbInputId input);
const char *cb_controller_layout_to_string(CbControllerLayout layout);

/* Mapping operations */
void cb_stick_config_set_defaults(CbStickConfig *stick);
void cb_stick_config_normalize(CbStickConfig *stick);

void cb_mapping_config_reset(CbMappingConfig *mapping);
bool cb_mapping_config_set_binding(CbMappingConfig *mapping,
                                   CbInputId input,
                                   CbAction action);
void cb_mapping_config_clear_binding(CbMappingConfig *mapping, CbInputId input);
const CbAction *cb_mapping_config_get_binding(const CbMappingConfig *mapping,
                                              CbInputId input);

bool cb_mapping_config_set_stick_mode(CbMappingConfig *mapping,
                                      CbStickId stick,
                                      CbStickMode mode);
bool cb_mapping_config_set_stick_params(CbMappingConfig *mapping,
                                        CbStickId stick,
                                        double deadzone,
                                        double digital_threshold,
                                        double mouse_speed,
                                        double mouse_curve);
void cb_mapping_config_set_trigger_threshold(CbMappingConfig *mapping,
                                             double threshold);
void cb_mapping_config_set_scroll_rate(CbMappingConfig *mapping,
                                       double rate);
void cb_mapping_config_set_scroll_repeat_delay_ms(CbMappingConfig *mapping,
                                                  double delay_ms);

/**
 * Returns false for directional inputs belonging to a stick currently set to
 * CB_STICK_MODE_MOUSE; returns true for all other valid inputs.
 */
bool cb_mapping_config_is_input_active(const CbMappingConfig *mapping,
                                       CbInputId input);

/* App config lifecycle and JSON persistence */
CbAppConfig *cb_app_config_new(void);
void cb_app_config_free(CbAppConfig *cfg);
void cb_app_config_set_portal_restore_token(CbAppConfig *cfg,
                                            const char *token);

char *cb_app_config_get_default_path(void);
bool cb_app_config_save_to_file(const CbAppConfig *cfg,
                                const char *path,
                                GError **error);
bool cb_app_config_load_from_file(CbAppConfig *cfg,
                                  const char *path,
                                  GError **error);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(CbAppConfig, cb_app_config_free)
