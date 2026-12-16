#include "cb-controller-view.h"
#include "cb-svg-theme.h"

#include <adwaita.h>
#include <math.h>
#include <string.h>

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
#include <malloc.h>
#endif

#define CB_MAX_CALLOUTS 32

typedef enum {
  CALLOUT_SIDE_LEFT = 0,
  CALLOUT_SIDE_RIGHT,
  CALLOUT_SIDE_TOP,
} CalloutSide;

typedef struct {
  bool is_stick_mouse;
  CbInputId input_id;
  CbStickId stick_id;
  CalloutSide side;
  const char *prefix_tag; /* Optional tiny tag for stick directions/L3/R3 */

  /* Anchor point on controller (widget logical coords) */
  double anchor_x;
  double anchor_y;

  /* Callout pill rect (widget logical coords) */
  double pill_x;
  double pill_y;
  double pill_w;
  double pill_h;

  /* Elbow point before horizontal tail into pill */
  double elbow_x;
  double elbow_y;

  /* Cached formatted callout text (rebuilt on mapping/layout changes) */
  char *display_label;
  bool mapped;
} CalloutItem;

typedef enum {
  HOVER_NONE = 0,
  HOVER_INPUT,
  HOVER_STICK,
} HoverKind;

struct _CbControllerView {
  GtkWidget parent_instance;

  CbControllerLayout layout;
  const CbMappingConfig *mapping; /* non-owning, may be NULL */
  CbProcessedInputState input_state;
  bool latched_state[CB_INPUT_COUNT];

  /* SVG data & cached HiDPI texture */
  GBytes *svg_bytes;
  RsvgHandle *svg_handle;
  CbSvgGeometry geom;
  bool layout_loaded;
  bool geom_valid;
  guint svg_release_source_id;

  GdkTexture *svg_texture;
  int cached_phys_w;
  int cached_phys_h;
  bool texture_dirty;

  /* Cached Pango objects for zero-allocation callout redraws */
  PangoFontDescription *callout_font;
  PangoLayout *callout_layout;
  guint callout_pango_serial;

  /* Theme state from AdwStyleManager */
  AdwStyleManager *style_manager;
  gulong dark_handler_id;
  gulong accent_handler_id;
  gulong hc_handler_id;
  gulong scale_handler_id;

  bool dark;
  bool high_contrast;
  GdkRGBA accent_bg;
  GdkRGBA accent_standalone;

  /* Computed layout geometry in logical widget coords */
  double svg_x;
  double svg_y;
  double svg_w;
  double svg_h;
  double svg_scale;

  CalloutItem callouts[CB_MAX_CALLOUTS];
  size_t callout_count;

  /* Hover state */
  HoverKind hover_kind;
  CbInputId hover_input;
  CbStickId hover_stick;
  bool pointer_cursor_active;
};

