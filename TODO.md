# Controllerboard — TODO

A libadwaita (GTK4 + C) desktop application that translates gamepad inputs (via SDL3) into keyboard presses, mouse movement, mouse buttons, and scroll events using Linux desktop portals (`org.freedesktop.portal.RemoteDesktop` + `libei`).

## Phase 1 — Project Scaffold, Data Model & Main Window Shell
- [x] Initialize Meson build system (`gtk4`, `libadwaita-1`, `gio-unix-2.0`, `sdl3`, `libei-1.0`, `librsvg-2.0`, `json-glib-1.0`, `libevdev`, `xkbcommon`) and GResource bundle
- [x] Implement core mapping data model (`CbMappingConfig` & `CbAppConfig`): keyboard keys, mouse buttons, scroll buttons, whole-stick Mouse Movement vs Directional modes, and separated portal settings
- [x] Implement evdev keycode validation/serialization (`libevdev`, XKB +8 conversion helpers) and atomic `0600` JSON config persistence
- [x] Build libadwaita application shell (`AdwApplication`, `AdwApplicationWindow`, header bar with menu, empty state, canvas placeholder)
- [x] Add `meson test` unit tests for mapping invariants, label formatting, and JSON round-trip

## Phase 2 — SDL3 Gamepad Engine & Live Input State
- [x] Implement headless SDL3 gamepad manager (`SDL_INIT_GAMEPAD`) with hotplug detection and multi-controller tracking
- [x] Detect connected controller layout type (Xbox, PlayStation, Nintendo) automatically via SDL3
- [x] Implement input normalization: buttons, analog triggers (threshold), D-pad, and analog sticks (deadzone, directional conversion vs continuous X/Y vector)
- [x] Bridge gamepad state updates safely into the GTK main loop and wire controller dropdown / empty-state switching in the UI

## Phase 3 — Controller SVGs & Interactive Diagram Canvas
- [x] Define standardized SVG specification (shared `viewBox`, semantic CSS classes for `rsvg_handle_set_stylesheet()` light/dark Adwaita theming, uniform strokes, semantic IDs, anchor coordinates)
- [x] Delegate generation of `xbox.svg`, `playstation.svg`, and `nintendo.svg` to parallel subagents following the spec
- [x] Build custom GTK4 canvas widget (`CbControllerView`) rendering the active SVG with `librsvg`, `---( key )` callout lines/badges, and whole-stick mouse indicator
- [x] Connect live physical input highlights to the rendered controller diagram

## Phase 4 — Interactive Mapping Editor
- [x] Implement key/action binding dialog when clicking any `---( key )` badge (capture keyboard key, choose mouse button, choose scroll direction, or clear)
- [x] Implement whole-stick mode controls for Left Stick and Right Stick (Directional vs Mouse Movement, deadzone, mouse speed/curve)
- [x] Persist changes automatically on edit and provide a Reset to Defaults action

## Phase 5 — System Portal Backend (`RemoteDesktop` + `libei`)
- [x] Implement `org.freedesktop.portal.RemoteDesktop` client via `GDBus` (`CreateSession`, `SelectDevices`, `Start`, `persist_mode` + `restore_token`, Wayland parent handle)
- [x] Implement `ConnectToEIS` + `libei-1.0` input injector with smooth high-frequency tick loop for analog-stick mouse movement
- [x] Implement D-Bus `Notify*` fallback for compositors/portals without EIS support
- [x] Add safety release of all held virtual keys/buttons on disable, disconnect, or exit, and surface portal status in the UI

## Phase 6 — Polish & End-to-End Verification
- [x] Add per-button "Disable repeat (single tap)" option (keyboard, mouse buttons, and scroll) and global Scroll Repeat Delay (ms) / optional `scroll_rate = 0`
- [x] Fix dialog spacing (`Clear Binding` pinned bottom bar) and geometric anti-crossing ordering for horizontal button pairs across all layouts and window sizes
- [x] End-to-end verification on Arch Linux / KDE Wayland (keyboard, mouse movement, mouse buttons, scroll, light/dark themes, disconnect edge cases)
- [x] Clean up warnings, memory leaks (ASAN/LSAN/UBSAN check), and UI spacing/responsiveness

## Deferred Backlog (Post-MVP)
- [ ] Multiple named mapping profiles (create, switch, duplicate, delete)
- [x] Flatpak manifest, GNOME app icons, Freedesktop metadata, and local `--user` installation (`io.github.docmine17.Controllerboard`)
- [ ] Optional Background portal / minimize-to-tray support
