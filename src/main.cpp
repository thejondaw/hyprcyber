#include <dlfcn.h>
#include <re2/re2.h>

#include <algorithm>
#include <array>
#include <bit>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string>
#include <type_traits>
#include <unordered_map>

#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/desktop/view/window/WindowMetadata.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>

using Desktop::View::CWindowPresentation;
using Desktop::View::IGeometric;
using Config::Values::CBoolValue;
using Config::Values::CIntValue;
using Config::Values::CStringValue;

namespace {
    // keep in sync with chamferMask() in shaders/rounding.glsl
    constexpr float   CHAMFER_POWER_BASE = 1.F;
    constexpr float   CHAMFER_POWER_STEP = 1024.F;

    constexpr uint8_t CORNER_TL = 1, CORNER_TR = 2, CORNER_BR = 4, CORNER_BL = 8;
    constexpr uint8_t CORNERS_LEFT = CORNER_TL | CORNER_BL, CORNERS_RIGHT = CORNER_TR | CORNER_BR;

    constexpr char    ROUNDING_GLSL[] = {
#embed "shaders/rounding.glsl"
        , 0};
    constexpr char BORDER_GLSL[] = {
#embed "shaders/border.glsl"
        , 0};
    constexpr char SHADOW_GLSL[] = {
#embed "shaders/shadow.glsl"
        , 0};
    constexpr char INNER_GLOW_GLSL[] = {
#embed "shaders/inner_glow.glsl"
        , 0};

    constexpr std::array<std::pair<const char*, const char*>, 4> SHADERS = {{
        {"rounding.glsl", ROUNDING_GLSL},
        {"border.glsl", BORDER_GLSL},
        {"shadow.glsl", SHADOW_GLSL},
        {"inner_glow.glsl", INNER_GLOW_GLSL},
    }};

    // break the build if Hyprland changes the signatures we hook
    static_assert(std::is_same_v<decltype(&CWindowPresentation::rounding), float (CWindowPresentation::*)()>);
    static_assert(std::is_same_v<decltype(&CWindowPresentation::roundingPower), float (CWindowPresentation::*)()>);
    static_assert(std::is_same_v<decltype(&CWindowPresentation::isInCurvedCorner), bool (CWindowPresentation::*)(double, double)>);

    using FnFloat  = float (*)(CWindowPresentation*);
    using FnCorner = bool (*)(CWindowPresentation*, double, double);

    struct SWindowInfo {
        PHLWINDOWREF window;
        std::string  appID;
        uint32_t     generation = 0;
        bool         excluded   = false;
    };

    struct SChamfer {
        float   leg  = 0.F; // logical px
        uint8_t mask = 0;
    };

    struct {
        HANDLE                                                      handle = nullptr;

        CFunctionHook*                                              hookRounding      = nullptr;
        CFunctionHook*                                              hookRoundingPower = nullptr;
        CFunctionHook*                                              hookCorner        = nullptr;

        SP<CIntValue>                                               size;
        SP<CStringValue>                                            corners, leftCorner, rightCorner, exclude;
        SP<CBoolValue>                                              noMaximized;

        // parsed settings, refreshed on config reload
        bool                                                        autoMode    = true;
        uint8_t                                                     fixedMask   = 0;
        uint8_t                                                     leftMask    = CORNER_TL;
        uint8_t                                                     rightMask   = CORNER_BR;
        UP<re2::RE2>                                                excludeRe;
        uint32_t                                                    generation = 1;

        CHyprSignalListener                                         configReloaded;
        std::filesystem::path                                       shaderDir;

        std::unordered_map<const CWindowPresentation*, SWindowInfo> windows;
    } g;

    std::expected<uint8_t, std::string> parseCorners(const std::string& str) {
        uint8_t mask = 0;
        for (auto&& part : str | std::views::split(' ')) {
            std::string tok(part.begin(), part.end());
            std::erase(tok, ',');

            if (tok.empty() || tok == "none")
                continue;
            else if (tok == "all")
                mask |= CORNERS_LEFT | CORNERS_RIGHT;
            else if (tok == "top_left")
                mask |= CORNER_TL;
            else if (tok == "top_right")
                mask |= CORNER_TR;
            else if (tok == "bottom_right")
                mask |= CORNER_BR;
            else if (tok == "bottom_left")
                mask |= CORNER_BL;
            else
                return std::unexpected(std::format("unknown corner \"{}\" (use top_left, top_right, bottom_right, bottom_left, all, none)", tok));
        }
        return mask;
    }