enum {
  SIGNAL_INPUT_CLICKED,
  SIGNAL_STICK_CLICKED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(CbControllerView, cb_controller_view, GTK_TYPE_WIDGET)

static void update_theme_colors(CbControllerView *self);
static void load_layout_bytes(CbControllerView *self);
static void rebuild_layout(CbControllerView *self, int width, int height);
static void clear_callouts(CbControllerView *self);
static void refresh_callout_labels(CbControllerView *self);

static bool
point_in_rect(double px, double py, double x, double y, double w, double h)
{
  return px >= x && px <= (x + w) && py >= y && py <= (y + h);
}

static void
map_svg_rect(const CbControllerView *self,
             CbSvgElementId el,
             double *x,
             double *y,
             double *w,
             double *h)
{
  const CbSvgRect *r = &self->geom.rects[el];
  if (!r->valid) {
    *x = *y = *w = *h = 0.0;
    return;
  }
  *x = self->svg_x + r->x * self->svg_scale;
  *y = self->svg_y + r->y * self->svg_scale;
  *w = r->width * self->svg_scale;
  *h = r->height * self->svg_scale;
}

static bool
map_svg_center(const CbControllerView *self,
               CbSvgElementId el,
               double *cx,
               double *cy)
{
  const CbSvgRect *r = &self->geom.rects[el];
  if (!r->valid)
    return false;
  *cx = self->svg_x + (r->x + r->width * 0.5) * self->svg_scale;
  *cy = self->svg_y + (r->y + r->height * 0.5) * self->svg_scale;
  return true;
}

static CbSvgElementId
svg_element_for_input(CbInputId input)
{
  switch (input) {
    case CB_INPUT_SOUTH:        return CB_SVG_EL_SOUTH;
    case CB_INPUT_EAST:         return CB_SVG_EL_EAST;
    case CB_INPUT_WEST:         return CB_SVG_EL_WEST;
    case CB_INPUT_NORTH:        return CB_SVG_EL_NORTH;
    case CB_INPUT_BACK:         return CB_SVG_EL_BACK;
    case CB_INPUT_GUIDE:        return CB_SVG_EL_GUIDE;
    case CB_INPUT_START:        return CB_SVG_EL_START;
    case CB_INPUT_L1:           return CB_SVG_EL_L1;
    case CB_INPUT_R1:           return CB_SVG_EL_R1;
    case CB_INPUT_L2:           return CB_SVG_EL_L2;
    case CB_INPUT_R2:           return CB_SVG_EL_R2;
    case CB_INPUT_L3:           return CB_SVG_EL_L3;
    case CB_INPUT_R3:           return CB_SVG_EL_R3;
    case CB_INPUT_DPAD_UP:      return CB_SVG_EL_DPAD_UP;
    case CB_INPUT_DPAD_DOWN:    return CB_SVG_EL_DPAD_DOWN;
    case CB_INPUT_DPAD_LEFT:    return CB_SVG_EL_DPAD_LEFT;
    case CB_INPUT_DPAD_RIGHT:   return CB_SVG_EL_DPAD_RIGHT;
    case CB_INPUT_LSTICK_UP:
    case CB_INPUT_LSTICK_DOWN:
    case CB_INPUT_LSTICK_LEFT:
    case CB_INPUT_LSTICK_RIGHT: return CB_SVG_EL_STICK_LEFT;
    case CB_INPUT_RSTICK_UP:
    case CB_INPUT_RSTICK_DOWN:
    case CB_INPUT_RSTICK_LEFT:
    case CB_INPUT_RSTICK_RIGHT: return CB_SVG_EL_STICK_RIGHT;
    default:                    return CB_SVG_EL_COUNT;
  }
}

static bool
is_stick_whole_mode(const CbControllerView *self, CbStickId stick)
{
  if (self->mapping == NULL)
    return false;
  return self->mapping->sticks[stick].mode != CB_STICK_MODE_DIRECTIONAL;
}

static const char *
stick_whole_short_label(const CbControllerView *self, CbStickId stick)
{
  if (self->mapping != NULL &&
      self->mapping->sticks[stick].mode == CB_STICK_MODE_SCROLL) {
    return "Scroll";
  }
  return "Mouse";
}

static bool
is_stick_deflected(const CbControllerView *self, CbStickId stick)
{
  return fabs(self->input_state.stick_x[stick]) > 1e-3 ||
         fabs(self->input_state.stick_y[stick]) > 1e-3;
}

static void
compute_anchor_for_input(const CbControllerView *self,
                         CbInputId input,
                         double *ax,
                         double *ay)
{
  CbSvgElementId el = svg_element_for_input(input);
  double x, y, w, h;
  map_svg_rect(self, el, &x, &y, &w, &h);
  double cx = x + w * 0.5;
  double cy = y + h * 0.5;
  double r = fmin(w, h) * 0.45;

  switch (input) {
    case CB_INPUT_LSTICK_UP:
    case CB_INPUT_RSTICK_UP:
      *ax = cx;
      *ay = cy - r;
      return;
    case CB_INPUT_LSTICK_DOWN:
    case CB_INPUT_RSTICK_DOWN:
      *ax = cx;
      *ay = cy + r;
      return;
    case CB_INPUT_LSTICK_LEFT:
    case CB_INPUT_RSTICK_LEFT:
      *ax = cx - r;
      *ay = cy;
      return;
    case CB_INPUT_LSTICK_RIGHT:
    case CB_INPUT_RSTICK_RIGHT:
      *ax = cx + r;
      *ay = cy;
      return;
    default:
      *ax = cx;
      *ay = cy;
      return;
  }
}

typedef struct {
  bool is_stick_mouse;
  CbInputId input_id;
  CbStickId stick_id;
  const char *prefix_tag;
  bool group_break_before;
} RailSpec;

static void
populate_rail(CbControllerView *self,
              CalloutSide side,
              const RailSpec *specs,
              size_t count,
              double rail_x,
              double pill_w,
              double elbow_tail,
              double top_y,
              double bottom_y)
{
  if (count == 0)
    return;

  size_t group_breaks = 0;
  for (size_t i = 0; i < count; i++) {
    if (specs[i].group_break_before && i > 0)
      group_breaks++;
  }

  double avail_h = fmax(80.0, bottom_y - top_y);
  double base_gap = 6.0;
  double group_gap = 12.0;
  double pill_h = 26.0;

  double needed = count * pill_h +
                  (count > 1 ? (count - 1) * base_gap : 0.0) +
                  group_breaks * group_gap;
  if (needed > avail_h) {
    double ratio = avail_h / needed;
    pill_h = CLAMP(pill_h * ratio, 18.0, 26.0);
    base_gap = fmax(2.0, base_gap * ratio);
    group_gap = fmax(4.0, group_gap * ratio);
    needed = count * pill_h +
             (count > 1 ? (count - 1) * base_gap : 0.0) +
             group_breaks * group_gap;
  }

  double y = top_y + fmax(0.0, (avail_h - needed) * 0.5);
  size_t rail_start = self->callout_count;

  for (size_t i = 0; i < count && self->callout_count < CB_MAX_CALLOUTS; i++) {
    if (specs[i].group_break_before && i > 0)
      y += group_gap;

    CalloutItem *item = &self->callouts[self->callout_count++];
    memset(item, 0, sizeof(*item));
    item->is_stick_mouse = specs[i].is_stick_mouse;
    item->input_id = specs[i].input_id;
    item->stick_id = specs[i].stick_id;
    item->side = side;
    item->prefix_tag = specs[i].prefix_tag;

    item->pill_x = rail_x;
    item->pill_y = y;
    item->pill_w = pill_w;
    item->pill_h = pill_h;

    if (item->is_stick_mouse) {
      CbSvgElementId el = (item->stick_id == CB_STICK_LEFT)
                            ? CB_SVG_EL_STICK_LEFT
                            : CB_SVG_EL_STICK_RIGHT;
      map_svg_center(self, el, &item->anchor_x, &item->anchor_y);
    } else {
      compute_anchor_for_input(self, item->input_id, &item->anchor_x, &item->anchor_y);
    }

    double mid_y = item->pill_y + item->pill_h * 0.5;
    item->elbow_y = mid_y;
    if (side == CALLOUT_SIDE_LEFT)
      item->elbow_x = item->pill_x + item->pill_w + elbow_tail;
    else
      item->elbow_x = item->pill_x - elbow_tail;

    y += pill_h + base_gap;
  }

  /* Geometric anti-crossing pass for adjacent equal-Y anchors (e.g. X/B, Left/Right):
   * orient near-side vs far-side order based on whether the pills sit above or below anchor_y. */
  for (size_t k = rail_start; k + 1 < self->callout_count; k++) {
    CalloutItem *a = &self->callouts[k];
    CalloutItem *b = &self->callouts[k + 1];
    if (a->is_stick_mouse || b->is_stick_mouse)
      continue;
    if (fabs(a->anchor_y - b->anchor_y) >= 1.0)
      continue;

    double mid_ey = (a->elbow_y + b->elbow_y) * 0.5;
    bool pills_below = (mid_ey > a->anchor_y);
    bool should_swap = false;

    if (side == CALLOUT_SIDE_RIGHT) {
      should_swap = pills_below ? (a->anchor_x < b->anchor_x)
                                : (a->anchor_x > b->anchor_x);
    } else if (side == CALLOUT_SIDE_LEFT) {
      should_swap = pills_below ? (a->anchor_x > b->anchor_x)
                                : (a->anchor_x < b->anchor_x);
    }

    if (should_swap) {
      CbInputId tmp_id = a->input_id;
      const char *tmp_tag = a->prefix_tag;
      double tmp_ax = a->anchor_x;
      double tmp_ay = a->anchor_y;

      a->input_id = b->input_id;
      a->prefix_tag = b->prefix_tag;
      a->anchor_x = b->anchor_x;
      a->anchor_y = b->anchor_y;

      b->input_id = tmp_id;
      b->prefix_tag = tmp_tag;
      b->anchor_x = tmp_ax;
      b->anchor_y = tmp_ay;
    }
  }
}

static void
clear_callouts(CbControllerView *self)
{
  for (size_t i = 0; i < self->callout_count; i++)
    g_clear_pointer(&self->callouts[i].display_label, g_free);
  self->callout_count = 0;
}

static void
refresh_callout_labels(CbControllerView *self)
{
  for (size_t i = 0; i < self->callout_count; i++) {
    CalloutItem *item = &self->callouts[i];
    g_clear_pointer(&item->display_label, g_free);
    item->mapped = false;

    g_autofree char *action_label = NULL;
    if (item->is_stick_mouse) {
      item->mapped = true;
      action_label = g_strdup(stick_whole_short_label(self, item->stick_id));
    } else if (self->mapping != NULL) {
      action_label = cb_mapping_config_format_input_label(self->mapping,
                                                          item->input_id);
      item->mapped = (action_label != NULL);
    }

    if (item->prefix_tag != NULL) {
      item->display_label = g_strdup_printf("%s  %s",
                                            item->prefix_tag,
                                            action_label != NULL ? action_label : "—");
    } else {
      item->display_label = g_strdup(action_label != NULL ? action_label : "—");
    }
  }
}

static void
rebuild_layout(CbControllerView *self, int width, int height)
{
  clear_callouts(self);

  if (width <= 0 || height <= 0)
    return;

  double W = (double)width;
  double H = (double)height;

  double pad_x = CLAMP(W * 0.018, 10.0, 24.0);
  double pad_y = CLAMP(H * 0.022, 10.0, 20.0);
  double pill_w = CLAMP(W * 0.115, 76.0, 112.0);
  double elbow_gap = CLAMP(W * 0.032, 18.0, 42.0);
  double elbow_tail = CLAMP(elbow_gap * 0.68, 12.0, 28.0);
  double top_rail_h = CLAMP(H * 0.085, 34.0, 50.0);

  double avail_w = fmax(160.0, W - 2.0 * (pad_x + pill_w + elbow_gap));
  double avail_h = fmax(120.0, H - (pad_y + top_rail_h + pad_y));

  /* Fit nominal controller silhouette [70..530, 48..368] into center slot */
  double scale = fmin(avail_w / CB_SVG_CONTENT_W, avail_h / CB_SVG_CONTENT_H);
  double content_w = CB_SVG_CONTENT_W * scale;
  double content_h = CB_SVG_CONTENT_H * scale;
  double content_x = (W - content_w) * 0.5;
  double content_y = pad_y + top_rail_h + (avail_h - content_h) * 0.5;

  self->svg_scale = scale;
  self->svg_x = content_x - CB_SVG_CONTENT_X * scale;
  self->svg_y = content_y - CB_SVG_CONTENT_Y * scale;
  self->svg_w = CB_SVG_VIEWBOX_W * scale;
  self->svg_h = CB_SVG_VIEWBOX_H * scale;

  /* Top rail: Back, (optional Guide), Start centered above the controller */
  const CbInputId top_candidates[3] = { CB_INPUT_BACK, CB_INPUT_GUIDE, CB_INPUT_START };
  CbInputId top_inputs[3];
  int top_count = 0;
  for (int i = 0; i < 3; i++) {
    CbSvgElementId el = svg_element_for_input(top_candidates[i]);
    if (el < CB_SVG_EL_COUNT && self->geom.rects[el].valid)
      top_inputs[top_count++] = top_candidates[i];
  }

  double top_pill_w = CLAMP(pill_w * 0.92, 66.0, 96.0);
  double top_pill_h = CLAMP(top_rail_h - 12.0, 20.0, 26.0);
  double top_gap = CLAMP(content_w * 0.06, 10.0, 24.0);
  double top_total_w = top_count * top_pill_w + (top_count > 1 ? (top_count - 1) * top_gap : 0.0);
  double top_start_x = (W - top_total_w) * 0.5;

  for (int i = 0; i < top_count && self->callout_count < CB_MAX_CALLOUTS; i++) {
    CalloutItem *item = &self->callouts[self->callout_count++];
    memset(item, 0, sizeof(*item));
    item->is_stick_mouse = false;
    item->input_id = top_inputs[i];
    item->side = CALLOUT_SIDE_TOP;
    item->pill_x = top_start_x + i * (top_pill_w + top_gap);
    item->pill_y = pad_y;
    item->pill_w = top_pill_w;
    item->pill_h = top_pill_h;
    compute_anchor_for_input(self, item->input_id, &item->anchor_x, &item->anchor_y);
    item->elbow_x = item->pill_x + item->pill_w * 0.5;
    item->elbow_y = item->pill_y + item->pill_h + 7.0;
  }

  /* Left rail: ordered per SVG geometry so leader lines do not cross */
  RailSpec left_specs[16];
  size_t left_n = 0;
  bool dpad_above_stick =
    (self->geom.rects[CB_SVG_EL_DPAD_UP].valid && self->geom.rects[CB_SVG_EL_STICK_LEFT].valid)
      ? (self->geom.rects[CB_SVG_EL_DPAD_UP].y < self->geom.rects[CB_SVG_EL_STICK_LEFT].y)
      : (self->layout == CB_LAYOUT_PLAYSTATION || self->layout == CB_LAYOUT_UNKNOWN);
  bool lstick_mouse = is_stick_whole_mode(self, CB_STICK_LEFT);

  left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L2 };
  left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L1 };

  if (dpad_above_stick) {
    /* Symmetrical layouts (PlayStation / Generic): D-Pad is above Left Stick */
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_UP,    .prefix_tag = "↑", .group_break_before = true };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_LEFT,  .prefix_tag = "←" };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_RIGHT, .prefix_tag = "→" };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_DOWN,  .prefix_tag = "↓" };

    if (lstick_mouse) {
      left_specs[left_n++] = (RailSpec){ .is_stick_mouse = true, .stick_id = CB_STICK_LEFT, .group_break_before = true };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L3, .prefix_tag = "L3" };
    } else {
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_UP,    .prefix_tag = "↑", .group_break_before = true };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_LEFT,  .prefix_tag = "←" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_RIGHT, .prefix_tag = "→" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_DOWN,  .prefix_tag = "↓" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L3,           .prefix_tag = "L3" };
    }
  } else {
    /* Xbox / Nintendo: Left Stick is above D-Pad */
    if (lstick_mouse) {
      left_specs[left_n++] = (RailSpec){ .is_stick_mouse = true, .stick_id = CB_STICK_LEFT, .group_break_before = true };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L3, .prefix_tag = "L3" };
    } else {
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_UP,    .prefix_tag = "↑", .group_break_before = true };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_LEFT,  .prefix_tag = "←" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_RIGHT, .prefix_tag = "→" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_LSTICK_DOWN,  .prefix_tag = "↓" };
      left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_L3,           .prefix_tag = "L3" };
    }

    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_UP,    .prefix_tag = "↑", .group_break_before = true };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_LEFT,  .prefix_tag = "←" };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_RIGHT, .prefix_tag = "→" };
    left_specs[left_n++] = (RailSpec){ .input_id = CB_INPUT_DPAD_DOWN,  .prefix_tag = "↓" };
  }

  populate_rail(self, CALLOUT_SIDE_LEFT, left_specs, left_n,
                pad_x, pill_w, elbow_tail, pad_y, H - pad_y);

  /* Right rail: R2, R1, Face diamond, Right Stick */
  RailSpec right_specs[16];
  size_t right_n = 0;
  bool rstick_mouse = is_stick_whole_mode(self, CB_STICK_RIGHT);

  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_R2 };
  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_R1 };

  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_NORTH, .group_break_before = true };
  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_WEST };
  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_EAST };
  right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_SOUTH };

  if (rstick_mouse) {
    right_specs[right_n++] = (RailSpec){ .is_stick_mouse = true, .stick_id = CB_STICK_RIGHT, .group_break_before = true };
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_R3, .prefix_tag = "R3" };
  } else {
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_RSTICK_UP,    .prefix_tag = "↑", .group_break_before = true };
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_RSTICK_LEFT,  .prefix_tag = "←" };
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_RSTICK_RIGHT, .prefix_tag = "→" };
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_RSTICK_DOWN,  .prefix_tag = "↓" };
    right_specs[right_n++] = (RailSpec){ .input_id = CB_INPUT_R3,           .prefix_tag = "R3" };
  }

  populate_rail(self, CALLOUT_SIDE_RIGHT, right_specs, right_n,
                W - pad_x - pill_w, pill_w, elbow_tail, pad_y, H - pad_y);

  refresh_callout_labels(self);
}

