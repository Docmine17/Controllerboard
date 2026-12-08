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

- **Automatic layout detection (SDL3):** Interactive SVG diagrams for **Xbox**, **PlayStation**, **Nintendo**, and **Generic** controllers.
- **Live visual feedback:** Real-time pressed button highlights, latched toggle indicators, and analog stick deflection synced with Adwaita light, dark, high-contrast, and accent colors.
- **Flexible analog sticks:** Bind each stick as whole-stick analog **Mouse** movement (with deadzone, speed, and response curve) or **Directional** digital actions.
- **Per-button action modes:** Choose between **Default** (hold / delayed scroll repeat), **Single Tap**, and **Toggle** per binding.
- **Safe local persistence:** Automatically saves mappings and portal restore tokens to `~/.config/controllerboard/config.json`.

## Installation

Download the latest `.flatpak` bundle from the [Releases](https://github.com/Docmine17/Controllerboard/releases) page and install it:

```bash
flatpak install --user Controllerboard-1.0.0-x86_64.flatpak
```

*(Requires the `org.gnome.Platform//51` runtime from Flathub.)*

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
