#include "cb-svg-theme.h"
#include "cb-config.h"

#include <string.h>

static const char *const SVG_LAYER_IDS[CB_SVG_EL_COUNT] = {
  [CB_SVG_EL_SOUTH]       = "#btn-south",
  [CB_SVG_EL_EAST]        = "#btn-east",
  [CB_SVG_EL_WEST]        = "#btn-west",
  [CB_SVG_EL_NORTH]       = "#btn-north",
  [CB_SVG_EL_BACK]        = "#btn-back",
  [CB_SVG_EL_GUIDE]       = "#btn-guide",
  [CB_SVG_EL_START]       = "#btn-start",
  [CB_SVG_EL_L1]          = "#btn-l1",
  [CB_SVG_EL_R1]          = "#btn-r1",
  [CB_SVG_EL_L2]          = "#btn-l2",
  [CB_SVG_EL_R2]          = "#btn-r2",
  [CB_SVG_EL_L3]          = "#btn-l3",
  [CB_SVG_EL_R3]          = "#btn-r3",
  [CB_SVG_EL_DPAD_UP]     = "#btn-dpad-up",
  [CB_SVG_EL_DPAD_DOWN]   = "#btn-dpad-down",
  [CB_SVG_EL_DPAD_LEFT]   = "#btn-dpad-left",
  [CB_SVG_EL_DPAD_RIGHT]  = "#btn-dpad-right",
  [CB_SVG_EL_STICK_LEFT]  = "#stick-left",
  [CB_SVG_EL_STICK_RIGHT] = "#stick-right",
};

const char *
cb_svg_element_id_to_layer(CbSvgElementId el)
{
  if (el < 0 || el >= CB_SVG_EL_COUNT)
    return NULL;
  return SVG_LAYER_IDS[el];
}

const char *
cb_svg_resource_path_for_layout(CbControllerLayout layout)
{
  switch (layout) {
    case CB_LAYOUT_PLAYSTATION:
      return CB_RESOURCE_PATH "/icons/controllers/playstation.svg";
    case CB_LAYOUT_NINTENDO:
      return CB_RESOURCE_PATH "/icons/controllers/nintendo.svg";
    case CB_LAYOUT_XBOX:
      return CB_RESOURCE_PATH "/icons/controllers/xbox.svg";
    case CB_LAYOUT_UNKNOWN:
    default:
      return CB_RESOURCE_PATH "/icons/controllers/generic.svg";
  }
}

static const char *
fmt_alpha(char buf[G_ASCII_DTOSTR_BUF_SIZE], double value)
{
  return g_ascii_formatd(buf, G_ASCII_DTOSTR_BUF_SIZE, "%.3f", value);
}

char *
cb_svg_build_stylesheet(bool dark, bool high_contrast)
{
  const char *rgb = dark ? "255, 255, 255" : "36, 36, 44";

  char b_fill[G_ASCII_DTOSTR_BUF_SIZE], b_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char d_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char bmp_fill[G_ASCII_DTOSTR_BUF_SIZE], bmp_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char btn_fill[G_ASCII_DTOSTR_BUF_SIZE], btn_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char w_fill[G_ASCII_DTOSTR_BUF_SIZE], w_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char c_fill[G_ASCII_DTOSTR_BUF_SIZE], c_stroke[G_ASCII_DTOSTR_BUF_SIZE];
  char g_stroke[G_ASCII_DTOSTR_BUF_SIZE], g_fill[G_ASCII_DTOSTR_BUF_SIZE];

  fmt_alpha(b_fill,    dark ? 0.065 : 0.050);
  fmt_alpha(b_stroke,  high_contrast ? 0.72 : (dark ? 0.30 : 0.32));
  fmt_alpha(d_stroke,  high_contrast ? 0.48 : (dark ? 0.20 : 0.22));
  fmt_alpha(bmp_fill,  dark ? 0.100 : 0.085);
  fmt_alpha(bmp_stroke, high_contrast ? 0.68 : (dark ? 0.28 : 0.30));
  fmt_alpha(btn_fill,  dark ? 0.120 : 0.105);
  fmt_alpha(btn_stroke, high_contrast ? 0.74 : (dark ? 0.34 : 0.34));
  fmt_alpha(w_fill,    0.085);
  fmt_alpha(w_stroke,  high_contrast ? 0.62 : (dark ? 0.26 : 0.27));
  fmt_alpha(c_fill,    dark ? 0.155 : 0.140);
  fmt_alpha(c_stroke,  high_contrast ? 0.78 : (dark ? 0.38 : 0.38));
  fmt_alpha(g_stroke,  high_contrast ? 0.88 : (dark ? 0.66 : 0.58));
  fmt_alpha(g_fill,    high_contrast ? 0.82 : (dark ? 0.56 : 0.48));

  return g_strdup_printf(
    ".cb-body {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 2.4px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-body-detail {\n"
    "  fill: none !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 1.4px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-bumper {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 2.0px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-button {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 1.8px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-stick-well {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 1.8px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-stick-cap {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 1.9px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-glyph {\n"
    "  fill: none !important;\n"
    "  stroke: rgba(%s, %s) !important;\n"
    "  stroke-width: 1.7px !important;\n"
    "  stroke-linecap: round !important;\n"
    "  stroke-linejoin: round !important;\n"
    "}\n"
    ".cb-glyph-fill {\n"
    "  fill: rgba(%s, %s) !important;\n"
    "  stroke: none !important;\n"
    "}\n",
    rgb, b_fill, rgb, b_stroke,
    rgb, d_stroke,
    rgb, bmp_fill, rgb, bmp_stroke,
    rgb, btn_fill, rgb, btn_stroke,
    rgb, w_fill, rgb, w_stroke,
    rgb, c_fill, rgb, c_stroke,
    rgb, g_stroke,
    rgb, g_fill);
}

