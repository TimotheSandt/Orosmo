// Composants de rendu de la scène (A75.1, A73 point 3 ; A79 lot L13), définis par le MOTEUR et rendus par
// `SceneRenderSystem` (scene_render_system.hpp). Ils se placent sur une entité qui a un `scene::Transform` (position, rotation,
// échelle : partie monde calculée par `World::updateTransforms`).
//
// Comme tout composant d'un `scene::World`, ce sont des données trivialement copiables décrites par la réflexion : ils tiennent
// leurs ressources par `core::Handle<T>` (validation d'A79, choix 2), jamais par pointeur, et la poignée désigne un objet d'une
// `ResourcePool` (`SceneResources`). Ils se sauvegardent avec la scène, mais une poignée n'a de sens que pour la réserve qui l'a
// donnée, dans la même exécution (G351).
//
// Mode de dessin (A73 point 3) : propriété du composant, pas du code qui dessine.
//   - `MeshRenderer` : `kSingle` (un dessin par entité, `SceneRenderer::drawMesh`) ou `kInstanced` (toutes les entités du même
//     maillage en UN dessin instancié, `renderer::InstanceRenderer` ; `kCrowd` est lu comme `kInstanced`).
//   - `AnimatedModelComponent` : `kSingle` (le modèle et son lecteur, dessiné à la place de chaque entité) ou `kCrowd` (toutes les
//     entités du même modèle en une foule, `anim::CrowdRenderer`, chacune avec son clip et son temps ; `kInstanced` est lu comme
//     `kCrowd`).
#pragma once

#include <orosmo/core/math.hpp>
#include <orosmo/core/reflection.hpp>
#include <orosmo/core/resources.hpp>
#include <orosmo/renderer/glow_light.hpp>
#include <orosmo/renderer/light.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <string_view>
#include <tuple>

namespace orosmo::renderer
{
class Mesh;
}
namespace orosmo::anim
{
class AnimatedModel;
}

