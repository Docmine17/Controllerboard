#include "cb-svg-theme.h"

#include <cairo.h>
#include <gio/gio.h>
#include <glib.h>
#include <locale.h>
#include <math.h>
#include <string.h>

static double
rect_cx(const CbSvgRect *r)
{
  return r->x + r->width * 0.5;
}

static double
rect_cy(const CbSvgRect *r)
{
  return r->y + r->height * 0.5;
}

static void
verify_controller_svg(CbControllerLayout layout)
{
  const char *res_path = cb_svg_resource_path_for_layout(layout);
  g_autoptr(GError) error = NULL;
  g_autoptr(GBytes) bytes = g_resources_lookup_data(res_path,
                                                    G_RESOURCE_LOOKUP_FLAGS_NONE,
                                                    &error);
  g_assert_no_error(error);
  g_assert_nonnull(bytes);

  /* Verify forbidden tags / inline styling attributes and !important are absent
   * (a default fallback <style> without !important is allowed for standalone preview) */
  gsize len = 0;
  const char *xml = (const char *)g_bytes_get_data(bytes, &len);
  g_autofree char *str = g_strndup(xml, len);
  g_assert_null(strstr(str, "<text"));
  g_assert_null(strstr(str, "!important"));
  g_assert_null(strstr(str, "style=\""));
  g_assert_null(strstr(str, "fill=\""));
  g_assert_null(strstr(str, "stroke=\""));
  g_assert_null(strstr(str, "stroke-width=\""));

  /* Load in both light and dark modes and render offscreen */
  for (int dark = 0; dark <= 1; dark++) {
    RsvgHandle *handle = cb_svg_load_from_bytes(bytes,
                                                dark != 0,
                                                false,
                                                &error);
    g_assert_no_error(error);
    g_assert_nonnull(handle);

    CbSvgGeometry geom;
    g_assert_true(cb_svg_extract_geometry(handle, &geom, &error));
    g_assert_no_error(error);

    /* All present elements must have valid boxes within [0..600, 0..400].
     * Generic layout intentionally omits #btn-guide (hardware Analog switch). */
    bool expect_guide = (layout != CB_LAYOUT_UNKNOWN);
    for (int i = 0; i < CB_SVG_EL_COUNT; i++) {
      const CbSvgRect *r = &geom.rects[i];
      if (i == CB_SVG_EL_GUIDE && !expect_guide) {
        g_assert_false(r->valid);
        continue;
      }
      g_assert_true(r->valid);
      g_assert_cmpfloat(r->x, >=, 0.0);
      g_assert_cmpfloat(r->y, >=, 0.0);
      g_assert_cmpfloat(r->x + r->width, <=, CB_SVG_VIEWBOX_W + 1.0);
      g_assert_cmpfloat(r->y + r->height, <=, CB_SVG_VIEWBOX_H + 1.0);
      g_assert_cmpfloat(r->width, >=, 6.0);
      g_assert_cmpfloat(r->height, >=, 6.0);
    }

    /* Spatial anti-crossing invariants */
    if (expect_guide) {
      g_assert_cmpfloat(rect_cx(&geom.rects[CB_SVG_EL_BACK]),
                        <,
                        rect_cx(&geom.rects[CB_SVG_EL_GUIDE]));
      g_assert_cmpfloat(rect_cx(&geom.rects[CB_SVG_EL_GUIDE]),
                        <,
                        rect_cx(&geom.rects[CB_SVG_EL_START]));
    } else {
      g_assert_cmpfloat(rect_cx(&geom.rects[CB_SVG_EL_BACK]),
                        <,
                        rect_cx(&geom.rects[CB_SVG_EL_START]));
    }

    g_assert_cmpfloat(rect_cy(&geom.rects[CB_SVG_EL_L2]),
                      <,
                      rect_cy(&geom.rects[CB_SVG_EL_L1]));
    g_assert_cmpfloat(rect_cy(&geom.rects[CB_SVG_EL_R2]),
                      <,
                      rect_cy(&geom.rects[CB_SVG_EL_R1]));

    /* Concentric sticks: cap strictly smaller than well and centered within 2px */
    g_assert_cmpfloat(geom.rects[CB_SVG_EL_L3].width,
                      <,
                      geom.rects[CB_SVG_EL_STICK_LEFT].width);
    g_assert_cmpfloat(fabs(rect_cx(&geom.rects[CB_SVG_EL_L3]) -
                           rect_cx(&geom.rects[CB_SVG_EL_STICK_LEFT])),
                      <=,
                      2.0);
    g_assert_cmpfloat(fabs(rect_cy(&geom.rects[CB_SVG_EL_L3]) -
                           rect_cy(&geom.rects[CB_SVG_EL_STICK_LEFT])),
                      <=,
                      2.0);

    g_assert_cmpfloat(geom.rects[CB_SVG_EL_R3].width,
                      <,
                      geom.rects[CB_SVG_EL_STICK_RIGHT].width);
    g_assert_cmpfloat(fabs(rect_cx(&geom.rects[CB_SVG_EL_R3]) -
                           rect_cx(&geom.rects[CB_SVG_EL_STICK_RIGHT])),
                      <=,
                      2.0);
    g_assert_cmpfloat(fabs(rect_cy(&geom.rects[CB_SVG_EL_R3]) -
                           rect_cy(&geom.rects[CB_SVG_EL_STICK_RIGHT])),
                      <=,
                      2.0);

    /* Layout-specific left side ordering (Xbox/Nintendo vs PlayStation/Generic) */
    if (layout == CB_LAYOUT_PLAYSTATION || layout == CB_LAYOUT_UNKNOWN) {
      g_assert_cmpfloat(rect_cy(&geom.rects[CB_SVG_EL_DPAD_DOWN]),
                        <,
                        rect_cy(&geom.rects[CB_SVG_EL_STICK_LEFT]));
    } else {
      g_assert_cmpfloat(rect_cy(&geom.rects[CB_SVG_EL_STICK_LEFT]),
                        <,
                        rect_cy(&geom.rects[CB_SVG_EL_DPAD_UP]));
    }

    /* Render cleanly to an offscreen Cairo ARGB32 surface */
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 600, 400);
    g_assert_cmpint(cairo_surface_status(surface), ==, CAIRO_STATUS_SUCCESS);
    g_assert_true(cb_svg_render_to_surface(handle, surface, 600, 400, &error));
    g_assert_no_error(error);
    cairo_surface_destroy(surface);
    g_object_unref(handle);
  }
}

