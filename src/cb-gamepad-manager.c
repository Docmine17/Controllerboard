#include "cb-gamepad-manager.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <string.h>

typedef struct {
  SDL_JoystickID id;
  SDL_Gamepad *handle;
  char *name;
  CbControllerLayout layout;
  CbGamepadCapabilities caps;
  SDL_SensorType gyro_sensor_type;
  SDL_SensorType accel_sensor_type;
  bool rumble_active;
} CbGamepadDevice;

typedef struct {
  uint64_t button_mask;
  Sint16 axes[6];
  float gyro[3];
  bool gyro_valid;
  float accel[3];
  bool accel_valid;
  bool touch_down;
  float touch_x;
  float touch_y;
  bool valid;
} RawSnapshot;

struct _CbGamepadManager {
  GObject parent_instance;

  bool sdl_initialized;
  guint poll_source_id;
  guint poll_interval_ms;

  CbGamepadTickCallback tick_cb;
  gpointer tick_user_data;

  GPtrArray *devices; /* element-type: CbGamepadDevice* */
  SDL_JoystickID active_id;

  bool want_gyro;
  bool want_accel;
  bool want_touchpad;

  RawSnapshot last_snapshot;
  CbRawGamepadState last_raw_state;
};

enum {
  SIGNAL_CONTROLLERS_CHANGED,
  SIGNAL_ACTIVE_CHANGED,
  SIGNAL_STATE_UPDATED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbGamepadManager, cb_gamepad_manager, G_TYPE_OBJECT)

typedef struct {
  SDL_GamepadButton sdl_btn;
  CbInputId cb_input;
} ButtonMapEntry;

static const ButtonMapEntry BUTTON_MAP[] = {
  { SDL_GAMEPAD_BUTTON_SOUTH,          CB_INPUT_SOUTH },
  { SDL_GAMEPAD_BUTTON_EAST,           CB_INPUT_EAST },
  { SDL_GAMEPAD_BUTTON_WEST,           CB_INPUT_WEST },
  { SDL_GAMEPAD_BUTTON_NORTH,          CB_INPUT_NORTH },
  { SDL_GAMEPAD_BUTTON_BACK,           CB_INPUT_BACK },
  { SDL_GAMEPAD_BUTTON_GUIDE,          CB_INPUT_GUIDE },
  { SDL_GAMEPAD_BUTTON_START,          CB_INPUT_START },
  { SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,  CB_INPUT_L1 },
  { SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, CB_INPUT_R1 },
  { SDL_GAMEPAD_BUTTON_LEFT_STICK,     CB_INPUT_L3 },
  { SDL_GAMEPAD_BUTTON_RIGHT_STICK,    CB_INPUT_R3 },
  { SDL_GAMEPAD_BUTTON_DPAD_UP,        CB_INPUT_DPAD_UP },
  { SDL_GAMEPAD_BUTTON_DPAD_DOWN,      CB_INPUT_DPAD_DOWN },
  { SDL_GAMEPAD_BUTTON_DPAD_LEFT,      CB_INPUT_DPAD_LEFT },
  { SDL_GAMEPAD_BUTTON_DPAD_RIGHT,     CB_INPUT_DPAD_RIGHT },
  { SDL_GAMEPAD_BUTTON_TOUCHPAD,       CB_INPUT_TOUCHPAD },
  { SDL_GAMEPAD_BUTTON_MISC1,          CB_INPUT_MISC1 },
  { SDL_GAMEPAD_BUTTON_LEFT_PADDLE1,   CB_INPUT_L_PADDLE1 },
  { SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,  CB_INPUT_R_PADDLE1 },
  { SDL_GAMEPAD_BUTTON_LEFT_PADDLE2,   CB_INPUT_L_PADDLE2 },
  { SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,  CB_INPUT_R_PADDLE2 },
  { SDL_GAMEPAD_BUTTON_MISC2,          CB_INPUT_MISC2 },
  { SDL_GAMEPAD_BUTTON_MISC3,          CB_INPUT_MISC3 },
  { SDL_GAMEPAD_BUTTON_MISC4,          CB_INPUT_MISC4 },
  { SDL_GAMEPAD_BUTTON_MISC5,          CB_INPUT_MISC5 },
  { SDL_GAMEPAD_BUTTON_MISC6,          CB_INPUT_MISC6 },
};

