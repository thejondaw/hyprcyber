# hyprcyber

A Hyprland **v0.57.0** plugin that gives windows a "futuristic" shape: selected
corners are cut with a straight 45° chamfer, the rest stay square.
By default the **top-left** and **bottom-right** corners are chamfered.

The same shape is used everywhere around a window:

- window contents (the cut-off corner shows whatever is below the window);
- border, including gradient borders and the border color animation. The border
  follows the slope and keeps its thickness on the diagonal;
- drop shadow (exact distance to the chamfered shape, also when `shadow:sharp` is on);
- blur behind transparent windows;
- inner glow (`decoration:glow`);
- mouse input: clicks inside a cut-off corner pass through to what is below;
- open/close/move/workspace animations, tiled, floating, grouped and XWayland windows.

Hyprland itself is not patched or rebuilt.

## What it looks like

```
    _______________________
   /                       |
  /                        |
 |                         |
 |                        /
 |_______________________/
```

The diagonal is anti-aliased. The chamfer size is given in logical pixels and
multiplied by the monitor scale, so it looks the same at scale 1.0, 1.25 and 1.5.

## How it works

- Three function hooks: `CWindowPresentation::rounding()`, `roundingPower()` and
  `isInCurvedCorner()`. Every renderer path (surface, blur, border, shadow, glow,
  close animation, screencopy) reads the window radius from these. The plugin
  returns its own chamfer size there and puts a corner mask into `roundingPower`
  (`1 + mask / 1024`). The shaders use that value as a marker.
- Override versions of four shader includes (`rounding.glsl`, `border.glsl`,
  `shadow.glsl`, `inner_glow.glsl`), embedded in the `.so`. On load they are written
  to `$XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/hyprcyber-shaders/` and
  activated with Hyprland's own `reloadShaders(path)`. On unload the plugin calls
  `reloadShaders("")`, which restores the built-in shaders.
- Anything without the marker (groupbar, layers, popups) goes through the original
  Hyprland code and keeps its normal rounding.
- Idle cost is zero: no extra passes, no timers, no forced redraws. Only the pixels
  near the corners do a few extra operations, and only in frames Hyprland renders anyway.

### `rounding` / `rounding_power`

For **windows** the plugin **replaces** `decoration:rounding` and
`decoration:rounding_power`. You can leave them at any value; they still apply to
everything that is not a window. This keeps the size in one place
(`plugin:hyprcyber:size`), and you don't have to set `rounding = 0`.

## Installation (NixOS flake + Home Manager)

### 1. Flake input

```nix
{
  inputs = {
    hyprland.url = "github:hyprwm/Hyprland/v0.57.0";

    hyprcyber = {
      url = "path:/path/to/hyprcyber"; # or a git URL once you push it
      inputs.hyprland.follows = "hyprland";
    };
  };
}
```

`inputs.hyprland.follows = "hyprland"` makes the plugin build against exactly the
Hyprland you run (same store path, same headers, same compiler). This is required:
the plugin refuses to load if the headers don't match the running Hyprland.

### 2. Home Manager

Pass `inputs` to Home Manager (e.g. `extraSpecialArgs = { inherit inputs; };`), then
put the plugin path into a Lua config module:

```nix
{ inputs, pkgs, ... }:
let
  hyprcyber = inputs.hyprcyber.packages.${pkgs.stdenv.hostPlatform.system}.default;
in
{
  xdg.configFile."hypr/config/hyprcyber.lua".text = ''
    hl.plugin.load("${hyprcyber}/lib/libhyprcyber.so")

    hl.config({
      plugin = {
        hyprcyber = {
          size    = 12,
          corners = "top_left bottom_right",
        },
      },
    })
  '';
}
```

and load that module from your `hyprland.lua` the same way you load your other
`config/*.lua` modules (e.g. `require("config.hyprcyber")`).

The `.so` is at `<package>/lib/libhyprcyber.so`. Build it by hand with
`nix build` → `./result/lib/libhyprcyber.so`.

## Lua config

