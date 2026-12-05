#pragma once

#include "cb-mapping.h"

#include <cairo.h>
#include <glib.h>
#include <librsvg/rsvg.h>
#include <stdbool.h>

#define CB_SVG_VIEWBOX_W 600.0
#define CB_SVG_VIEWBOX_H 400.0

/* Nominal silhouette content box inside the 600x400 viewBox */
#define CB_SVG_CONTENT_X 70.0
#define CB_SVG_CONTENT_Y 48.0
#define CB_SVG_CONTENT_W 460.0
#define CB_SVG_CONTENT_H 320.0

typedef enum {
  CB_SVG_EL_SOUTH = 0,
  CB_SVG_EL_EAST,
  CB_SVG_EL_WEST,
  CB_SVG_EL_NORTH,
  CB_SVG_EL_BACK,
  CB_SVG_EL_GUIDE,
  CB_SVG_EL_START,
  CB_SVG_EL_L1,
  CB_SVG_EL_R1,
  CB_SVG_EL_L2,
  CB_SVG_EL_R2,
  CB_SVG_EL_L3,
  CB_SVG_EL_R3,
  CB_SVG_EL_DPAD_UP,
  CB_SVG_EL_DPAD_DOWN,
  CB_SVG_EL_DPAD_LEFT,
  CB_SVG_EL_DPAD_RIGHT,
  CB_SVG_EL_STICK_LEFT,
  CB_SVG_EL_STICK_RIGHT,
  CB_SVG_EL_COUNT,
} CbSvgElementId;

typedef struct {
  double x;
  double y;
  double width;
  double height;
  bool valid;
} CbSvgRect;

typedef struct {
  CbSvgRect rects[CB_SVG_EL_COUNT];
} CbSvgGeometry;

const char *cb_svg_element_id_to_layer(CbSvgElementId el);
const char *cb_svg_resource_path_for_layout(CbControllerLayout layout);

/**
 * Build an Adwaita-inspired soft monochromatic stylesheet for librsvg.
 * Caller owns the returned string (g_free).
 */
char *cb_svg_build_stylesheet(bool dark, bool high_contrast);

/**
 * Create a fresh RsvgHandle from raw SVG bytes and apply the theme stylesheet.
 * Recreating the handle per theme change avoids stylesheet accumulation in librsvg.
 */
RsvgHandle *cb_svg_load_from_bytes(GBytes *bytes,
                                   bool dark,
                                   bool high_contrast,
                                   GError **error);

/**
 * Extract canonical 600x400 logical bounding boxes for all 19 mandatory elements
 * via rsvg_handle_get_geometry_for_layer().
 */
bool cb_svg_extract_geometry(RsvgHandle *handle,
                             CbSvgGeometry *out_geom,
                             GError **error);

/**
 * Render an RsvgHandle into an existing ARGB32 Cairo image surface and flush it.
 */
bool cb_svg_render_to_surface(RsvgHandle *handle,
                              cairo_surface_t *surface,
                              int phys_w,
                              int phys_h,
                              GError **error);