static void
update_theme_colors(CbControllerView *self)
{
  if (self->style_manager == NULL)
    return;

  self->dark = adw_style_manager_get_dark(self->style_manager);
  self->high_contrast = adw_style_manager_get_high_contrast(self->style_manager);

  GdkRGBA *accent = adw_style_manager_get_accent_color_rgba(self->style_manager);
  if (accent != NULL) {
    self->accent_bg = *accent;
    adw_rgba_to_standalone(accent, self->dark, &self->accent_standalone);
    gdk_rgba_free(accent);
  } else {
    self->accent_bg = (GdkRGBA){ 0.21f, 0.52f, 0.89f, 1.0f };
    self->accent_standalone = self->accent_bg;
  }
}

static gboolean
on_svg_release_timeout(gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  self->svg_release_source_id = 0;
  g_clear_object(&self->svg_handle);
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
  malloc_trim(0);
#endif
  return G_SOURCE_REMOVE;
}

static void
schedule_svg_handle_release(CbControllerView *self)
{
  g_clear_handle_id(&self->svg_release_source_id, g_source_remove);
  if (self->svg_handle != NULL)
    self->svg_release_source_id = g_timeout_add(500, on_svg_release_timeout, self);
}

static bool
ensure_svg_handle(CbControllerView *self)
{
  if (self->svg_handle != NULL)
    return true;

  if (self->svg_bytes == NULL)
    return false;

  g_autoptr(GError) error = NULL;
  self->svg_handle = cb_svg_load_from_bytes(self->svg_bytes,
                                            self->dark,
                                            self->high_contrast,
                                            &error);
  if (self->svg_handle == NULL) {
    g_warning("Failed to load themed SVG handle: %s", error ? error->message : "unknown");
    return false;
  }

  if (!self->geom_valid) {
    if (cb_svg_extract_geometry(self->svg_handle, &self->geom, &error)) {
      self->geom_valid = true;
    } else {
      g_warning("Failed to extract SVG element geometry: %s",
                error ? error->message : "unknown");
    }
  }

  return true;
}

