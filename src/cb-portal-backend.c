#include "cb-portal-backend.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <glib-unix.h>
#include <libei-1.0/libei.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#endif

#define PORTAL_BUS_NAME        "org.freedesktop.portal.Desktop"
#define PORTAL_OBJECT_PATH     "/org/freedesktop/portal/desktop"
#define PORTAL_RD_IFACE        "org.freedesktop.portal.RemoteDesktop"
#define PORTAL_REQUEST_IFACE   "org.freedesktop.portal.Request"
#define PORTAL_SESSION_IFACE   "org.freedesktop.portal.Session"

#define PORTAL_DEVICE_KEYBOARD 1u
#define PORTAL_DEVICE_POINTER  2u
#define PORTAL_PERSIST_REVOKED 2u

#define EI_SCROLL_DETENT 120

typedef struct {
  struct ei_device *dev;
  bool emulating;
} EiTrackedDevice;

typedef enum {
  STEP_NONE = 0,
  STEP_CREATE_SESSION,
  STEP_SELECT_DEVICES,
  STEP_START,
} PortalStep;

struct _CbPortalBackend {
  GObject parent_instance;

  CbPortalState state;
  uint64_t generation;
  guint token_counter;

  GDBusConnection *bus;
  GCancellable *cancellable;

  char *pending_restore_token;
  bool sent_restore_token;

  GWeakRef parent_window_ref;
  GWeakRef exported_toplevel_ref;
  char *exported_wayland_handle;

  PortalStep step;
  char *active_request_path;
  guint request_sub_id;

  char *session_handle;
  guint session_closed_sub_id;
  uint32_t granted_devices;

  /* libei state (primary low-latency transport) */
  struct ei *ei;
  guint ei_source_id;
  uint32_t ei_sequence;
  GPtrArray *ei_devices; /* element-type: EiTrackedDevice* */

  /* D-Bus smooth scroll axis tracking (finish=true ends both axes) */
  bool dbus_scroll_active_x;
  bool dbus_scroll_active_y;
};

enum {
  SIGNAL_STATE_CHANGED,
  SIGNAL_RESTORE_TOKEN_UPDATED,
  SIGNAL_DEVICES_PAUSED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbPortalBackend, cb_portal_backend, G_TYPE_OBJECT)

typedef struct {
  GWeakRef backend_ref;
  GWeakRef toplevel_ref;
  uint64_t generation;
} AsyncCtx;

static AsyncCtx *
async_ctx_new(CbPortalBackend *self)
{
  AsyncCtx *ctx = g_new0(AsyncCtx, 1);
  g_weak_ref_init(&ctx->backend_ref, self);
  g_weak_ref_init(&ctx->toplevel_ref, NULL);
  ctx->generation = self->generation;
  return ctx;
}

static void
async_ctx_free(gpointer data)
{
  AsyncCtx *ctx = data;
  if (ctx == NULL)
    return;
  g_weak_ref_clear(&ctx->backend_ref);
  g_weak_ref_clear(&ctx->toplevel_ref);
  g_free(ctx);
}

static CbPortalBackend *
async_ctx_lock(AsyncCtx *ctx)
{
  CbPortalBackend *self = g_weak_ref_get(&ctx->backend_ref);
  if (self == NULL)
    return NULL;
  if (self->generation != ctx->generation) {
    g_object_unref(self);
    return NULL;
  }
  return self;
}

static void
ei_tracked_device_free(gpointer data)
{
  EiTrackedDevice *td = data;
  if (td == NULL)
    return;
  if (td->dev != NULL)
    ei_device_unref(td->dev);
  g_free(td);
}

static void
set_state(CbPortalBackend *self, CbPortalState state, const char *message)
{
  if (self->state == state && message == NULL)
    return;

  self->state = state;
  g_signal_emit(self, signals[SIGNAL_STATE_CHANGED], 0, (int)state, message);
}

static void
drop_exported_wayland_handle(CbPortalBackend *self)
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
unsubscribe_request(CbPortalBackend *self)
{
  if (self->bus != NULL && self->request_sub_id != 0) {
    g_dbus_connection_signal_unsubscribe(self->bus, self->request_sub_id);
    self->request_sub_id = 0;
  }
  g_clear_pointer(&self->active_request_path, g_free);
  self->step = STEP_NONE;
}

