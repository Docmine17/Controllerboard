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
  uint32_t id;
  const char *name;
  CbControllerLayout layout;
} CbGamepadInfo;

CbGamepadManager *cb_gamepad_manager_new(void);

bool cb_gamepad_manager_start(CbGamepadManager *self);
void cb_gamepad_manager_shutdown(CbGamepadManager *self);

guint cb_gamepad_manager_get_count(CbGamepadManager *self);
bool cb_gamepad_manager_get_device_info(CbGamepadManager *self,
                                        guint index,
                                        CbGamepadInfo *out_info);

uint32_t cb_gamepad_manager_get_active_id(CbGamepadManager *self);
bool cb_gamepad_manager_get_active_info(CbGamepadManager *self,
                                        CbGamepadInfo *out_info);
bool cb_gamepad_manager_set_active_id(CbGamepadManager *self, uint32_t id);

const CbRawGamepadState *cb_gamepad_manager_get_last_state(CbGamepadManager *self);

G_END_DECLS