    // a single corner on the given side
    auto sideValidator(uint8_t side) {
        return [side](const Config::STRING& s) -> std::expected<void, std::string> {
            const auto R = parseCorners(s);
            if (!R || std::popcount(*R) != 1 || !(*R & side))
                return std::unexpected(side == CORNERS_LEFT ? "must be top_left or bottom_left" : "must be top_right or bottom_right");
            return {};
        };
    }

    bool isEmpty(const std::string& s) {
        return s.empty() || s == "[[EMPTY]]";
    }

    void applySettings() {
        const auto CORNERS = g.corners->value();
        g.autoMode         = CORNERS == "auto";
        if (const auto R = parseCorners(CORNERS); !g.autoMode && R)
            g.fixedMask = *R;
        if (const auto R = parseCorners(g.leftCorner->value()); R && *R)
            g.leftMask = *R & CORNERS_LEFT;
        if (const auto R = parseCorners(g.rightCorner->value()); R && *R)
            g.rightMask = *R & CORNERS_RIGHT;

        const auto EXCLUDE = g.exclude->value();
        g.excludeRe.reset();
        if (!isEmpty(EXCLUDE)) {
            auto re = makeUnique<re2::RE2>(EXCLUDE, re2::RE2::Quiet);
            if (re->ok())
                g.excludeRe = std::move(re);
        }

        g.generation++;
    }

    // CWindowPresentation keeps its window private, so map it back through the public window list
    SWindowInfo* infoOf(const CWindowPresentation* self) {
        if (const auto it = g.windows.find(self); it != g.windows.end()) {
            if (const auto w = it->second.window.lock(); w && &w->presentation() == self)
                return &it->second;
            g.windows.erase(it);
        }

        if (g.windows.size() > 512)
            g.windows.clear();

        for (const auto& w : Desktop::windowState()->windows()) {
            if (&w->presentation() == self)
                return &(g.windows[self] = SWindowInfo{.window = w});
        }

        return nullptr;
    }

    bool isExcluded(SWindowInfo& info, const PHLWINDOW& w) {
        if (!g.excludeRe)
            return false;

        const auto& APPID = w->metadata().appID();
        if (info.generation != g.generation || info.appID != APPID) {
            info.appID      = APPID;
            info.generation = g.generation;
            info.excluded   = re2::RE2::FullMatch(APPID, *g.excludeRe);
        }
        return info.excluded;
    }

    // auto mode: cut only the corners on the outer edge of the tiled layout
    uint8_t autoMask(const PHLWINDOW& w) {
        const uint8_t BOTH = g.leftMask | g.rightMask;
        if (w->isFloating() || !w->m_workspace)
            return BOTH;

        // goal geometry, so corners don't flip mid-animation
        const auto POS  = w->position(IGeometric::GEOMETRIC_GOAL);
        const auto SIZE = w->size(IGeometric::GEOMETRIC_GOAL);

        // outline of all visible tiled windows on the workspace
        double minX = POS.x, minY = POS.y, maxX = POS.x + SIZE.x, maxY = POS.y + SIZE.y;
        for (const auto& o : Desktop::windowState()->windows()) {
            if (o == w || o->m_workspace != w->m_workspace || !o->mapped() || o->isHidden() || o->isFloating())
                continue;
            const auto P = o->position(IGeometric::GEOMETRIC_GOAL);
            const auto S = o->size(IGeometric::GEOMETRIC_GOAL);
            minX         = std::min(minX, P.x);
            minY         = std::min(minY, P.y);
            maxX         = std::max(maxX, P.x + S.x);
            maxY         = std::max(maxY, P.y + S.y);
        }

        constexpr double TOLERANCE = 2.0;
        const bool       LEFT      = POS.x <= minX + TOLERANCE;
        const bool       RIGHT     = POS.x + SIZE.x >= maxX - TOLERANCE;
        const bool       TOP       = POS.y <= minY + TOLERANCE;
        const bool       BOTTOM    = POS.y + SIZE.y >= maxY - TOLERANCE;

        // the only window (or one covering the whole layout)
        if (LEFT && RIGHT && TOP && BOTTOM)
            return BOTH;

        // full height uses left/right_corner, otherwise the corner facing the screen corner
        const uint8_t LEFTMASK  = TOP && BOTTOM ? g.leftMask : TOP ? CORNER_TL : BOTTOM ? CORNER_BL : 0;
        const uint8_t RIGHTMASK = TOP && BOTTOM ? g.rightMask : TOP ? CORNER_TR : BOTTOM ? CORNER_BR : 0;

        return (LEFT ? LEFTMASK : 0) | (RIGHT ? RIGHTMASK : 0);
    }