static void
teardown_ei(CbPortalBackend *self, bool send_stop_emulating)
{
  /* Always remove fd GSource BEFORE ei_unref() closes the underlying fd */
  g_clear_handle_id(&self->ei_source_id, g_source_remove);

  if (self->ei_devices != NULL) {
    if (send_stop_emulating) {
      for (guint i = 0; i < self->ei_devices->len; i++) {
        EiTrackedDevice *td = g_ptr_array_index(self->ei_devices, i);
        if (td->emulating && td->dev != NULL) {
          ei_device_stop_emulating(td->dev);
          td->emulating = false;
        }
      }
    }
    g_ptr_array_set_size(self->ei_devices, 0);
  }

  if (self->ei != NULL) {
    ei_disconnect(self->ei);
    ei_unref(self->ei);
    self->ei = NULL;
  }
}

static void
close_portal_session(CbPortalBackend *self)
{
  if (self->bus != NULL && self->session_closed_sub_id != 0) {
    g_dbus_connection_signal_unsubscribe(self->bus, self->session_closed_sub_id);
    self->session_closed_sub_id = 0;
  }

  if (self->bus != NULL && self->session_handle != NULL) {
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           self->session_handle,
                           PORTAL_SESSION_IFACE,
                           "Close",
                           NULL,
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }

  g_clear_pointer(&self->session_handle, g_free);
  self->granted_devices = 0;
}

static void
cleanup_internal(CbPortalBackend *self, bool send_stop_emulating, bool close_request)
{
  self->generation++;

  if (self->cancellable != NULL) {
    g_cancellable_cancel(self->cancellable);
    g_clear_object(&self->cancellable);
  }

  if (close_request && self->bus != NULL && self->active_request_path != NULL) {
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
  teardown_ei(self, send_stop_emulating);
  close_portal_session(self);
  g_clear_pointer(&self->pending_restore_token, g_free);
  self->sent_restore_token = false;
  self->dbus_scroll_active_x = false;
  self->dbus_scroll_active_y = false;
  g_weak_ref_set(&self->parent_window_ref, NULL);
}

static char *
make_sender_token(GDBusConnection *bus)
{
  const char *unique = g_dbus_connection_get_unique_name(bus);
  if (unique == NULL)
    return g_strdup("unknown");

  if (unique[0] == ':')
    unique++;

  char *copy = g_strdup(unique);
  for (char *p = copy; *p != '\0'; p++) {
    if (*p == '.')
      *p = '_';
  }
  return copy;
}

static char *
next_token(CbPortalBackend *self, const char *prefix)
{
  self->token_counter++;
  return g_strdup_printf("cb_%s_%u_%u",
                         prefix,
                         (unsigned)getpid(),
                         self->token_counter);
}

static char *
predict_request_path(GDBusConnection *bus, const char *handle_token)
{
  g_autofree char *sender = make_sender_token(bus);
  return g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s",
                         sender,
                         handle_token);
}

/* Forward declarations for portal flow steps */
static void on_portal_request_response(GDBusConnection *connection,
                                       const char *sender_name,
                                       const char *object_path,
                                       const char *interface_name,
                                       const char *signal_name,
                                       GVariant *parameters,
                                       gpointer user_data);
static void start_select_devices(CbPortalBackend *self);
static void begin_portal_start(CbPortalBackend *self);
static void start_connect_eis(CbPortalBackend *self);

static void
subscribe_request_path(CbPortalBackend *self, const char *path, PortalStep step)
{
  unsubscribe_request(self);
  self->step = step;
  self->active_request_path = g_strdup(path);
  self->request_sub_id = g_dbus_connection_signal_subscribe(
    self->bus,
    PORTAL_BUS_NAME,
    PORTAL_REQUEST_IFACE,
    "Response",
    self->active_request_path,
    NULL,
    G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
    on_portal_request_response,
    self,
    NULL);
}

static void
on_session_closed_signal(GDBusConnection *connection G_GNUC_UNUSED,
                         const char *sender_name G_GNUC_UNUSED,
                         const char *object_path G_GNUC_UNUSED,
                         const char *interface_name G_GNUC_UNUSED,
                         const char *signal_name G_GNUC_UNUSED,
                         GVariant *parameters G_GNUC_UNUSED,
                         gpointer user_data)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);
  if (self->state == CB_PORTAL_STATE_INACTIVE)
    return;

  /* Server/user closed the portal session (e.g. via KDE system tray) */
  cleanup_internal(self, false, false);
  set_state(self, CB_PORTAL_STATE_INACTIVE, "Portal session closed by desktop");
}

/* --- libei event processing --- */

static EiTrackedDevice *
find_ei_device(CbPortalBackend *self, struct ei_device *dev, guint *out_index)
{
  for (guint i = 0; i < self->ei_devices->len; i++) {
    EiTrackedDevice *td = g_ptr_array_index(self->ei_devices, i);
    if (td->dev == dev) {
      if (out_index != NULL)
        *out_index = i;
      return td;
    }
  }
  return NULL;
}

