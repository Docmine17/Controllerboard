#include "cb-gamepad-manager.h"

#include <SDL3/SDL.h>
#include <string.h>

#define CB_GAMEPAD_POLL_INTERVAL_MS 8 /* ~125 Hz */

typedef struct {
  SDL_JoystickID id;
  SDL_Gamepad *handle;
  char *name;
  CbControllerLayout layout;
} CbGamepadDevice;

typedef struct {
  uint32_t button_mask;
  Sint16 axes[6];
  bool valid;
} RawSnapshot;

struct _CbGamepadManager {
  GObject parent_instance;

  bool sdl_initialized;
  guint poll_source_id;

  GPtrArray *devices; /* element-type: CbGamepadDevice* */
  SDL_JoystickID active_id;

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

static void
gamepad_device_free(gpointer data)
{
  CbGamepadDevice *dev = data;
  if (dev == NULL)
    return;

  if (dev->handle != NULL)
    SDL_CloseGamepad(dev->handle);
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
    case SDL_GAMEPAD_BUTTON_LABEL_A:
      return CB_LAYOUT_XBOX;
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

  g_ptr_array_add(self->devices, dev);

  bool became_active = false;
  if (self->active_id == 0) {
    self->active_id = id;
    self->last_snapshot.valid = false;
    became_active = true;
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

  bool changed = (g_strcmp0(dev->name, new_name) != 0) || (dev->layout != new_layout);
  if (!changed)
    return;

  g_free(dev->name);
  dev->name = g_steal_pointer(&new_name);
  dev->layout = new_layout;

  g_signal_emit(self, signals[SIGNAL_CONTROLLERS_CHANGED], 0);
  if (self->active_id == id)
    g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
}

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
};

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
      snap.button_mask |= (1u << i);
  }

  snap.axes[0] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFTX);
  snap.axes[1] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFTY);
  snap.axes[2] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHTX);
  snap.axes[3] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHTY);
  snap.axes[4] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
  snap.axes[5] = SDL_GetGamepadAxis(active->handle, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);

  bool changed = !self->last_snapshot.valid ||
                 snap.button_mask != self->last_snapshot.button_mask;
  if (!changed) {
    for (int i = 0; i < 6; i++) {
      if (snap.axes[i] != self->last_snapshot.axes[i]) {
        changed = true;
        break;
      }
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
  return G_SOURCE_CONTINUE;
}

static void
cb_gamepad_manager_dispose(GObject *object)
{
  CbGamepadManager *self = CB_GAMEPAD_MANAGER(object);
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

  self->sdl_initialized = true;

  /* Scan already-connected gamepads (deduplicated against initial ADDED events) */
  int count = 0;
  SDL_JoystickID *ids = SDL_GetGamepads(&count);
  if (ids != NULL) {
    for (int i = 0; i < count; i++)
      add_gamepad(self, ids[i]);
    SDL_free(ids);
  }

  self->poll_source_id = g_timeout_add(CB_GAMEPAD_POLL_INTERVAL_MS, on_poll_tick, self);
  return true;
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

  /* Release any held logical inputs before switching active controller */
  emit_zero_state(self);
  self->active_id = (SDL_JoystickID)id;
  self->last_snapshot.valid = false;
  g_signal_emit(self, signals[SIGNAL_ACTIVE_CHANGED], 0);
  return true;
}

const CbRawGamepadState *
cb_gamepad_manager_get_last_state(CbGamepadManager *self)
{
  g_return_val_if_fail(CB_IS_GAMEPAD_MANAGER(self), NULL);
  return &self->last_raw_state;
}