bool
cb_gamepad_capabilities_has_button(const CbGamepadCapabilities *caps,
                                   CbInputId input)
{
  if (caps == NULL || !cb_input_id_is_extra_button(input))
    return false;
  uint64_t bit = UINT64_C(1) << (unsigned)(input - CB_INPUT_EXTRA_FIRST);
  return (caps->extra_button_mask & bit) != 0;
}

bool
cb_gamepad_capabilities_has_extra_buttons(const CbGamepadCapabilities *caps)
{
  return caps != NULL && caps->extra_button_mask != 0;
}

bool
cb_gamepad_capabilities_has_sensors_or_touchpad(const CbGamepadCapabilities *caps)
{
  return caps != NULL && (caps->has_gyro || caps->has_accel || caps->touchpad_count > 0);
}

bool
cb_gamepad_capabilities_equal(const CbGamepadCapabilities *a,
                              const CbGamepadCapabilities *b)
{
  if (a == b)
    return true;
  if (a == NULL || b == NULL)
    return false;
  return a->extra_button_mask == b->extra_button_mask &&
         a->has_gyro == b->has_gyro &&
         a->has_accel == b->has_accel &&
         a->touchpad_count == b->touchpad_count &&
         a->has_rumble == b->has_rumble;
}

static SDL_SensorType
detect_sensor_type(SDL_Gamepad *gp,
                   SDL_SensorType primary,
                   SDL_SensorType alt1,
                   SDL_SensorType alt2)
{
  if (SDL_GamepadHasSensor(gp, primary))
    return primary;
  if (SDL_GamepadHasSensor(gp, alt1))
    return alt1;
  if (SDL_GamepadHasSensor(gp, alt2))
    return alt2;
  return SDL_SENSOR_INVALID;
}

static void
probe_device_capabilities(CbGamepadDevice *dev)
{
  memset(&dev->caps, 0, sizeof(dev->caps));
  dev->gyro_sensor_type = SDL_SENSOR_INVALID;
  dev->accel_sensor_type = SDL_SENSOR_INVALID;

  if (dev->handle == NULL)
    return;

  for (size_t i = 0; i < G_N_ELEMENTS(BUTTON_MAP); i++) {
    CbInputId id = BUTTON_MAP[i].cb_input;
    if (!cb_input_id_is_extra_button(id))
      continue;
    if (SDL_GamepadHasButton(dev->handle, BUTTON_MAP[i].sdl_btn))
      dev->caps.extra_button_mask |= (UINT64_C(1) << (unsigned)(id - CB_INPUT_EXTRA_FIRST));
  }

  dev->gyro_sensor_type = detect_sensor_type(dev->handle,
                                             SDL_SENSOR_GYRO,
                                             SDL_SENSOR_GYRO_R,
                                             SDL_SENSOR_GYRO_L);
  dev->caps.has_gyro = (dev->gyro_sensor_type != SDL_SENSOR_INVALID);

  dev->accel_sensor_type = detect_sensor_type(dev->handle,
                                              SDL_SENSOR_ACCEL,
                                              SDL_SENSOR_ACCEL_R,
                                              SDL_SENSOR_ACCEL_L);
  dev->caps.has_accel = (dev->accel_sensor_type != SDL_SENSOR_INVALID);

  int tp_count = SDL_GetNumGamepadTouchpads(dev->handle);
  dev->caps.touchpad_count = (tp_count > 0) ? tp_count : 0;

  SDL_PropertiesID props = SDL_GetGamepadProperties(dev->handle);
  dev->caps.has_rumble = (props != 0) &&
    SDL_GetBooleanProperty(props, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
}

static void
stop_device_rumble(CbGamepadDevice *dev)
{
  if (dev == NULL || dev->handle == NULL)
    return;

  if (SDL_GamepadConnected(dev->handle) && (dev->caps.has_rumble || dev->rumble_active))
    SDL_RumbleGamepad(dev->handle, 0, 0, 0);
  dev->rumble_active = false;
}

static void
apply_device_sensors(CbGamepadDevice *dev, bool enable_gyro, bool enable_accel)
{
  if (dev == NULL || dev->handle == NULL)
    return;

  if (dev->gyro_sensor_type != SDL_SENSOR_INVALID)
    SDL_SetGamepadSensorEnabled(dev->handle, dev->gyro_sensor_type, enable_gyro);
  if (dev->accel_sensor_type != SDL_SENSOR_INVALID)
    SDL_SetGamepadSensorEnabled(dev->handle, dev->accel_sensor_type, enable_accel);
}

static void
sync_active_sensors(CbGamepadManager *self)
{
  if (self->devices == NULL)
    return;

  for (guint i = 0; i < self->devices->len; i++) {
    CbGamepadDevice *dev = g_ptr_array_index(self->devices, i);
    bool is_active = (dev->id == self->active_id);
    apply_device_sensors(dev,
                         is_active && self->want_gyro,
                         is_active && self->want_accel);
  }
}

static void
gamepad_device_free(gpointer data)
{
  CbGamepadDevice *dev = data;
  if (dev == NULL)
    return;

  if (dev->handle != NULL) {
    stop_device_rumble(dev);
    apply_device_sensors(dev, false, false);
    SDL_CloseGamepad(dev->handle);
  }
  g_free(dev->name);
  g_free(dev);
}

static CbControllerLayout
layout_from_sdl_type(SDL_GamepadType type)
{
  switch (type) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE:
#if SDL_VERSION_ATLEAST(3, 4, 20)
    case SDL_GAMEPAD_TYPE_STEAM:
#endif
      return CB_LAYOUT_XBOX;

    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5:
      return CB_LAYOUT_PLAYSTATION;

    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
    case SDL_GAMEPAD_TYPE_GAMECUBE:
      return CB_LAYOUT_NINTENDO;

    default:
      return CB_LAYOUT_UNKNOWN;
  }
}

