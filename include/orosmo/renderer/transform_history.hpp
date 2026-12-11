// REN-21 : historique des transformations pour les vecteurs de mouvement (AOV kMotion), sans dépendance graphique. Partagé par
// `Mesh` (un suivi par emplacement d'historique), `ObjectSet` (un suivi par objet) et les objets instanciés de l'application
// (M10 bis L10, G169) : un objet instancié a le même « modèle précédent » qu'un maillage identique dessiné seul.
#pragma once

#include <glm/glm.hpp>

#include <cstdint>

namespace orosmo::renderer
{

// Historique d'une image (REN-21) : `frame` = numéro de l'image (0 : pas d'historique, le modèle précédent est le courant),
// `previousOrigin` = origine du rendu relatif à la caméra de l'image précédente. `SceneRenderer::motionHistory()` le donne.
struct TransformHistory
{
    std::uint64_t frame = 0;
    glm::vec3 previousOrigin{0.0f};
};

// Suivi d'UN objet d'une image à l'autre. `advance(world, frame)` à chaque dessin de l'image `frame` (non nul) : au premier appel
// d'une nouvelle image, le modèle précédent devient le dernier vu SI cette image suit directement la dernière où l'objet a été
// vu ; sinon (objet non dessiné, suivi interrompu) le modèle courant sert de repli : aucun faux mouvement. Plusieurs appels dans
// la même image ne changent pas `previousWorld` (le dernier `world` de l'image sera le « précédent » de la suivante).
struct TransformTrack
{
    glm::mat4 previousWorld{1.0f}; // modèle (monde) de l'image précédente
    glm::mat4 lastWorld{1.0f};     // modèle (monde) vu au dernier `advance`
    bool hasLastWorld = false;
    std::uint64_t lastFrame = 0;

    // Vrai si l'image a changé (le « précédent » a été recalculé, même pour un objet immobile).
    bool advance(const glm::mat4 &world, std::uint64_t frame) noexcept
    {
        bool newFrame = false;
        if (frame != lastFrame)
        {
            previousWorld = hasLastWorld && frame == lastFrame + 1 ? lastWorld : world;
            lastFrame = frame;
            newFrame = true;
        }
        lastWorld = world;
        hasLastWorld = true;
        return newFrame;
    }
};

} // namespace orosmo::renderer