static struct ei_device *
find_emulating_device_with_cap(CbPortalBackend *self, enum ei_device_capability cap)
{
  if (self->ei_devices == NULL)
    return NULL;

  for (guint i = 0; i < self->ei_devices->len; i++) {
    EiTrackedDevice *td = g_ptr_array_index(self->ei_devices, i);
    if (td->emulating && td->dev != NULL && ei_device_has_capability(td->dev, cap))
      return td->dev;
  }
  return NULL;
}

static bool
process_ei_events(CbPortalBackend *self)
{
  if (self->ei == NULL)
    return false;

  ei_dispatch(self->ei);

  bool disconnected = false;
  struct ei_event *ev = NULL;
  while ((ev = ei_get_event(self->ei)) != NULL) {
    enum ei_event_type type = ei_event_get_type(ev);

    switch (type) {
      case EI_EVENT_CONNECT:
        break;

      case EI_EVENT_SEAT_ADDED: {
        struct ei_seat *seat = ei_event_get_seat(ev);
        if (seat != NULL) {
          ei_seat_bind_capabilities(seat,
                                    EI_DEVICE_CAP_POINTER,
                                    EI_DEVICE_CAP_KEYBOARD,
                                    EI_DEVICE_CAP_BUTTON,
                                    EI_DEVICE_CAP_SCROLL,
                                    NULL);
        }
        break;
      }

      case EI_EVENT_DEVICE_ADDED: {
        struct ei_device *dev = ei_event_get_device(ev);
        if (dev != NULL && find_ei_device(self, dev, NULL) == NULL) {
          EiTrackedDevice *td = g_new0(EiTrackedDevice, 1);
          td->dev = ei_device_ref(dev);
          td->emulating = false;
          g_ptr_array_add(self->ei_devices, td);
        }
        break;
      }

      case EI_EVENT_DEVICE_RESUMED: {
        struct ei_device *dev = ei_event_get_device(ev);
        EiTrackedDevice *td = find_ei_device(self, dev, NULL);
        if (td != NULL && !td->emulating) {
          ei_device_start_emulating(td->dev, ++self->ei_sequence);
          td->emulating = true;
          if (self->state == CB_PORTAL_STATE_CONNECTING)
            set_state(self, CB_PORTAL_STATE_ACTIVE_EIS, NULL);
        }
        break;
      }

      case EI_EVENT_DEVICE_PAUSED: {
        struct ei_device *dev = ei_event_get_device(ev);
        EiTrackedDevice *td = find_ei_device(self, dev, NULL);
        if (td != NULL)
          td->emulating = false;
        g_signal_emit(self, signals[SIGNAL_DEVICES_PAUSED], 0);
        break;
      }

      case EI_EVENT_DEVICE_REMOVED: {
        struct ei_device *dev = ei_event_get_device(ev);
        guint idx = 0;
        if (find_ei_device(self, dev, &idx) != NULL)
          g_ptr_array_remove_index(self->ei_devices, idx);
        break;
      }

      case EI_EVENT_DISCONNECT:
        disconnected = true;
        break;

      case EI_EVENT_SYNC:
      default:
        /* Unreffing EI_EVENT_SYNC sends the pong response */
        break;
    }

    ei_event_unref(ev);
  }

  return !disconnected;
}

static gboolean
on_ei_fd_ready(gint fd G_GNUC_UNUSED, GIOCondition cond, gpointer user_data)
{
  g_autoptr(CbPortalBackend) self = g_object_ref(CB_PORTAL_BACKEND(user_data));

  bool ok = process_ei_events(self);
  if (!ok || (cond & (G_IO_ERR | G_IO_HUP))) {
    /* Source will be removed by returning G_SOURCE_REMOVE */
    self->ei_source_id = 0;
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_INACTIVE, "EIS input connection closed");
    return G_SOURCE_REMOVE;
  }

  return G_SOURCE_CONTINUE;
}

static void
activate_dbus_fallback(CbPortalBackend *self, const char *reason)
{
  g_debug("Falling back to D-Bus RemoteDesktop Notify* (%s)", reason ? reason : "");
  set_state(self, CB_PORTAL_STATE_ACTIVE_DBUS, NULL);
}