static CbControllerLayout
detect_layout(SDL_Gamepad *gp)
{
  CbControllerLayout layout = layout_from_sdl_type(SDL_GetGamepadType(gp));
  if (layout != CB_LAYOUT_UNKNOWN)
    return layout;

  layout = layout_from_sdl_type(SDL_GetRealGamepadType(gp));
  if (layout != CB_LAYOUT_UNKNOWN)
    return layout;

  switch (SDL_GetGamepadButtonLabel(gp, SDL_GAMEPAD_BUTTON_SOUTH)) {
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
      return CB_LAYOUT_PLAYSTATION;
    case SDL_GAMEPAD_BUTTON_LABEL_B:
      return CB_LAYOUT_NINTENDO;
    default:
      return CB_LAYOUT_UNKNOWN;
  }
}

static char *
get_safe_gamepad_name(SDL_Gamepad *gp)
{
  const char *name = SDL_GetGamepadName(gp);
  if (name == NULL || *name == '\0')
    return g_strdup("Unknown Controller");
  return g_strdup(name);
}

static CbGamepadDevice *
find_device_by_id(CbGamepadManager *self, SDL_JoystickID id, guint *out_index)
{
  for (guint i = 0; i < self->devices->len; i++) {
    CbGamepadDevice *dev = g_ptr_array_index(self->devices, i);
    if (dev->id == id) {
      if (out_index != NULL)
        *out_index = i;
      return dev;
    }
  }
  return NULL;
}

static void
emit_zero_state(CbGamepadManager *self)
{
  memset(&self->last_snapshot, 0, sizeof(self->last_snapshot));
  memset(&self->last_raw_state, 0, sizeof(self->last_raw_state));
  g_signal_emit(self, signals[SIGNAL_STATE_UPDATED], 0, &self->last_raw_state);
}

