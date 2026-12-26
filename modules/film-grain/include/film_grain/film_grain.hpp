// Grain de film par-dessus l'image de la scène (module « film-grain », docs/MODULES_AND_ADDONS.md).
//
// Installer le module suffit : le grain est là avec les réglages par défaut. Pour les choisir, une entité porte le composant :
//
//     auto type = app.world().componentType<film_grain::FilmGrain>(film_grain::kComponent);
//     app.world().add(entity, *type, {.intensity = 0.1f});
#pragma once

#include <orosmo/core/error.hpp>
#include <orosmo/core/reflection.hpp>

#include <tuple>

namespace orosmo::app
{
class ModuleContext;
}

namespace film_grain
{

inline constexpr const char *kComponent = "film_grain.FilmGrain";

struct FilmGrain
{
    float intensity = 0.2f; // 0 : aucun grain (aucune passe) ; 1 : de moitié plus sombre à moitié plus clair
    float size = 1.5f;      // taille d'un grain, en pixels de l'image de la scène
};

// Fonction d'entrée du module (`entry` de module.json).
orosmo::core::Result<> registerModule(orosmo::app::ModuleContext &module);

} // namespace film_grain

template <> struct orosmo::core::Reflect<film_grain::FilmGrain>
{
    static constexpr auto fields()
    {
        using G = film_grain::FilmGrain;
        return std::make_tuple(field("intensity", &G::intensity), field("size", &G::size));
    }
};