static void
on_connect_eis_reply(GObject *source, GAsyncResult *res, gpointer user_data)
{
  AsyncCtx *ctx = user_data;
  g_autoptr(CbPortalBackend) self = async_ctx_lock(ctx);
  if (self == NULL) {
    async_ctx_free(ctx);
    return;
  }

  g_autoptr(GUnixFDList) fd_list = NULL;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish(
    G_DBUS_CONNECTION(source), &fd_list, res, &error);
  async_ctx_free(ctx);

  if (reply == NULL || fd_list == NULL) {
    activate_dbus_fallback(self, error ? error->message : "ConnectToEIS unavailable");
    return;
  }

  gint32 fd_idx = -1;
  g_variant_get(reply, "(h)", &fd_idx);
  int fd = g_unix_fd_list_get(fd_list, fd_idx, &error);
  if (fd < 0) {
    activate_dbus_fallback(self, error ? error->message : "invalid EIS fd");
    return;
  }

  struct ei *ei = ei_new_sender(self);
  if (ei == NULL) {
    close(fd);
    activate_dbus_fallback(self, "ei_new_sender failed");
    return;
  }

  ei_configure_name(ei, "Controllerboard");
  if (ei_setup_backend_fd(ei, fd) < 0) {
    /* On failure libei does NOT take ownership of fd */
    close(fd);
    ei_unref(ei);
    activate_dbus_fallback(self, "ei_setup_backend_fd failed");
    return;
  }

  /* On success libei owns fd; monitor ei_get_fd(ei) */
  self->ei = ei;
  self->ei_sequence = 0;
  self->ei_source_id = g_unix_fd_add(ei_get_fd(self->ei),
                                     G_IO_IN | G_IO_ERR | G_IO_HUP,
                                     on_ei_fd_ready,
                                     self);

  if (!process_ei_events(self)) {
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_ERROR, "EIS handshake disconnected");
  }
}

static void
start_connect_eis(CbPortalBackend *self)
{
  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);

  AsyncCtx *ctx = async_ctx_new(self);
  g_dbus_connection_call_with_unix_fd_list(
    self->bus,
    PORTAL_BUS_NAME,
    PORTAL_OBJECT_PATH,
    PORTAL_RD_IFACE,
    "ConnectToEIS",
    g_variant_new("(oa{sv})", self->session_handle, &opts),
    G_VARIANT_TYPE("(h)"),
    G_DBUS_CALL_FLAGS_NONE,
    -1,
    NULL,
    self->cancellable,
    on_connect_eis_reply,
    ctx);
}

/* --- Portal D-Bus async method reply & Request::Response handlers --- */

static void
on_portal_method_reply(GObject *source, GAsyncResult *res, gpointer user_data)
{
  AsyncCtx *ctx = user_data;
  g_autoptr(CbPortalBackend) self = async_ctx_lock(ctx);
  if (self == NULL) {
    async_ctx_free(ctx);
    return;
  }

  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish(
    G_DBUS_CONNECTION(source), res, &error);
  async_ctx_free(ctx);

  if (reply == NULL) {
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;

    g_autofree char *msg = g_strdup_printf("Portal error: %s", error->message);
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_ERROR, msg);
    return;
  }

  const char *returned_path = NULL;
  g_variant_get(reply, "(&o)", &returned_path);
  if (returned_path != NULL &&
      self->active_request_path != NULL &&
      g_strcmp0(returned_path, self->active_request_path) != 0) {
    PortalStep cur_step = self->step;
    subscribe_request_path(self, returned_path, cur_step);
  }
}