static void
load_layout_bytes(CbControllerView *self)
{
  g_clear_handle_id(&self->svg_release_source_id, g_source_remove);
  g_clear_object(&self->svg_handle);
  g_clear_object(&self->svg_texture);
  g_clear_pointer(&self->svg_bytes, g_bytes_unref);
  self->cached_phys_w = 0;
  self->cached_phys_h = 0;
  self->texture_dirty = true;
  self->geom_valid = false;
  memset(&self->geom, 0, sizeof(self->geom));

  const char *res_path = cb_svg_resource_path_for_layout(self->layout);
  g_autoptr(GError) error = NULL;
  self->svg_bytes = g_resources_lookup_data(res_path,
                                            G_RESOURCE_LOOKUP_FLAGS_NONE,
                                            &error);
  if (self->svg_bytes == NULL) {
    g_warning("Failed to load SVG resource '%s': %s",
              res_path,
              error ? error->message : "unknown");
    self->layout_loaded = false;
    return;
  }

  self->layout_loaded = true;
  if (ensure_svg_handle(self))
    schedule_svg_handle_release(self);
}

static void
ensure_svg_texture(CbControllerView *self)
{
  if (self->svg_w <= 1.0 || self->svg_h <= 1.0)
    return;

  int scale = gtk_widget_get_scale_factor(GTK_WIDGET(self));
  if (scale < 1)
    scale = 1;

  int phys_w = (int)ceil(self->svg_w * scale);
  int phys_h = (int)ceil(self->svg_h * scale);

  if (!self->texture_dirty &&
      self->svg_texture != NULL &&
      self->cached_phys_w == phys_w &&
      self->cached_phys_h == phys_h) {
    return;
  }

  if (!self->layout_loaded)
    load_layout_bytes(self);

  if (!ensure_svg_handle(self))
    return;

  g_clear_object(&self->svg_texture);

  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
                                                        phys_w,
                                                        phys_h);
  if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surface);
    return;
  }

  g_autoptr(GError) error = NULL;
  if (cb_svg_render_to_surface(self->svg_handle, surface, phys_w, phys_h, &error)) {
    int stride = cairo_image_surface_get_stride(surface);
    const unsigned char *data = cairo_image_surface_get_data(surface);
    g_autoptr(GBytes) bytes = g_bytes_new_with_free_func(
      data,
      (gsize)stride * (gsize)phys_h,
      (GDestroyNotify)cairo_surface_destroy,
      cairo_surface_reference(surface));

    self->svg_texture = gdk_memory_texture_new(phys_w,
                                               phys_h,
                                               GDK_MEMORY_DEFAULT,
                                               bytes,
                                               (gsize)stride);
    self->cached_phys_w = phys_w;
    self->cached_phys_h = phys_h;
    self->texture_dirty = false;
    schedule_svg_handle_release(self);
  } else {
    g_warning("Failed to render controller SVG: %s",
              error ? error->message : "unknown");
  }

  cairo_surface_destroy(surface);
}

static void
cairo_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r)
{
  r = fmin(r, fmin(w, h) * 0.5);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0.0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0.0, G_PI_2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3.0 * G_PI_2);
  cairo_close_path(cr);
}

static void
draw_active_button_highlights(const CbControllerView *self, cairo_t *cr)
{
  const GdkRGBA *acc = &self->accent_standalone;
  const GdkRGBA *bg = &self->accent_bg;

  static const CbInputId HIGHLIGHT_INPUTS[] = {
    CB_INPUT_SOUTH, CB_INPUT_EAST, CB_INPUT_WEST, CB_INPUT_NORTH,
    CB_INPUT_BACK, CB_INPUT_GUIDE, CB_INPUT_START,
    CB_INPUT_L1, CB_INPUT_R1, CB_INPUT_L2, CB_INPUT_R2,
    CB_INPUT_DPAD_UP, CB_INPUT_DPAD_DOWN, CB_INPUT_DPAD_LEFT, CB_INPUT_DPAD_RIGHT,
  };

  for (size_t i = 0; i < G_N_ELEMENTS(HIGHLIGHT_INPUTS); i++) {
    CbInputId id = HIGHLIGHT_INPUTS[i];
    bool pressed = self->input_state.active[id] || self->latched_state[id];
    bool hovered = (self->hover_kind == HOVER_INPUT && self->hover_input == id);
    if (!pressed && !hovered)
      continue;

    double x, y, w, h;
    map_svg_rect(self, svg_element_for_input(id), &x, &y, &w, &h);
    if (w <= 0.0 || h <= 0.0)
      continue;

    double pad = 2.0;
    cairo_rounded_rect(cr, x - pad, y - pad, w + 2.0 * pad, h + 2.0 * pad,
                       fmin(w, h) * 0.45);
    if (pressed) {
      cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, 0.36);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.90);
      cairo_set_line_width(cr, 2.0);
      cairo_stroke(cr);
    } else {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.14);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.50);
      cairo_set_line_width(cr, 1.4);
      cairo_stroke(cr);
    }
  }
}

