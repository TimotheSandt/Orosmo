// UI-09 : navigation au clavier et à la manette. Ordre de tabulation explicite (`tabIndex`, `setFocusable`), flèches entre widgets
// voisins (grille), flèches gardées par les widgets qui s'en servent (curseur, liste), manette simulée (platform::Gamepads::simulate
// et GamepadNavigator : croix, stick, répétition, A, B, LB / RB, branchement à chaud), anneau de focus dessiné par le thème
// (style "focusRing") seulement après une navigation au clavier ou à la manette. Sans GPU ni fenêtre.
#include "ui/ui_harness.hpp"

#include <orosmo/platform/gamepad.hpp>
#include <orosmo/ui/controls.hpp>
#include <orosmo/ui/menus.hpp>
#include <orosmo/ui/gamepad_navigation.hpp>

namespace ui = orosmo::ui;
namespace rd = orosmo::renderer;
namespace pf = orosmo::platform;
using tests::UiHarness;

namespace
{
// Thème de test avec un anneau de focus : bordure "ring" (#00ff00) de 2 px, à 3 px du widget.
constexpr const char *kRingTheme = R"({
    "name": "ring",
    "tokens": {"fg": "#ffffff", "bg": "#102030", "ring": "#00ff00", "ring.width": 2, "ring.gap": 3},
    "widgets": {
        "default": {"foreground": "fg", "fontSize": 10, "padding": 0, "spacing": 0, "width": 10},
        "box": {"spacing": 4},
        "button": {"padding": 2, "background": "bg"},
        "focusRing": {"border": "ring", "borderWidth": "ring.width", "radius": 4, "padding": "ring.gap"}
    }
})";

// Grille 3 x 3 de boutons "b0".."b8" (ligne par ligne), 40 x 20 chacun.
std::vector<ui::Button *> grid(UiHarness &h)
{
    auto g = std::make_unique<ui::Grid>(3);
    g->setAlign(ui::Align::kStart, ui::Align::kStart);
    std::vector<ui::Button *> out;
    for (int i = 0; i < 9; ++i)
    {
        auto &b = g->emplace<ui::Button>("b" + std::to_string(i));
        b.setId("b" + std::to_string(i));
        b.setWidth(ui::SizeSpec::fixed(40)).setHeight(ui::SizeSpec::fixed(20));
        out.push_back(&b);
    }
    h.ui.setRoot(std::move(g));
    h.frame();
    return out;
}

std::vector<rd::DrawRect> ringsOf(const rd::DrawList &list)
{
    std::vector<rd::DrawRect> out;
    for (const auto &c : list.commands)
        if (const auto *r = std::get_if<rd::DrawRect>(&c); r != nullptr && r->borderColor == glm::vec4(0, 1, 0, 1))
            out.push_back(*r);
    return out;
}

void useRingTheme(UiHarness &h)
{
    auto theme = ui::Theme::parse(kRingTheme, {}, "ring");
    REQUIRE(theme.has_value());
    h.ui.themes().set(std::move(*theme));
    h.frame();
}

// Une image avec la manette `pad` lue par `nav`.
void padFrame(UiHarness &h, ui::GamepadNavigator &nav, const pf::GamepadState *pad, float dt = 1.0f / 60.0f)
{
    ui::InputFrame in = h.input();
    in.deltaTime = dt;
    nav.apply(pad, in);
    h.ui.update(in, h.viewport);
}
} // namespace