static void
on_portal_request_response(GDBusConnection *connection G_GNUC_UNUSED,
                           const char *sender_name G_GNUC_UNUSED,
                           const char *object_path G_GNUC_UNUSED,
                           const char *interface_name G_GNUC_UNUSED,
                           const char *signal_name G_GNUC_UNUSED,
                           GVariant *parameters,
                           gpointer user_data)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);
  PortalStep step = self->step;
  unsubscribe_request(self);

  guint32 response = 2;
  g_autoptr(GVariant) results = NULL;
  g_variant_get(parameters, "(u@a{sv})", &response, &results);

  if (step == STEP_START)
    drop_exported_wayland_handle(self);

  if (response == 1) {
    /* User cancelled the system portal dialog */
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_INACTIVE, "Portal permission cancelled");
    return;
  }

  if (response != 0) {
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_ERROR, "Portal request denied or failed");
    return;
  }

  switch (step) {
    case STEP_CREATE_SESSION: {
      /* Per RemoteDesktop spec, session_handle is typed 's' (tolerate 'o') */
      g_autofree char *session = NULL;
      if (!g_variant_lookup(results, "session_handle", "s", &session))
        g_variant_lookup(results, "session_handle", "o", &session);

      if (session == NULL || !g_variant_is_object_path(session)) {
        cleanup_internal(self, false, false);
        set_state(self, CB_PORTAL_STATE_ERROR, "Portal returned invalid session handle");
        return;
      }

      self->session_handle = g_steal_pointer(&session);
      self->session_closed_sub_id = g_dbus_connection_signal_subscribe(
        self->bus,
        PORTAL_BUS_NAME,
        PORTAL_SESSION_IFACE,
        "Closed",
        self->session_handle,
        NULL,
        G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
        on_session_closed_signal,
        self,
        NULL);

      start_select_devices(self);
      break;
    }

    case STEP_SELECT_DEVICES:
      begin_portal_start(self);
      break;

    case STEP_START: {
      guint32 devices = PORTAL_DEVICE_KEYBOARD | PORTAL_DEVICE_POINTER;
      g_variant_lookup(results, "devices", "u", &devices);
      self->granted_devices = devices;

      if (self->granted_devices == 0) {
        cleanup_internal(self, false, false);
        set_state(self, CB_PORTAL_STATE_INACTIVE, "No input devices were granted");
        return;
      }

      g_autofree char *new_token = NULL;
      if (g_variant_lookup(results, "restore_token", "s", &new_token) &&
          new_token != NULL && *new_token != '\0') {
        g_signal_emit(self, signals[SIGNAL_RESTORE_TOKEN_UPDATED], 0, new_token);
      } else if (self->sent_restore_token) {
        /* Clear stale/revoked restore token so we don't keep resending it */
        g_signal_emit(self, signals[SIGNAL_RESTORE_TOKEN_UPDATED], 0, NULL);
      }

      start_connect_eis(self);
      break;
    }

    case STEP_NONE:
    default:
      break;
  }
}

static void
call_portal_start_with_parent(CbPortalBackend *self, const char *parent_str)
{
  g_autofree char *handle_token = next_token(self, "start");
  g_autofree char *req_path = predict_request_path(self->bus, handle_token);
  subscribe_request_path(self, req_path, STEP_START);

  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&opts, "{sv}", "handle_token",
                        g_variant_new_string(handle_token));

  AsyncCtx *ctx = async_ctx_new(self);
  g_dbus_connection_call(self->bus,
                         PORTAL_BUS_NAME,
                         PORTAL_OBJECT_PATH,
                         PORTAL_RD_IFACE,
                         "Start",
                         g_variant_new("(osa{sv})",
                                       self->session_handle,
                                       parent_str ? parent_str : "",
                                       &opts),
                         G_VARIANT_TYPE("(o)"),
                         G_DBUS_CALL_FLAGS_NONE,
                         -1,
                         self->cancellable,
                         on_portal_method_reply,
                         ctx);
}

#ifdef GDK_WINDOWING_WAYLAND
static void
on_wayland_handle_exported(GdkToplevel *toplevel,
                           const char *handle,
                           gpointer user_data)
{
  AsyncCtx *ctx = user_data;
  g_autoptr(CbPortalBackend) self = async_ctx_lock(ctx);

  if (self == NULL) {
    if (handle != NULL &&
        GDK_IS_WAYLAND_TOPLEVEL(toplevel) &&
        !gdk_surface_is_destroyed(GDK_SURFACE(toplevel))) {
      gdk_wayland_toplevel_drop_exported_handle(toplevel, handle);
    }
    return;
  }

  if (handle == NULL || *handle == '\0') {
    call_portal_start_with_parent(self, "");
    return;
  }

  self->exported_wayland_handle = g_strdup(handle);
  g_weak_ref_set(&self->exported_toplevel_ref, toplevel);

  g_autofree char *parent_str = g_strdup_printf("wayland:%s", handle);
  call_portal_start_with_parent(self, parent_str);
}
#endif

static void
begin_portal_start(CbPortalBackend *self)
{
#ifdef GDK_WINDOWING_WAYLAND
  GtkWindow *parent = g_weak_ref_get(&self->parent_window_ref);
  if (parent != NULL) {
    if (gtk_widget_get_mapped(GTK_WIDGET(parent))) {
      GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(parent));
      if (surface != NULL &&
          GDK_IS_WAYLAND_TOPLEVEL(surface) &&
          !gdk_surface_is_destroyed(surface)) {
        AsyncCtx *ctx = async_ctx_new(self);
        g_weak_ref_set(&ctx->toplevel_ref, surface);
        gboolean started = gdk_wayland_toplevel_export_handle(
          GDK_TOPLEVEL(surface),
          on_wayland_handle_exported,
          ctx,
          async_ctx_free);
        g_object_unref(parent);
        if (started)
          return;
        /* GTK4 does NOT invoke destroy_func when export_handle returns FALSE */
        async_ctx_free(ctx);
        call_portal_start_with_parent(self, "");
        return;
      }
    }
    g_object_unref(parent);
  }
