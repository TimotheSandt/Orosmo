// UI-07 : thèmes JSON (jetons, états, extension, erreurs lisibles, rechargement à chaud), et les thèmes livrés (res/themes).
#include <doctest/doctest.h>

#include "renderer/repo_paths.hpp"
#include "support/temp_dir.hpp"

#include <orosmo/core/file_watcher.hpp>
#include <orosmo/ui/theme.hpp>

#include <algorithm>
#include <cmath>
#include <thread>

namespace ui = orosmo::ui;

namespace
{
bool near(const ui::Color &a, const ui::Color &b) { return glm::all(glm::lessThan(glm::abs(a - b), ui::Color(1e-6f))); }

// Rapport de contraste WCAG 2.x entre deux couleurs opaques (composantes sRGB 0..1).
float contrast(const ui::Color &a, const ui::Color &b)
{
    const auto luminance = [](const ui::Color &c)
    {
        const auto channel = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
        return 0.2126f * channel(c.r) + 0.7152f * channel(c.g) + 0.0722f * channel(c.b);
    };
    const float la = luminance(a);
    const float lb = luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

// `top` (éventuellement translucide) posé sur `under` (opaque).
ui::Color over(const ui::Color &top, const ui::Color &under) { return ui::Color(glm::mix(glm::vec3(under), glm::vec3(top), top.a), 1.0f); }

constexpr const char *kBase = R"({
    "name": "base",
    "tokens": {"radius.small": 3, "space.medium": 8, "brand": "color.primary"},
    "widgets": {
        "default": {"foreground": "color.text", "padding": "space.medium",
                    "states": {"disabled": {"foreground": "color.muted"}, "focus": {"border": "color.primary", "borderWidth": 2}}},
        "button": {"background": "color.primary", "radius": "radius.small",
                   "states": {"hover": {"background": "#ff0000"}, "disabled": {"background": "color.muted"}}}
    }
})";
} // namespace

