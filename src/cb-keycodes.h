#pragma once

#include <stdbool.h>
#include <stdint.h>

/**
 * Check whether an evdev code is a valid keyboard key (KEY_* and not KEY_RESERVED).
 */
bool cb_keycode_is_valid_key(uint32_t evdev_code);

/**
 * Check whether an evdev code is one of the supported mouse buttons
 * (BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA).
 */
bool cb_keycode_is_valid_mouse_button(uint32_t evdev_code);

/**
 * Convert an XKB hardware keycode (as reported by GTK4) to an evdev keycode (xkb - 8).
 * Returns false if xkb_keycode < 8 or the resulting code is not a valid keyboard key.
 */
bool cb_keycode_from_xkb(uint32_t xkb_keycode, uint32_t *out_evdev_code);

/**
 * Convert an evdev keyboard keycode to an XKB hardware keycode (evdev + 8).
 * Returns 0 if evdev_code is not a valid keyboard key.
 */
uint32_t cb_keycode_to_xkb(uint32_t evdev_code);

/**
 * Return the canonical Linux input event name (e.g. "KEY_W", "BTN_LEFT") for
 * a valid keyboard key or mouse button, or NULL if invalid.
 */
const char *cb_keycode_to_name(uint32_t evdev_code);

/**
 * Parse a canonical Linux input event name (e.g. "KEY_W", "BTN_LEFT") into an
 * evdev code. Returns true only for valid keyboard keys or supported mouse buttons.
 */
bool cb_keycode_from_name(const char *name, uint32_t *out_evdev_code);

/**
 * Format a compact human-readable label suitable for controller callout badges
 * (e.g. "W", "Space", "LMB"). Caller owns the returned string (g_free).
 * Returns NULL if evdev_code is invalid.
 */
char *cb_keycode_format_short(uint32_t evdev_code);