#endif

  call_portal_start_with_parent(self, "");
}

static void
start_select_devices(CbPortalBackend *self)
{
  g_autofree char *handle_token = next_token(self, "select");
  g_autofree char *req_path = predict_request_path(self->bus, handle_token);
  subscribe_request_path(self, req_path, STEP_SELECT_DEVICES);

  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&opts, "{sv}", "handle_token",
                        g_variant_new_string(handle_token));
  g_variant_builder_add(&opts, "{sv}", "types",
                        g_variant_new_uint32(PORTAL_DEVICE_KEYBOARD |
                                             PORTAL_DEVICE_POINTER));
  g_variant_builder_add(&opts, "{sv}", "persist_mode",
                        g_variant_new_uint32(PORTAL_PERSIST_REVOKED));

  if (self->pending_restore_token != NULL && *self->pending_restore_token != '\0') {
    g_variant_builder_add(&opts, "{sv}", "restore_token",
                          g_variant_new_string(self->pending_restore_token));
    self->sent_restore_token = true;
  }

  AsyncCtx *ctx = async_ctx_new(self);
  g_dbus_connection_call(self->bus,
                         PORTAL_BUS_NAME,
                         PORTAL_OBJECT_PATH,
                         PORTAL_RD_IFACE,
                         "SelectDevices",
                         g_variant_new("(oa{sv})", self->session_handle, &opts),
                         G_VARIANT_TYPE("(o)"),
                         G_DBUS_CALL_FLAGS_NONE,
                         -1,
                         self->cancellable,
                         on_portal_method_reply,
                         ctx);
}

static void
start_create_session(CbPortalBackend *self)
{
  g_autofree char *handle_token = next_token(self, "create");
  g_autofree char *session_token = next_token(self, "sess");
  g_autofree char *req_path = predict_request_path(self->bus, handle_token);
  subscribe_request_path(self, req_path, STEP_CREATE_SESSION);

  GVariantBuilder opts;
  g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&opts, "{sv}", "handle_token",
                        g_variant_new_string(handle_token));
  g_variant_builder_add(&opts, "{sv}", "session_handle_token",
                        g_variant_new_string(session_token));

  AsyncCtx *ctx = async_ctx_new(self);
  g_dbus_connection_call(self->bus,
                         PORTAL_BUS_NAME,
                         PORTAL_OBJECT_PATH,
                         PORTAL_RD_IFACE,
                         "CreateSession",
                         g_variant_new("(a{sv})", &opts),
                         G_VARIANT_TYPE("(o)"),
                         G_DBUS_CALL_FLAGS_NONE,
                         -1,
                         self->cancellable,
                         on_portal_method_reply,
                         ctx);
}

static void
on_bus_ready(GObject *source G_GNUC_UNUSED, GAsyncResult *res, gpointer user_data)
{
  AsyncCtx *ctx = user_data;
  g_autoptr(CbPortalBackend) self = async_ctx_lock(ctx);
  if (self == NULL) {
    async_ctx_free(ctx);
    return;
  }

  g_autoptr(GError) error = NULL;
  GDBusConnection *bus = g_bus_get_finish(res, &error);
  async_ctx_free(ctx);

  if (bus == NULL) {
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;

    g_autofree char *msg = g_strdup_printf("D-Bus error: %s", error->message);
    cleanup_internal(self, false, false);
    set_state(self, CB_PORTAL_STATE_ERROR, msg);
    return;
  }

  g_clear_object(&self->bus);
  self->bus = bus;
  start_create_session(self);
}

/* --- CbInputSink implementation --- */