static void
add_gamepad(CbGamepadManager *self, SDL_JoystickID id)
{
  /* Idempotent: SDL_Init queues ADDED events for already-connected gamepads */
  if (id == 0 || find_device_by_id(self, id, NULL) != NULL)
    return;

  SDL_Gamepad *handle = SDL_OpenGamepad(id);
  if (handle == NULL) {
    g_warning("Failed to open SDL gamepad %u: %s", (unsigned)id, SDL_GetError());
    return;
  }

  CbGamepadDevice *dev = g_new0(CbGamepadDevice, 1);
  dev->id = id;
  dev->handle = handle;
  dev->name = get_safe_gamepad_name(handle);
  dev->layout = detect_layout(handle);
  probe_device_capabilities(dev);

  g_ptr_array_add(self->devices, dev);

  bool became_active = false;
  if (self->active_id == 0) {
    self->active_id = id;
    self->last_snapshot.valid = false;
    became_active = true;
    sync_active_sensors(self);
  }

  g_signal_emit(self, signals[SIGNAL_CONTROLLERS_CHANGED], 0);
  if (became_active)
    g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

static void
remove_gamepad(CbGamepadManager *self, SDL_JoystickID id)
{
  guint index = 0;
  if (find_device_by_id(self, id, &index) == NULL)
    return;

  bool was_active = (self->active_id == id);
  if (was_active)
    emit_zero_state(self);

  g_ptr_array_remove_index(self->devices, index);

  if (was_active) {
    if (self->devices->len > 0) {
      CbGamepadDevice *next = g_ptr_array_index(self->devices, 0);
      self->active_id = next->id;
    } else {
      self->active_id = 0;
    }
    self->last_snapshot.valid = false;
    sync_active_sensors(self);
  }

  g_signal_emit(self, signals[SIGNAL_CONTROLLERS_CHANGED], 0);
  if (was_active)
    g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

static void
refresh_gamepad(CbGamepadManager *self, SDL_JoystickID id)
{
  CbGamepadDevice *dev = find_device_by_id(self, id, NULL);
  if (dev == NULL || dev->handle == NULL)
    return;

  g_autofree char *new_name = get_safe_gamepad_name(dev->handle);
  CbControllerLayout new_layout = detect_layout(dev->handle);
  CbGamepadCapabilities old_caps = dev->caps;
  probe_device_capabilities(dev);

  bool changed = (g_strcmp0(dev->name, new_name) != 0) ||
                 (dev->layout != new_layout) ||
                 !cb_gamepad_capabilities_equal(&old_caps, &dev->caps);
  if (!changed)
    return;

  g_free(dev->name);
  dev->name = g_steal_pointer(&new_name);
  dev->layout = new_layout;

  if (self->active_id == id) {
    self->last_snapshot.valid = false;
    sync_active_sensors(self);
  }

  g_signal_emit(self, signals[SIGNAL_CONTROLLERS_CHANGED], 0);
  if (self->active_id == id)
    g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

static void
sample_active_gamepad(CbGamepadManager *self)
{
  if (self->active_id == 0)
    return;

  CbGamepadDevice *active = find_device_by_id(self, self->active_id, NULL);
  if (active == NULL || active->handle == NULL || !SDL_GamepadConnected(active->handle))
    return;

  RawSnapshot snap;
  memset(&snap, 0, sizeof(snap));
  snap.valid = true;

  CbRawGamepadState raw;
  memset(&raw, 0, sizeof(raw));

  for (size_t i = 0; i < G_N_ELEMENTS(BUTTON_MAP); i++) {
    bool pressed = SDL_GetGamepadButton(active->handle, BUTTON_MAP[i].sdl_btn);
    raw.buttons[BUTTON_MAP[i].cb_input] = pressed;
    if (pressed)
      snap.button_mask |= (UINT64_C(1) << i);
  }

  snap.axes[0] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFTX);
  snap.axes[1] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFTY);
  snap.axes[2] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHTX);
  snap.axes[3] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHTY);
  snap.axes[4] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
  snap.axes[5] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);

  if (self->want_gyro && active->gyro_sensor_type != SDL_SENSOR_INVALID) {
    float gdata[3] = {0.0f, 0.0f, 0.0f};
    if (SDL_GetGamepadSensorData(active->handle, active->gyro_sensor_type, gdata, 3) &&
        isfinite(gdata[0]) && isfinite(gdata[1]) && isfinite(gdata[2])) {
      snap.gyro_valid = true;
      snap.gyro[0] = gdata[0];
      snap.gyro[1] = gdata[1];
      snap.gyro[2] = gdata[2];
    }
  }

  if (self->want_accel && active->accel_sensor_type != SDL_SENSOR_INVALID) {
    float adata[3] = {0.0f, 0.0f, 0.0f};
    if (SDL_GetGamepadSensorData(active->handle, active->accel_sensor_type, adata, 3) &&
        isfinite(adata[0]) && isfinite(adata[1]) && isfinite(adata[2])) {
      double norm = sqrt((double)adata[0] * adata[0] +
                         (double)adata[1] * adata[1] +
                         (double)adata[2] * adata[2]);
      /* Discard initial {0,0,0} samples before the first HID sensor packet arrives */
      if (norm >= 2.0) {
        snap.accel_valid = true;
        snap.accel[0] = adata[0];
        snap.accel[1] = adata[1];
        snap.accel[2] = adata[2];
      }
    }
  }

  if (self->want_touchpad &&
      active->caps.touchpad_count > 0 &&
      SDL_GetNumGamepadTouchpadFingers(active->handle, 0) > 0) {
    bool down = false;
    float tx = 0.0f, ty = 0.0f, pressure = 0.0f;
    if (SDL_GetGamepadTouchpadFinger(active->handle, 0, 0, &down, &tx, &ty, &pressure) &&
        down && isfinite(tx) && isfinite(ty)) {
      snap.touch_down = true;
      snap.touch_x = CLAMP(tx, 0.0f, 1.0f);
      snap.touch_y = CLAMP(ty, 0.0f, 1.0f);
    }
  }

  bool changed = !self->last_snapshot.valid ||
                 snap.button_mask != self->last_snapshot.button_mask ||
                 snap.gyro_valid != self->last_snapshot.gyro_valid ||
                 snap.accel_valid != self->last_snapshot.accel_valid ||
                 snap.touch_down != self->last_snapshot.touch_down;
  if (!changed) {
    for (int i = 0; i < 6; i++) {
      if (snap.axes[i] != self->last_snapshot.axes[i]) {
        changed = true;
        break;
      }
    }
  }
  if (!changed && snap.gyro_valid) {
    for (int i = 0; i < 3; i++) {
      float a = snap.gyro[i];
      float b = self->last_snapshot.gyro[i];
      if (fabsf(a - b) > 1e-4f || ((a == 0.0f) != (b == 0.0f))) {
        changed = true;
        break;
      }
    }
  }
  if (!changed && snap.accel_valid) {
    for (int i = 0; i < 3; i++) {
      if (fabsf(snap.accel[i] - self->last_snapshot.accel[i]) > 1e-3f) {
        changed = true;
        break;
      }
    }
  }
  if (!changed && snap.touch_down) {
    if (fabsf(snap.touch_x - self->last_snapshot.touch_x) > 1e-4f ||
        fabsf(snap.touch_y - self->last_snapshot.touch_y) > 1e-4f) {
      changed = true;
    }
  }

  if (!changed)
    return;

  raw.stick_x[CB_STICK_LEFT]  = cb_axis_s16_to_double(snap.axes[0]);
  raw.stick_y[CB_STICK_LEFT]  = cb_axis_s16_to_double(snap.axes[1]);
  raw.stick_x[CB_STICK_RIGHT] = cb_axis_s16_to_double(snap.axes[2]);
  raw.stick_y[CB_STICK_RIGHT] = cb_axis_s16_to_double(snap.axes[3]);
  raw.triggers[0]             = cb_trigger_s16_to_double(snap.axes[4]);
  raw.triggers[1]             = cb_trigger_s16_to_double(snap.axes[5]);

  raw.gyro_valid = snap.gyro_valid;
  if (snap.gyro_valid) {
    raw.gyro[0] = (double)snap.gyro[0];
    raw.gyro[1] = (double)snap.gyro[1];
    raw.gyro[2] = (double)snap.gyro[2];
  }
  raw.accel_valid = snap.accel_valid;
  if (snap.accel_valid) {
    raw.accel[0] = (double)snap.accel[0];
    raw.accel[1] = (double)snap.accel[1];
    raw.accel[2] = (double)snap.accel[2];
  }
  raw.touch_down = snap.touch_down;
  raw.touch_x = snap.touch_down ? (double)snap.touch_x : 0.0;
  raw.touch_y = snap.touch_down ? (double)snap.touch_y : 0.0;
  raw.timestamp_us = g_get_monotonic_time();

  self->last_snapshot = snap;
  self->last_raw_state = raw;
  g_signal_emit(self, signals[SIGNAL_STATE_UPDATED], 0, &self->last_raw_state);
}