static void
test_xbox_svg(void)
{
  verify_controller_svg(CB_LAYOUT_XBOX);
}

static void
test_playstation_svg(void)
{
  verify_controller_svg(CB_LAYOUT_PLAYSTATION);
}

static void
test_nintendo_svg(void)
{
  verify_controller_svg(CB_LAYOUT_NINTENDO);
}

static void
test_generic_svg(void)
{
  verify_controller_svg(CB_LAYOUT_UNKNOWN);
}

static void
test_stylesheet_locale_safety(void)
{
  const char *prev_locale = setlocale(LC_NUMERIC, NULL);
  g_autofree char *saved = g_strdup(prev_locale ? prev_locale : "C");

  /* Switch to a comma-decimal locale if available on the host */
  if (setlocale(LC_NUMERIC, "pt_BR.UTF-8") == NULL)
    setlocale(LC_NUMERIC, "de_DE.UTF-8");

  g_autofree char *css_light = cb_svg_build_stylesheet(false, false);
  g_autofree char *css_dark = cb_svg_build_stylesheet(true, false);

  g_assert_nonnull(strstr(css_light, "0.050"));
  g_assert_null(strstr(css_light, "0,050"));
  g_assert_nonnull(strstr(css_dark, "0.065"));
  g_assert_null(strstr(css_dark, "0,065"));

  setlocale(LC_NUMERIC, saved);
}

int
main(int argc, char *argv[])
{
  g_test_init(&argc, &argv, NULL);

  g_test_add_func("/svg/stylesheet_locale_safety", test_stylesheet_locale_safety);
  g_test_add_func("/svg/xbox", test_xbox_svg);
  g_test_add_func("/svg/playstation", test_playstation_svg);
  g_test_add_func("/svg/nintendo", test_nintendo_svg);
  g_test_add_func("/svg/generic", test_generic_svg);

  return g_test_run();
}
