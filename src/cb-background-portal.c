#include "cb-background-portal.h"

#include <gio/gio.h>
#include <string.h>

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#endif

#define PORTAL_BUS_NAME      "org.freedesktop.portal.Desktop"
#define PORTAL_OBJECT_PATH   "/org/freedesktop/portal/desktop"
#define PORTAL_BG_IFACE      "org.freedesktop.portal.Background"
#define PORTAL_REQUEST_IFACE "org.freedesktop.portal.Request"

struct _CbBackgroundPortal {
  GObject parent_instance;

  GDBusConnection *bus;
  GCancellable *bus_cancellable; /* cancelled only in dispose() */
  bool bus_connecting;

  /* Active RequestBackground state */
  uint64_t generation;
  guint token_counter;
  GCancellable *req_cancellable;
  bool request_pending;
  bool waiting_for_bus;

  GWeakRef parent_window_ref;
  GWeakRef exported_toplevel_ref;
  char *exported_wayland_handle;

  char *active_request_path;
  guint request_sub_id;

  CbBgRequestCallback pending_cb;
  gpointer pending_user_data;
  GDestroyNotify pending_destroy;

  /* SetStatus v2 state */
  bool status_unsupported;
  char *pending_status_message;
  char *last_sent_status;
};

G_DEFINE_FINAL_TYPE(CbBackgroundPortal, cb_background_portal, G_TYPE_OBJECT)

typedef struct {
  GWeakRef portal_ref;
  GWeakRef toplevel_ref;
  uint64_t generation;
} BgAsyncCtx;

static BgAsyncCtx *
bg_async_ctx_new(CbBackgroundPortal *self)
{
  BgAsyncCtx *ctx = g_new0(BgAsyncCtx, 1);
  g_weak_ref_init(&ctx->portal_ref, self);
  g_weak_ref_init(&ctx->toplevel_ref, NULL);
  ctx->generation = self->generation;
  return ctx;
}

static void
bg_async_ctx_free(gpointer data)
{
  BgAsyncCtx *ctx = data;
  if (ctx == NULL)
    return;
  g_weak_ref_clear(&ctx->portal_ref);
  g_weak_ref_clear(&ctx->toplevel_ref);
  g_free(ctx);
}

static CbBackgroundPortal *
bg_async_ctx_lock(BgAsyncCtx *ctx)
{
  CbBackgroundPortal *self = g_weak_ref_get(&ctx->portal_ref);
  if (self == NULL)
    return NULL;
  if (self->generation != ctx->generation) {
    g_object_unref(self);
    return NULL;
  }
  return self;
}

bool
cb_background_portal_is_sandboxed(void)
{
  return g_file_test("/.flatpak-info", G_FILE_TEST_EXISTS);
}

static void
drop_exported_wayland_handle(CbBackgroundPortal *self)
{
#ifdef GDK_WINDOWING_WAYLAND
  if (self->exported_wayland_handle != NULL) {
    GdkToplevel *toplevel = g_weak_ref_get(&self->exported_toplevel_ref);
    if (toplevel != NULL &&
        GDK_IS_WAYLAND_TOPLEVEL(toplevel) &&
        !gdk_surface_is_destroyed(GDK_SURFACE(toplevel))) {
      gdk_wayland_toplevel_drop_exported_handle(toplevel,
                                                self->exported_wayland_handle);
    }
    g_clear_object(&toplevel);
    g_clear_pointer(&self->exported_wayland_handle, g_free);
  }
#endif
  g_weak_ref_set(&self->exported_toplevel_ref, NULL);
}

static void
unsubscribe_request(CbBackgroundPortal *self)
{
  if (self->bus != NULL && self->request_sub_id != 0) {
    g_dbus_connection_signal_unsubscribe(self->bus, self->request_sub_id);
    self->request_sub_id = 0;
  }
  g_clear_pointer(&self->active_request_path, g_free);
}