static void
draw_stick_overlays(const CbControllerView *self, cairo_t *cr)
{
  const GdkRGBA *acc = &self->accent_standalone;
  const GdkRGBA *bg = &self->accent_bg;

  for (int s = 0; s < CB_STICK_COUNT; s++) {
    CbStickId stick = (CbStickId)s;
    CbSvgElementId well_el = (stick == CB_STICK_LEFT) ? CB_SVG_EL_STICK_LEFT : CB_SVG_EL_STICK_RIGHT;
    CbSvgElementId cap_el  = (stick == CB_STICK_LEFT) ? CB_SVG_EL_L3 : CB_SVG_EL_R3;
    CbInputId click_id     = (stick == CB_STICK_LEFT) ? CB_INPUT_L3 : CB_INPUT_R3;

    double wx, wy, ww, wh;
    double cx_r, cy_r, cw, ch;
    map_svg_rect(self, well_el, &wx, &wy, &ww, &wh);
    map_svg_rect(self, cap_el, &cx_r, &cy_r, &cw, &ch);
    if (ww <= 0.0 || cw <= 0.0)
      continue;

    double cx = wx + ww * 0.5;
    double cy = wy + wh * 0.5;
    double well_r = fmin(ww, wh) * 0.5;
    double cap_r = fmin(cw, ch) * 0.5;

    bool whole_mode = is_stick_whole_mode(self, stick);
    bool deflected = is_stick_deflected(self, stick);
    bool clicked = self->input_state.active[click_id] || self->latched_state[click_id];
    bool hovered_stick = (self->hover_kind == HOVER_STICK && self->hover_stick == stick);
    bool hovered_click = (self->hover_kind == HOVER_INPUT && self->hover_input == click_id);

    /* Subtle accent ring when in Mouse/Scroll mode, hovered, or deflected */
    if (whole_mode || deflected || hovered_stick) {
      cairo_new_sub_path(cr);
      cairo_arc(cr, cx, cy, well_r + 1.5, 0.0, 2.0 * G_PI);
      if (deflected) {
        cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, 0.14);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.85);
        cairo_set_line_width(cr, 2.0);
      } else if (hovered_stick) {
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.10);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.55);
        cairo_set_line_width(cr, 1.6);
      } else {
        /* Idle mouse mode ring */
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.42);
        cairo_set_line_width(cr, 1.6);
      }
      cairo_stroke(cr);
    }

    /* Live deflected cap + L3/R3 click highlight */
    double travel = fmax(2.0, (well_r - cap_r) * 0.92);
    double dx = self->input_state.stick_x[stick] * travel;
    double dy = self->input_state.stick_y[stick] * travel;

    if (deflected || clicked || hovered_click) {
      cairo_new_sub_path(cr);
      cairo_arc(cr, cx + dx, cy + dy, cap_r, 0.0, 2.0 * G_PI);
      if (clicked) {
        cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, 0.42);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.95);
        cairo_set_line_width(cr, 2.2);
      } else if (deflected) {
        cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, 0.22);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.80);
        cairo_set_line_width(cr, 1.8);
      } else {
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.14);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.55);
        cairo_set_line_width(cr, 1.4);
      }
      cairo_stroke(cr);
    }
  }
}

static void
draw_callouts(CbControllerView *self, cairo_t *cr)
{
  const GdkRGBA *acc = &self->accent_standalone;
  const GdkRGBA *bg = &self->accent_bg;
  double fg = self->dark ? 1.0 : 0.14;

  PangoContext *pango_ctx = gtk_widget_get_pango_context(GTK_WIDGET(self));
  guint serial = pango_context_get_serial(pango_ctx);
  if (self->callout_layout == NULL) {
    self->callout_layout = pango_layout_new(pango_ctx);
    pango_layout_set_ellipsize(self->callout_layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_alignment(self->callout_layout, PANGO_ALIGN_CENTER);
    if (self->callout_font != NULL)
      pango_layout_set_font_description(self->callout_layout, self->callout_font);
    self->callout_pango_serial = serial;
  } else if (self->callout_pango_serial != serial) {
    pango_layout_context_changed(self->callout_layout);
    self->callout_pango_serial = serial;
  }
  PangoLayout *layout = self->callout_layout;

  for (size_t i = 0; i < self->callout_count; i++) {
    const CalloutItem *item = &self->callouts[i];

    bool active = false;
    bool hovered = false;
    bool mapped = item->mapped;

    if (item->is_stick_mouse) {
      active = is_stick_deflected(self, item->stick_id);
      hovered = (self->hover_kind == HOVER_STICK && self->hover_stick == item->stick_id);
    } else {
      active = self->input_state.active[item->input_id] || self->latched_state[item->input_id];
      hovered = (self->hover_kind == HOVER_INPUT && self->hover_input == item->input_id);
    }

    /* 1. Draw leader line: anchor dot -> elbow -> horizontal tail into pill */
    double conn_x = item->pill_x;
    double conn_y = item->pill_y + item->pill_h * 0.5;
    if (item->side == CALLOUT_SIDE_LEFT)
      conn_x = item->pill_x + item->pill_w;
    else if (item->side == CALLOUT_SIDE_TOP) {
      conn_x = item->pill_x + item->pill_w * 0.5;
      conn_y = item->pill_y + item->pill_h;
    }

    cairo_save(cr);
    if (active) {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.92);
      cairo_set_line_width(cr, 1.9);
    } else if (hovered) {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.72);
      cairo_set_line_width(cr, 1.6);
    } else if (item->is_stick_mouse) {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.45);
      cairo_set_line_width(cr, 1.3);
    } else if (mapped) {
      cairo_set_source_rgba(cr, fg, fg, fg, self->high_contrast ? 0.58 : 0.34);
      cairo_set_line_width(cr, 1.25);
    } else {
      cairo_set_source_rgba(cr, fg, fg, fg, self->high_contrast ? 0.32 : 0.14);
      cairo_set_line_width(cr, 1.0);
    }

    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, item->anchor_x, item->anchor_y);
    cairo_line_to(cr, item->elbow_x, item->elbow_y);
    cairo_line_to(cr, conn_x, conn_y);
    cairo_stroke(cr);

    /* Anchor dot */
    cairo_new_sub_path(cr);
    cairo_arc(cr, item->anchor_x, item->anchor_y, active ? 3.2 : 2.3, 0.0, 2.0 * G_PI);
    cairo_fill(cr);
    cairo_restore(cr);

    /* 2. Draw pill background and border */
    double radius = item->pill_h * 0.5;
    cairo_rounded_rect(cr, item->pill_x, item->pill_y, item->pill_w, item->pill_h, radius);

    if (active) {
      cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, 0.95);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 1.0);
      cairo_set_line_width(cr, 1.5);
      cairo_stroke(cr);
    } else if (item->is_stick_mouse) {
      cairo_set_source_rgba(cr, bg->red, bg->green, bg->blue, hovered ? 0.26 : 0.16);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, hovered ? 0.85 : 0.55);
      cairo_set_line_width(cr, hovered ? 1.5 : 1.2);
      cairo_stroke(cr);
    } else if (hovered) {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.14);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.72);
      cairo_set_line_width(cr, 1.4);
      cairo_stroke(cr);
    } else if (mapped) {
      cairo_set_source_rgba(cr, fg, fg, fg, self->dark ? 0.11 : 0.075);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, fg, fg, fg, self->high_contrast ? 0.58 : 0.28);
      cairo_set_line_width(cr, 1.15);
      cairo_stroke(cr);
    } else {
      cairo_set_source_rgba(cr, fg, fg, fg, self->dark ? 0.04 : 0.03);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, fg, fg, fg, self->high_contrast ? 0.34 : 0.14);
      cairo_set_line_width(cr, 1.0);
      cairo_stroke(cr);
    }

    /* 3. Draw pill text (cached per mapping/layout rebuild) */
    const char *display = (item->display_label != NULL) ? item->display_label : "—";

    double inner_w = fmax(12.0, item->pill_w - 14.0);
    pango_layout_set_width(layout, (int)(inner_w * PANGO_SCALE));
    pango_layout_set_text(layout, display, -1);

    int text_w = 0, text_h = 0;
    pango_layout_get_pixel_size(layout, &text_w, &text_h);
    double tx = item->pill_x + 7.0;
    double ty = item->pill_y + (item->pill_h - text_h) * 0.5;

    if (active) {
      cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.98);
    } else if (item->is_stick_mouse) {
      cairo_set_source_rgba(cr, acc->red, acc->green, acc->blue, 0.95);
    } else if (mapped) {
      cairo_set_source_rgba(cr, fg, fg, fg, 0.90);
    } else {
      cairo_set_source_rgba(cr, fg, fg, fg, hovered ? 0.70 : 0.36);
    }

    cairo_move_to(cr, tx, ty);
    pango_cairo_show_layout(cr, layout);
  }
}

