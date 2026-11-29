#include <dlfcn.h>

#include <algorithm>
#include <array>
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
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRuleApplicator.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>

using Desktop::View::CWindowPresentation;
using Desktop::View::IGeometric;

namespace {
    // keep in sync with chamferMask() in shaders/rounding.glsl
    constexpr float   CHAMFER_POWER_BASE = 1.F;
    constexpr float   CHAMFER_POWER_STEP = 1024.F;

    constexpr uint8_t CORNER_TL = 1, CORNER_TR = 2, CORNER_BR = 4, CORNER_BL = 8;

    constexpr std::array<std::pair<const char*, const char*>, 4> SHADERS = {{
        {"rounding.glsl",
#include "rounding.glsl.inc"
        },
        {"border.glsl",
#include "border.glsl.inc"
        },
        {"shadow.glsl",
#include "shadow.glsl.inc"
        },
        {"inner_glow.glsl",
#include "inner_glow.glsl.inc"
        },
    }};

    // break the build if Hyprland changes the signatures we hook
    static_assert(std::is_same_v<decltype(&CWindowPresentation::rounding), float (CWindowPresentation::*)()>);
    static_assert(std::is_same_v<decltype(&CWindowPresentation::roundingPower), float (CWindowPresentation::*)()>);
    static_assert(std::is_same_v<decltype(&CWindowPresentation::isInCurvedCorner), bool (CWindowPresentation::*)(double, double)>);

    using FnFloat  = float (*)(CWindowPresentation*);
    using FnCorner = bool (*)(CWindowPresentation*, double, double);

    struct {
        HANDLE                                                       handle = nullptr;

        CFunctionHook*                                               hookRounding      = nullptr;
        CFunctionHook*                                               hookRoundingPower = nullptr;
        CFunctionHook*                                               hookCorner        = nullptr;

        SP<Config::Values::CIntValue>                                size;
        SP<Config::Values::CStringValue>                             corners;
        SP<Config::Values::CBoolValue>                               noMaximized;

        uint8_t                                                      mask = CORNER_TL | CORNER_BR;
        CHyprSignalListener                                          configReloaded;
        std::filesystem::path                                        shaderDir;

        std::unordered_map<const CWindowPresentation*, PHLWINDOWREF> owners;
    } g;

    std::expected<uint8_t, std::string> parseCorners(const std::string& str) {
        uint8_t mask = 0;
        for (auto&& part : str | std::views::split(' ')) {
            std::string tok(part.begin(), part.end());
            std::erase(tok, ',');

            if (tok.empty() || tok == "none")
                continue;
            else if (tok == "all")
                mask |= CORNER_TL | CORNER_TR | CORNER_BR | CORNER_BL;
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

    // CWindowPresentation keeps its window private, so map it back through the public window list
    PHLWINDOW windowOf(const CWindowPresentation* self) {
        if (const auto it = g.owners.find(self); it != g.owners.end()) {
            if (const auto w = it->second.lock(); w && &w->presentation() == self)
                return w;
            g.owners.erase(it);
        }

        if (g.owners.size() > 512)
            g.owners.clear();

        for (const auto& w : Desktop::windowState()->windows()) {
            if (&w->presentation() == self) {
                g.owners[self] = w;
                return w;
            }
        }

        return nullptr;
    }

    // chamfer leg in logical px, 0 = no chamfer
    float chamferFor(const PHLWINDOW& w) {
        if (g.mask == 0)
            return 0.F;

        const auto MODE = Fullscreen::controller()->getFullscreenModes(w).internal;
        if (MODE == Fullscreen::FSMODE_FULLSCREEN || (MODE == Fullscreen::FSMODE_MAXIMIZED && g.noMaximized->value()))
            return 0.F;

        // a "rounding" window/workspace rule overrides the size for that window
        const auto& RULE = w->m_ruleApplicator->rounding();
        if (RULE.hasValue())
            return std::max<Config::INTEGER>(RULE.value(), 0);

        return std::max<Config::INTEGER>(g.size->value(), 0);
    }

    float hkRounding(CWindowPresentation* self) {
        const auto W = windowOf(self);
        if (!W)
            return ((FnFloat)g.hookRounding->m_original)(self);

        return chamferFor(W);
    }

    float hkRoundingPower(CWindowPresentation* self) {
        const auto W = windowOf(self);
        if (!W || chamferFor(W) <= 0.F)
            return ((FnFloat)g.hookRoundingPower->m_original)(self);

        return CHAMFER_POWER_BASE + sc<float>(g.mask) / CHAMFER_POWER_STEP;
    }

    // true if (x, y) falls into a cut-off corner, so input passes through
    bool hkIsInCurvedCorner(CWindowPresentation* self, double x, double y) {
        const auto W = windowOf(self);
        if (!W)
            return ((FnCorner)g.hookCorner->m_original)(self, x, y);

        const double LEG = chamferFor(W);
        if (LEG <= 0 || self->borderSize() >= LEG)
            return false;

        const auto   POS  = W->position(IGeometric::GEOMETRIC_CURRENT);
        const auto   SIZE = W->size(IGeometric::GEOMETRIC_CURRENT);
        const double LX   = x - POS.x;
        const double LY   = y - POS.y;
        const bool   RIGHT  = LX > SIZE.x / 2.0;
        const bool   BOTTOM = LY > SIZE.y / 2.0;
        const auto   BIT    = BOTTOM ? (RIGHT ? CORNER_BR : CORNER_BL) : (RIGHT ? CORNER_TR : CORNER_TL);

        if (!(g.mask & BIT))
            return false;

        const double DX = RIGHT ? SIZE.x - LX : LX;
        const double DY = BOTTOM ? SIZE.y - LY : LY;
        return DX + DY < std::min({LEG, SIZE.x / 2.0, SIZE.y / 2.0});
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
        g.owners.clear();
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

    g.size        = makeShared<Config::Values::CIntValue>("plugin:hyprcyber:size", "chamfer size in logical px", 12, Config::Values::SIntValueOptions{.min = 0, .max = 256});
    g.corners     = makeShared<Config::Values::CStringValue>("plugin:hyprcyber:corners", "corners to chamfer", "top_left bottom_right",
                                                         Config::Values::SStringValueOptions{.validator = [](const Config::STRING& s) -> std::expected<void, std::string> {
                                                             if (const auto r = parseCorners(s); !r)
                                                                 return std::unexpected(r.error());
                                                             return {};
                                                         }});
    g.noMaximized = makeShared<Config::Values::CBoolValue>("plugin:hyprcyber:no_maximized", "no chamfer on maximized windows", false);

    for (const auto& v : {SP<Config::Values::IValue>(g.size), SP<Config::Values::IValue>(g.corners), SP<Config::Values::IValue>(g.noMaximized)}) {
        if (!HyprlandAPI::addConfigValueV2(handle, v))
            fail(std::format("failed to register {}", v->name()));
    }

    if (const auto r = parseCorners(g.corners->value()); r)
        g.mask = *r;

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

    g.configReloaded = Event::bus()->m_events.config.reloaded.listen([] {
        if (const auto r = parseCorners(g.corners->value()); r)
            g.mask = *r;
        damageAll();
    });

    damageAll();

    return {"hyprcyber", "Asymmetric chamfered window corners", "hyprcyber", "0.1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g.configReloaded.reset();
    removeHooks();
    removeShaders();
    damageAll();
}