static void
cleanup_request_transport(CbBackgroundPortal *self, bool close_portal_request)
{
  self->generation++;
  self->request_pending = false;
  self->waiting_for_bus = false;

  if (self->req_cancellable != NULL) {
    g_cancellable_cancel(self->req_cancellable);
    g_clear_object(&self->req_cancellable);
  }

  if (close_portal_request && self->bus != NULL && self->active_request_path != NULL) {
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           self->active_request_path,
                           PORTAL_REQUEST_IFACE,
                           "Close",
                           NULL,
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }

  unsubscribe_request(self);
  drop_exported_wayland_handle(self);
  g_weak_ref_set(&self->parent_window_ref, NULL);
}

static void
clear_pending_request(CbBackgroundPortal *self, bool close_portal_request)
{
  cleanup_request_transport(self, close_portal_request);

  gpointer ud = self->pending_user_data;
  GDestroyNotify dn = self->pending_destroy;
  self->pending_cb = NULL;
  self->pending_user_data = NULL;
  self->pending_destroy = NULL;

  if (dn != NULL)
    dn(ud);
}

static void
finish_request(CbBackgroundPortal *self,
               CbBgRequestResult result,
               const char *message)
{
  g_autoptr(CbBackgroundPortal) guard = g_object_ref(self);

  cleanup_request_transport(self, false);

  CbBgRequestCallback cb = self->pending_cb;
  gpointer ud = self->pending_user_data;
  GDestroyNotify dn = self->pending_destroy;
  self->pending_cb = NULL;
  self->pending_user_data = NULL;
  self->pending_destroy = NULL;

  if (cb != NULL)
    cb(self, result, message, ud);
  if (dn != NULL)
    dn(ud);
}

static char *
make_sender_token(GDBusConnection *bus)
{
  const char *unique = g_dbus_connection_get_unique_name(bus);
  if (unique == NULL)
    return g_strdup("unknown");

  const char *start = (*unique == ':') ? unique + 1 : unique;
  char *tok = g_strdup(start);
  for (char *p = tok; *p != '\0'; p++) {
    if (*p == '.')
      *p = '_';
  }
  return tok;
}

static char *
make_handle_token(CbBackgroundPortal *self)
{
  self->token_counter++;
  return g_strdup_printf("cb_bg_%u_%u",
                         (guint)g_get_monotonic_time(),
                         self->token_counter);
}

static void
on_request_response(GDBusConnection *conn G_GNUC_UNUSED,
                    const char *sender G_GNUC_UNUSED,
                    const char *object_path,
                    const char *interface_name G_GNUC_UNUSED,
                    const char *signal_name G_GNUC_UNUSED,
                    GVariant *parameters,
                    gpointer user_data)
{
  BgAsyncCtx *ctx = user_data;
  g_autoptr(CbBackgroundPortal) self = bg_async_ctx_lock(ctx);
  if (self == NULL)
    return;

  if (self->active_request_path == NULL ||
      g_strcmp0(self->active_request_path, object_path) != 0)
    return;

  guint32 response = 2;
  g_autoptr(GVariant) results = NULL;
  g_variant_get(parameters, "(u@a{sv})", &response, &results);

  if (response == 0) {
    gboolean allowed = TRUE;
    if (results != NULL)
      g_variant_lookup(results, "background", "b", &allowed);

    if (allowed) {
      finish_request(self, CB_BG_RESULT_GRANTED, NULL);
    } else {
      finish_request(self,
                     CB_BG_RESULT_DENIED,
                     "Background permission was denied by the desktop");
    }
    return;
  }

  if (response == 1) {
    finish_request(self,
                   CB_BG_RESULT_DENIED,
                   "Background permission request was cancelled");
    return;
  }

  /* response == 2 (other/error): host (non-Flatpak) runs outside a desktop
   * scope commonly receive response=2 from xdg-desktop-portal; fall back
   * gracefully locally while treating it as denied inside Flatpak. */
  if (!cb_background_portal_is_sandboxed()) {
    g_debug("Background portal returned response=%u outside Flatpak; using local fallback",
            response);
    finish_request(self, CB_BG_RESULT_UNAVAILABLE_FALLBACK, NULL);
  } else {
    finish_request(self,
                   CB_BG_RESULT_DENIED,
                   "Background permission was denied by the desktop");
  }
}

