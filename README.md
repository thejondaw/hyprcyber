# hyprcyber

Hyprland v0.57.0 plugin that cuts window corners with a straight 45° chamfer
instead of rounding them. The content, border, shadow and blur all follow the cut.

By default the corners depend on where the window is:

- left half of the screen: top-left corner;
- right half: bottom-right corner;
- middle of the screen, or the only window on the workspace: both.

## Install (NixOS + Home Manager)

`flake.nix`:

```nix
inputs.hyprcyber = {
  url = "github:thejondaw/hyprcyber";
  inputs.hyprland.follows = "hyprland";
};
```

Copy [`hyprcyber.lua`](hyprcyber.lua) into your dotfiles next to your Home Manager
module and edit it there. Then:

```nix
{ inputs, pkgs, ... }:
let
  hyprcyber = inputs.hyprcyber.packages.${pkgs.stdenv.hostPlatform.system}.default;
in
{
  xdg.configFile."hypr/config/hyprcyber.lua".text = ''
    hl.plugin.load("${hyprcyber}/lib/libhyprcyber.so")
  '' + builtins.readFile ./hyprcyber.lua;
}
```

Load it from `hyprland.lua`:

```lua
require("config.hyprcyber")
```

All settings are in [`hyprcyber.lua`](hyprcyber.lua).

## Try it without touching your session

```sh
nix build
HYPRCYBER_SO=$(realpath result/lib/libhyprcyber.so) Hyprland -c test/nested.lua
```