```lua
hl.plugin.load("/nix/store/...-hyprcyber-0.1.0/lib/libhyprcyber.so")

hl.config({
    plugin = {
        hyprcyber = {
            -- chamfer size in logical px: how far the cut goes along each edge
            size = 12,

            -- any of: top_left top_right bottom_right bottom_left, or "all" / "none"
            corners = "top_left bottom_right",

            -- true: maximized windows get square corners
            no_maximized = false,
        },
    },
})
```

| Option                          | Type   | Default                   | Description                                                                 |
| ------------------------------- | ------ | ------------------------- | --------------------------------------------------------------------------- |
| `plugin:hyprcyber:size`         | int    | `12`                      | Chamfer size in logical px (0–256): the length cut off along each edge. 0 disables it. |
| `plugin:hyprcyber:corners`      | string | `"top_left bottom_right"` | Corners to chamfer, separated by spaces or commas. `all`, `none` also work.  |
| `plugin:hyprcyber:no_maximized` | bool   | `false`                   | Square corners for maximized windows.                                       |

Fullscreen windows are always square (Hyprland draws them without decorations).

### Per-window control (window rules)

The plugin uses the standard `rounding` window rule, so no new rule type is needed:

```lua
-- no chamfer for this window
hl.window_rule({ name = "no-chamfer", match = { class = "mpv" }, rounding = 0 })

-- bigger chamfer for this window (logical px)
hl.window_rule({ name = "big-chamfer", match = { class = "kitty" }, rounding = 24 })
```

Workspace rules that disable rounding disable the chamfer as well.

## Testing safely

### Option A: nested session (recommended for the first run)

From inside your running Hyprland:

```sh
cd /path/to/hyprcyber
nix build
HYPRCYBER_SO=$(realpath result/lib/libhyprcyber.so) Hyprland -c test/nested.lua
```

A second Hyprland opens as a window and loads the plugin there only. It starts
four kitty windows: a translucent tiled one (blur), one with `rounding = 0` (no
chamfer), one with `rounding = 32` and a translucent floating one. If anything goes
wrong, only that window/process dies; your main session is untouched.

### Option B: load into the running session

```sh
hyprctl plugin load "$(realpath result/lib/libhyprcyber.so)"
hyprctl plugin list
# roll back:
hyprctl plugin unload "$(realpath result/lib/libhyprcyber.so)"
```

A plugin loaded with `hyprctl` is not stored anywhere. If Hyprland crashes, the
next start comes up without it. Add `hl.plugin.load(...)` to your config only after
this test works. If a plugin in the config ever prevents Hyprland from starting,
`Hyprland --safe-mode` starts it without your config.

If `ecosystem:enforce_permissions` is on, Hyprland asks before loading. Allow it, or
add `hl.permission(".../libhyprcyber.so", "plugin", "allow")`.

## Known limitations

- **`hyprctl reloadshaders`** (without the plugin's path) drops the plugin's shaders.
  Windows then get the plain L¹ shape (all four corners cut). Reload the plugin
  (`hyprctl plugin unload` + `load`) to fix it. For the same reason, a custom shader
  path set with `hyprctl reloadshaders <dir>` is replaced while the plugin is loaded.
  Files in `~/.config/hypr/shaders/` keep working, except the four that the plugin
  overrides.
- **Alternative blur providers** that draw their own shape (e.g. acrylic) are not
  overridden. Their blur is cut on all four corners. The default blur is correct.
- **Rotated windows** (render modifiers with rotation) and **rotated monitors** were
  not tested.
- The content is cut 1 physical px less than the inner edge of the border. Hyprland
  does the same for rounding (`rounding - 1`); the border hides it.
- After `hyprctl plugin unload`, `plugin.hyprcyber.*` keys still in your config show
  "unknown config key" errors on the next reload until you remove them.
- Built and tested only against Hyprland v0.57.0. Function signatures are checked at
  compile time, so on another version the plugin fails to build instead of crashing.

## Building without Nix

```sh
meson setup build && ninja -C build   # needs `pkg-config hyprland` from the same Hyprland build
```

## Credits

The four shader files in `src/shaders/` are modified copies of Hyprland's shaders
(BSD-3-Clause, see `src/shaders/LICENSE.hyprland`).