static void
subscribe_request_path(CbBackgroundPortal *self, const char *path)
{
  unsubscribe_request(self);
  self->active_request_path = g_strdup(path);

  BgAsyncCtx *ctx = bg_async_ctx_new(self);
  self->request_sub_id = g_dbus_connection_signal_subscribe(
    self->bus,
    PORTAL_BUS_NAME,
    PORTAL_REQUEST_IFACE,
    "Response",
    self->active_request_path,
    NULL,
    G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
    on_request_response,
    ctx,
    bg_async_ctx_free);
}

static void
on_request_background_reply(GObject *source,
                            GAsyncResult *res,
                            gpointer user_data)
{
  BgAsyncCtx *ctx = user_data;
  g_autoptr(CbBackgroundPortal) self = bg_async_ctx_lock(ctx);
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply =
    g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &error);
  bg_async_ctx_free(ctx);

  if (self == NULL)
    return;

  if (reply == NULL) {
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;

    if (!cb_background_portal_is_sandboxed()) {
      g_debug("Background portal RequestBackground failed outside Flatpak (%s); using local fallback",
              error ? error->message : "unknown");
      finish_request(self, CB_BG_RESULT_UNAVAILABLE_FALLBACK, NULL);
    } else {
      g_autofree char *msg = g_strdup_printf(
        "Background portal error: %s",
        error ? error->message : "unknown error");
      finish_request(self, CB_BG_RESULT_ERROR, msg);
    }
    return;
  }

  const char *returned_path = NULL;
  g_variant_get(reply, "(&o)", &returned_path);
  if (returned_path != NULL &&
      g_strcmp0(returned_path, self->active_request_path) != 0) {
    subscribe_request_path(self, returned_path);
  }
}

static void
send_request_background(CbBackgroundPortal *self, const char *parent_window_id)
{
  g_autofree char *handle_token = make_handle_token(self);
  g_autofree char *sender = make_sender_token(self->bus);
  g_autofree char *expected_path =
    g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s",
                    sender,
                    handle_token);

  subscribe_request_path(self, expected_path);

  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&opts, "{sv}", "handle_token", g_variant_new_string(handle_token));
  g_variant_builder_add(&opts,
                        "{sv}",
                        "reason",
                        g_variant_new_string(
                          "Keep translating gamepad inputs while the window is closed"));
  g_variant_builder_add(&opts, "{sv}", "autostart", g_variant_new_boolean(FALSE));

  BgAsyncCtx *ctx = bg_async_ctx_new(self);
  g_dbus_connection_call(self->bus,
                         PORTAL_BUS_NAME,
                         PORTAL_OBJECT_PATH,
                         PORTAL_BG_IFACE,
                         "RequestBackground",
                         g_variant_new("(sa{sv})",
                                       parent_window_id ? parent_window_id : "",
                                       &opts),
                         G_VARIANT_TYPE("(o)"),
                         G_DBUS_CALL_FLAGS_NONE,
                         -1,
                         self->req_cancellable,
                         on_request_background_reply,
                         ctx);
}

#ifdef GDK_WINDOWING_WAYLAND
static void
on_wayland_handle_exported(GdkToplevel *toplevel,
                           const char *handle,
                           gpointer user_data)
{
  BgAsyncCtx *ctx = user_data;
  g_autoptr(CbBackgroundPortal) self = bg_async_ctx_lock(ctx);

  if (self == NULL) {
    if (handle != NULL &&
        GDK_IS_WAYLAND_TOPLEVEL(toplevel) &&
        !gdk_surface_is_destroyed(GDK_SURFACE(toplevel))) {
      gdk_wayland_toplevel_drop_exported_handle(toplevel, handle);
    }
    return;
  }

  if (handle != NULL && *handle != '\0') {
    self->exported_wayland_handle = g_strdup(handle);
    g_weak_ref_set(&self->exported_toplevel_ref, toplevel);
    g_autofree char *window_id = g_strdup_printf("wayland:%s", handle);
    send_request_background(self, window_id);
  } else {
    send_request_background(self, "");
  }
}
#endif