static void
sink_send_key(void *user_data, uint32_t evdev_keycode, bool pressed)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_KEYBOARD);
    if (dev != NULL) {
      ei_device_keyboard_key(dev, evdev_keycode, pressed);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_KEYBOARD)) {
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyKeyboardKeycode",
                           g_variant_new("(oa{sv}iu)",
                                         self->session_handle,
                                         &opts,
                                         (gint32)evdev_keycode,
                                         pressed ? 1u : 0u),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

static void
sink_send_mouse_button(void *user_data, uint32_t evdev_button, bool pressed)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_BUTTON);
    if (dev != NULL) {
      ei_device_button_button(dev, evdev_button, pressed);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_POINTER)) {
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyPointerButton",
                           g_variant_new("(oa{sv}iu)",
                                         self->session_handle,
                                         &opts,
                                         (gint32)evdev_button,
                                         pressed ? 1u : 0u),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

static void
sink_send_pointer_motion(void *user_data, double dx, double dy)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_POINTER);
    if (dev != NULL) {
      ei_device_pointer_motion(dev, dx, dy);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_POINTER)) {
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyPointerMotion",
                           g_variant_new("(oa{sv}dd)",
                                         self->session_handle,
                                         &opts,
                                         dx,
                                         dy),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

static void
sink_send_scroll(void *user_data, CbScrollDir dir, int steps)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);
  if (steps <= 0)
    return;

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_SCROLL);
    if (dev != NULL) {
      int32_t sx = 0, sy = 0;
      switch (dir) {
        case CB_SCROLL_UP:    sy = -EI_SCROLL_DETENT * steps; break;
        case CB_SCROLL_DOWN:  sy =  EI_SCROLL_DETENT * steps; break;
        case CB_SCROLL_LEFT:  sx = -EI_SCROLL_DETENT * steps; break;
        case CB_SCROLL_RIGHT: sx =  EI_SCROLL_DETENT * steps; break;
      }
      ei_device_scroll_discrete(dev, sx, sy);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_POINTER)) {
    guint32 axis = 0;
    gint32 delta = 0;
    switch (dir) {
      case CB_SCROLL_UP:    axis = 0; delta = -steps; break;
      case CB_SCROLL_DOWN:  axis = 0; delta =  steps; break;
      case CB_SCROLL_LEFT:  axis = 1; delta = -steps; break;
      case CB_SCROLL_RIGHT: axis = 1; delta =  steps; break;
    }

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyPointerAxisDiscrete",
                           g_variant_new("(oa{sv}ui)",
                                         self->session_handle,
                                         &opts,
                                         axis,
                                         delta),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

static void
sink_send_scroll_delta(void *user_data, double dx, double dy)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);
  if (!isfinite(dx) || !isfinite(dy) || (dx == 0.0 && dy == 0.0))
    return;

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_SCROLL);
    if (dev != NULL) {
      ei_device_scroll_delta(dev, dx, dy);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_POINTER)) {
    if (dx != 0.0)
      self->dbus_scroll_active_x = true;
    if (dy != 0.0)
      self->dbus_scroll_active_y = true;

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyPointerAxis",
                           g_variant_new("(oa{sv}dd)",
                                         self->session_handle,
                                         &opts,
                                         dx,
                                         dy),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

static void
sink_send_scroll_stop(void *user_data, bool stop_x, bool stop_y, bool cancel)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(user_data);
  if (!stop_x && !stop_y)
    return;

  if (self->state == CB_PORTAL_STATE_ACTIVE_EIS && self->ei != NULL) {
    struct ei_device *dev = find_emulating_device_with_cap(self, EI_DEVICE_CAP_SCROLL);
    if (dev != NULL) {
      if (cancel)
        ei_device_scroll_cancel(dev, stop_x, stop_y);
      else
        ei_device_scroll_stop(dev, stop_x, stop_y);
      ei_device_frame(dev, ei_now(self->ei));
    }
    return;
  }

  if (self->state == CB_PORTAL_STATE_ACTIVE_DBUS &&
      self->bus != NULL &&
      self->session_handle != NULL &&
      (self->granted_devices & PORTAL_DEVICE_POINTER)) {
    bool was_any_active = self->dbus_scroll_active_x || self->dbus_scroll_active_y;
    if (stop_x)
      self->dbus_scroll_active_x = false;
    if (stop_y)
      self->dbus_scroll_active_y = false;

    /* D-Bus NotifyPointerAxis finish=true ends both axes; only emit once both stopped */
    if (!was_any_active || self->dbus_scroll_active_x || self->dbus_scroll_active_y)
      return;

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&opts, "{sv}", "finish", g_variant_new_boolean(TRUE));
    g_dbus_connection_call(self->bus,
                           PORTAL_BUS_NAME,
                           PORTAL_OBJECT_PATH,
                           PORTAL_RD_IFACE,
                           "NotifyPointerAxis",
                           g_variant_new("(oa{sv}dd)",
                                         self->session_handle,
                                         &opts,
                                         0.0,
                                         0.0),
                           NULL,
                           G_DBUS_CALL_FLAGS_NONE,
                           -1,
                           NULL,
                           NULL,
                           NULL);
  }
}

/* --- GObject lifecycle & public API --- */