static bool
hit_test(const CbControllerView *self,
         double x,
         double y,
         HoverKind *out_kind,
         CbInputId *out_input,
         CbStickId *out_stick)
{
  /* 1. Check callout pills first */
  for (size_t i = 0; i < self->callout_count; i++) {
    const CalloutItem *item = &self->callouts[i];
    if (point_in_rect(x, y, item->pill_x, item->pill_y, item->pill_w, item->pill_h)) {
      if (item->is_stick_mouse) {
        *out_kind = HOVER_STICK;
        *out_stick = item->stick_id;
      } else {
        *out_kind = HOVER_INPUT;
        *out_input = item->input_id;
      }
      return true;
    }
  }

  /* 2. Check stick wells on the controller SVG (emits stick-clicked in both modes) */
  for (int s = 0; s < CB_STICK_COUNT; s++) {
    CbSvgElementId well_el = (s == CB_STICK_LEFT) ? CB_SVG_EL_STICK_LEFT : CB_SVG_EL_STICK_RIGHT;
    double wx, wy, ww, wh;
    map_svg_rect(self, well_el, &wx, &wy, &ww, &wh);
    if (ww > 0.0 && wh > 0.0) {
      double cx = wx + ww * 0.5;
      double cy = wy + wh * 0.5;
      double r = fmin(ww, wh) * 0.5;
      if (hypot(x - cx, y - cy) <= r) {
        *out_kind = HOVER_STICK;
        *out_stick = (CbStickId)s;
        return true;
      }
    }
  }

  /* 3. Check physical buttons directly on the controller SVG */
  static const CbInputId DIRECT_SVG_INPUTS[] = {
    CB_INPUT_SOUTH, CB_INPUT_EAST, CB_INPUT_WEST, CB_INPUT_NORTH,
    CB_INPUT_BACK, CB_INPUT_GUIDE, CB_INPUT_START,
    CB_INPUT_L1, CB_INPUT_R1, CB_INPUT_L2, CB_INPUT_R2,
    CB_INPUT_DPAD_UP, CB_INPUT_DPAD_DOWN, CB_INPUT_DPAD_LEFT, CB_INPUT_DPAD_RIGHT,
  };

  for (size_t i = 0; i < G_N_ELEMENTS(DIRECT_SVG_INPUTS); i++) {
    CbInputId id = DIRECT_SVG_INPUTS[i];
    double bx, by, bw, bh;
    map_svg_rect(self, svg_element_for_input(id), &bx, &by, &bw, &bh);
    if (bw > 0.0 && bh > 0.0 && point_in_rect(x, y, bx - 2.0, by - 2.0, bw + 4.0, bh + 4.0)) {
      *out_kind = HOVER_INPUT;
      *out_input = id;
      return true;
    }
  }

  *out_kind = HOVER_NONE;
  return false;
}