RsvgHandle *
cb_svg_load_from_bytes(GBytes *bytes,
                       bool dark,
                       bool high_contrast,
                       GError **error)
{
  g_return_val_if_fail(bytes != NULL, NULL);

  gsize len = 0;
  const guint8 *data = g_bytes_get_data(bytes, &len);
  RsvgHandle *handle = rsvg_handle_new_from_data(data, len, error);
  if (handle == NULL)
    return NULL;

  rsvg_handle_set_dpi(handle, 96.0);

  g_autofree char *css = cb_svg_build_stylesheet(dark, high_contrast);
  if (!rsvg_handle_set_stylesheet(handle,
                                  (const guint8 *)css,
                                  strlen(css),
                                  error)) {
    g_object_unref(handle);
    return NULL;
  }

  return handle;
}

bool
cb_svg_extract_geometry(RsvgHandle *handle,
                        CbSvgGeometry *out_geom,
                        GError **error)
{
  g_return_val_if_fail(handle != NULL, false);
  g_return_val_if_fail(out_geom != NULL, false);

  memset(out_geom, 0, sizeof(*out_geom));

  const RsvgRectangle canonical_vp = {
    .x = 0.0,
    .y = 0.0,
    .width = CB_SVG_VIEWBOX_W,
    .height = CB_SVG_VIEWBOX_H,
  };

  for (int i = 0; i < CB_SVG_EL_COUNT; i++) {
    /* Guide button is optional (generic/D-Input controllers often lack it) */
    if (i == CB_SVG_EL_GUIDE && !rsvg_handle_has_sub(handle, SVG_LAYER_IDS[i]))
      continue;

    RsvgRectangle logical = {0};
    if (!rsvg_handle_get_geometry_for_layer(handle,
                                            SVG_LAYER_IDS[i],
                                            &canonical_vp,
                                            NULL,
                                            &logical,
                                            error)) {
      return false;
    }

    out_geom->rects[i].x = logical.x;
    out_geom->rects[i].y = logical.y;
    out_geom->rects[i].width = logical.width;
    out_geom->rects[i].height = logical.height;
    out_geom->rects[i].valid = (logical.width > 0.0 && logical.height > 0.0);
  }

  return true;
}

bool
cb_svg_render_to_surface(RsvgHandle *handle,
                         cairo_surface_t *surface,
                         int phys_w,
                         int phys_h,
                         GError **error)
{
  g_return_val_if_fail(handle != NULL, false);
  g_return_val_if_fail(surface != NULL, false);
  g_return_val_if_fail(phys_w > 0 && phys_h > 0, false);

  cairo_t *cr = cairo_create(surface);
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

  const RsvgRectangle vp = {
    .x = 0.0,
    .y = 0.0,
    .width = (double)phys_w,
    .height = (double)phys_h,
  };

  bool ok = rsvg_handle_render_document(handle, cr, &vp, error);
  cairo_destroy(cr);

  if (ok)
    cairo_surface_flush(surface);

  return ok;
}
