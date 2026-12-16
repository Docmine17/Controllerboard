#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define CB_CONFIG_SCHEMA_VERSION 2
#define CB_PROFILE_NAME_MAX_LEN 64
#define CB_PROFILE_MAX_COUNT 64
#define CB_PROFILE_DEFAULT_NAME "Default"
#define CB_PROFILE_EXPORT_FORMAT "controllerboard-profile"
#define CB_PROFILE_EXPORT_VERSION 1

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

#define CB_STICK_SCROLL_SPEED_MIN 50.0
#define CB_STICK_SCROLL_SPEED_MAX 2000.0
#define CB_STICK_SCROLL_SPEED_DEFAULT 300.0

#define CB_STICK_SCROLL_CURVE_MIN 1.0
#define CB_STICK_SCROLL_CURVE_MAX 3.5
#define CB_STICK_SCROLL_CURVE_DEFAULT 2.0

#define CB_VIBRATION_INTENSITY_MIN 10
#define CB_VIBRATION_INTENSITY_MAX 100
#define CB_VIBRATION_INTENSITY_DEFAULT 75

#define CB_TRIGGER_THRESHOLD_MIN 0.05
#define CB_TRIGGER_THRESHOLD_MAX 0.95
#define CB_TRIGGER_THRESHOLD_DEFAULT 0.35

#define CB_SCROLL_RATE_MIN 0.0
#define CB_SCROLL_RATE_MAX 60.0
#define CB_SCROLL_RATE_DEFAULT 12.0

#define CB_SCROLL_DELAY_MIN 0.0
#define CB_SCROLL_DELAY_MAX 1000.0
#define CB_SCROLL_DELAY_DEFAULT 280.0

#define CB_HOLD_DELAY_MIN 100.0
#define CB_HOLD_DELAY_MAX 2000.0
#define CB_HOLD_DELAY_DEFAULT 350.0

#define CB_GYRO_SENSITIVITY_MIN 0.5
#define CB_GYRO_SENSITIVITY_MAX 25.0
#define CB_GYRO_SENSITIVITY_DEFAULT 5.0
#define CB_GYRO_PX_PER_RAD_UNIT 100.0

#define CB_GYRO_DEADZONE_MIN 0.0
#define CB_GYRO_DEADZONE_MAX 20.0
#define CB_GYRO_DEADZONE_DEFAULT 2.0

#define CB_TILT_THRESHOLD_MIN 10.0
#define CB_TILT_THRESHOLD_MAX 60.0
#define CB_TILT_THRESHOLD_DEFAULT 25.0

#define CB_TILT_FLICK_SPEED_MIN 80.0
#define CB_TILT_FLICK_SPEED_MAX 450.0
#define CB_TILT_FLICK_SPEED_DEFAULT 180.0

#define CB_TOUCHPAD_SENSITIVITY_MIN 200.0
#define CB_TOUCHPAD_SENSITIVITY_MAX 4000.0
#define CB_TOUCHPAD_SENSITIVITY_DEFAULT 1200.0

#define CB_COMBO_MAX_ITEMS 6
#define CB_MACRO_MAX_STEPS 32
#define CB_MACRO_STEP_DELAY_MAX_MS 10000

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
  CB_INPUT_STANDARD_COUNT,

  /* SDL3 extra physical buttons (discovered via SDL_GamepadHasButton) */
  CB_INPUT_TOUCHPAD = CB_INPUT_STANDARD_COUNT,
  CB_INPUT_MISC1,
  CB_INPUT_L_PADDLE1,
  CB_INPUT_R_PADDLE1,
  CB_INPUT_L_PADDLE2,
  CB_INPUT_R_PADDLE2,
  CB_INPUT_MISC2,
  CB_INPUT_MISC3,
  CB_INPUT_MISC4,
  CB_INPUT_MISC5,
  CB_INPUT_MISC6,

  /* Touchpad Split Click virtual halves */
  CB_INPUT_TOUCHPAD_LEFT,
  CB_INPUT_TOUCHPAD_RIGHT,

  /* Accelerometer 4-way Tilt virtual directions */
  CB_INPUT_TILT_LEFT,
  CB_INPUT_TILT_RIGHT,
  CB_INPUT_TILT_FORWARD,
  CB_INPUT_TILT_BACK,

  CB_INPUT_COUNT,
} CbInputId;