TEST_SUITE("UI-09 navigation")
{
    TEST_CASE("UI-09 tab order follows tabIndex: positive ascending, then 0 in tree order, negative and non-focusable skipped")
    {
        UiHarness h;
        auto root = std::make_unique<ui::VBox>();
        auto &a = root->emplace<ui::Button>("a");
        auto &b = root->emplace<ui::Button>("b");
        auto &c = root->emplace<ui::Button>("c");
        auto &d = root->emplace<ui::Button>("d");
        auto &e = root->emplace<ui::Button>("e");
        auto &f = root->emplace<ui::Button>("f");
        c.setTabIndex(2);
        e.setTabIndex(1);
        b.setTabIndex(-1); // hors de l'ordre de tabulation
        f.setFocusable(false);
        h.ui.setRoot(std::move(root));
        h.frame();

        std::vector<ui::Widget *> seen;
        for (int i = 0; i < 4; ++i)
        {
            h.keys({ui::kKeyTab});
            seen.push_back(h.ui.focused());
        }
        CHECK(seen == std::vector<ui::Widget *>{&e, &c, &a, &d});
        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == &e); // boucle
        h.keys({ui::kKeyTab}, true);
        CHECK(h.ui.focused() == &d); // Maj+Tab : en arrière

        // Le clic atteint un widget hors de l'ordre de tabulation, pas un widget non focalisable.
        h.click(UiHarness::center(b));
        CHECK(h.ui.focused() == &b);
        h.click(UiHarness::center(f));
        CHECK(h.ui.focused() == nullptr);
        CHECK_FALSE(f.canTakeFocus());
    }

    TEST_CASE("UI-09 arrows move the focus to the neighbour in a grid, without wrapping")
    {
        UiHarness h;
        auto b = grid(h);
        h.ui.focus(b[4]); // centre
        h.keys({ui::kKeyRight});
        CHECK(h.ui.focused() == b[5]);
        h.keys({ui::kKeyDown});
        CHECK(h.ui.focused() == b[8]);
        h.keys({ui::kKeyLeft, ui::kKeyLeft});
        CHECK(h.ui.focused() == b[6]);
        h.keys({ui::kKeyLeft}); // bord : le focus reste
        CHECK(h.ui.focused() == b[6]);
        h.keys({ui::kKeyUp, ui::kKeyUp});
        CHECK(h.ui.focused() == b[0]);
        h.keys({ui::kKeyUp});
        CHECK(h.ui.focused() == b[0]);
        h.keys({ui::kKeyRight, ui::kKeyDown});
        CHECK(h.ui.focused() == b[4]);
        CHECK(h.ui.focusVisible());

        // Sans focus, les flèches du clavier ne font rien (l'application peut s'en servir) ; Tab commence la navigation.
        h.ui.focus(nullptr);
        h.keys({ui::kKeyDown});
        CHECK(h.ui.focused() == nullptr);
    }

    TEST_CASE("UI-09 widgets that use the arrows keep them; the gamepad leaves a horizontal slider vertically")
    {
        UiHarness h;
        double value = 50.0;
        auto root = std::make_unique<ui::VBox>();
        root->setAlign(ui::Align::kStart, ui::Align::kStart);
        auto &top = root->emplace<ui::Button>("top");
        auto &slider = root->emplace<ui::Slider>(ui::numberBinding(value), 0.0, 100.0, 1.0);
        slider.setWidth(ui::SizeSpec::fixed(100));
        auto &bottom = root->emplace<ui::Button>("bottom");
        h.ui.setRoot(std::move(root));
        h.frame();

        h.ui.focus(&slider);
        h.keys({ui::kKeyRight, ui::kKeyDown}); // clavier : le curseur garde les quatre flèches (comportement d'avant UI-09)
        h.frame();
        CHECK(value == doctest::Approx(50.0));
        CHECK(h.ui.focused() == &slider);
        h.keys({ui::kKeyRight});
        h.frame();
        CHECK(value == doctest::Approx(51.0));

        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        pad.setButton(pf::GamepadButton::kDpadRight, true);
        padFrame(h, nav, &pad); // manette : Droite change la valeur
        h.frame();
        CHECK(value == doctest::Approx(52.0));
        pad.setButton(pf::GamepadButton::kDpadRight, false);
        pad.setButton(pf::GamepadButton::kDpadDown, true);
        padFrame(h, nav, &pad); // Bas sort du curseur
        CHECK(h.ui.focused() == &bottom);
        pad.setButton(pf::GamepadButton::kDpadDown, false);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kDpadUp, true);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kDpadUp, false);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kDpadUp, true);
        padFrame(h, nav, &pad);
        CHECK(h.ui.focused() == &top);
    }

    TEST_CASE("UI-09 simulated gamepad: hot-plug, d-pad and stick with repeat, A activates, B cancels, bumpers tab")
    {
        UiHarness h;
        auto b = grid(h);
        int clicks = 0;
        b[3]->onClick(ui::handler([&] { ++clicks; }));

        pf::Gamepads pads;
        CHECK(pads.first() == nullptr);
        pf::GamepadState pad;
        pad.connected = true;
        pad.name = "Simulated";
        pads.simulate(2, pad);
        REQUIRE(pads.events().size() == 1);
        CHECK(pads.events()[0].slot == 2);
        CHECK(pads.events()[0].connected);
        REQUIRE(pads.first() != nullptr);
        CHECK(pads.first()->name == "Simulated");

        ui::GamepadNavigator nav;
        // Sans focus, Bas donne le focus au premier widget de l'ordre de tabulation.
        pad.setButton(pf::GamepadButton::kDpadDown, true);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        CHECK(h.ui.focused() == b[0]);
        CHECK(h.ui.focusVisible());
        // Tenu : pas de répétition avant le délai, puis une par intervalle.
        padFrame(h, nav, pads.first(), 0.2f);
        CHECK(h.ui.focused() == b[0]);
        padFrame(h, nav, pads.first(), 0.25f); // 0.45 s >= 0.4 s
        CHECK(h.ui.focused() == b[3]);
        pad.setButton(pf::GamepadButton::kDpadDown, false);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());

        // A active le bouton focalisé, une seule fois même tenu.
        pad.setButton(pf::GamepadButton::kA, true);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        padFrame(h, nav, pads.first(), 1.0f);
        CHECK(clicks == 1);
        pad.setButton(pf::GamepadButton::kA, false);

        // Stick gauche au-delà de la zone morte : une flèche.
        pad.setAxis(pf::GamepadAxis::kLeftX, 0.9f);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        CHECK(h.ui.focused() == b[4]);
        pad.setAxis(pf::GamepadAxis::kLeftX, 0.3f); // dans la zone morte : relâché
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        CHECK(h.ui.focused() == b[4]);

        // RB : suivant dans l'ordre de tabulation ; LB : précédent.
        pad.setButton(pf::GamepadButton::kRightBumper, true);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        CHECK(h.ui.focused() == b[5]);
        pad.setButton(pf::GamepadButton::kRightBumper, false);
        pad.setButton(pf::GamepadButton::kLeftBumper, true);
        pads.simulate(2, pad);
        padFrame(h, nav, pads.first());
        CHECK(h.ui.focused() == b[4]);

        // Débranchée : plus aucune commande, boutons oubliés ; l'événement est signalé.
        pf::GamepadState unplugged;
        pads.simulate(2, unplugged);
        REQUIRE_FALSE(pads.events().empty());
        CHECK_FALSE(pads.events().back().connected);
        CHECK(pads.first() == nullptr);
        CHECK_FALSE(pads.state(2).pressed(pf::GamepadButton::kLeftBumper));
        ui::InputFrame in;
        nav.apply(pads.first(), in);
        CHECK(in.navigation.empty());
        CHECK(pads.state(99).connected == false); // hors bornes : déconnecté
    }

    TEST_CASE("UI-09 gamepad B closes an open dropdown, like Escape")
    {
        UiHarness h;
        int choice = 0;
        auto root = std::make_unique<ui::VBox>();
        root->setAlign(ui::Align::kStart, ui::Align::kStart);
        auto &dd = root->emplace<ui::Dropdown>(std::vector<std::string>{"a", "b", "c"}, ui::Binding<int>::ref(choice));
        dd.setWidth(ui::SizeSpec::fixed(80));
        h.ui.setRoot(std::move(root));
        h.frame();
        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        pad.setButton(pf::GamepadButton::kRightBumper, true);
        padFrame(h, nav, &pad);
        CHECK(h.ui.focused() == &dd);
        pad.setButton(pf::GamepadButton::kRightBumper, false);
        pad.setButton(pf::GamepadButton::kA, true);
        padFrame(h, nav, &pad);
        CHECK(h.ui.popupOpenFor(dd));
        pad.setButton(pf::GamepadButton::kA, false);
        pad.setButton(pf::GamepadButton::kB, true);
        padFrame(h, nav, &pad);
        CHECK_FALSE(h.ui.popupOpenFor(dd));
    }

    TEST_CASE("UI-09 (revue PR #37) gamepad Up/Down leave a closed dropdown; open, they change its option; the keyboard keeps them")
    {
        UiHarness h;
        int choice = 0;
        auto root = std::make_unique<ui::VBox>();
        root->setAlign(ui::Align::kStart, ui::Align::kStart);
        auto &dd = root->emplace<ui::Dropdown>(std::vector<std::string>{"a", "b", "c"}, ui::Binding<int>::ref(choice));
        dd.setWidth(ui::SizeSpec::fixed(80));
        auto &below = root->emplace<ui::Button>("below");
        h.ui.setRoot(std::move(root));
        h.frame();

        h.ui.focus(&dd);
        h.keys({ui::kKeyDown}); // clavier : l'option change, le focus reste
        h.frame();
        CHECK(choice == 1);
        CHECK(h.ui.focused() == &dd);

        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        pad.setButton(pf::GamepadButton::kA, true); // liste ouverte : Bas change l'option
        padFrame(h, nav, &pad);
        REQUIRE(h.ui.popupOpenFor(dd));
        pad.setButton(pf::GamepadButton::kA, false);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kDpadDown, true);
        padFrame(h, nav, &pad);
        h.frame();
        CHECK(choice == 2);
        CHECK(h.ui.focused() == &dd);
        pad.setButton(pf::GamepadButton::kDpadDown, false);
        padFrame(h, nav, &pad);
        REQUIRE_FALSE(h.ui.popupOpenFor(dd));
        pad.setButton(pf::GamepadButton::kDpadDown, true); // liste fermée : Bas sort de la liste déroulante
        padFrame(h, nav, &pad);
        h.frame();
        CHECK(h.ui.focused() == &below);
        CHECK(choice == 2);
    }

    TEST_CASE("UI-09 the focus ring comes from the theme and only shows after keyboard or gamepad navigation")
    {
        UiHarness h;
        auto b = grid(h);
        {
            rd::DrawList list;
            h.keys({ui::kKeyTab});
            h.ui.draw(list);
            CHECK(ringsOf(list).empty()); // thème sans "focusRing" : aucun anneau, aucune valeur en dur
        }
        useRingTheme(h);
        {
            rd::DrawList list;
            h.ui.draw(list);
            const auto rings = ringsOf(list);
            REQUIRE(rings.size() == 1);
            const ui::Rect &r = b[0]->rect();
            CHECK(rings[0].position == r.position - glm::vec2(3.0f));
            CHECK(rings[0].size == r.size + glm::vec2(6.0f));
            CHECK(rings[0].borderWidth == doctest::Approx(2.0f));
            CHECK(rings[0].radius == doctest::Approx(4.0f));
            CHECK(rings[0].color.a == doctest::Approx(0.0f)); // contour seul
        }
        // Un clic donne le focus sans anneau.
        h.click(UiHarness::center(*b[4]));
        CHECK(h.ui.focused() == b[4]);
        CHECK_FALSE(h.ui.focusVisible());
        {
            rd::DrawList list;
            h.ui.draw(list);
            CHECK(ringsOf(list).empty());
        }
        // Une flèche le montre à nouveau, autour du nouveau widget.
        h.keys({ui::kKeyRight});
        {
            rd::DrawList list;
            h.ui.draw(list);
            const auto rings = ringsOf(list);
            REQUIRE(rings.size() == 1);
            CHECK(rings[0].position == b[5]->rect().position - glm::vec2(3.0f));
        }
    }

    TEST_CASE("UI-09 ScrollView scrolls minimally to reveal a focused widget at the bottom or top, and stays put when already visible")
    {
        UiHarness h;
        useRingTheme(h);
        auto root = std::make_unique<ui::Overlay>();
        auto &view = root->emplace<ui::ScrollView>();
        view.setAlign(ui::Align::kStart, ui::Align::kStart);
        view.setWidth(ui::SizeSpec::fixed(100)).setHeight(ui::SizeSpec::fixed(50));
        auto &box = view.emplace<ui::VBox>();
        std::vector<ui::Button *> items;
        for (int i = 0; i < 10; ++i)
        {
            items.push_back(&box.emplace<ui::Button>("item" + std::to_string(i))); // hauteur 14, espacement 4 -> pas de 18
        }
        h.ui.setRoot(std::move(root));
        h.frame();
        REQUIRE(view.maxScroll() == doctest::Approx(126.0f));

        const auto insideView = [](const ui::Widget &w, const ui::ScrollView &sv)
        {
            const ui::Rect clip = sv.childClip();
            return w.rect().position.y >= clip.position.y - 1.0e-3f && w.rect().end().y <= clip.end().y + 1.0e-3f;
        };
        const auto hasVisibleRing = [&](const rd::DrawList &list)
        {
            std::vector<ui::Rect> clips{{{0.0f, 0.0f}, h.viewport}};
            for (const auto &cmd : list.commands)
            {
                if (const auto *push = std::get_if<rd::PushClip>(&cmd))
                {
                    const glm::vec2 lo = glm::max(clips.back().position, push->position);
                    const glm::vec2 hi = glm::min(clips.back().end(), push->position + push->size);
                    clips.push_back({lo, glm::max(hi - lo, glm::vec2(0.0f))});
                }
                else if (std::holds_alternative<rd::PopClip>(cmd) && clips.size() > 1)
                {
                    clips.pop_back();
                }
                else if (const auto *r = std::get_if<rd::DrawRect>(&cmd); r != nullptr && r->borderColor == glm::vec4(0, 1, 0, 1))
                {
                    const glm::vec2 lo = glm::max(clips.back().position, r->position);
                    const glm::vec2 hi = glm::min(clips.back().end(), r->position + r->size);
                    if (hi.x > lo.x && hi.y > lo.y)
                    {
                        return true;
                    }
                }
            }
            return false;
        };

        // Déjà visibles (0..14, 18..32, 36..50 dans [0, 50]) : aucun défilement.
        for (int i = 0; i < 3; ++i)
        {
            h.keys({ui::kKeyTab});
            CHECK(h.ui.focused() == items[static_cast<std::size_t>(i)]);
            CHECK(view.scroll() == 0.0f);
        }

        // Caché en bas (54..68) : défilement minimal de 18 px, widget entièrement dans la zone et anneau de focus visible.
        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == items[3]);
        CHECK(view.scroll() == doctest::Approx(18.0f));
        CHECK(insideView(*items[3], view));
        {
            rd::DrawList list;
            h.ui.draw(list);
            CHECK(ringsOf(list).size() == 1);
            CHECK(hasVisibleRing(list));
        }

        // Flèche Bas puis manette Bas : défilement minimal cran par cran.
        h.keys({ui::kKeyDown});
        CHECK(h.ui.focused() == items[4]);
        CHECK(view.scroll() == doctest::Approx(36.0f));
        CHECK(insideView(*items[4], view));

        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        pad.setButton(pf::GamepadButton::kDpadDown, true);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kDpadDown, false);
        padFrame(h, nav, &pad);
        CHECK(h.ui.focused() == items[5]);
        CHECK(view.scroll() == doctest::Approx(54.0f));
        CHECK(insideView(*items[5], view));

        // Retour vers des widgets déjà dans la fenêtre [54, 104] (items[4] et items[3]) : aucun défilement.
        h.keys({ui::kKeyUp});
        CHECK(h.ui.focused() == items[4]);
        CHECK(view.scroll() == doctest::Approx(54.0f));
        h.keys({ui::kKeyTab}, true);
        CHECK(h.ui.focused() == items[3]);
        CHECK(view.scroll() == doctest::Approx(54.0f));

        // Retour vers le haut (items[2] était à -18..-4) : la vue remonte juste assez (36 px), puis jusqu'à la borne 0.
        h.keys({ui::kKeyUp});
        CHECK(h.ui.focused() == items[2]);
        CHECK(view.scroll() == doctest::Approx(36.0f));
        CHECK(insideView(*items[2], view));

        pad.setButton(pf::GamepadButton::kLeftBumper, true);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kLeftBumper, false);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kLeftBumper, true);
        padFrame(h, nav, &pad);
        pad.setButton(pf::GamepadButton::kLeftBumper, false);
        padFrame(h, nav, &pad);
        CHECK(h.ui.focused() == items[0]);
        CHECK(view.scroll() == doctest::Approx(0.0f));
        CHECK(insideView(*items[0], view));

        // Boucle Maj+Tab vers le dernier élément : borné à maxScroll.
        h.keys({ui::kKeyTab}, true);
        CHECK(h.ui.focused() == items[9]);
        CHECK(view.scroll() == doctest::Approx(view.maxScroll()));
        CHECK(insideView(*items[9], view));

        // Molette et Maj+Tab dans la même image : le défilement fait par la molette (126 -> 96, trois lignes de 10 px), pas encore
        // mis en page, compte. items[8] (contenu 144..158) dépasse alors en bas de [96, 146] : la vue descend à 108.
        {
            ui::InputFrame in = h.input();
            in.mouse = {20.0f, 20.0f};
            in.wheel = {0.0f, 1.0f};
            in.keys = {ui::kKeyTab};
            in.shift = true;
            h.frame(in);
        }
        CHECK(h.ui.focused() == items[8]);
        CHECK(view.scroll() == doctest::Approx(108.0f));
        CHECK(insideView(*items[8], view));
    }

    TEST_CASE("UI-09 nested ScrollViews each scroll minimally to reveal the focused widget")
    {
        UiHarness h;
        useRingTheme(h);
        auto root = std::make_unique<ui::Overlay>();
        auto &outer = root->emplace<ui::ScrollView>();
        outer.setAlign(ui::Align::kStart, ui::Align::kStart);
        outer.setWidth(ui::SizeSpec::fixed(120)).setHeight(ui::SizeSpec::fixed(60));
        auto &outerBox = outer.emplace<ui::VBox>();
        auto &topBtn = outerBox.emplace<ui::Button>("top");
        topBtn.setHeight(ui::SizeSpec::fixed(50)); // [0, 50]
        auto &inner = outerBox.emplace<ui::ScrollView>();
        inner.setHeight(ui::SizeSpec::fixed(40)); // [54, 94] dans outer -> outer.maxScroll = 34
        auto &innerBox = inner.emplace<ui::VBox>();
        std::vector<ui::Button *> innerItems;
        for (int i = 0; i < 5; ++i)
        {
            innerItems.push_back(&innerBox.emplace<ui::Button>("in" + std::to_string(i))); // 5 x 14 + 4 x 4 = 86 -> inner.maxScroll = 46
        }
        h.ui.setRoot(std::move(root));
        h.frame();
        REQUIRE(outer.maxScroll() == doctest::Approx(34.0f));
        REQUIRE(inner.maxScroll() == doctest::Approx(46.0f));

        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == &topBtn);
        CHECK(outer.scroll() == 0.0f);
        CHECK(inner.scroll() == 0.0f);

        // in0 est déjà visible dans inner ([0, 14] dans [0, 40]), mais dépasse outer ([54, 68] dans [0, 60]) de 8 px seulement.
        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == innerItems[0]);
        CHECK(inner.scroll() == 0.0f);
        CHECK(outer.scroll() == doctest::Approx(8.0f));
        CHECK(innerItems[0]->rect().position.y >= inner.childClip().position.y - 1.0e-3f);
        CHECK(innerItems[0]->rect().end().y <= inner.childClip().end().y + 1.0e-3f);
        CHECK(innerItems[0]->rect().position.y >= outer.childClip().position.y - 1.0e-3f);
        CHECK(innerItems[0]->rect().end().y <= outer.childClip().end().y + 1.0e-3f);

        // in3 ([54, 68] dans inner) fait défiler inner à 28 et outer jusqu'à 34.
        h.keys({ui::kKeyTab, ui::kKeyTab, ui::kKeyTab});
        CHECK(h.ui.focused() == innerItems[3]);
        CHECK(inner.scroll() == doctest::Approx(28.0f));
        CHECK(outer.scroll() == doctest::Approx(34.0f));
        CHECK(innerItems[3]->rect().position.y >= inner.childClip().position.y - 1.0e-3f);
        CHECK(innerItems[3]->rect().end().y <= inner.childClip().end().y + 1.0e-3f);
        CHECK(innerItems[3]->rect().position.y >= outer.childClip().position.y - 1.0e-3f);
        CHECK(innerItems[3]->rect().end().y <= outer.childClip().end().y + 1.0e-3f);

        // in2 est déjà visible dans les deux vues : aucun défilement.
        h.keys({ui::kKeyUp});
        CHECK(h.ui.focused() == innerItems[2]);
        CHECK(inner.scroll() == doctest::Approx(28.0f));
        CHECK(outer.scroll() == doctest::Approx(34.0f));

        // Remonter à in0 fait défiler inner à 0 ; in0 ([20, 34]) étant déjà dans outer ([0, 60]), outer ne bouge pas.
        h.keys({ui::kKeyUp, ui::kKeyUp});
        CHECK(h.ui.focused() == innerItems[0]);
        CHECK(inner.scroll() == doctest::Approx(0.0f));
        CHECK(outer.scroll() == doctest::Approx(34.0f));

        // Remonter à topBtn fait défiler outer à 0 sans toucher à inner.
        h.keys({ui::kKeyTab}, true);
        CHECK(h.ui.focused() == &topBtn);
        CHECK(outer.scroll() == doctest::Approx(0.0f));
    }

    TEST_CASE("UI-09 a widget taller than a ScrollView aligns its top on keyboard focus unless it already covers the view; mouse click "
              "does not scroll")
    {
        UiHarness h;
        useRingTheme(h);
        auto root = std::make_unique<ui::Overlay>();
        auto &view = root->emplace<ui::ScrollView>();
        view.setAlign(ui::Align::kStart, ui::Align::kStart);
        view.setWidth(ui::SizeSpec::fixed(100)).setHeight(ui::SizeSpec::fixed(50));
        auto &box = view.emplace<ui::VBox>();
        auto &small = box.emplace<ui::Button>("small"); // [0, 14]
        auto &tall = box.emplace<ui::Button>("tall");   // [18, 98], plus grand que la vue (80 > 50)
        tall.setHeight(ui::SizeSpec::fixed(80));
        auto &after = box.emplace<ui::Button>("after"); // [102, 116]
        h.ui.setRoot(std::move(root));
        h.frame();
        REQUIRE(view.maxScroll() == doctest::Approx(66.0f));

        h.keys({ui::kKeyTab});
        REQUIRE(h.ui.focused() == &small);
        CHECK(view.scroll() == 0.0f);

        // En venant du haut : le haut de `tall` s'aligne sur le haut de la vue.
        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == &tall);
        CHECK(view.scroll() == doctest::Approx(18.0f));
        CHECK(tall.rect().position.y == doctest::Approx(view.childClip().position.y));

        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == &after);
        CHECK(view.scroll() == doctest::Approx(66.0f));

        // En venant du bas : le haut de `tall` s'aligne aussi sur le haut de la vue.
        h.keys({ui::kKeyTab}, true);
        CHECK(h.ui.focused() == &tall);
        CHECK(view.scroll() == doctest::Approx(18.0f));
        CHECK(tall.rect().position.y == doctest::Approx(view.childClip().position.y));

        // `tall` couvre déjà toute la vue (défilement 30 : [-12, 68] autour de [0, 50]) : le focus clavier ne la recadre pas.
        h.ui.focus(&small); // focus donné par programme : aucun défilement
        view.setScroll(30.0f);
        h.frame();
        h.keys({ui::kKeyTab});
        CHECK(h.ui.focused() == &tall);
        CHECK(view.scroll() == doctest::Approx(30.0f));

        // Un clic souris sur un widget partiellement coupé lui donne le focus sans faire défiler la vue.
        view.setScroll(10.0f); // `small` à [-10, 4], `tall` à [8, 88]
        h.frame();
        h.click({20.0f, 2.0f});
        CHECK(h.ui.focused() == &small);
        CHECK_FALSE(h.ui.focusVisible());
        CHECK(view.scroll() == doctest::Approx(10.0f));
        h.click({20.0f, 30.0f});
        CHECK(h.ui.focused() == &tall);
        CHECK_FALSE(h.ui.focusVisible());
        CHECK(view.scroll() == doctest::Approx(10.0f));
    }
}