static void
update_hover(CbControllerView *self, HoverKind kind, CbInputId input, CbStickId stick)
{
  bool changed = (self->hover_kind != kind) ||
                 (kind == HOVER_INPUT && self->hover_input != input) ||
                 (kind == HOVER_STICK && self->hover_stick != stick);
  if (!changed)
    return;

  self->hover_kind = kind;
  self->hover_input = input;
  self->hover_stick = stick;

  bool want_pointer = (kind != HOVER_NONE);
  if (want_pointer != self->pointer_cursor_active) {
    self->pointer_cursor_active = want_pointer;
    gtk_widget_set_cursor_from_name(GTK_WIDGET(self),
                                    want_pointer ? "pointer" : NULL);
  }

  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void
on_motion(GtkEventControllerMotion *controller G_GNUC_UNUSED,
          double x,
          double y,
          gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  HoverKind kind = HOVER_NONE;
  CbInputId input = CB_INPUT_SOUTH;
  CbStickId stick = CB_STICK_LEFT;
  hit_test(self, x, y, &kind, &input, &stick);
  update_hover(self, kind, input, stick);
}

static void
on_leave(GtkEventControllerMotion *controller G_GNUC_UNUSED, gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  update_hover(self, HOVER_NONE, CB_INPUT_SOUTH, CB_STICK_LEFT);
}

static void
on_click_released(GtkGestureClick *gesture G_GNUC_UNUSED,
                  int n_press G_GNUC_UNUSED,
                  double x,
                  double y,
                  gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  HoverKind kind = HOVER_NONE;
  CbInputId input = CB_INPUT_SOUTH;
  CbStickId stick = CB_STICK_LEFT;

  if (!hit_test(self, x, y, &kind, &input, &stick))
    return;

  if (kind == HOVER_STICK)
    g_signal_emit(self, signals[SIGNAL_STICK_CLICKED], 0, (int)stick);
  else if (kind == HOVER_INPUT)
    g_signal_emit(self, signals[SIGNAL_INPUT_CLICKED], 0, (int)input);
}

static gboolean
on_query_tooltip(GtkWidget *widget,
                 int x,
                 int y,
                 gboolean keyboard_mode G_GNUC_UNUSED,
                 GtkTooltip *tooltip,
                 gpointer user_data G_GNUC_UNUSED)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(widget);
  HoverKind kind = HOVER_NONE;
  CbInputId input = CB_INPUT_SOUTH;
  CbStickId stick = CB_STICK_LEFT;

  if (!hit_test(self, (double)x, (double)y, &kind, &input, &stick))
    return FALSE;

  if (kind == HOVER_STICK) {
    const char *stick_name = (stick == CB_STICK_LEFT) ? "Left Stick" : "Right Stick";
    const char *mode_name = "Directional Bindings";
    if (self->mapping != NULL) {
      if (self->mapping->sticks[stick].mode == CB_STICK_MODE_MOUSE)
        mode_name = "Mouse Movement";
      else if (self->mapping->sticks[stick].mode == CB_STICK_MODE_SCROLL)
        mode_name = "Precision Scroll";
    }
    g_autofree char *text = g_strdup_printf("%s — %s\nClick to configure stick mode",
                                            stick_name,
                                            mode_name);
    gtk_tooltip_set_text(tooltip, text);
    return TRUE;
  }

  const char *name = cb_input_id_get_display_name(self->layout, input);
  const CbAction *press_act = NULL;
  const CbAction *hold_act = NULL;
  g_autofree char *press_lbl = NULL;
  g_autofree char *hold_lbl = NULL;

  if (self->mapping != NULL) {
    press_act = cb_mapping_config_get_binding(self->mapping, input);
    press_lbl = cb_action_format_label(press_act);
    hold_act = cb_mapping_config_get_hold_binding(self->mapping, input);
    hold_lbl = cb_action_format_label(hold_act);
  }

  const char *press_mode_lbl = NULL;
  if (press_act != NULL && press_act->type == CB_ACTION_MACRO) {
    if (press_act->mode == CB_ACTION_MODE_DEFAULT) press_mode_lbl = "Hold Loop";
    else if (press_act->mode == CB_ACTION_MODE_TOGGLE) press_mode_lbl = "Toggle Loop";
  } else if (press_act != NULL && press_act->type != CB_ACTION_NONE &&
             press_act->mode != CB_ACTION_MODE_DEFAULT) {
    press_mode_lbl = cb_action_mode_to_display_name(press_act->mode);
  }

  const char *hold_mode_lbl = NULL;
  if (hold_act != NULL && hold_act->type == CB_ACTION_MACRO) {
    if (hold_act->mode == CB_ACTION_MODE_DEFAULT) hold_mode_lbl = "Hold Loop";
    else if (hold_act->mode == CB_ACTION_MODE_TOGGLE) hold_mode_lbl = "Toggle Loop";
  } else if (hold_act != NULL && hold_act->type != CB_ACTION_NONE &&
             hold_act->mode != CB_ACTION_MODE_DEFAULT) {
    hold_mode_lbl = cb_action_mode_to_display_name(hold_act->mode);
  }

  g_autoptr(GString) tip = g_string_new(name);
  if (press_lbl == NULL && hold_lbl == NULL) {
    g_string_append(tip, " — Unmapped");
  } else if (hold_lbl == NULL) {
    g_string_append_printf(tip, " — %s", press_lbl);
    if (press_mode_lbl != NULL)
      g_string_append_printf(tip, " (%s)", press_mode_lbl);
  } else {
    double delay_ms = cb_mapping_config_get_effective_hold_delay_ms(self->mapping, input);
    bool custom_delay = cb_mapping_config_has_hold_delay_override(self->mapping, input);
    if (press_lbl != NULL) {
      g_string_append_printf(tip, "\nPress: %s", press_lbl);
      if (press_mode_lbl != NULL)
        g_string_append_printf(tip, " (%s)", press_mode_lbl);
    }
    g_string_append_printf(tip,
                           "\nHold (%.0f ms%s): %s",
                           round(delay_ms),
                           custom_delay ? " custom" : "",
                           hold_lbl);
    if (hold_mode_lbl != NULL)
      g_string_append_printf(tip, " (%s)", hold_mode_lbl);
  }
  g_string_append(tip, "\nClick to edit binding");

  gtk_tooltip_set_text(tooltip, tip->str);
  return TRUE;
}

static void
on_style_changed(GObject *object G_GNUC_UNUSED,
                 GParamSpec *pspec G_GNUC_UNUSED,
                 gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  bool old_dark = self->dark;
  bool old_hc = self->high_contrast;

  update_theme_colors(self);
  g_clear_object(&self->callout_layout);
  self->callout_pango_serial = 0;

  /* Only dark/high-contrast affect the SVG stylesheet; accent color does not */
  if (self->dark != old_dark || self->high_contrast != old_hc) {
    g_clear_handle_id(&self->svg_release_source_id, g_source_remove);
    g_clear_object(&self->svg_handle);
    g_clear_object(&self->svg_texture);
    self->cached_phys_w = 0;
    self->cached_phys_h = 0;
    self->texture_dirty = true;
  }

  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void
on_scale_factor_changed(GObject *object G_GNUC_UNUSED,
                        GParamSpec *pspec G_GNUC_UNUSED,
                        gpointer user_data)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(user_data);
  g_clear_object(&self->callout_layout);
  self->callout_pango_serial = 0;
  self->texture_dirty = true;
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

static void
cb_controller_view_measure(GtkWidget *widget G_GNUC_UNUSED,
                           GtkOrientation orientation,
                           int for_size G_GNUC_UNUSED,
                           int *minimum,
                           int *natural,
                           int *minimum_baseline,
                           int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL) {
    *minimum = 560;
    *natural = 900;
  } else {
    *minimum = 320;
    *natural = 520;
  }
  *minimum_baseline = -1;
  *natural_baseline = -1;
}

static void
cb_controller_view_size_allocate(GtkWidget *widget,
                                 int width,
                                 int height,
                                 int baseline)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(widget);
  GTK_WIDGET_CLASS(cb_controller_view_parent_class)->size_allocate(widget, width, height, baseline);

  if (!self->layout_loaded && width > 0 && height > 0)
    load_layout_bytes(self);

  rebuild_layout(self, width, height);
  self->texture_dirty = true;
}

static void
cb_controller_view_unrealize(GtkWidget *widget)
{
  cb_controller_view_release_caches(CB_CONTROLLER_VIEW(widget));
  GTK_WIDGET_CLASS(cb_controller_view_parent_class)->unrealize(widget);
}

static void
cb_controller_view_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(widget);
  int width = gtk_widget_get_width(widget);
  int height = gtk_widget_get_height(widget);

  if (width <= 0 || height <= 0)
    return;

  ensure_svg_texture(self);

  if (self->svg_texture != NULL) {
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(
      (float)self->svg_x,
      (float)self->svg_y,
      (float)self->svg_w,
      (float)self->svg_h);
    gtk_snapshot_append_scaled_texture(snapshot,
                                       self->svg_texture,
                                       GSK_SCALING_FILTER_TRILINEAR,
                                       &bounds);
  }

  graphene_rect_t full = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)width, (float)height);
  cairo_t *cr = gtk_snapshot_append_cairo(snapshot, &full);
  draw_active_button_highlights(self, cr);
  draw_stick_overlays(self, cr);
  draw_callouts(self, cr);
  cairo_destroy(cr);
}

static void
cb_controller_view_dispose(GObject *object)
{
  CbControllerView *self = CB_CONTROLLER_VIEW(object);

  if (self->style_manager != NULL) {
    g_clear_signal_handler(&self->dark_handler_id, self->style_manager);
    g_clear_signal_handler(&self->accent_handler_id, self->style_manager);
    g_clear_signal_handler(&self->hc_handler_id, self->style_manager);
    self->style_manager = NULL;
  }

  g_clear_signal_handler(&self->scale_handler_id, self);
  g_clear_handle_id(&self->svg_release_source_id, g_source_remove);
  clear_callouts(self);
  g_clear_object(&self->callout_layout);
  g_clear_pointer(&self->callout_font, pango_font_description_free);
  g_clear_object(&self->svg_texture);
  g_clear_object(&self->svg_handle);
  g_clear_pointer(&self->svg_bytes, g_bytes_unref);

  G_OBJECT_CLASS(cb_controller_view_parent_class)->dispose(object);
}