static void
cb_portal_backend_dispose(GObject *object)
{
  CbPortalBackend *self = CB_PORTAL_BACKEND(object);

  cleanup_internal(self, true, true);
  g_clear_pointer(&self->ei_devices, g_ptr_array_unref);
  g_clear_object(&self->bus);
  g_weak_ref_clear(&self->parent_window_ref);
  g_weak_ref_clear(&self->exported_toplevel_ref);

  G_OBJECT_CLASS(cb_portal_backend_parent_class)->dispose(object);
}

static void
cb_portal_backend_class_init(CbPortalBackendClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  object_class->dispose = cb_portal_backend_dispose;

  signals[SIGNAL_STATE_CHANGED] = g_signal_new(
    "state-changed",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_STRING);

  signals[SIGNAL_RESTORE_TOKEN_UPDATED] = g_signal_new(
    "restore-token-updated",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_STRING);

  signals[SIGNAL_DEVICES_PAUSED] = g_signal_new(
    "devices-paused",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 0);
}

static void
cb_portal_backend_init(CbPortalBackend *self)
{
  self->state = CB_PORTAL_STATE_INACTIVE;
  self->ei_devices = g_ptr_array_new_with_free_func(ei_tracked_device_free);
  g_weak_ref_init(&self->parent_window_ref, NULL);
  g_weak_ref_init(&self->exported_toplevel_ref, NULL);
}

CbPortalBackend *
cb_portal_backend_new(void)
{
  return g_object_new(CB_TYPE_PORTAL_BACKEND, NULL);
}

void
cb_portal_backend_start(CbPortalBackend *self,
                        GtkWindow *parent_window,
                        const char *restore_token)
{
  g_return_if_fail(CB_IS_PORTAL_BACKEND(self));

  cleanup_internal(self, true, true);

  self->cancellable = g_cancellable_new();
  if (restore_token != NULL && *restore_token != '\0')
    self->pending_restore_token = g_strdup(restore_token);
  g_weak_ref_set(&self->parent_window_ref, parent_window);

  set_state(self, CB_PORTAL_STATE_CONNECTING, NULL);

  if (self->bus != NULL && !g_dbus_connection_is_closed(self->bus)) {
    start_create_session(self);
    return;
  }

  g_clear_object(&self->bus);
  AsyncCtx *ctx = async_ctx_new(self);
  g_bus_get(G_BUS_TYPE_SESSION, self->cancellable, on_bus_ready, ctx);
}

void
cb_portal_backend_stop(CbPortalBackend *self)
{
  g_return_if_fail(CB_IS_PORTAL_BACKEND(self));

  bool was_inactive = (self->state == CB_PORTAL_STATE_INACTIVE);
  cleanup_internal(self, true, true);
  if (!was_inactive)
    set_state(self, CB_PORTAL_STATE_INACTIVE, NULL);
}

CbPortalState
cb_portal_backend_get_state(CbPortalBackend *self)
{
  g_return_val_if_fail(CB_IS_PORTAL_BACKEND(self), CB_PORTAL_STATE_INACTIVE);
  return self->state;
}

bool
cb_portal_backend_is_active(CbPortalBackend *self)
{
  g_return_val_if_fail(CB_IS_PORTAL_BACKEND(self), false);
  return self->state == CB_PORTAL_STATE_ACTIVE_EIS ||
         self->state == CB_PORTAL_STATE_ACTIVE_DBUS;
}

const char *
cb_portal_state_to_label(CbPortalState state)
{
  switch (state) {
    case CB_PORTAL_STATE_CONNECTING:  return "Connecting…";
    case CB_PORTAL_STATE_ACTIVE_EIS:  return "Portal Active (EIS)";
    case CB_PORTAL_STATE_ACTIVE_DBUS: return "Portal Active (D-Bus)";
    case CB_PORTAL_STATE_ERROR:       return "Portal Error";
    case CB_PORTAL_STATE_INACTIVE:
    default:                          return "Portal Inactive";
  }
}

void
cb_portal_backend_get_sink(CbPortalBackend *self, CbInputSink *out_sink)
{
  g_return_if_fail(CB_IS_PORTAL_BACKEND(self));
  g_return_if_fail(out_sink != NULL);

  out_sink->send_key = sink_send_key;
  out_sink->send_mouse_button = sink_send_mouse_button;
  out_sink->send_pointer_motion = sink_send_pointer_motion;
  out_sink->send_scroll = sink_send_scroll;
  out_sink->send_scroll_delta = sink_send_scroll_delta;
  out_sink->send_scroll_stop = sink_send_scroll_stop;
}
