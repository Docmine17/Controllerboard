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

## Release 1.0.0 — Completed
- [x] Flatpak manifest, GNOME HIG app icons, Freedesktop metadata, and local `--user` installation (`io.github.docmine17.Controllerboard`)
- [x] Generic controller layout (`generic.svg`) with SDL3 physical names and optional Guide button handling
- [x] Bind dialog Tab focus cleanup (`GtkGrid` replacement) and public v1.0.0 release with `.flatpak` bundle

## Phase 8 (1.1.0) — Data Model Expansion, Per-Setting Reset UI & Long Press / Combo / Macro Engine
- [x] Extend `CbAction` and `CbMappingConfig` (inline fixed-capacity structs, v1 JSON backward-compatible) with Long Press (`hold_bindings` + global/per-input `hold_delay_ms`), Simultaneous Combos (`CB_ACTION_COMBO`), and Macro Sequences (`CB_ACTION_MACRO`)
- [x] Upgrade `CbTranslator` with per-slot virtual output refcounting (zero stuck keys), Long Press state machine (zero latency when no hold binding is set), Combo press/LIFO release, and tick-driven Macro runner (Default loop, Single Tap 1x, Toggle loop)
- [x] Add reusable per-row `↺` reset-to-default/global button helper and wire it across Input Settings (including new Global Hold Delay ms) and Stick Dialog
- [x] Update `CbControllerView` pills (`E · Tab`, `Ctrl+C`, `Macro (N)`) and rich tooltips for Press + Long Press bindings
- [x] Expand unit tests (`test-mapping`, `test-translator`) covering Long Press timing/cancellation, Combos, Macros, shared-key refcounting, and JSON round-trip/v1 migration

## Phase 9 (1.1.0) — Redesigned Bind Dialog (Press / Long Press, Combos, Macro Editor & Live Recorder)
- [x] Redesign `CbBindingDialog` with top `Press | Long Press` switcher (plus per-input `Hold Delay (ms)` with `↺` reset-to-global on Long Press tab) and non-closing live-apply flow (`Done` / `Esc`)
- [x] Support Single Key / Simultaneous Combo capture (`Ctrl+C`, `Alt+Tab`, `Shift+LMB`, etc.), quick chips, mouse buttons, and scroll within the `Input` mode
- [x] Build polished `Macro` step editor (`+ Key`, `+ Mouse`, `+ Scroll`, `+ Delay`, step type Tap/Press/Release, reorder, delete) and in-dialog real-time **Record** mode capturing keystrokes/clicks and delays

## Phase 10 (1.1.0) — Extra Buttons & Sensors (SDL3)
- [x] Expand `CbInputId` and `CbGamepadManager` with SDL3 extra buttons (`TOUCHPAD`, `MISC1`, `LEFT/RIGHT_PADDLE1/2`, `MISC2..6`) discovered dynamically via `SDL_GamepadHasButton()`, exposed cleanly at the bottom of the canvas only when present on the active controller
- [x] Implement `SDL_SENSOR_GYRO` → Mouse movement (activation modes: Off / Always On / Hold button / Toggle button, sensitivity, Yaw/Roll/Combined axis, invert X/Y, tremor deadzone) with per-row `↺` reset controls
- [x] Implement `SDL_SENSOR_ACCEL` → 4-way Tilt directional bindings (Left/Right/Forward/Back) with neutral Recenter calibration and angle threshold, mappable through the full Bind Dialog
- [x] Implement PS4/PS5 Touchpad modes (`SDL_GetNumGamepadTouchpads`): Off (System Default to avoid duplicating KDE/libinput cursor), Trackpad Mouse, and Left/Right Split Touchpad Click

## Phase 11 (1.1.0) — Verification, Polish & Release 1.1.0
- [x] End-to-end live verification on Arch Linux / KDE Wayland (DualShock 4 gyro/accel/touchpad + Xbox/Generic controllers, Long Press, Combos, Macros, Recorder)
- [x] Run ASAN/LSAN/UBSAN memory and undefined-behavior checks across all test suites
- [x] Bump version to `1.1.0`, update `metainfo.xml.in` and `README.md`, build Flatpak bundle, push tag `v1.1.0`, publish Gitea/GitHub releases, and close Issue #3

## Phase 12 (1.2.0) — Named Profiles, UI Reorganization & Unified Settings Dialog
- [x] Extend `CbAppConfig` with named profiles (`CbProfile`), active profile persistence (v2 JSON with automatic v1 migration), single-profile JSON import/export, and app-level `run_in_background` setting
- [x] Move Profile selector (`GtkDropDown`, switch-only) to the left of `AdwHeaderBar` and move Controller selector (`GtkDropDown`) below the controller diagram between the grips
- [x] Rename menu entry to **Settings** (`Ctrl+,`) and implement single-page `CbSettingsDialog` (`AdwPreferencesDialog` without tabs) with **Profiles** management (New, Duplicate, Rename, Import, Export, Delete) and active-profile **Input** thresholds

## Phase 13 (1.2.0) — Background Portal (`org.freedesktop.portal.Background`)
- [x] Implement `org.freedesktop.portal.Background` integration (`RequestBackground` + `SetStatus` showing live active/idle status and profile name)
- [x] Add **General → Run in Background** switch in `CbSettingsDialog` and intercept window `close-request` to keep translating while hidden (with `Quit` / `Ctrl+Q` exiting cleanly and re-activation restoring the window)

