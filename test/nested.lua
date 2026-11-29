-- Nested test session for hyprcyber. Run from inside a running Hyprland:
--   nix build && HYPRCYBER_SO=$(realpath result/lib/libhyprcyber.so) Hyprland -c test/nested.lua
-- Closing the window (or a crash) only ends the nested session.

hl.plugin.load(os.getenv("HYPRCYBER_SO"))

hl.config({
    general = {
        gaps_in     = 8,
        gaps_out    = 24,
        border_size = 3,
        col = {
            active_border   = { colors = { "rgba(00e5ffee)", "rgba(ff2bd6ee)" }, angle = 45 },
            inactive_border = "rgba(595959aa)",
        },
    },

    decoration = {
        -- ignored for windows while hyprcyber is loaded
        rounding       = 10,
        rounding_power = 2,

        shadow = { enabled = true, range = 24, render_power = 2, color = 0xee00e5ff },
        blur   = { enabled = true, size = 6, passes = 2 },
    },

    plugin = {
        hyprcyber = {
            size         = 16,
            corners      = "top_left bottom_right",
            no_maximized = false,
        },
    },
})

hl.window_rule({ name = "cyber-float", match = { class = "cyber-float" }, float = true, size = "600 400" })
hl.window_rule({ name = "cyber-off",   match = { class = "cyber-off" },   rounding = 0 })
hl.window_rule({ name = "cyber-big",   match = { class = "cyber-big" },   rounding = 32 })

hl.on("hyprland.start", function()
    hl.exec_cmd("kitty -o background_opacity=0.6")
    hl.exec_cmd("kitty --class cyber-off")
    hl.exec_cmd("kitty --class cyber-big")
    hl.exec_cmd("kitty --class cyber-float -o background_opacity=0.6")
end)

hl.bind("SUPER + Return", hl.dsp.exec_cmd("kitty"))
hl.bind("SUPER + Q", hl.dsp.window.close())
