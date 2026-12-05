#pragma once

#include "cb-translator.h"

#include <glib-object.h>
#include <gtk/gtk.h>
#include <stdbool.h>

G_BEGIN_DECLS

#define CB_TYPE_PORTAL_BACKEND (cb_portal_backend_get_type())
G_DECLARE_FINAL_TYPE(CbPortalBackend, cb_portal_backend, CB, PORTAL_BACKEND, GObject)

typedef enum {
  CB_PORTAL_STATE_INACTIVE = 0,
  CB_PORTAL_STATE_CONNECTING,
  CB_PORTAL_STATE_ACTIVE_EIS,
  CB_PORTAL_STATE_ACTIVE_DBUS,
  CB_PORTAL_STATE_ERROR,
} CbPortalState;

CbPortalBackend *cb_portal_backend_new(void);

void cb_portal_backend_start(CbPortalBackend *self,
                             GtkWindow *parent_window,
                             const char *restore_token);
void cb_portal_backend_stop(CbPortalBackend *self);

CbPortalState cb_portal_backend_get_state(CbPortalBackend *self);
bool cb_portal_backend_is_active(CbPortalBackend *self);
const char *cb_portal_state_to_label(CbPortalState state);

void cb_portal_backend_get_sink(CbPortalBackend *self, CbInputSink *out_sink);

G_END_DECLS