namespace orosmo::app
{

enum class DrawMode : std::uint8_t
{
    kSingle,    // un dessin par entité
    kInstanced, // maillages : un dessin instancié par maillage
    kCrowd,     // modèles animés : une foule par modèle
};

// M10 L7c-7 : ce que lit un objet qui contribue à l'éclairage précalculé (`MeshRenderer::receiveGI`, Unity : « Receive Global
// Illumination »).
enum class ReceiveGI : std::uint8_t
{
    kLightmaps,   // sa lightmap cuite (défaut)
    kLightProbes, // la grille de sondes (il cache et renvoie quand même la lumière à la cuisson)
};
inline constexpr std::uint32_t kNoLightmap = 0xFFFFFFFFu; // `MeshRenderer::lightmapIndex` : pas de lightmap

// Maillage dessiné à la transformation de l'entité. `kInstanced` : maillage à la disposition colorée (`MeshLayout::kColored`,
// programme `mesh_instanced.vert` + `mesh.frag`, ou `Mesh::instancedProgram`) ; un maillage qui porte un matériau PBR est dessiné en
// `kSingle` (G352). API-26 : les formes de l'API simple (`oro::Scene::cube`...) sont des maillages unité en `kInstanced`.
struct MeshRenderer
{
    core::Handle<renderer::Mesh> mesh{};
    DrawMode mode = DrawMode::kSingle;
    bool visible = true;
    bool castShadows = false; // caster mobile du plugin d'ombres de l'application (s'il y en a un)
    // Ne bouge pas : son ombre reste dans le cache des lumières `shadowCached` (la déplacer reste permis, le cache est refait).
    // Le caster est par maillage : toutes les entités qui le partagent suivent le choix de la dernière.
    bool staticShadow = false;
    // Valide : l'ombre est projetée par ce modèle (maillage simplifié), posé à la transformation de l'entité, à la place du
    // maillage ci-dessus. Il doit vivre dans la réserve et n'être donné qu'à UNE entité (la dernière transformation l'emporte).
    core::Handle<anim::AnimatedModel> shadowModel{};
    // > 0 : ombre dédiée (`ShadowFeature::setCasterDedicated`), cadrée sur la sphère de centre `dedicatedCenter` et de ce rayon,
    // dans le repère de l'entité. Le maillage ne doit être donné qu'à UNE entité.
    core::Vec3 dedicatedCenter{0.0f};
    float dedicatedRadius = 0.0f;
    // API-24 : reçoit les ombres du plugin d'ombres (défaut : oui). Par entité, même si le maillage est partagé
    // (`Mesh::setReceivesShadows` avant chaque dessin ; instance : `renderer::setReceivesShadows`). Ne change pas `castShadows`.
    bool receiveShadows = true;
    // API-26 : taille propre du dessin, appliquée au maillage AVANT la transformation de l'entité (ni les enfants ni `Transform`
    // ne la voient) : un maillage unité partagé dessine des formes de tailles différentes. Ombre comprise ; pas la sphère d'une
    // ombre dédiée ni le modèle d'ombre (`shadowModel`), donnés dans le repère de l'entité.
    core::Vec3 size{1.0f};
    // API-26 : couleur de l'instance (`kInstanced`), multipliée à celle des sommets ; sans effet en `kSingle`.
    core::Vec4 color{1.0f};
    // API-40 : lueur du dessin (`renderer::Mesh::setGlow`) : rgb, émission linéaire (couleur × force) ajoutée à la couleur ; w > 0,
    // elle remplace l'émission d'un matériau PBR. `kSingle` seulement (un dessin instancié n'en a pas : G861). Défaut : aucune.
    core::Vec4 glow{0.0f};
    // M10 L3 : rugosité et métal vus des réflexions écran (`renderer::Mesh::setSurface`, AOV matériau des programmes par défaut)
    // ; rugosité < 0 : non réglés (0,5 ; 0, comme avant). `kSingle` seulement ; sans effet sur un matériau PBR (qui a les siens).
    float roughness = -1.0f;
    float metallic = 0.0f;
    // M10 L5 (REN-43) : sa lueur (`glow`, ou l'émission de son matériau PBR quand `glow.w` est nul) éclaire aussi les autres
    // objets, par des lumières refaites à chaque image (`renderer::glowLights`, dans le budget de `SceneRenderSystem`), sans ombre.
    // `emissiveShape` : la forme qu'elles imitent, dans le repère du maillage (taille propre comprise) ; `kAuto` : d'après sa boîte et
    // son aire. `kSingle` et visible seulement, comme `glow`. Défaut : non (image inchangée).
    bool emissiveLighting = false;
    renderer::GlowShape emissiveShape = renderer::GlowShape::kAuto;
    // M10 L7c-7 (REN-16) : lightmaps, noms d'Unity (« Contribute Global Illumination », « Receive Global Illumination », « Scale In
    // Lightmap ») et d'Unreal (« Overridden Light Map Res »). `contributeGI` : l'objet est vu par la cuisson de
    // `Application::bakeLighting` (il cache et renvoie la lumière) ; il doit être `kSingle`, visible, et son maillage avoir une
    // géométrie gardée (`Application::addMesh` d'un `MeshBuilder` avec UV2), sinon il est ignoré (journal). Avec `receiveGI` =
    // kLightmaps, il reçoit sa lightmap (UV2 requises) ; kLightProbes : il lit la grille de sondes comme un objet dynamique.
    // `lightmapScale` multiplie la densité de texels, `lightmapResolution` > 0 impose le côté de son carré (texels). Défauts : rien
    // de cuit, image d'avant.
    bool contributeGI = false;
    ReceiveGI receiveGI = ReceiveGI::kLightmaps;
    float lightmapScale = 1.0f;
    std::uint32_t lightmapResolution = 0;
    // Écrit par l'application (`Application::loadBakedLighting`) : place de l'objet dans les lightmaps chargées, lue à chaque dessin
    // (`LightmapFeature::assign`) ; kNoLightmap : aucune. État d'exécution, pas une donnée du jeu (ni réfléchi ni sauvegardé).
    std::uint32_t lightmapIndex = kNoLightmap;
};

// Lumière. Position : celle de l'entité (Transform monde) ; `direction` (sens de PROPAGATION, comme les fabriques d'A75.10) est
// tournée par la rotation monde de l'entité. Ambiante : `color` × `intensity`, la dernière entité ambiante l'emporte.
struct LightComponent
{
    renderer::LightType type = renderer::LightType::kDirectional;
    core::Vec3 color{1.0f};
    float intensity = 1.0f;
    core::Vec3 direction{0.0f, -1.0f, 0.0f};
    float range = 10.0f;             // ponctuelle, projecteur (m) ; infinie : sans atténuation
    float outerAngleDegrees = 30.0f; // projecteur
    float innerAngleDegrees = 25.0f;
    // REN-42 : lumières de surface (kRect, kDisk). Rectangle `width` × `height` (m), largeur selon `widthAxis` (tourné par
    // l'entité, rendu perpendiculaire à `direction`) ; disque de diamètre `width`. `twoSided` : éclaire des deux côtés.
    float width = 1.0f;
    float height = 1.0f;
    core::Vec3 widthAxis{1.0f, 0.0f, 0.0f};
    bool twoSided = false;
    bool castShadows = false; // `ShadowMode::kDynamic` (ombres de l'application activées)
    bool shadowCached = false;           // `ShadowMode::kCached` : casters fixes gardés en cache
    std::uint32_t shadowResolution = 0;  // résolution maximale de ses ombres (0 : celle des réglages)
    std::int32_t shadowPriority = 0;     // plus grand : servi d'abord (atlas et budget)
    // Deux résolutions : casters fixes gardés dans une image (`shadowResolution`), mobiles redessinés dans une autre.
    bool shadowSplit = false;
    std::uint32_t shadowMovingResolution = 0; // 0 : celle des réglages
    // M10 L4 : taille de la source pour les ombres douces (PCSS), noms d'Unreal : rayon (m) d'une ponctuelle, d'un projecteur ou d'une
    // lumière de surface ; diamètre apparent (degrés) du soleil. Négatif : par défaut (`renderer::pcssSourceRadius`) ; 0 : nette.
    float sourceRadius = -1.0f;
    float sourceAngle = -1.0f;
    // API-40 : interrupteur. Faux : la lumière n'éclaire plus et ne projette plus d'ombre (elle n'est pas envoyée au
    // `LightManager` : ni vue d'ombre, ni place dans l'atlas, ni rang dans les priorités) ; ses autres champs restent tels quels.
    bool enabled = true;
    // M10 L7 (REN-16) : part dans l'éclairage précalculé (noms d'Unity) : kNone « realtime » (mobilité Dynamic, rien de cuit,
    // défaut) ; kIndirect « mixed » (Stationary : rebonds cuits, direct et ombre en temps réel) ; kFull « baked » (Static en
    // `ShadowMode::kBaked` : tout cuit, ni lumière ni ombre en temps réel une fois les données chargées ; `castShadows` ignoré).
    renderer::LightBakeRole lightMode = renderer::LightBakeRole::kNone;
    // M10 L7d : la lumière suit un chemin cuit (keyframed bake, `Application::bakeLighting` avec un `BakedLightPath`) : Baked ou
    // Mixed, elle bouge sans avertissement de mobilité (`renderer::Light::bakedPath`). Défaut : non.
    bool bakedPath = false;
};

// Caméra : position de l'entité ; `forward` et `up` tournés par sa rotation monde. La première caméra `active` (ordre dense du
// stockage) remplace, à chaque image, la caméra de l'application (`Application::camera`).
struct CameraComponent
{
    float fovDegrees = 60.0f;
    float nearPlane = 0.1f;
    float farPlane = 1000.0f; // fini : une scène se sauvegarde en JSON, sans réel infini
    core::Vec3 forward{0.0f, 0.0f, -1.0f};
    core::Vec3 up{0.0f, 1.0f, 0.0f};
    bool active = true;
};

// Modèle animé (`anim::AnimatedModel` de la réserve). `kSingle` : le lecteur du modèle (`play`, `crossFade`) avance d'un delta
// d'image par image (une fois par modèle, même s'il est dessiné par plusieurs entités) ; `clip` et `time` ne servent pas.
// `kCrowd` : chaque entité joue le clip d'indice `clip` (`AnimatedModel::clips()`) au temps `time` (secondes, bouclé), que la
// logique du jeu fait avancer ; le rendu ne fait que les lire.
struct AnimatedModelComponent
{
    core::Handle<anim::AnimatedModel> model{};
    DrawMode mode = DrawMode::kSingle;
    std::uint32_t clip = 0;
    float time = 0.0f;
    bool visible = true;
    bool castShadows = false;
    core::Handle<anim::AnimatedModel> shadowModel{}; // comme `MeshRenderer::shadowModel` (`kSingle` seulement)
    core::Vec3 dedicatedCenter{0.0f};                // comme `MeshRenderer` : ombre dédiée si `dedicatedRadius` > 0
    float dedicatedRadius = 0.0f;
    bool receiveShadows = true; // comme `MeshRenderer` ; `kCrowd` : une foule reçoit toujours (G671)
    // API-40 : comme `MeshRenderer::glow`, posé sur chaque maillage du modèle à chaque dessin (w > 0 : remplace l'émission de ses
    // matériaux ; 0 : ils gardent la leur). `kSingle` seulement (une foule garde l'émission de ses matériaux : G861).
    core::Vec4 glow{0.0f};
    // M10 L5 (REN-43) : comme `MeshRenderer::emissiveLighting` : un seul maillage qui émet donne la forme de sa boîte (`kAuto`), plusieurs
    // une ponctuelle au centre de leurs boîtes, de leur aire et de leur émission moyenne. `kSingle` seulement.
    bool emissiveLighting = false;
    // M10 L7c-8 (REN-16) : lightmaps d'un modèle, comme `MeshRenderer` (mêmes noms, mêmes défauts : rien de cuit, image d'avant).
    // `contributeGI` : chaque dessin du modèle (nœud × primitive) est vu par la cuisson, à sa place (entité × nœud), avec la
    // couleur moyenne de son matériau ; le modèle doit être `kSingle`, visible et statique (ni skin ni animation), sinon il est
    // ignoré (journal). Avec `receiveGI` = kLightmaps, chaque dessin dont la primitive a des UV2 dans [0, 1]² (TEXCOORD_1 du
    // fichier, ou `assets::generateModelLightmapUvs`) reçoit sa lightmap : une place par (entité, dessin) ; les autres dessins
    // cachent et renvoient la lumière sans rien recevoir. `lightmapScale` et `lightmapResolution` valent pour chaque dessin.
    // Les places sont gardées par le système (`SceneRenderSystem::setModelLightmaps`), pas par le composant.
    bool contributeGI = false;
    ReceiveGI receiveGI = ReceiveGI::kLightmaps;
    float lightmapScale = 1.0f;
    std::uint32_t lightmapResolution = 0;
};

// Noms d'enregistrement dans le `scene::World` (registerRenderComponents).
inline constexpr std::string_view kMeshRendererName = "MeshRenderer";
inline constexpr std::string_view kLightComponentName = "Light";
inline constexpr std::string_view kCameraComponentName = "Camera";
inline constexpr std::string_view kAnimatedModelComponentName = "AnimatedModel";

} // namespace orosmo::app

