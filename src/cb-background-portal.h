#pragma once

#include <glib-object.h>
#include <gtk/gtk.h>
#include <stdbool.h>

G_BEGIN_DECLS

#define CB_TYPE_BACKGROUND_PORTAL (cb_background_portal_get_type())
G_DECLARE_FINAL_TYPE(CbBackgroundPortal,
                     cb_background_portal,
                     CB,
                     BACKGROUND_PORTAL,
                     GObject)

typedef enum {
  CB_BG_RESULT_GRANTED = 0,
  CB_BG_RESULT_DENIED,
  CB_BG_RESULT_UNAVAILABLE_FALLBACK,
  CB_BG_RESULT_ERROR,
} CbBgRequestResult;

typedef void (*CbBgRequestCallback)(CbBackgroundPortal *portal,
                                    CbBgRequestResult result,
                                    const char *message,
                                    gpointer user_data);

CbBackgroundPortal *cb_background_portal_new(void);

void cb_background_portal_request(CbBackgroundPortal *self,
                                  GtkWindow *parent_window,
                                  CbBgRequestCallback callback,
                                  gpointer user_data,
                                  GDestroyNotify destroy_notify);
bool cb_background_portal_is_request_pending(CbBackgroundPortal *self);
void cb_background_portal_cancel(CbBackgroundPortal *self);

void cb_background_portal_set_status(CbBackgroundPortal *self,
                                     const char *message);

bool cb_background_portal_is_sandboxed(void);

G_END_DECLS