#define CB_INPUT_EXTRA_FIRST CB_INPUT_TOUCHPAD
#define CB_INPUT_EXTRA_LAST  CB_INPUT_MISC6
#define CB_INPUT_EXTRA_COUNT ((CB_INPUT_EXTRA_LAST - CB_INPUT_EXTRA_FIRST) + 1)

typedef enum {
  CB_STICK_LEFT = 0,
  CB_STICK_RIGHT = 1,
  CB_STICK_COUNT = 2,
} CbStickId;

/**
 * Analog stick behavior mode. Mouse movement and Precision Scroll apply at the
 * whole-stick level (never to individual directions or buttons).
 */
typedef enum {
  CB_STICK_MODE_DIRECTIONAL = 0,
  CB_STICK_MODE_MOUSE,
  CB_STICK_MODE_SCROLL,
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
  CB_ACTION_COMBO,
  CB_ACTION_MACRO,
} CbActionType;

typedef enum {
  CB_ACTION_MODE_DEFAULT = 0,
  CB_ACTION_MODE_SINGLE_TAP,
  CB_ACTION_MODE_TOGGLE,
} CbActionMode;

typedef enum {
  CB_HAPTIC_OFF = 0,
  CB_HAPTIC_SUBTLE,
  CB_HAPTIC_MEDIUM,
  CB_HAPTIC_STRONG,
} CbHapticStrength;

typedef enum {
  CB_HAPTIC_PATTERN_PRESS = 0,
  CB_HAPTIC_PATTERN_LONG_PRESS,
  CB_HAPTIC_PATTERN_TOGGLE_ON,
  CB_HAPTIC_PATTERN_TOGGLE_OFF,
  CB_HAPTIC_PATTERN_GYRO_ON,
  CB_HAPTIC_PATTERN_GYRO_OFF,
  CB_HAPTIC_PATTERN_PORTAL_ACTIVE,
  CB_HAPTIC_PATTERN_PROFILE_SWITCH,
  CB_HAPTIC_PATTERN_TEST,
} CbHapticPattern;

typedef enum {
  CB_COMBO_ITEM_KEY = 0,
  CB_COMBO_ITEM_MOUSE_BUTTON,
} CbComboItemKind;

typedef struct {
  CbComboItemKind kind;
  uint32_t code;
} CbComboItem;

typedef struct {
  uint8_t count;
  CbComboItem items[CB_COMBO_MAX_ITEMS];
} CbComboData;

typedef enum {
  CB_MACRO_STEP_KEY_TAP = 0,
  CB_MACRO_STEP_KEY_DOWN,
  CB_MACRO_STEP_KEY_UP,
  CB_MACRO_STEP_MOUSE_TAP,
  CB_MACRO_STEP_MOUSE_DOWN,
  CB_MACRO_STEP_MOUSE_UP,
  CB_MACRO_STEP_SCROLL,
  CB_MACRO_STEP_DELAY,
} CbMacroStepType;

typedef struct {
  uint8_t type;       /* CbMacroStepType */
  uint8_t scroll_dir; /* CbScrollDir for CB_MACRO_STEP_SCROLL */
  uint16_t delay_ms;  /* [1..CB_MACRO_STEP_DELAY_MAX_MS] for CB_MACRO_STEP_DELAY */
  uint32_t code;      /* evdev keycode or mouse button */
} CbMacroStep;

typedef struct {
  uint8_t count;
  CbMacroStep steps[CB_MACRO_MAX_STEPS];
} CbMacroData;

typedef struct {
  CbActionType type;
  CbActionMode mode;       /* Default (hold/repeat), Single Tap (pulse/1-step), or Toggle (latch) */
  CbHapticStrength haptic; /* Tactile controller pulse on trigger (default Off) */
  union {
    uint32_t keycode;
    uint32_t mouse_button;
    CbScrollDir scroll_dir;
    CbComboData combo;
    CbMacroData macro;
  } data;
} CbAction;