    SChamfer chamferFor(SWindowInfo& info) {
        const auto W = info.window.lock();
        if (!W || isExcluded(info, W))
            return {};

        const auto MODE = Fullscreen::controller()->getFullscreenModes(W).internal;
        if (MODE == Fullscreen::FSMODE_FULLSCREEN || (MODE == Fullscreen::FSMODE_MAXIMIZED && g.noMaximized->value()))
            return {};

        SChamfer res;
        res.mask = g.autoMode ? autoMask(W) : g.fixedMask;

        // a "rounding" window/workspace rule overrides the size for that window
        const auto& RULE = W->m_ruleApplicator->rounding();
        res.leg          = std::max<Config::INTEGER>(RULE.hasValue() ? RULE.value() : g.size->value(), 0);

        if (res.mask == 0)
            res.leg = 0.F;
        return res;
    }

    float hkRounding(CWindowPresentation* self) {
        auto* info = infoOf(self);
        if (!info)
            return ((FnFloat)g.hookRounding->m_original)(self);

        return chamferFor(*info).leg;
    }

    float hkRoundingPower(CWindowPresentation* self) {
        auto*      info = infoOf(self);
        const auto CH   = info ? chamferFor(*info) : SChamfer{};
        if (CH.leg <= 0.F)
            return ((FnFloat)g.hookRoundingPower->m_original)(self);

        return CHAMFER_POWER_BASE + sc<float>(CH.mask) / CHAMFER_POWER_STEP;
    }

    // true if (x, y) falls into a cut-off corner, so input passes through
    bool hkIsInCurvedCorner(CWindowPresentation* self, double x, double y) {
        auto* info = infoOf(self);
        if (!info)
            return ((FnCorner)g.hookCorner->m_original)(self, x, y);

        const auto CH = chamferFor(*info);
        const auto W  = info->window.lock();
        if (!W || CH.leg <= 0 || self->borderSize() >= CH.leg)
            return false;

        const auto   POS    = W->position(IGeometric::GEOMETRIC_CURRENT);
        const auto   SIZE   = W->size(IGeometric::GEOMETRIC_CURRENT);
        const double LX     = x - POS.x;
        const double LY     = y - POS.y;
        const bool   RIGHT  = LX > SIZE.x / 2.0;
        const bool   BOTTOM = LY > SIZE.y / 2.0;
        const auto   BIT    = BOTTOM ? (RIGHT ? CORNER_BR : CORNER_BL) : (RIGHT ? CORNER_TR : CORNER_TL);

        if (!(CH.mask & BIT))
            return false;

        const double DX = RIGHT ? SIZE.x - LX : LX;
        const double DY = BOTTOM ? SIZE.y - LY : LY;
        return DX + DY < std::min({sc<double>(CH.leg), SIZE.x / 2.0, SIZE.y / 2.0});
    }

    CFunctionHook* hook(const char* symbol, void* destination) {
        void* src = dlsym(RTLD_DEFAULT, symbol);
        if (!src)
            return nullptr;

        auto* h = HyprlandAPI::createFunctionHook(g.handle, src, destination);
        if (h && !h->hook()) {
            HyprlandAPI::removeFunctionHook(g.handle, h);
            return nullptr;
        }
        return h;
    }

    void removeHooks() {
        for (auto* h : {&g.hookRounding, &g.hookRoundingPower, &g.hookCorner}) {
            if (*h)
                HyprlandAPI::removeFunctionHook(g.handle, *h);
            *h = nullptr;
        }
        g.windows.clear();
    }