static void
start_request_with_bus(CbBackgroundPortal *self)
{
  self->waiting_for_bus = false;
  self->req_cancellable = g_cancellable_new();

#ifdef GDK_WINDOWING_WAYLAND
  GtkWindow *parent = g_weak_ref_get(&self->parent_window_ref);
  if (parent != NULL) {
    if (gtk_widget_get_mapped(GTK_WIDGET(parent))) {
      GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(parent));
      if (surface != NULL &&
          GDK_IS_WAYLAND_TOPLEVEL(surface) &&
          !gdk_surface_is_destroyed(surface)) {
        BgAsyncCtx *ctx = bg_async_ctx_new(self);
        g_weak_ref_set(&ctx->toplevel_ref, surface);
        if (gdk_wayland_toplevel_export_handle(GDK_WAYLAND_TOPLEVEL(surface),
                                               on_wayland_handle_exported,
                                               ctx,
                                               bg_async_ctx_free)) {
          g_object_unref(parent);
          return;
        }
        /* GTK4 does NOT invoke destroy_func when export_handle returns FALSE */
        bg_async_ctx_free(ctx);
      }
    }
    g_object_unref(parent);
  }
#endif

  send_request_background(self, "");
}

/* ── SetStatus v2 ──────────────────────────────────────────────────────────── */

static void
on_set_status_reply(GObject *source,
                    GAsyncResult *res,
                    gpointer user_data)
{
  GWeakRef *ref = user_data;
  g_autoptr(CbBackgroundPortal) self = g_weak_ref_get(ref);
  g_weak_ref_clear(ref);
  g_free(ref);

  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply =
    g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), res, &error);

  if (reply != NULL || self == NULL)
    return;

  if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  if (error != NULL &&
      (g_dbus_error_is_remote_error(error) ||
       g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD) ||
       g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED))) {
    g_debug("Background portal SetStatus unsupported/rejected: %s", error->message);
    self->status_unsupported = true;
  }
}

static void
dispatch_pending_status(CbBackgroundPortal *self)
{
  if (self->bus == NULL ||
      self->status_unsupported ||
      !cb_background_portal_is_sandboxed() ||
      self->pending_status_message == NULL)
    return;

  g_autofree char *msg = g_steal_pointer(&self->pending_status_message);
  if (g_strcmp0(self->last_sent_status, msg) == 0)
    return;

  g_free(self->last_sent_status);
  self->last_sent_status = g_strdup(msg);

  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&opts, "{sv}", "message", g_variant_new_string(msg));

  GWeakRef *ref = g_new0(GWeakRef, 1);
  g_weak_ref_init(ref, self);

  g_dbus_connection_call(self->bus,
                         PORTAL_BUS_NAME,
                         PORTAL_OBJECT_PATH,
                         PORTAL_BG_IFACE,
                         "SetStatus",
                         g_variant_new("(a{sv})", &opts),
                         NULL,
                         G_DBUS_CALL_FLAGS_NONE,
                         -1,
                         self->bus_cancellable,
                         on_set_status_reply,
                         ref);
}

/* ── Lazy Session Bus Acquisition ──────────────────────────────────────────── */

static void
on_bus_ready(GObject *source G_GNUC_UNUSED,
             GAsyncResult *res,
             gpointer user_data)
{
  GWeakRef *ref = user_data;
  g_autoptr(CbBackgroundPortal) self = g_weak_ref_get(ref);
  g_weak_ref_clear(ref);
  g_free(ref);

  g_autoptr(GError) error = NULL;
  GDBusConnection *bus = g_bus_get_finish(res, &error);

  if (self == NULL) {
    g_clear_object(&bus);
    return;
  }

  self->bus_connecting = false;

  if (bus == NULL) {
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;

    if (self->waiting_for_bus && self->request_pending) {
      if (!cb_background_portal_is_sandboxed()) {
        g_debug("Session D-Bus unavailable outside Flatpak (%s); using local fallback",
                error ? error->message : "unknown");
        finish_request(self, CB_BG_RESULT_UNAVAILABLE_FALLBACK, NULL);
      } else {
        g_autofree char *msg = g_strdup_printf(
          "Failed to connect to session D-Bus: %s",
          error ? error->message : "unknown error");
        finish_request(self, CB_BG_RESULT_ERROR, msg);
      }
    }
    return;
  }

  self->bus = bus;

  if (self->waiting_for_bus && self->request_pending)
    start_request_with_bus(self);

  dispatch_pending_status(self);
}