typedef struct {
  CbStickMode mode;
  double deadzone;
  double digital_threshold;
  double mouse_speed;
  double mouse_curve;
  double scroll_speed;
  double scroll_curve;
  bool scroll_invert_x;
  bool scroll_invert_y;
} CbStickConfig;

typedef enum {
  CB_GYRO_MODE_OFF = 0,
  CB_GYRO_MODE_ALWAYS,
  CB_GYRO_MODE_HOLD,
  CB_GYRO_MODE_LONG_PRESS,
  CB_GYRO_MODE_TOGGLE,
} CbGyroMode;

typedef enum {
  CB_GYRO_AXIS_COMBINED = 0,
  CB_GYRO_AXIS_YAW,
  CB_GYRO_AXIS_ROLL,
} CbGyroHorizontalAxis;

typedef struct {
  CbGyroMode mode;
  CbInputId activation_input;
  double hold_delay_override_ms; /* 0.0 = inherit global hold_delay_ms (Long Press mode) */
  CbGyroHorizontalAxis h_axis;
  double sensitivity;
  double deadzone_dps;
  bool invert_x;
  bool invert_y;
  CbHapticStrength haptic;
} CbGyroConfig;

typedef enum {
  CB_TILT_ACTIVATION_OFF = 0,
  CB_TILT_ACTIVATION_ALWAYS,
  CB_TILT_ACTIVATION_HOLD,
  CB_TILT_ACTIVATION_LONG_PRESS,
  CB_TILT_ACTIVATION_TOGGLE,
} CbTiltActivation;

typedef enum {
  CB_TILT_STYLE_CONTINUOUS = 0,
  CB_TILT_STYLE_FLICK,
} CbTiltStyle;

typedef struct {
  CbTiltActivation activation;
  CbInputId activation_input;
  double hold_delay_override_ms; /* 0.0 = inherit global hold_delay_ms (Long Press mode) */
  CbTiltStyle style;
  double threshold_deg;
  double flick_speed_dps;
  double neutral[3];
} CbTiltConfig;

typedef enum {
  CB_TOUCHPAD_MODE_OFF = 0,
  CB_TOUCHPAD_MODE_MOUSE,
  CB_TOUCHPAD_MODE_SPLIT_CLICK,
} CbTouchpadMode;

typedef struct {
  CbTouchpadMode mode;
  double sensitivity;
  bool invert_x;
  bool invert_y;
} CbTouchpadConfig;

typedef struct {
  CbAction bindings[CB_INPUT_COUNT];
  CbAction hold_bindings[CB_INPUT_COUNT];
  double hold_delay_overrides_ms[CB_INPUT_COUNT]; /* 0.0 = inherit global hold_delay_ms */
  CbStickConfig sticks[CB_STICK_COUNT];
  CbGyroConfig gyro;
  CbTiltConfig tilt;
  CbTouchpadConfig touchpad;
  double trigger_threshold;
  double scroll_rate;
  double scroll_repeat_delay_ms;
  double hold_delay_ms;
} CbMappingConfig;

/**
 * A single named mapping profile.
 */
typedef struct {
  char *name;
  CbMappingConfig mapping;
} CbProfile;

/**
 * Top-level persisted application config, keeping portal authorization and
 * general app settings separated from named controller mapping profiles.
 */
typedef struct {
  GPtrArray *profiles;       /* element-type: CbProfile*, invariant: len >= 1 */
  size_t active_profile_idx; /* invariant: < profiles->len */
  char *portal_restore_token;
  bool run_in_background;
  bool vibration_enabled;
  int vibration_intensity;
  bool vibration_system_feedback;
} CbAppConfig;