## Phase 14 (1.2.0) — CLI Control & Per-Game Wrapper Mode
- [x] Enable `G_APPLICATION_HANDLES_COMMAND_LINE` for single-instance remote CLI commands (`--profile`, `--enable`, `--disable`, `--toggle`, `--background`, `--list-profiles`, `--status`, `--quit`)
- [x] Implement native wrapper command (`controllerboard run [--profile <name>] -- <command...>`) saving/restoring previous profile & translation state around game execution
- [x] Add per-profile **Copy Launch Command** action in Settings auto-detecting Flatpak vs native installs

## Phase 15 (1.2.0) — Verification, Polish & Release 1.2.0
- [x] End-to-end live verification on Arch Linux / KDE Wayland (native + Flatpak: profiles CRUD/import/export, bottom controller selector across all 4 layouts, Background Portal, CLI & game wrapper)
- [x] Run ASAN/LSAN/UBSAN checks across all test suites
- [x] Bump version to `1.2.0`, update `metainfo.xml.in` and `README.md`, build `.flatpak` bundle, push tag `v1.2.0`, publish Gitea/GitHub releases, and close Gitea Project 1.2.0 + issues `#4`, `#5`, `#13`, `#15`, `#17`

## Phase 16 (1.3.0) — Analog Stick Precision Scroll (#12) & Haptic Feedback (#14)
- [x] Add `CB_STICK_MODE_SCROLL` with dedicated speed, acceleration curve, and vertical/horizontal invert parameters, smooth continuous scroll output (`ei_device_scroll_delta` + `ei_device_scroll_stop` / D-Bus `NotifyPointerAxis`), and UI updates in `CbStickDialog`, `CbControllerView`, and `CbWindow`
- [x] Add `CbHapticStrength` (`Off / Subtle / Medium / Strong`) per action (`Press` and `Long Press`) and for Gyro activation, plus global Vibration controls (`Enable Vibration`, `Intensity (%)` with live test pulse, `Portal & Profile Feedback`) in `CbSettingsDialog`
- [x] Implement SDL3 rumble support (`SDL_RumbleGamepad` + `SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN` capability probing) in `CbGamepadManager` and wire tactile patterns across `CbTranslator`, `CbApplication`, `CbBindingDialog`, `CbSensorsDialog`, and `CbSettingsDialog`
- [x] Expand unit tests (`test-mapping`, `test-input-processor`, `test-translator`) and verify under ASAN/LSAN/UBSAN + live KDE Wayland testing

## Phase 17 (1.3.0) — Photo-Faithful Controller SVGs (#16) & Gamepad Inhibition Docs (#6)
- [x] Redesign `xbox.svg` (Series X), `playstation.svg` (DualSense), and `nintendo.svg` (Switch Pro) from real front/top reference photos without company logos, and fix `generic.svg` shoulder pedestal vs. `L1/R1` and `L2/R2` anatomy
- [x] Document rootless environment-variable gamepad inhibition (SDL2/SDL3, Proton, Wine `winebus.sys=d`) in `README.md`
- [x] Verify all 4 SVGs pass `test-svg-assets` (light/dark rendering, required IDs, spatial invariants, grip-cavity clearance) under native and ASAN/LSAN/UBSAN builds

## Phase 18 (1.3.0) — Profiling (#7) & Performance / Memory Optimizations (#19)
- [x] Profile baseline CPU, wakeups, syscalls, and memory across `--background` and GUI modes (`strace`, `perf stat`, `gprofng`, `/proc/<pid>/smaps*`)
- [x] Implement adaptive `CbGamepadManager` polling (`8 ms` active / `16 ms` UI preview / `250 ms` idle/minimized/no-controller) and demand-gated SDL3 IMU sensor streaming
- [x] Unify translation tick into the `CbGamepadManager` poll callback with demand detection (`cb_translator_needs_tick`, `cb_input_processor_has_active_pulses`) and cached `latched` UI sync
- [x] Track `GDK_TOPLEVEL_STATE_MINIMIZED | GDK_TOPLEVEL_STATE_SUSPENDED` in `CbWindow`, skip hidden/minimized UI updates, destroy `CbWindow` on hide-to-background with `malloc_trim(0)`, and add `gdk_surface_is_destroyed` guards in `CbPortalBackend`
- [x] Optimize `CbControllerView` with lazy SVG loading, 500 ms `RsvgHandle` auto-release + `release_caches()`, cached Pango font/layout & preformatted callout labels, and `--buildtype=debugoptimized` in Flatpak manifest
- [x] Expand unit tests (`test-translator`, `test-input-processor`), verify under native and ASAN/LSAN/UBSAN builds, and measure Before vs. After benchmark
- [x] Bump version to `1.3.0`, update `metainfo.xml.in`, `README.md`, and main screenshot, build `.flatpak` bundle, tag `v1.3.0`, publish Gitea/GitHub releases, and close Gitea Project 1.3.0 + issues `#6`, `#7`, `#12`, `#14`, `#16`, `#19`
