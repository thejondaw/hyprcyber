-- hyprcyber settings. Reloaded together with the Hyprland config.

hl.config({
    plugin = {
        hyprcyber = {
            -- chamfer size in logical px
            size = 12,

            -- "auto": pick corners by window position (see below)
            -- or a fixed list: "top_left bottom_right", "top_left", "all", "none"
            corners = "auto",

            -- auto: only corners on the outer edge of the layout are cut,
            -- e.g. top-left window -> top_left, bottom-right window -> bottom_right.
            -- Windows between others stay square.
            -- Full-height window on the left edge -> left_corner (top_left or bottom_left)
            left_corner = "top_left",
            -- Full-height window on the right edge -> right_corner (top_right or bottom_right)
            right_corner = "bottom_right",
            -- The only window or a floating one -> both of them

            -- window classes that are never chamfered (regex, same as match.class)
            exclude = "firefox|chromium-browser",

            -- square corners for maximized windows
            no_maximized = false,
        },
    },
})

-- Optional: a different size for one app (0 = no chamfer).
-- hl.window_rule({ name = "kitty-chamfer", match = { class = "kitty" }, rounding = 24 })
