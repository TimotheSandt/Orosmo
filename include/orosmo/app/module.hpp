// Modules et addons d'un projet, côté programme (M11, MOD-01 ; format et installation : docs/MODULES_AND_ADDONS.md).
//
// `"entry": "fog::registerModule"` dans le `module.json` d'un module nomme une fonction de cette forme :
//
//     orosmo::core::Result<> fog::registerModule(orosmo::app::ModuleContext &module)
//     {
//         auto feature = FogFeature::create(module.app().renderContext(), module.shaderPath("fog.comp"));
//         if (!feature) return std::unexpected(feature.error());
//         auto added = module.app().addSceneFeature(std::move(*feature));
//         return added ? orosmo::core::Result<>() : std::unexpected(added.error());
//     }
//
// `Application::create` l'appelle au démarrage, une fois, chaque module après ceux dont il dépend, avant le jeu : installer un addon
// suffit. `ApplicationSettings::manualModules` nomme ceux que le programme démarre lui-même (`Application::startModule`).
// Résultat rendu : kUnsupported (capacité absente du périphérique, règle 11) laisse le module de côté avec un avertissement, comme
// ceux qui en dépendent ; toute autre erreur arrête la création de l'application, avec le nom du module.
//
// Coût (MOD-10) : ces fonctions et les rappels ci-dessous sont appelés une fois, ou une fois par image, jamais par objet.
#pragma once

#include <orosmo/app/application.hpp>
#include <orosmo/core/error.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace oro
{
class Game;
} // namespace oro

namespace orosmo::app
{

// Reçu par la fonction d'entrée. Il vit autant que l'application : le module peut en garder l'adresse.
class ModuleContext
{
  public:
    ModuleContext(Application &app, std::string name, std::filesystem::path directory);
    ModuleContext(const ModuleContext &) = delete;
    ModuleContext &operator=(const ModuleContext &) = delete;

    // Tout le moteur : `renderContext()`, `addSceneFeature`, `scene()`, `world()`, `simulation()`... Seule la vue de l'interface attend
    // (`setView`, `views()`) : elle vient avec le jeu, après les modules ; un module la pose dans `onUpdate`.
    Application &app() const noexcept { return app_; }
    const std::string &name() const noexcept { return name_; }

    // Fichiers du module, copiés par la construction dans res/addons/<nom>/ : ceux des dossiers `shaders` et `resources` de son
    // manifeste. Un shader inclut ceux du moteur (`#include "frame_data.glsl"`, `#include "orosmo/noise.glsl"`).
    std::filesystem::path shaderPath(const std::filesystem::path &relative) const { return directory_ / "shader" / relative; }
    std::filesystem::path resourcePath(const std::filesystem::path &relative) const { return directory_ / "res" / relative; }

    // Rappels du module, à côté de ceux du programme (`Application::onUpdate`... n'en garde qu'un, laissé au jeu). À chaque image,
    // les modules passent dans l'ordre de leur démarrage, avant le programme ; à la fin, après lui et dans l'ordre inverse. Un nouvel
    // appel remplace le rappel précédent de ce module ; une fonction vide le retire.
    void onUpdate(UpdateCallback callback);
    void onRender(RenderCallback callback);
    void onExit(std::function<void(Application &)> callback);

    // API simple dans un addon (A169) : `M` dérive d'`oro::Monitor` et fait tout ce que fait une scène (`cube`, `model`, `pressed`,
    // `showView`...), à côté de la scène en cours (`currentScene()`) et pendant tout le jeu. Rien à écrire dans le jeu :
    //
    //     struct Pluie : oro::Monitor { void start() override { cube({.color = oro::Color::blue}); } };
    //     namespace pluie
    //     {
    //     orosmo::core::Result<> registerModule(orosmo::app::ModuleContext &module) { return module.addMonitor<Pluie>(); }
    //     }
    //
    // Un `M` qui se construit avec un `ModuleContext &` le reçoit (`resourcePath` de ses modèles et sons). Il démarre après les moniteurs
    // du jeu et avant la première scène, ou à l'image suivante si le jeu tourne déjà. Programme sans `oro::Game` : jamais démarré, avec
    // un avertissement. Défini dans simple.hpp (`#include <orosmo/orosmo.hpp>`).
    template <class M> core::Result<> addMonitor();

  private:
    friend class Application;
    friend class oro::Game;
    Application &app_;
    std::string name_;
    std::filesystem::path directory_;
    // Par pointeur partagé, comme ceux d'`Application` : un rappel peut se remplacer pendant son propre appel.
    std::shared_ptr<UpdateCallback> onUpdate_;
    std::shared_ptr<RenderCallback> onRender_;
    std::shared_ptr<std::function<void(Application &)>> onExit_;
    // Ce que le module ajoute au jeu de l'API simple, dans l'ordre ; `gameSeen_` : un `oro::Game` les prend.
    std::vector<std::function<void(oro::Game &)>> gameParts_;
    bool gameSeen_ = false;
    int unseenFrames_ = 0; // images passées sans lui : l'avertissement vient à la deuxième, une fois
};

// Module lié dans le programme : une ligne d'addons/addons.cpp, écrit par `orosmo addon`.
struct ModuleEntry
{
    const char *name;
    core::Result<> (*registerModule)(ModuleContext &);
    std::span<const char *const> dependencies{}; // modules de cette liste à démarrer avant lui
    // `"deviceFeatures": ["rayQuery"]` : comme `ApplicationSettings::hardwareRayTracing`. Lu avant la création du périphérique, donc avant
    // la fonction d'entrée, et même pour un module de `manualModules`.
    bool rayQuery = false;
};

// Modules du projet, dans l'ordre de démarrage. Vide sans addon.
std::span<const ModuleEntry> projectModules() noexcept;

namespace detail
{
// Appelée par addons.cpp avant `main` : le programme se compile et se lie de la même façon avec ou sans addon. `modules` doit
// vivre autant que le programme. Rend vrai (pour l'initialisation d'une constante).
bool setProjectModules(std::span<const ModuleEntry> modules) noexcept;
} // namespace detail

} // namespace orosmo::app
