#include "cb-keycodes.h"

#include <glib.h>
#include <libevdev/libevdev.h>
#include <linux/input-event-codes.h>

bool
cb_keycode_is_valid_key(uint32_t evdev_code)
{
  const char *name;

  if (evdev_code == KEY_RESERVED || evdev_code > KEY_MAX)
    return false;

  name = libevdev_event_code_get_name(EV_KEY, evdev_code);
  return name != NULL && g_str_has_prefix(name, "KEY_");
}

bool
cb_keycode_is_valid_mouse_button(uint32_t evdev_code)
{
  switch (evdev_code) {
    case BTN_LEFT:
    case BTN_RIGHT:
    case BTN_MIDDLE:
    case BTN_SIDE:
    case BTN_EXTRA:
      return true;
    default:
      return false;
  }
}

bool
cb_keycode_from_xkb(uint32_t xkb_keycode, uint32_t *out_evdev_code)
{
  uint32_t evdev_code;

  if (xkb_keycode < 8)
    return false;

  evdev_code = xkb_keycode - 8;
  if (!cb_keycode_is_valid_key(evdev_code))
    return false;

  if (out_evdev_code != NULL)
    *out_evdev_code = evdev_code;

  return true;
}

uint32_t
cb_keycode_to_xkb(uint32_t evdev_code)
{
  if (!cb_keycode_is_valid_key(evdev_code))
    return 0;

  return evdev_code + 8;
}

const char *
cb_keycode_to_name(uint32_t evdev_code)
{
  if (!cb_keycode_is_valid_key(evdev_code) &&
      !cb_keycode_is_valid_mouse_button(evdev_code))
    return NULL;

  return libevdev_event_code_get_name(EV_KEY, evdev_code);
}

bool
cb_keycode_from_name(const char *name, uint32_t *out_evdev_code)
{
  int code;

  if (name == NULL || *name == '\0')
    return false;

  code = libevdev_event_code_from_name(EV_KEY, name);
  if (code < 0)
    return false;

  if (!cb_keycode_is_valid_key((uint32_t)code) &&
      !cb_keycode_is_valid_mouse_button((uint32_t)code))
    return false;

  if (out_evdev_code != NULL)
    *out_evdev_code = (uint32_t)code;

  return true;
}

char *
cb_keycode_format_short(uint32_t evdev_code)
{
  const char *name;

  switch (evdev_code) {
    /* Mouse buttons */
    case BTN_LEFT:       return g_strdup("LMB");
    case BTN_RIGHT:      return g_strdup("RMB");
    case BTN_MIDDLE:     return g_strdup("MMB");
    case BTN_SIDE:       return g_strdup("MB4");
    case BTN_EXTRA:      return g_strdup("MB5");

    /* Common keyboard keys */
    case KEY_SPACE:      return g_strdup("Space");
    case KEY_ENTER:      return g_strdup("Enter");
    case KEY_KPENTER:    return g_strdup("NmpEnter");
    case KEY_ESC:        return g_strdup("Esc");
    case KEY_TAB:        return g_strdup("Tab");
    case KEY_BACKSPACE:  return g_strdup("Bksp");
    case KEY_CAPSLOCK:   return g_strdup("Caps");
    case KEY_LEFTSHIFT:  return g_strdup("LShift");
    case KEY_RIGHTSHIFT: return g_strdup("RShift");
    case KEY_LEFTCTRL:   return g_strdup("LCtrl");
    case KEY_RIGHTCTRL:  return g_strdup("RCtrl");
    case KEY_LEFTALT:    return g_strdup("LAlt");
    case KEY_RIGHTALT:   return g_strdup("RAlt");
    case KEY_LEFTMETA:   return g_strdup("Super");
    case KEY_RIGHTMETA:  return g_strdup("RSuper");
    case KEY_UP:         return g_strdup("↑");
    case KEY_DOWN:       return g_strdup("↓");
    case KEY_LEFT:       return g_strdup("←");
    case KEY_RIGHT:      return g_strdup("→");
    case KEY_DELETE:     return g_strdup("Del");
    case KEY_INSERT:     return g_strdup("Ins");
    case KEY_HOME:       return g_strdup("Home");
    case KEY_END:        return g_strdup("End");
    case KEY_PAGEUP:     return g_strdup("PgUp");
    case KEY_PAGEDOWN:   return g_strdup("PgDn");
    case KEY_MINUS:      return g_strdup("-");
    case KEY_EQUAL:      return g_strdup("=");
    case KEY_LEFTBRACE:  return g_strdup("[");
    case KEY_RIGHTBRACE: return g_strdup("]");
    case KEY_SEMICOLON:  return g_strdup(";");
    case KEY_APOSTROPHE: return g_strdup("'");
    case KEY_GRAVE:      return g_strdup("`");
    case KEY_BACKSLASH:  return g_strdup("\\");
    case KEY_COMMA:      return g_strdup(",");
    case KEY_DOT:        return g_strdup(".");
    case KEY_SLASH:      return g_strdup("/");
    default:
      break;
  }

  if (!cb_keycode_is_valid_key(evdev_code))
    return NULL;

  name = libevdev_event_code_get_name(EV_KEY, evdev_code);
  if (name == NULL)
    return NULL;

  if (g_str_has_prefix(name, "KEY_"))
    return g_strdup(name + 4);

  return g_strdup(name);
}