// ── Réflexion (champs sauvegardés, inspecteur) ─────────────────────────────────

template <typename T> struct orosmo::core::Reflect<orosmo::core::Handle<T>>
{
    static constexpr auto fields()
    {
        using H = orosmo::core::Handle<T>;
        return std::make_tuple(field("index", &H::index), field("generation", &H::generation));
    }
};

template <> struct orosmo::core::EnumNames<orosmo::app::DrawMode>
{
    static constexpr std::array<const char *, 3> names{"single", "instanced", "crowd"};
};

template <> struct orosmo::core::EnumNames<orosmo::renderer::GlowShape>
{
    static constexpr std::array<const char *, 6> names{"auto", "plane", "disk", "box", "sphere", "point"};
};

template <> struct orosmo::core::EnumNames<orosmo::app::ReceiveGI>
{
    static constexpr std::array<const char *, 2> names{"lightmaps", "lightProbes"};
};

template <> struct orosmo::core::EnumNames<orosmo::renderer::LightBakeRole>
{
    static constexpr std::array<const char *, 3> names{"realtime", "mixed", "baked"};
};

template <> struct orosmo::core::EnumNames<orosmo::renderer::LightType>
{
    static constexpr std::array<const char *, 7> names{"none", "ambient", "directional", "point", "spot", "rect", "disk"};
};