static void
cb_controller_view_class_init(CbControllerViewClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS(klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);

  object_class->dispose = cb_controller_view_dispose;
  widget_class->measure = cb_controller_view_measure;
  widget_class->size_allocate = cb_controller_view_size_allocate;
  widget_class->snapshot = cb_controller_view_snapshot;
  widget_class->unrealize = cb_controller_view_unrealize;

  signals[SIGNAL_INPUT_CLICKED] = g_signal_new(
    "input-clicked",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_INT);

  signals[SIGNAL_STICK_CLICKED] = g_signal_new(
    "stick-clicked",
    G_TYPE_FROM_CLASS(klass),
    G_SIGNAL_RUN_LAST,
    0,
    NULL, NULL, NULL,
    G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
cb_controller_view_init(CbControllerView *self)
{
  gtk_widget_set_hexpand(GTK_WIDGET(self), TRUE);
  gtk_widget_set_vexpand(GTK_WIDGET(self), TRUE);
  gtk_widget_set_has_tooltip(GTK_WIDGET(self), TRUE);

  g_signal_connect(self, "query-tooltip", G_CALLBACK(on_query_tooltip), NULL);

  GtkEventController *motion = gtk_event_controller_motion_new();
  g_signal_connect(motion, "motion", G_CALLBACK(on_motion), self);
  g_signal_connect(motion, "leave", G_CALLBACK(on_leave), self);
  gtk_widget_add_controller(GTK_WIDGET(self), motion);

  GtkGesture *click = gtk_gesture_click_new();
  g_signal_connect(click, "released", G_CALLBACK(on_click_released), self);
  gtk_widget_add_controller(GTK_WIDGET(self), GTK_EVENT_CONTROLLER(click));

  self->scale_handler_id = g_signal_connect(self,
                                            "notify::scale-factor",
                                            G_CALLBACK(on_scale_factor_changed),
                                            self);

  self->style_manager = adw_style_manager_get_default();
  self->dark_handler_id = g_signal_connect(self->style_manager,
                                           "notify::dark",
                                           G_CALLBACK(on_style_changed),
                                           self);
  self->accent_handler_id = g_signal_connect(self->style_manager,
                                             "notify::accent-color-rgba",
                                             G_CALLBACK(on_style_changed),
                                             self);
  self->hc_handler_id = g_signal_connect(self->style_manager,
                                         "notify::high-contrast",
                                         G_CALLBACK(on_style_changed),
                                         self);

  self->callout_font = pango_font_description_from_string("Sans SemiBold 9");
  update_theme_colors(self);
  self->layout = CB_LAYOUT_UNKNOWN;
  self->layout_loaded = false;
}

GtkWidget *
cb_controller_view_new(void)
{
  return g_object_new(CB_TYPE_CONTROLLER_VIEW, NULL);
}

void
cb_controller_view_set_layout(CbControllerView *self, CbControllerLayout layout)
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));

  if (self->layout_loaded && self->layout == layout)
    return;

  self->layout = layout;
  load_layout_bytes(self);
  rebuild_layout(self,
                 gtk_widget_get_width(GTK_WIDGET(self)),
                 gtk_widget_get_height(GTK_WIDGET(self)));
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

void
cb_controller_view_set_mapping(CbControllerView *self,
                               const CbMappingConfig *mapping)
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));
  self->mapping = mapping;
  rebuild_layout(self,
                 gtk_widget_get_width(GTK_WIDGET(self)),
                 gtk_widget_get_height(GTK_WIDGET(self)));
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

void
cb_controller_view_refresh_mapping(CbControllerView *self)
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));
  rebuild_layout(self,
                 gtk_widget_get_width(GTK_WIDGET(self)),
                 gtk_widget_get_height(GTK_WIDGET(self)));
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

void
cb_controller_view_release_caches(CbControllerView *self)
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));

  g_clear_handle_id(&self->svg_release_source_id, g_source_remove);
  g_clear_object(&self->svg_texture);
  g_clear_object(&self->svg_handle);
  g_clear_object(&self->callout_layout);
  self->cached_phys_w = 0;
  self->cached_phys_h = 0;
  self->callout_pango_serial = 0;
  self->texture_dirty = true;
}

void
cb_controller_view_set_input_state(CbControllerView *self,
                                   const CbProcessedInputState *state)
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));

  CbProcessedInputState zero = {0};
  const CbProcessedInputState *next = (state != NULL) ? state : &zero;

  /* Guard against idle 125 Hz redraw churn when visible SVG state is unchanged */
  bool changed = false;
  for (int i = 0; i < CB_INPUT_STANDARD_COUNT; i++) {
    if (self->input_state.active[i] != next->active[i]) {
      changed = true;
      break;
    }
  }
  if (!changed) {
    for (int s = 0; s < CB_STICK_COUNT; s++) {
      if (fabs(self->input_state.stick_x[s] - next->stick_x[s]) > 1e-3 ||
          fabs(self->input_state.stick_y[s] - next->stick_y[s]) > 1e-3) {
        changed = true;
        break;
      }
    }
  }
  if (!changed) {
    for (int t = 0; t < 2; t++) {
      if (fabs(self->input_state.triggers[t] - next->triggers[t]) > 1e-2) {
        changed = true;
        break;
      }
    }
  }

  if (!changed)
    return;

  self->input_state = *next;
  gtk_widget_queue_draw(GTK_WIDGET(self));
}

void
cb_controller_view_set_latched_state(CbControllerView *self,
                                     const bool latched[CB_INPUT_COUNT])
{
  g_return_if_fail(CB_IS_CONTROLLER_VIEW(self));

  bool changed = false;
  for (int i = 0; i < CB_INPUT_STANDARD_COUNT; i++) {
    bool v = (latched != NULL) ? latched[i] : false;
    if (self->latched_state[i] != v) {
      self->latched_state[i] = v;
      changed = true;
    }
  }

  if (changed)
    gtk_widget_queue_draw(GTK_WIDGET(self));
}

bool
cb_controller_view_get_grip_slot_rect(CbControllerView *self,
                                      graphene_rect_t *out_rect)
{
  g_return_val_if_fail(CB_IS_CONTROLLER_VIEW(self), false);
  g_return_val_if_fail(out_rect != NULL, false);

  if (self->svg_scale <= 0.0)
    return false;

  /* Natural open cavity between left/right grips across all 4 controller SVGs:
   * x in [192, 408] (216 SVG units), y in [308, 366] (58 SVG units). */
  float x = (float)(self->svg_x + 192.0 * self->svg_scale);
  float y = (float)(self->svg_y + 308.0 * self->svg_scale);
  float w = (float)(216.0 * self->svg_scale);
  float h = (float)(58.0 * self->svg_scale);

  graphene_rect_init(out_rect, x, y, w, h);
  return true;
}