static void
ensure_bus(CbBackgroundPortal *self)
{
  if (self->bus != NULL || self->bus_connecting)
    return;

  self->bus_connecting = true;
  if (self->bus_cancellable == NULL)
    self->bus_cancellable = g_cancellable_new();

  GWeakRef *ref = g_new0(GWeakRef, 1);
  g_weak_ref_init(ref, self);
  g_bus_get(G_BUS_TYPE_SESSION, self->bus_cancellable, on_bus_ready, ref);
}

/* ── Public API ────────────────────────────────────────────────────────────── */

void
cb_background_portal_request(CbBackgroundPortal *self,
                             GtkWindow *parent_window,
                             CbBgRequestCallback callback,
                             gpointer user_data,
                             GDestroyNotify destroy_notify)
{
  g_return_if_fail(CB_IS_BACKGROUND_PORTAL(self));

  clear_pending_request(self, true);

  self->request_pending = true;
  self->pending_cb = callback;
  self->pending_user_data = user_data;
  self->pending_destroy = destroy_notify;
  g_weak_ref_set(&self->parent_window_ref, parent_window);

  if (self->bus != NULL) {
    start_request_with_bus(self);
  } else {
    self->waiting_for_bus = true;
    ensure_bus(self);
  }
}

bool
cb_background_portal_is_request_pending(CbBackgroundPortal *self)
{
  g_return_val_if_fail(CB_IS_BACKGROUND_PORTAL(self), false);
  return self->request_pending;
}

void
cb_background_portal_cancel(CbBackgroundPortal *self)
{
  g_return_if_fail(CB_IS_BACKGROUND_PORTAL(self));
  clear_pending_request(self, true);
}

void
cb_background_portal_set_status(CbBackgroundPortal *self,
                                const char *message)
{
  g_return_if_fail(CB_IS_BACKGROUND_PORTAL(self));
  if (message == NULL || *message == '\0')
    return;

  if (!cb_background_portal_is_sandboxed() || self->status_unsupported)
    return;

  g_free(self->pending_status_message);
  self->pending_status_message = g_strdup(message);

  if (self->bus != NULL)
    dispatch_pending_status(self);
  else
    ensure_bus(self);
}

/* ── GObject Lifecycle ─────────────────────────────────────────────────────── */

static void
cb_background_portal_dispose(GObject *object)
{
  CbBackgroundPortal *self = CB_BACKGROUND_PORTAL(object);

  clear_pending_request(self, true);

  if (self->bus_cancellable != NULL) {
    g_cancellable_cancel(self->bus_cancellable);
    g_clear_object(&self->bus_cancellable);
  }

  g_clear_object(&self->bus);
  g_clear_pointer(&self->pending_status_message, g_free);
  g_clear_pointer(&self->last_sent_status, g_free);

  G_OBJECT_CLASS(cb_background_portal_parent_class)->dispose(object);
}

static void
cb_background_portal_finalize(GObject *object)
{
  CbBackgroundPortal *self = CB_BACKGROUND_PORTAL(object);
  g_weak_ref_clear(&self->parent_window_ref);
  g_weak_ref_clear(&self->exported_toplevel_ref);
  G_OBJECT_CLASS(cb_background_portal_parent_class)->finalize(object);
}

static void
cb_background_portal_class_init(CbBackgroundPortalClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = cb_background_portal_dispose;
  object_class->finalize = cb_background_portal_finalize;
}

static void
cb_background_portal_init(CbBackgroundPortal *self)
{
  g_weak_ref_init(&self->parent_window_ref, NULL);
  g_weak_ref_init(&self->exported_toplevel_ref, NULL);
}

CbBackgroundPortal *
cb_background_portal_new(void)
{
  return g_object_new(CB_TYPE_BACKGROUND_PORTAL, NULL);
}