/* Action constructors and helpers */
CbAction cb_action_none(void);
CbAction cb_action_key(uint32_t evdev_keycode);
CbAction cb_action_mouse_button(uint32_t evdev_button);
CbAction cb_action_scroll(CbScrollDir dir);
CbAction cb_action_combo(const CbComboItem *items, size_t count);
CbAction cb_action_macro(const CbMacroStep *steps, size_t count);
CbMacroStep cb_macro_step_key(CbMacroStepType type, uint32_t evdev_keycode);
CbMacroStep cb_macro_step_mouse(CbMacroStepType type, uint32_t evdev_button);
CbMacroStep cb_macro_step_scroll(CbScrollDir dir);
CbMacroStep cb_macro_step_delay(uint16_t delay_ms);
bool cb_action_is_valid(const CbAction *action);
char *cb_action_format_label(const CbAction *action);
const char *cb_action_mode_to_display_name(CbActionMode mode);
bool cb_haptic_strength_is_valid(CbHapticStrength strength);
const char *cb_haptic_strength_to_display_name(CbHapticStrength strength);
bool cb_compute_rumble_params(CbHapticStrength strength,
                              CbHapticPattern pattern,
                              int global_intensity_pct,
                              uint16_t *out_low,
                              uint16_t *out_high,
                              uint32_t *out_duration_ms);

/* Input metadata helpers */
const char *cb_input_id_to_string(CbInputId input);
bool cb_input_id_from_string(const char *str, CbInputId *out_input);
const char *cb_input_id_get_display_name(CbControllerLayout layout, CbInputId input);
const char *cb_controller_layout_to_string(CbControllerLayout layout);
bool cb_input_id_is_extra_button(CbInputId input);
bool cb_input_id_is_tilt(CbInputId input);
bool cb_input_id_is_valid_gyro_activation(CbInputId input);

/* Mapping operations */
void cb_stick_config_set_defaults(CbStickConfig *stick);
void cb_stick_config_normalize(CbStickConfig *stick);

void cb_gyro_config_set_defaults(CbGyroConfig *gyro);
void cb_gyro_config_normalize(CbGyroConfig *gyro);
double cb_mapping_config_get_effective_gyro_hold_delay_ms(const CbMappingConfig *mapping);

void cb_tilt_config_set_defaults(CbTiltConfig *tilt);
void cb_tilt_config_normalize(CbTiltConfig *tilt);
void cb_tilt_config_set_neutral(CbTiltConfig *tilt, const double vec[3]);
bool cb_tilt_config_is_enabled(const CbTiltConfig *tilt);
double cb_mapping_config_get_effective_tilt_hold_delay_ms(const CbMappingConfig *mapping);

void cb_touchpad_config_set_defaults(CbTouchpadConfig *touchpad);
void cb_touchpad_config_normalize(CbTouchpadConfig *touchpad);

void cb_mapping_config_reset(CbMappingConfig *mapping);
bool cb_mapping_config_set_binding(CbMappingConfig *mapping,
                                   CbInputId input,
                                   CbAction action);
void cb_mapping_config_clear_binding(CbMappingConfig *mapping, CbInputId input);
const CbAction *cb_mapping_config_get_binding(const CbMappingConfig *mapping,
                                              CbInputId input);

bool cb_mapping_config_set_hold_binding(CbMappingConfig *mapping,
                                        CbInputId input,
                                        CbAction action);
void cb_mapping_config_clear_hold_binding(CbMappingConfig *mapping, CbInputId input);
const CbAction *cb_mapping_config_get_hold_binding(const CbMappingConfig *mapping,
                                                   CbInputId input);

void cb_mapping_config_set_global_hold_delay_ms(CbMappingConfig *mapping,
                                                double delay_ms);
void cb_mapping_config_set_hold_delay_override_ms(CbMappingConfig *mapping,
                                                  CbInputId input,
                                                  double delay_ms);
void cb_mapping_config_clear_hold_delay_override(CbMappingConfig *mapping,
                                                 CbInputId input);
bool cb_mapping_config_has_hold_delay_override(const CbMappingConfig *mapping,
                                               CbInputId input);
double cb_mapping_config_get_effective_hold_delay_ms(const CbMappingConfig *mapping,
                                                     CbInputId input);