    bool installShaders() {
        const auto& INSTANCE = g_pCompositor->m_instancePath;
        g.shaderDir          = std::filesystem::path(INSTANCE.empty() ? "/tmp" : INSTANCE) / "hyprcyber-shaders";

        std::error_code ec;
        std::filesystem::create_directories(g.shaderDir, ec);
        if (ec)
            return false;

        for (const auto& [name, src] : SHADERS) {
            std::ofstream f(g.shaderDir / name, std::ios::trunc);
            f << src;
            if (!f)
                return false;
        }

        return g_pHyprRenderer && g_pHyprRenderer->reloadShaders(g.shaderDir.string());
    }

    void removeShaders() {
        if (g_pHyprRenderer)
            g_pHyprRenderer->reloadShaders("");

        if (!g.shaderDir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(g.shaderDir, ec);
        }
    }

    void damageAll() {
        if (!g_pHyprRenderer)
            return;
        for (const auto& m : State::monitorState()->monitors())
            g_pHyprRenderer->damageMonitor(m);
    }

    void fail(const std::string& msg) {
        HyprlandAPI::addNotification(g.handle, "[hyprcyber] " + msg, CHyprColor{1.0, 0.2, 0.2, 1.0}, 8000);
        throw std::runtime_error("[hyprcyber] " + msg);
    }
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g.handle = handle;

    if (std::string{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash())
        fail("built against different Hyprland headers than the running Hyprland, refusing to load");

    g.size    = makeShared<CIntValue>("plugin:hyprcyber:size", "chamfer size in logical px", 12, Config::Values::SIntValueOptions{.min = 0, .max = 256});
    g.corners = makeShared<CStringValue>("plugin:hyprcyber:corners", "\"auto\" or a list of corners", "auto",
                                         Config::Values::SStringValueOptions{.validator = [](const Config::STRING& s) -> std::expected<void, std::string> {
                                             if (s == "auto")
                                                 return {};
                                             if (const auto R = parseCorners(s); !R)
                                                 return std::unexpected(R.error());
                                             return {};
                                         }});
    g.leftCorner  = makeShared<CStringValue>("plugin:hyprcyber:left_corner", "auto: corner for windows on the left", "top_left",
                                            Config::Values::SStringValueOptions{.validator = sideValidator(CORNERS_LEFT)});
    g.rightCorner = makeShared<CStringValue>("plugin:hyprcyber:right_corner", "auto: corner for windows on the right", "bottom_right",
                                             Config::Values::SStringValueOptions{.validator = sideValidator(CORNERS_RIGHT)});
    g.exclude     = makeShared<CStringValue>("plugin:hyprcyber:exclude", "regex of window classes without chamfer", "",
                                         Config::Values::SStringValueOptions{.validator = [](const Config::STRING& s) -> std::expected<void, std::string> {
                                             if (isEmpty(s))
                                                 return {};
                                             re2::RE2 re(s, re2::RE2::Quiet);
                                             if (!re.ok())
                                                 return std::unexpected("invalid regex: " + re.error());
                                             return {};
                                         }});
    g.noMaximized = makeShared<CBoolValue>("plugin:hyprcyber:no_maximized", "no chamfer on maximized windows", false);

    for (const SP<Config::Values::IValue>& v :
         std::initializer_list<SP<Config::Values::IValue>>{g.size, g.corners, g.leftCorner, g.rightCorner, g.exclude, g.noMaximized}) {
        if (!HyprlandAPI::addConfigValueV2(handle, v))
            fail(std::format("failed to register {}", v->name()));
    }

    applySettings();

    g.hookRounding      = hook("_ZN7Desktop4View19CWindowPresentation8roundingEv", (void*)&hkRounding);
    g.hookRoundingPower = hook("_ZN7Desktop4View19CWindowPresentation13roundingPowerEv", (void*)&hkRoundingPower);
    g.hookCorner        = hook("_ZN7Desktop4View19CWindowPresentation16isInCurvedCornerEdd", (void*)&hkIsInCurvedCorner);

    if (!g.hookRounding || !g.hookRoundingPower || !g.hookCorner) {
        removeHooks();
        fail("failed to hook window rounding functions");
    }

    if (!installShaders()) {
        removeHooks();
        removeShaders();
        fail("failed to install chamfer shaders");
    }

    g.configReloaded = Event::bus()->m_events.config.reloaded.listen([] { applySettings(); });

    damageAll();

    return {"hyprcyber", "Asymmetric chamfered window corners", "hyprcyber", "0.3.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g.configReloaded.reset();
    removeHooks();
    removeShaders();
    damageAll();
}