template <> struct orosmo::core::Reflect<orosmo::app::MeshRenderer>
{
    static constexpr int kVersion = 1;
    static constexpr auto fields()
    {
        using T = orosmo::app::MeshRenderer;
        return std::make_tuple(field("mesh", &T::mesh), field("mode", &T::mode), field("visible", &T::visible),
                               field("castShadows", &T::castShadows), field("staticShadow", &T::staticShadow),
                               field("shadowModel", &T::shadowModel), field("dedicatedCenter", &T::dedicatedCenter),
                               field("dedicatedRadius", &T::dedicatedRadius), field("receiveShadows", &T::receiveShadows),
                               field("size", &T::size), field("color", &T::color), field("glow", &T::glow),
                               field("emissiveLighting", &T::emissiveLighting, {}, "its glow lights the other objects"),
                               field("emissiveShape", &T::emissiveShape),
                               field("contributeGI", &T::contributeGI, {}, "seen by the bake of the lightmaps"),
                               field("receiveGI", &T::receiveGI, {}, "lightmaps or lightProbes"),
                               field("lightmapScale", &T::lightmapScale, range(0.0, 1e6), "density of its lightmap (times)"),
                               field("lightmapResolution", &T::lightmapResolution, {}, "side of its lightmap (texels) ; 0 : from its area"));
    }
};

