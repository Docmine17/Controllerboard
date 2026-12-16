<div align="center">
  <img src="data/icons/hicolor/scalable/apps/io.github.docmine17.Controllerboard.svg" width="128" height="128" alt="Controllerboard icon" />
  <h1>Controllerboard</h1>
  <p>Translate gamepad inputs into keyboard keys, mouse movement, clicks, and scroll events on Linux — without root access.</p>
  <br />
  <img src="data/screenshots/main-window.png" alt="Controllerboard main window" />
</div>

<br />

**Controllerboard** is a native GTK4 / libadwaita desktop application that maps controllers to keyboard and mouse actions using the Linux `RemoteDesktop` desktop portal and `libei` (with automatic D-Bus fallback), requiring no root privileges or custom `uinput` rules.

## Features

- **Automatic layout detection (SDL3):** Interactive SVG diagrams for **Xbox**, **PlayStation**, **Nintendo**, and **Generic** controllers, plus dynamic **Extra Buttons** when exposed by the hardware.
- **Live visual feedback:** Real-time pressed button highlights, latched toggle indicators, and analog stick deflection synced with Adwaita light, dark, high-contrast, and accent colors.
- **Flexible analog sticks:** Bind each stick as whole-stick analog **Mouse** movement, **Precision Scroll** (smooth vertical and horizontal scrolling with deadzone, speed, curve, and axis inversion), or **Directional** digital actions.
- **Press, Long Press, Macros & Haptics:** Assign both Press and Long Press actions per input (with global and per-input hold delay), choose **Default**, **Single Tap**, or **Toggle** behavior, build multi-key **Macros** with step editing and live recording, and enable per-action, gyro, and system **Haptic Feedback** (Subtle, Medium, Strong) with a global master intensity slider.
- **Motion sensors & Touchpad:** Configure **Gyroscope-to-Mouse** (Off, Always On, Hold, Long Press, Toggle; Player Space / Yaw / Roll), **Tilt & Quick Flick** 4-way gestures with auto-recenter, and PlayStation **Touchpad** modes (**Off**, **Trackpad Mouse**, **Split Click**).
- **Named profiles & unified Settings:** Switch profiles directly from the header bar, manage profiles (create, duplicate, rename, delete, import/export `.json`) and per-profile thresholds in **Settings** (`Ctrl+,`), and copy ready-to-paste per-game launch commands.
- **Background Portal & CLI:** Keep translating inputs when the window is closed via `org.freedesktop.portal.Background`, control a running instance from the terminal (`--profile`, `--enable`, `--disable`, `--toggle`, `--status`, `--list-profiles`, `--background`, `--quit`), or launch games with automatic profile switching and restore (`controllerboard run --profile "Game" -- %command%`).
- **Low-overhead background & minimized mode:** Adaptive SDL3 polling, demand-gated motion sensors, unified translation tick, and automatic UI/window cache release keep idle background CPU at ~0%.
- **Safe local persistence:** Automatically saves profiles, app settings, and portal restore tokens to `~/.config/controllerboard/config.json`.

## Installation

Download the latest `.flatpak` bundle from the [Releases](https://github.com/Docmine17/Controllerboard/releases) page and install it:

```bash
flatpak install --user Controllerboard-1.3.0-x86_64.flatpak
```

*(Requires the `org.gnome.Platform//51` runtime from Flathub.)*

## Hiding the Physical Gamepad from Games

If a game has native controller support that conflicts with Controllerboard's keyboard/mouse bindings, you can hide the physical gamepad from the launched game using environment variables — no root access or `udev` rules required.

In Steam Launch Options (or before your game command in Heroic, Lutris, or Bottles):

```bash
# SDL2 / SDL3 native games and Proton (SDL backend)
SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0x0000/0x0000 SDL_JOYSTICK_HIDAPI=0 PROTON_ENABLE_HIDRAW=0 %command%
```

If a Wine/Proton game still detects the controller outside SDL, also disable Wine's gamepad bus driver (keyboard and mouse continue working normally):

```bash
SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0x0000/0x0000 SDL_JOYSTICK_HIDAPI=0 PROTON_ENABLE_HIDRAW=0 WINEDLLOVERRIDES="${WINEDLLOVERRIDES:+$WINEDLLOVERRIDES;}winebus.sys=d" %command%
```

*(Apply these variables to the game process, not to Controllerboard itself. Native Linux games that read `/dev/input/*` directly without SDL are not affected.)*

## Building from Source

Dependencies: `meson`, `ninja`, `gtk4`, `libadwaita-1`, `json-glib-1.0`, `libevdev`, `sdl3`, `libei-1.0`, `librsvg-2.0`, `xkbcommon`.

```bash
meson setup build
meson compile -C build
meson test -C build
```

Run directly with `./build/src/controllerboard`, or build and install the Flatpak locally:

```bash
flatpak-builder --user --install --force-clean flatpak-build io.github.docmine17.Controllerboard.json
```

## License

Licensed under the [GPL-3.0-or-later](https://www.gnu.org/licenses/gpl-3.0.html).