static gboolean
on_poll_tick(gpointer user_data)
{
  CbGamepadManager *self = CB_GAMEPAD_MANAGER(user_data);

  if (!self->sdl_initialized)
    return G_SOURCE_REMOVE;

  GSource *cur_src = g_main_current_source();
  guint cur_id = (cur_src != NULL) ? g_source_get_id(cur_src) : 0;

  SDL_Event event;
  while (SDL_PollEvent(&event)) {
    switch (event.type) {
      case SDL_EVENT_GAMEPAD_ADDED:
        add_gamepad(self, event.gdevice.which);
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        remove_gamepad(self, event.gdevice.which);
        break;
      case SDL_EVENT_GAMEPAD_REMAPPED:
        refresh_gamepad(self, event.gdevice.which);
        break;
      default:
        break;
    }
  }

  sample_active_gamepad(self);

  if (self->sdl_initialized && self->tick_cb != NULL)
    self->tick_cb(self, self->tick_user_data);

  return (self->sdl_initialized && cur_id != 0 && self->poll_source_id == cur_id)
           ? G_SOURCE_CONTINUE
           : G_SOURCE_REMOVE;
}

static void
cb_gamepad_manager_dispose(GObject *object)
{
  CbGamepadManager *self = CB_GAMEPAD_MANAGER(object);
  self->tick_cb = NULL;
  self->tick_user_data = NULL;
  cb_gamepad_manager_shutdown(self);
  g_clear_pointer(&self->devices, g_ptr_array_unref);
  G_OBJECT_CLASS(cb_gamepad_manager_parent_class)->dispose(object);
}