template <> struct orosmo::core::Reflect<orosmo::app::LightComponent>
{
    static constexpr int kVersion = 1;
    static constexpr auto fields()
    {
        using T = orosmo::app::LightComponent;
        return std::make_tuple(field("type", &T::type), field("color", &T::color), field("intensity", &T::intensity, range(0.0, 1e6)),
                               field("direction", &T::direction, {}, "propagation direction, rotated by the entity"),
                               field("range", &T::range), field("outerAngleDegrees", &T::outerAngleDegrees, range(0.0, 180.0)),
                               field("innerAngleDegrees", &T::innerAngleDegrees, range(0.0, 180.0)),
                               field("width", &T::width, range(0.0, 1e6), "area light (m) ; a disk's diameter"),
                               field("height", &T::height, range(0.0, 1e6), "rect light (m)"),
                               field("widthAxis", &T::widthAxis, {}, "rect light, rotated by the entity"),
                               field("twoSided", &T::twoSided), field("castShadows", &T::castShadows), field("shadowCached", &T::shadowCached),
                               field("shadowResolution", &T::shadowResolution), field("shadowPriority", &T::shadowPriority),
                               field("shadowSplit", &T::shadowSplit), field("shadowMovingResolution", &T::shadowMovingResolution),
                               field("sourceRadius", &T::sourceRadius, {}, "soft shadows : radius of the light (m) ; < 0 : default"),
                               field("sourceAngle", &T::sourceAngle, {}, "soft shadows : apparent diameter of the sun (degrees) ; < 0 : default"),
                               field("enabled", &T::enabled),
                               field("lightMode", &T::lightMode, {}, "baked lighting : realtime, mixed (bounces baked) or baked"),
                               field("bakedPath", &T::bakedPath, {}, "follows a baked path (keyframed bake) : moves without warnings"));
    }
};

template <> struct orosmo::core::Reflect<orosmo::app::CameraComponent>
{
    static constexpr int kVersion = 1;
    static constexpr auto fields()
    {
        using T = orosmo::app::CameraComponent;
        return std::make_tuple(field("fovDegrees", &T::fovDegrees, range(1.0, 179.0)), field("nearPlane", &T::nearPlane),
                               field("farPlane", &T::farPlane), field("forward", &T::forward), field("up", &T::up),
                               field("active", &T::active));
    }
};

template <> struct orosmo::core::Reflect<orosmo::app::AnimatedModelComponent>
{
    static constexpr int kVersion = 1;
    static constexpr auto fields()
    {
        using T = orosmo::app::AnimatedModelComponent;
        return std::make_tuple(field("model", &T::model), field("mode", &T::mode), field("clip", &T::clip), field("time", &T::time),
                               field("visible", &T::visible), field("castShadows", &T::castShadows), field("shadowModel", &T::shadowModel),
                               field("dedicatedCenter", &T::dedicatedCenter), field("dedicatedRadius", &T::dedicatedRadius),
                               field("receiveShadows", &T::receiveShadows), field("glow", &T::glow),
                               field("emissiveLighting", &T::emissiveLighting, {}, "its glow lights the other objects"),
                               field("contributeGI", &T::contributeGI, {}, "seen by the bake of the lightmaps (static models)"),
                               field("receiveGI", &T::receiveGI, {}, "lightmaps or lightProbes"),
                               field("lightmapScale", &T::lightmapScale, range(0.0, 1e6), "density of its lightmaps (times)"),
                               field("lightmapResolution", &T::lightmapResolution, {}, "side of the lightmap of each of its draws (texels) ; 0 : from its area"));
    }
};
