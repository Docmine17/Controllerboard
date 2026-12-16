#pragma once

#include "cb-input-processor.h"
#include "cb-mapping.h"

#include <glib-object.h>
#include <stdbool.h>
#include <stdint.h>

G_BEGIN_DECLS

#define CB_TYPE_GAMEPAD_MANAGER (cb_gamepad_manager_get_type())
G_DECLARE_FINAL_TYPE(CbGamepadManager, cb_gamepad_manager, CB, GAMEPAD_MANAGER, GObject)

typedef struct {
  uint64_t extra_button_mask; /* Bit (input - CB_INPUT_EXTRA_FIRST) for present SDL extra buttons */
  bool has_gyro;
  bool has_accel;
  int touchpad_count;
  bool has_rumble;
} CbGamepadCapabilities;

typedef struct {
  uint32_t id;
  const char *name;
  CbControllerLayout layout;
  CbGamepadCapabilities caps;
} CbGamepadInfo;

bool cb_gamepad_capabilities_has_button(const CbGamepadCapabilities *caps,
                                        CbInputId input);
bool cb_gamepad_capabilities_has_extra_buttons(const CbGamepadCapabilities *caps);
bool cb_gamepad_capabilities_has_sensors_or_touchpad(const CbGamepadCapabilities *caps);
bool cb_gamepad_capabilities_equal(const CbGamepadCapabilities *a,
                                   const CbGamepadCapabilities *b);

#define CB_GAMEPAD_POLL_ACTIVE_MS 8u   /* ~125 Hz during active translation or sensor preview */
#define CB_GAMEPAD_POLL_UI_MS     16u  /* ~60 Hz for visible UI preview while portal inactive */
#define CB_GAMEPAD_POLL_IDLE_MS   250u /* 4 Hz hotplug-only when idle/minimized/no controller */

typedef void (*CbGamepadTickCallback)(CbGamepadManager *manager,
                                      gpointer user_data);

CbGamepadManager *cb_gamepad_manager_new(void);

bool cb_gamepad_manager_start(CbGamepadManager *self);
void cb_gamepad_manager_shutdown(CbGamepadManager *self);

void cb_gamepad_manager_set_poll_interval_ms(CbGamepadManager *self,
                                             guint interval_ms);
guint cb_gamepad_manager_get_poll_interval_ms(CbGamepadManager *self);
void cb_gamepad_manager_set_tick_callback(CbGamepadManager *self,
                                          CbGamepadTickCallback cb,
                                          gpointer user_data);

void cb_gamepad_manager_set_sensor_demand(CbGamepadManager *self,
                                          bool want_gyro,
                                          bool want_accel,
                                          bool want_touchpad);

guint cb_gamepad_manager_get_count(CbGamepadManager *self);
bool cb_gamepad_manager_get_device_info(CbGamepadManager *self,
                                        guint index,
                                        CbGamepadInfo *out_info);

uint32_t cb_gamepad_manager_get_active_id(CbGamepadManager *self);
bool cb_gamepad_manager_get_active_info(CbGamepadManager *self,
                                        CbGamepadInfo *out_info);
bool cb_gamepad_manager_set_active_id(CbGamepadManager *self, uint32_t id);

const CbRawGamepadState *cb_gamepad_manager_get_last_state(CbGamepadManager *self);

bool cb_gamepad_manager_rumble(CbGamepadManager *self,
                               uint16_t low_freq,
                               uint16_t high_freq,
                               uint32_t duration_ms);
void cb_gamepad_manager_stop_rumble(CbGamepadManager *self);

G_END_DECLS