TEST_SUITE("UI-09 navigation (revue de la PR #18)")
{
    TEST_CASE("UI-09 gamepad Down leaves a closed menu bar title without opening it; A opens it")
    {
        UiHarness h;
        auto root = std::make_unique<ui::VBox>();
        root->setAlign(ui::Align::kStart, ui::Align::kStart);
        auto &bar = root->emplace<ui::MenuBar>();
        auto &file = bar.emplace<ui::Menu>("File");
        auto &save = file.items().emplace<ui::MenuItem>("Save");
        auto &below = root->emplace<ui::Button>("below");
        h.ui.setRoot(std::move(root));
        h.frame();
        h.ui.focus(&file);

        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        const auto tap = [&](pf::GamepadButton button)
        {
            pad.setButton(button, true);
            padFrame(h, nav, &pad);
            pad.setButton(button, false);
            padFrame(h, nav, &pad);
        };
        tap(pf::GamepadButton::kDpadDown);
        CHECK_FALSE(h.ui.popupOpenFor(file));
        CHECK(h.ui.focused() == &below);
        tap(pf::GamepadButton::kDpadUp);
        REQUIRE(h.ui.focused() == &file);
        CHECK_FALSE(h.ui.popupOpenFor(file));
        tap(pf::GamepadButton::kA);
        CHECK(h.ui.popupOpenFor(file));
        CHECK(h.ui.focused() == &save);
        tap(pf::GamepadButton::kB);
        CHECK_FALSE(h.ui.popupOpenFor(file));
        CHECK(h.ui.focused() == &file);
    }

    TEST_CASE("UI-09 setFocusable(false) is honoured in menus: opening skips the entry, the bar skips the menu")
    {
        UiHarness h;
        auto root = std::make_unique<ui::VBox>();
        auto &bar = root->emplace<ui::MenuBar>();
        auto &file = bar.emplace<ui::Menu>("File");
        auto &hidden = file.items().emplace<ui::MenuItem>("Hidden");
        hidden.setFocusable(false);
        auto &save = file.items().emplace<ui::MenuItem>("Save");
        auto &edit = bar.emplace<ui::Menu>("Edit");
        edit.setFocusable(false);
        auto &view = bar.emplace<ui::Menu>("View");
        view.items().emplace<ui::MenuItem>("Grid");
        h.ui.setRoot(std::move(root));
        h.frame();

        h.keys({ui::kKeyTab});
        REQUIRE(h.ui.focused() == &file);
        h.keys({ui::kKeyDown}); // ouvre : la première entrée focalisable
        CHECK(h.ui.focused() == &save);
        h.keys({ui::kKeyEscape});
        REQUIRE(h.ui.focused() == &file);
        h.keys({ui::kKeyRight}); // barre : « Edit » est sauté
        CHECK(h.ui.focused() == &view);
    }

    TEST_CASE("UI-09 the gamepad reaches the high handle of a RangeSlider (A switches the handle)")
    {
        UiHarness h;
        double low = 20.0;
        double high = 80.0;
        auto root = std::make_unique<ui::VBox>();
        root->setAlign(ui::Align::kStart, ui::Align::kStart);
        auto &range = root->emplace<ui::RangeSlider>(ui::numberBinding(low), ui::numberBinding(high), 0.0, 100.0, 1.0);
        range.setWidth(ui::SizeSpec::fixed(120));
        h.ui.setRoot(std::move(root));
        h.frame();
        ui::GamepadNavigator nav;
        pf::GamepadState pad;
        pad.connected = true;
        const auto press = [&](pf::GamepadButton b)
        {
            pad.setButton(b, true);
            padFrame(h, nav, &pad);
            pad.setButton(b, false);
            padFrame(h, nav, &pad);
        };
        press(pf::GamepadButton::kDpadDown); // sans focus : le premier widget
        REQUIRE(h.ui.focused() == &range);
        press(pf::GamepadButton::kDpadRight);
        CHECK(low == doctest::Approx(21.0));
        press(pf::GamepadButton::kA); // poignée haute
        press(pf::GamepadButton::kDpadRight);
        CHECK(high == doctest::Approx(81.0));
        CHECK(low == doctest::Approx(21.0));
        press(pf::GamepadButton::kA); // retour à la poignée basse
        press(pf::GamepadButton::kDpadLeft);
        CHECK(low == doctest::Approx(20.0));
    }

    TEST_CASE("UI-09 no focus ring around a focused widget hidden since the last update")
    {
        UiHarness h;
        auto b = grid(h);
        useRingTheme(h);
        h.keys({ui::kKeyTab});
        REQUIRE(h.ui.focused() == b[0]);
        b[0]->setVisible(false); // masqué par une action différée, avant le dessin
        rd::DrawList list;
        h.ui.draw(list);
        CHECK(ringsOf(list).empty());
        CHECK_FALSE(b[0]->visibleInTree());
        CHECK(b[1]->visibleInTree());
    }
}