static void
cb_gamepad_manager_class_init(CbGamepadManagerClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = cb_gamepad_manager_dispose;

  signals[SIGNAL_CONTROLLERS_CHANGED] = g_signal_new(
    "controllers-changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);

  signals[SIGNAL_ACTIVE_CHANGED] = g_signal_new(
    "active-changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);

  signals[SIGNAL_STATE_UPDATED] = g_signal_new(
    "state-updated",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_POINTER);
}

static void
cb_gamepad_manager_init(CbGamepadManager *self)
{
  self->devices = g_ptr_array_new_with_free_func(gamepad_device_free);
  self->poll_interval_ms = CB_GAMEPAD_POLL_IDLE_MS;
}

CbGamepadManager *
cb_gamepad_manager_new(void)
{
  return g_object_new(CB_TYPE_GAMEPAD_MANAGER, NULL);
}

bool
cb_gamepad_manager_start(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), false);

  if (self->sdl_initialized)
    return true;

  /* Allow reading gamepads without an SDL window, and keep SIGINT/SIGTERM intact */
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");

  if (!SDL_Init(SDL_INIT_GAMEPAD)) {
    g_warning("Failed to initialize SDL3 gamepad subsystem: %s", SDL_GetError());
    return false;
  }
  /* Best-effort sensor subsystem init (non-fatal on systems without standalone sensors) */
  SDL_InitSubSystem(SDL_INIT_SENSOR);

  self->sdl_initialized = true;

  /* Scan already-connected gamepads (deduplicated against initial ADDED events) */
  int count = 0;
  SDL_JoystickID *ids = SDL_GetGamepads(&count);
  if (ids != NULL) {
    for (int i = 0; i < count; i++)
      add_gamepad(self, ids[i]);
    SDL_free(ids);
  }

  self->poll_source_id = g_timeout_add(self->poll_interval_ms, on_poll_tick, self);
  return true;
}

void
cb_gamepad_manager_set_poll_interval_ms(CbGamepadManager *self,
                                        guint interval_ms)
{
  g_return_if_fail(CB_IS_GAMEPAD_MANAGER(self));

  guint clamped = CLAMP(interval_ms, CB_GAMEPAD_POLL_ACTIVE_MS, 1000u);
  if (self->poll_interval_ms == clamped)
    return;

  self->poll_interval_ms = clamped;
  if (self->poll_source_id != 0) {
    g_clear_handle_id(&self->poll_source_id, g_source_remove);
    self->poll_source_id = g_timeout_add(self->poll_interval_ms, on_poll_tick, self);
  }
}

guint
cb_gamepad_manager_get_poll_interval_ms(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), CB_GAMEPAD_POLL_IDLE_MS);
  return self->poll_interval_ms;
}

void
cb_gamepad_manager_set_tick_callback(CbGamepadManager *self,
                                     CbGamepadTickCallback cb,
                                     gpointer user_data)
{
  g_return_if_fail(CB_IS_GAMEPAD_MANAGER(self));
  self->tick_cb = cb;
  self->tick_user_data = user_data;
}