TEST_SUITE("ui/theme")
{
    TEST_CASE("colors are read as #rrggbb or #rrggbbaa; anything else is refused")
    {
        const auto orange = ui::parseColor("#ff8000");
        const auto halfBlack = ui::parseColor("#00000080");
        REQUIRE(orange.has_value());
        REQUIRE(halfBlack.has_value());
        CHECK(near(*orange, {1.0f, 128.0f / 255.0f, 0.0f, 1.0f}));
        CHECK(near(*halfBlack, {0.0f, 0.0f, 0.0f, 128.0f / 255.0f}));
        CHECK_FALSE(ui::parseColor("ff8000").has_value());
        CHECK_FALSE(ui::parseColor("#ff80").has_value());
        CHECK_FALSE(ui::parseColor("#gg0000").has_value());
    }

    TEST_CASE("tokens, aliases and states: default, then the widget, then the state of default, then the state of the widget")
    {
        tests::TempDir dir("ui_theme");
        dir.write("base.json", kBase);
        dir.write("dark.json", R"({"name": "dark", "extends": "base.json",
            "tokens": {"color.primary": "#336699", "color.text": "#eeeeee", "color.muted": "#555555"}})");
        auto theme = ui::Theme::load(dir.path / "dark.json");
        INFO((theme ? std::string() : theme.error().message));
        REQUIRE(theme.has_value());
        CHECK(theme->name() == "dark");
        REQUIRE(theme->sources().size() == 2); // le fichier, puis son parent
        CHECK(theme->sources()[1].filename() == "base.json");

        const ui::Style &normal = theme->style("button", ui::WidgetState::kNormal);
        CHECK(near(normal.background, *ui::parseColor("#336699")));
        CHECK(near(normal.foreground, *ui::parseColor("#eeeeee"))); // hérité de default
        CHECK(normal.radius == 3.0f);
        CHECK(normal.padding == 8.0f);
        CHECK(near(theme->style("button", ui::WidgetState::kHover).background, {1, 0, 0, 1}));
        const ui::Style &disabled = theme->style("button", ui::WidgetState::kDisabled);
        CHECK(near(disabled.background, *ui::parseColor("#555555")));
        CHECK(near(disabled.foreground, *ui::parseColor("#555555"))); // état générique de default
        const ui::Style &focus = theme->style("button", ui::WidgetState::kFocus);
        CHECK(focus.borderWidth == 2.0f);
        CHECK(near(focus.background, *ui::parseColor("#336699"))); // l'état focus ne touche pas au fond
        // Type inconnu : style de default ; jeton alias résolu.
        CHECK(near(theme->style("nothing", ui::WidgetState::kNormal).foreground, *ui::parseColor("#eeeeee")));
        CHECK_FALSE(theme->hasWidget("nothing"));
        REQUIRE(theme->token("brand").has_value());
        CHECK(near(std::get<ui::Color>(*theme->token("brand")), *ui::parseColor("#336699")));
        // Valeurs d'une surcharge locale : jeton, couleur ou nombre.
        const auto radius = theme->resolve("radius.small");
        const auto twelve = theme->resolve("12");
        const auto green = theme->resolve("#00ff00");
        const auto nope = theme->resolve("nope");
        REQUIRE((radius && std::holds_alternative<float>(*radius)));
        REQUIRE((twelve && std::holds_alternative<float>(*twelve)));
        REQUIRE((green && std::holds_alternative<ui::Color>(*green)));
        REQUIRE_FALSE(nope.has_value());
        CHECK(std::get<float>(*radius) == 3.0f);
        CHECK(std::get<float>(*twelve) == 12.0f);
        CHECK(near(std::get<ui::Color>(*green), {0, 1, 0, 1}));
        CHECK((nope.error().code == orosmo::core::ErrorCode::kNotFound));
    }

    TEST_CASE("errors name the file and the JSON path")
    {
        auto expectError = [](const char *json, const std::string &fragment)
        {
            auto theme = ui::Theme::parse(json, {}, "t.json");
            REQUIRE_FALSE(theme.has_value());
            INFO(theme.error().message);
            CHECK((theme.error().code == orosmo::core::ErrorCode::kParse));
            CHECK(theme.error().message.find(fragment) != std::string::npos);
            CHECK(theme.error().message.starts_with("t.json: "));
        };
        expectError(R"({"widgets": {"button": {"colour": "#ffffff"}}})", "widgets.button.colour: unknown property");
        expectError(R"({"widgets": {"button": {"background": "color.nope"}}})", "widgets.button.background: unknown token 'color.nope'");
        expectError(R"({"widgets": {"button": {"states": {"hovered": {}}}}})", "widgets.button.states.hovered: unknown state");
        expectError(R"({"tokens": {"a": 3}, "widgets": {"button": {"background": "a"}}})", "widgets.button.background: expects a color");
        expectError(R"({"tokens": {"c": "#ffffff"}, "widgets": {"button": {"radius": "c"}}})", "widgets.button.radius: expects a number");
        expectError(R"({"tokens": {"a": "b", "b": "a"}})", "tokens.a: alias cycle");
        expectError(R"({"tokens": {"a": "#12"}})", "tokens.a: invalid color");
        expectError(R"({"widget": {}})", "widget: unknown key");
        expectError(R"([1, 2])", "not a JSON object");
        tests::TempDir empty("ui_theme_missing"); // dossier vide : aucun missing.json du dossier de lancement n'est trouvé
        auto missing = ui::Theme::parse(R"({"extends": "missing.json"})", empty.path, "t.json");
        REQUIRE_FALSE(missing.has_value());
        CHECK((missing.error().code == orosmo::core::ErrorCode::kIo));
        CHECK(missing.error().message.find("missing.json: cannot read the theme file") != std::string::npos);
    }

    TEST_CASE("a cycle of extends is refused")
    {
        tests::TempDir dir("ui_theme_cycle");
        dir.write("a.json", R"({"extends": "b.json"})");
        dir.write("b.json", R"({"extends": "a.json"})");
        auto theme = ui::Theme::load(dir.path / "a.json");
        REQUIRE_FALSE(theme.has_value());
        CHECK(theme.error().message.find("cycle") != std::string::npos);
    }

    TEST_CASE("the shipped themes (res/themes) load; dark and light share the structure and differ by their tokens")
    {
        const auto root = tests::repoRoot(__FILE__) / "res" / "themes";
        auto dark = ui::Theme::load(root / "dark.json");
        auto light = ui::Theme::load(root / "light.json");
        INFO((dark ? std::string() : dark.error().message));
        INFO((light ? std::string() : light.error().message));
        REQUIRE(dark.has_value());
        REQUIRE(light.has_value());
        for (const char *widget : {"panel", "label", "title", "button", "checkbox", "slider", "textField", "dropdown", "popup", "item",
                                   "tab", "tabs", "scroll", "tooltip", "plot", "section", "colorPicker", "separator"})
        {
            CAPTURE(widget);
            CHECK(dark->hasWidget(widget));
            CHECK(light->hasWidget(widget));
            CHECK(dark->style(widget, ui::WidgetState::kNormal).padding == light->style(widget, ui::WidgetState::kNormal).padding);
        }
        CHECK_FALSE(
            near(dark->style("panel", ui::WidgetState::kNormal).background, light->style("panel", ui::WidgetState::kNormal).background));
        CHECK(dark->style("button", ui::WidgetState::kFocus).borderWidth > 0.0f);
        // Variante à images (neuf parties) : elle étend le thème sombre.
        auto framed = ui::Theme::load(root / "framed.json");
        INFO((framed ? std::string() : framed.error().message));
        REQUIRE(framed.has_value());
        REQUIRE(framed->style("button", ui::WidgetState::kNormal).image != nullptr);
        REQUIRE(framed->style("button", ui::WidgetState::kHover).image != nullptr);
        REQUIRE(framed->style("panel", ui::WidgetState::kNormal).image != nullptr);
        CHECK(framed->style("button", ui::WidgetState::kHover).image->name == "frame.buttonHover");
        CHECK(framed->style("panel", ui::WidgetState::kNormal).image->edges == ui::SliceFill::kRepeat);
        CHECK(framed->style("slider", ui::WidgetState::kNormal).image == nullptr);
    }

    TEST_CASE("the argile theme (res/themes/argile.json) loads with its fonts; its text, focus ring and control borders meet WCAG AA")
    {
        const auto root = tests::repoRoot(__FILE__) / "res" / "themes";
        auto argile = ui::Theme::load(root / "argile.json");
        auto dark = ui::Theme::load(root / "dark.json");
        INFO((argile ? std::string() : argile.error().message)); // un jeton, une police ou une image introuvable fait échouer le chargement
        REQUIRE(argile.has_value());
        REQUIRE(dark.has_value());
        CHECK(argile->name() == "argile");
        // Même structure que les autres thèmes : base.json, tous ses widgets.
        for (const char *widget :
             {"panel",         "label",        "title",        "caption",    "button",    "checkbox",    "slider",  "textField", "textArea",
              "dropdown",      "popup",        "item",         "tab",        "tabs",      "scroll",      "tooltip", "plot",      "section",
              "sectionHeader", "colorPicker",  "separator",    "radio",      "dialog",    "dialogTitle", "menuBar", "menu",      "menuItem",
              "toast",         "toastSuccess", "toastWarning", "toastError", "focusRing", "debugPanel"})
        {
            CAPTURE(widget);
            CHECK(argile->hasWidget(widget));
        }
        for (const char *token :
             {"color.background",   "color.surface",         "color.surfaceRaised", "color.outline",  "color.outlineHover",
              "color.text",         "color.textMuted",       "color.textDisabled",  "color.muted",    "color.control",
              "color.controlHover", "color.controlDisabled", "color.field",         "color.primary",  "color.primaryHover",
              "color.onPrimary",    "color.focus",           "color.scrollbar",     "color.tooltip",  "color.onTooltip",
              "color.success",      "color.warning",         "color.error",         "color.backdrop", "color.shadow",
              "color.danger",       "color.onDanger"})
        {
            CAPTURE(token);
            CHECK(dark->token(token).has_value());
            REQUIRE(argile->token(token).has_value());
            CHECK(std::holds_alternative<ui::Color>(*argile->token(token)));
        }
        // Polices du thème : texte (Atkinson Hyperlegible Next), boutons en gras, titres (Fraunces).
        const auto font = [&](std::string_view widget)
        {
            const auto &face = argile->style(widget, ui::WidgetState::kNormal).font;
            return face ? face->name : std::string("default");
        };
        CHECK(font("label") == "text");
        CHECK(font("caption") == "text");
        CHECK(font("button") == "strong");
        CHECK(font("title") == "title");
        CHECK(font("dialogTitle") == "title");
        for (const char *name : {"text", "strong", "title"})
        {
            CAPTURE(name);
            REQUIRE(argile->font(name) != nullptr);
            CHECK(std::filesystem::exists(argile->font(name)->path));
        }
        // Plus rond et plus aéré que dark.
        CHECK(argile->style("button", ui::WidgetState::kNormal).radius > dark->style("button", ui::WidgetState::kNormal).radius);
        CHECK(argile->style("panel", ui::WidgetState::kNormal).radius > dark->style("panel", ui::WidgetState::kNormal).radius);
        CHECK(argile->style("panel", ui::WidgetState::kNormal).padding > dark->style("panel", ui::WidgetState::kNormal).padding);

        const auto color = [&](std::string_view token) { return std::get<ui::Color>(*argile->token(token)); };
        const ui::Color page = color("color.background");
        const ui::Color panel = over(argile->style("panel", ui::WidgetState::kNormal).background, page);
        const ui::Color raised = color("color.surfaceRaised");
        // Texte : AA (4,5:1) sur chaque fond où il se pose.
        for (const ui::Color &background : {panel, raised, color("color.control"), color("color.controlHover"), color("color.field")})
        {
            CHECK(contrast(color("color.text"), background) >= 4.5f);
            CHECK(contrast(color("color.textMuted"), background) >= 4.5f);
        }
        CHECK(contrast(color("color.onPrimary"), color("color.primary")) >= 4.5f);
        CHECK(contrast(color("color.onPrimary"), color("color.primaryHover")) >= 4.5f);
        CHECK(contrast(color("color.onTooltip"), color("color.tooltip")) >= 4.5f);
        CHECK(contrast(color("color.onDanger"), color("color.danger")) >= 4.5f);
        // Le texte d'un curseur (couleur du texte) se lit sur sa partie remplie comme sur sa piste.
        const ui::Style &slider = argile->style("slider", ui::WidgetState::kNormal);
        CHECK(contrast(slider.foreground, slider.accent) >= 4.5f);
        CHECK(contrast(slider.foreground, argile->style("slider", ui::WidgetState::kHover).accent) >= 4.5f);
        CHECK(contrast(slider.foreground, slider.background) >= 4.5f);
        for (const char *state : {"color.success", "color.warning", "color.error"})
        {
            CAPTURE(state);
            CHECK(contrast(color(state), raised) >= 4.5f);
        }
        // Anneau de focus et bords de contrôle : 3:1 (WCAG 1.4.11) sur le panneau.
        const ui::Style &ring = argile->style("focusRing", ui::WidgetState::kNormal);
        CHECK(ring.borderWidth >= 2.0f);
        CHECK(contrast(ring.border, panel) >= 3.0f);
        CHECK(contrast(argile->style("textField", ui::WidgetState::kNormal).border, panel) >= 3.0f);
        CHECK(contrast(argile->style("button", ui::WidgetState::kNormal).border, panel) >= 3.0f);
    }

    TEST_CASE("hot reload: a modified file installs the new theme; an invalid file keeps the previous one")
    {
        tests::TempDir dir("ui_theme_reload");
        dir.write("base.json", kBase);
        dir.write("t.json",
                  R"({"extends": "base.json", "tokens": {"color.primary": "#000000", "color.text": "#111111", "color.muted": "#222222"}})");
        orosmo::core::FileWatcher watcher;
        ui::ThemeHost host;
        REQUIRE(host.load(dir.path / "t.json").has_value());
        host.watch(watcher);
        const std::uint64_t first = host.revision();
        CHECK_FALSE(host.reloadIfChanged());

        // Le parent change : le thème est relu (la taille du fichier change, la date aussi sur la plupart des systèmes).
        std::string changed = kBase;
        changed.replace(changed.find("\"radius.small\": 3"), 17, "\"radius.small\": 9");
        changed += "\n";
        dir.write("base.json", changed);
        CHECK(watcher.poll() >= 1);
        CHECK(host.reloadIfChanged());
        CHECK(host.revision() == first + 1);
        CHECK(host.current().style("button", ui::WidgetState::kNormal).radius == 9.0f);

        dir.write("t.json", R"({"extends": "base.json", "tokens": {"color.primary": "not a color"}})");
        CHECK(watcher.poll() >= 1);
        CHECK_FALSE(host.reloadIfChanged());
        REQUIRE(host.lastError().has_value());
        CHECK(host.lastError()->message.find("t.json") != std::string::npos);
        CHECK(host.revision() == first + 1);
        CHECK(host.current().style("button", ui::WidgetState::kNormal).radius == 9.0f); // l'ancien thème reste
        host.unwatch();
    }

    TEST_CASE("hot reload: set() forgets the reload source; a failed load watches the requested theme and the parents it looked for")
    {
        tests::TempDir dir("ui_theme_reload");
        dir.write("base.json", kBase);
        dir.write(
            "dark.json",
            R"({"name": "dark", "extends": "base.json", "tokens": {"color.primary": "#336699", "color.text": "#eeeeee", "color.muted": "#555555"}})");
        dir.write("light.json", R"({"name": "light", "extends": "base.json", "tokens": {"color.primary": "not a color"}})");
        orosmo::core::FileWatcher watcher;
        ui::ThemeHost host;
        REQUIRE(host.load(dir.path / "dark.json").has_value());
        host.watch(watcher);

        // Thème demandé invalide : le sombre reste, mais corriger light.json installe le clair.
        CHECK_FALSE(host.load(dir.path / "light.json").has_value());
        CHECK(host.current().name() == "dark");
        dir.write(
            "light.json",
            R"({"name": "light", "extends": "base.json", "tokens": {"color.primary": "#336699", "color.text": "#eeeeee", "color.muted": "#555555"}})");
        CHECK(watcher.poll() >= 1);
        CHECK(host.reloadIfChanged());
        CHECK(host.current().name() == "light");

        // Un nouveau parent qui n'existe pas encore : sa création relance le chargement.
        dir.write(
            "light.json",
            R"({"name": "light2", "extends": "new-base.json", "tokens": {"color.primary": "#336699", "color.text": "#eeeeee", "color.muted": "#555555"}})");
        CHECK(watcher.poll() >= 1);
        CHECK_FALSE(host.reloadIfChanged());
        dir.write("new-base.json", kBase);
        CHECK(watcher.poll() >= 1);
        CHECK(host.reloadIfChanged());
        CHECK(host.current().name() == "light2");

        // set() installe un thème sans fichier : une modification signalée juste avant ne le remplace pas. Nom de longueur
        // différente : la taille change, la modification est vue même si l'horodatage ne bouge pas (Windows, G124).
        dir.write(
            "light.json",
            R"({"name": "light-three", "extends": "new-base.json", "tokens": {"color.primary": "#336699", "color.text": "#eeeeee", "color.muted": "#555555"}})");
        CHECK(watcher.poll() >= 1);
        host.set(ui::Theme::fallback());
        CHECK_FALSE(host.reloadIfChanged());
        CHECK(host.current().name() == "fallback");
        host.unwatch();
    }

    TEST_CASE("the built-in fallback theme is complete enough to draw every widget")
    {
        const ui::Theme theme = ui::Theme::fallback();
        CHECK(theme.name() == "fallback");
        CHECK(theme.style("button", ui::WidgetState::kNormal).fontSize > 0.0f);
        CHECK(theme.style("anything", ui::WidgetState::kNormal).foreground.a > 0.0f);
    }

    TEST_CASE(
        "numberToken returns the token value or the fallback; shipped themes expose the UI-07 widget tokens, the Plot ones optional (G111)")
    {
        auto parsed = ui::Theme::parse(R"({
            "name": "numbers",
            "tokens": {
                "color.primary": "#336699",
                "base": 14,
                "alias": "base"
            }
        })");
        REQUIRE(parsed.has_value());
        CHECK(parsed->numberToken("base", 1.0f) == doctest::Approx(14.0f));
        CHECK(parsed->numberToken("alias", 1.0f) == doctest::Approx(14.0f));
        CHECK(parsed->numberToken("missing", 7.5f) == doctest::Approx(7.5f));
        CHECK(parsed->numberToken("color.primary", 9.0f) == doctest::Approx(9.0f));

        // Thème de secours : aucun de ces jetons, les valeurs par défaut s'appliquent.
        const ui::Theme fb = ui::Theme::fallback();
        for (const char *name :
             {"textField.minChars", "plot.width", "plot.height", "scroll.stepLines", "tooltip.offsetX", "tooltip.offsetY"})
        {
            CAPTURE(name);
            CHECK_FALSE(fb.token(name).has_value());
            CHECK(fb.numberToken(name, 42.0f) == doctest::Approx(42.0f));
        }

        // Tous les thèmes livrés héritent des jetons de base.json avec les valeurs par défaut d'origine. Les jetons de Plot
        // (plot.width / plot.height) sont optionnels et absents des thèmes livrés : la taille par défaut d'un Plot reste dérivée
        // de style.width (style.width * 6 / * 3), donc d'une surcharge de control.size ou de widgets.plot.width.
        const auto root = tests::repoRoot(__FILE__) / "res" / "themes";
        for (const char *file : {"dark.json", "light.json", "framed.json", "hud.json", "argile.json"})
        {
            CAPTURE(file);
            auto theme = ui::Theme::load(root / file);
            INFO((theme ? std::string() : theme.error().message));
            REQUIRE(theme.has_value());
            CHECK(theme->numberToken("textField.minChars", 0.0f) == doctest::Approx(10.0f));
            CHECK_FALSE(theme->token("plot.width").has_value());
            CHECK_FALSE(theme->token("plot.height").has_value());
            CHECK(theme->numberToken("scroll.stepLines", 0.0f) == doctest::Approx(3.0f));
            CHECK(theme->numberToken("tooltip.offsetX", 0.0f) == doctest::Approx(12.0f));
            CHECK(theme->numberToken("tooltip.offsetY", 0.0f) == doctest::Approx(18.0f));
        }
    }
}