char *cb_mapping_config_format_input_label(const CbMappingConfig *mapping,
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
bool cb_mapping_config_set_stick_scroll_params(CbMappingConfig *mapping,
                                               CbStickId stick,
                                               double scroll_speed,
                                               double scroll_curve,
                                               bool invert_x,
                                               bool invert_y);
void cb_mapping_config_set_trigger_threshold(CbMappingConfig *mapping,
                                             double threshold);
void cb_mapping_config_set_scroll_rate(CbMappingConfig *mapping,
                                       double rate);
void cb_mapping_config_set_scroll_repeat_delay_ms(CbMappingConfig *mapping,
                                                  double delay_ms);

/**
 * Returns false for directional inputs belonging to a stick currently set to
 * a whole-stick mode (CB_STICK_MODE_MOUSE or CB_STICK_MODE_SCROLL); returns
 * true for all other valid inputs.
 */
bool cb_mapping_config_is_input_active(const CbMappingConfig *mapping,
                                       CbInputId input);

/* App config lifecycle, profiles, and JSON persistence */
CbAppConfig *cb_app_config_new(void);
void cb_app_config_free(CbAppConfig *cfg);
void cb_app_config_set_portal_restore_token(CbAppConfig *cfg,
                                            const char *token);
void cb_app_config_set_run_in_background(CbAppConfig *cfg, bool enabled);
void cb_app_config_set_vibration_enabled(CbAppConfig *cfg, bool enabled);
void cb_app_config_set_vibration_intensity(CbAppConfig *cfg, int intensity_pct);
void cb_app_config_set_vibration_system_feedback(CbAppConfig *cfg, bool enabled);

CbMappingConfig *cb_app_config_get_active_mapping(CbAppConfig *cfg);
const CbMappingConfig *cb_app_config_get_active_mapping_const(const CbAppConfig *cfg);
const CbMappingConfig *cb_app_config_get_profile_mapping_const(const CbAppConfig *cfg,
                                                               size_t index);
size_t cb_app_config_get_profile_count(const CbAppConfig *cfg);
size_t cb_app_config_get_active_profile_index(const CbAppConfig *cfg);
const char *cb_app_config_get_profile_name(const CbAppConfig *cfg, size_t index);
const char *cb_app_config_get_active_profile_name(const CbAppConfig *cfg);
bool cb_app_config_find_profile_by_name(const CbAppConfig *cfg,
                                        const char *name,
                                        size_t *out_index);
bool cb_app_config_set_active_profile_index(CbAppConfig *cfg, size_t index);

bool cb_app_config_can_use_profile_name(const CbAppConfig *cfg,
                                        const char *name,
                                        ssize_t ignore_index);
bool cb_app_config_create_profile(CbAppConfig *cfg,
                                  const char *name,
                                  size_t *out_index);
bool cb_app_config_duplicate_profile(CbAppConfig *cfg,
                                     size_t source_index,
                                     const char *new_name,
                                     size_t *out_index);
bool cb_app_config_rename_profile(CbAppConfig *cfg,
                                  size_t index,
                                  const char *new_name);
bool cb_app_config_delete_profile(CbAppConfig *cfg, size_t index);
char *cb_app_config_make_unique_profile_name(const CbAppConfig *cfg,
                                             const char *base_name);
char *cb_app_config_sanitize_export_filename(const char *profile_name);

typedef enum {
  CB_BG_STATUS_IDLE = 0,
  CB_BG_STATUS_CONNECTING,
  CB_BG_STATUS_ACTIVE,
} CbBgStatusKind;

/**
 * Format a single-line status string for org.freedesktop.portal.Background.SetStatus,
 * guaranteed valid UTF-8 and <= 95 bytes (< 96 chars per XDG portal spec).
 */
char *cb_format_background_status_message(CbBgStatusKind kind,
                                          const char *profile_name);

char *cb_app_config_get_default_path(void);
bool cb_app_config_save_to_file(const CbAppConfig *cfg,
                                const char *path,
                                GError **error);
bool cb_app_config_load_from_file(CbAppConfig *cfg,
                                  const char *path,
                                  GError **error);
bool cb_app_config_export_profile_to_file(const CbAppConfig *cfg,
                                          size_t index,
                                          const char *path,
                                          GError **error);
bool cb_app_config_import_profile_from_file(CbAppConfig *cfg,
                                            const char *path,
                                            size_t *out_index,
                                            GError **error);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(CbAppConfig, cb_app_config_free)