void
cb_gamepad_manager_shutdown(CbGamepadManager *self)
{
  g_return_if_fail(CB_IS_GAMEPAD_MANAGER(self));

  g_clear_handle_id(&self->poll_source_id, g_source_remove);

  if (self->devices != NULL && self->devices->len > 0) {
    if (self->active_id != 0)
      emit_zero_state(self);
    g_ptr_array_set_size(self->devices, 0);
  }

  self->active_id = 0;
  self->last_snapshot.valid = false;

  if (self->sdl_initialized) {
    SDL_Quit();
    self->sdl_initialized = false;
  }
}

void
cb_gamepad_manager_set_sensor_demand(CbGamepadManager *self,
                                     bool want_gyro,
                                     bool want_accel,
                                     bool want_touchpad)
{
  g_return_if_fail(CB_IS_GAMEPAD_MANAGER(self));

  bool changed = (self->want_gyro != want_gyro) ||
                 (self->want_accel != want_accel) ||
                 (self->want_touchpad != want_touchpad);
  self->want_gyro = want_gyro;
  self->want_accel = want_accel;
  self->want_touchpad = want_touchpad;

  if (changed)
    self->last_snapshot.valid = false;

  if (self->sdl_initialized)
    sync_active_sensors(self);
}

guint
cb_gamepad_manager_get_count(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), 0);
  return self->devices != NULL ? self->devices->len : 0;
}

bool
cb_gamepad_manager_get_device_info(CbGamepadManager *self,
                                   guint index,
                                   CbGamepadInfo *out_info)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), false);

  if (self->devices == NULL || index >= self->devices->len)
    return false;

  CbGamepadDevice *dev = g_ptr_array_index(self->devices, index);
  if (out_info != NULL) {
    out_info->id = (uint32_t)dev->id;
    out_info->name = dev->name;
    out_info->layout = dev->layout;
    out_info->caps = dev->caps;
  }
  return true;
}

uint32_t
cb_gamepad_manager_get_active_id(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), 0);
  return (uint32_t)self->active_id;
}

bool
cb_gamepad_manager_get_active_info(CbGamepadManager *self,
                                   CbGamepadInfo *out_info)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), false);

  if (self->active_id == 0)
    return false;

  CbGamepadDevice *dev = find_device_by_id(self, self->active_id, NULL);
  if (dev == NULL)
    return false;

  if (out_info != NULL) {
    out_info->id = (uint32_t)dev->id;
    out_info->name = dev->name;
    out_info->layout = dev->layout;
    out_info->caps = dev->caps;
  }
  return true;
}

bool
cb_gamepad_manager_set_active_id(CbGamepadManager *self, uint32_t id)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), false);

  if ((SDL_JoystickID)id == self->active_id)
    return true;

  if (find_device_by_id(self, (SDL_JoystickID)id, NULL) == NULL)
    return false;

  CbGamepadDevice *old_dev = find_device_by_id(self, self->active_id, NULL);
  if (old_dev != NULL)
    stop_device_rumble(old_dev);

  /* Release any held logical inputs before switching active controller */
  emit_zero_state(self);
  self->active_id = (SDL_JoystickID)id;
  self->last_snapshot.valid = false;
  sync_active_sensors(self);
  g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
  return true;
}

const CbRawGamepadState *
cb_gamepad_manager_get_last_state(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), NULL);
  return &self->last_raw_state;
}

bool
cb_gamepad_manager_rumble(CbGamepadManager *self,
                          uint16_t low_freq,
                          uint16_t high_freq,
                          uint32_t duration_ms)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), false);

  if (!self->sdl_initialized || self->active_id == 0 || self->devices == NULL)
    return false;

  CbGamepadDevice *dev = find_device_by_id(self, self->active_id, NULL);
  if (dev == NULL || dev->handle == NULL || !SDL_GamepadConnected(dev->handle))
    return false;

  bool ok = SDL_RumbleGamepad(dev->handle, low_freq, high_freq, duration_ms);
  if (ok)
    dev->rumble_active = ((low_freq > 0 || high_freq > 0) && duration_ms > 0);
  return ok;
}

void
cb_gamepad_manager_stop_rumble(CbGamepadManager *self)
{
  g_return_if_fail(CB_IS_GAMEPAD_MANAGER(self));

  if (!self->sdl_initialized || self->devices == NULL)
    return;

  for (guint i = 0; i < self->devices->len; i++) {
    CbGamepadDevice *dev = g_ptr_array_index(self->devices, i);
    stop_device_rumble(dev);
  }
}
