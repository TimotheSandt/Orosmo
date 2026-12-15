// M10 L7 (REN-16) : éclairage précalculé par sondes cuites. Réutilise l'éclairage global de L6 (`GiFeature`, probe_volume.hpp) :
// la cuisson fait converger la grille d'irradiance et les sondes de reflet d'une scène, hors ligne (sans fenêtre), avec assez de
// passes pour les rebonds, ajoute le direct des lumières `Baked` dans la grille, puis écrit un fichier. Le chargement renvoie ces
// données au GPU sans aucune capture (ni compute) et éteint les lumières `Baked` en temps réel : leur apport n'est plus que dans
// les données cuites.
//
// Noms des logiciels 3D : « Baked » d'Unity (`Light.lightmapBakeType`, « Generate Lighting », « Lighting Data Asset »), « Static »
// et « Build Lighting » d'Unreal, « Bake » de Godot (LightmapGI) et de Blender (Irradiance Volume, « Bake Light Caches »).
//
// Lumières (rôle `lightBakeRole`, shadows.hpp) :
//   - Baked (`ShadowMode::kBaked` sur une lumière Static ou Stationary) : direct et rebonds cuits ; une fois les données chargées,
//     ni éclairage ni ombre en temps réel (aucun coût par pixel, aucune vue d'ombre) ;
//   - Mixed (Static ou Stationary, autre mode d'ombre) : rebonds cuits, direct et ombre en temps réel ;
//   - Realtime (Dynamic) : rien de cuit (elle n'éclaire pas les captures de la cuisson), tout en temps réel.
//
// Le direct d'une lumière Baked est ajouté à chaque sonde (lobe en harmoniques sphériques, même convention que mesh.frag :
// une surface blanche face à la lumière reçoit couleur × intensité × atténuation), caché par la visibilité de la sonde (moments
// de distance, test de Chebyshev) : une lumière derrière un mur épais n'éclaire pas la sonde. Résolution : celle de la grille
// (basse fréquence, pas d'ombre nette ; les lightmaps, textures d'éclairage par UV2, restent à faire : G970).
//
// Déterminisme (règle 9) : ordre fixe des sondes et des passes, sans hystérésis, sans horloge ni hasard ; deux cuissons d'une même
// scène sur un même GPU donnent les mêmes données (testé) ; d'un GPU à l'autre, à la précision flottante près (G972).
#pragma once

#include "orosmo/core/error.hpp"
#include "orosmo/renderer/gi_feature.hpp"
#include "orosmo/renderer/light.hpp"
#include "orosmo/renderer/lightmap.hpp"
#include "orosmo/renderer/probe_volume.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace orosmo::renderer
{

// Données cuites d'une scène : la grille (si la scène en a une), ses sondes de reflet (kMaxReflectionProbes au plus, même taille)
// et, depuis M10 L7c-6, ses lightmaps (lightmap.hpp : pages RGBA16F, place de chaque objet, empreinte de la scène). M10 bis L12 :
// les volumes manuels suivants (`additionalVolumes`, dans l'ordre d'ajout, kMaxGiVolumes − 1 au plus, seulement avec `volume`).
struct BakedLighting
{
    std::optional<IrradianceVolumeData> volume; // premier volume manuel
    std::vector<ReflectionProbeData> reflections;
    std::optional<LightmapData> lightmaps;
    std::vector<IrradianceVolumeData> additionalVolumes; // M10 bis L12 : volumes manuels suivants

    bool empty() const noexcept { return !volume && reflections.empty() && !lightmaps; }
    // M10 bis L12 : tous les volumes, dans l'ordre (le premier, puis les suivants).
    std::vector<IrradianceVolumeData> volumes() const;
    std::size_t volumeCount() const noexcept { return (volume ? 1u : 0u) + additionalVolumes.size(); }
    // Grilles cohérentes (au plus kMaxGiVolumes, les suivantes seulement avec la première, kMaxIrradianceProbes sondes en tout), au
    // plus kMaxReflectionProbes sondes de reflet, cohérentes et de même taille et mêmes niveaux, lightmaps cohérentes
    // (`LightmapData::consistent`).
    bool consistent() const noexcept;
};

// Format « OGBL » version 2 (M10 L7c-6, petit-boutiste) : conteneur à sections de core/container.hpp (CRC-32 de l'en-tête, de la
// table et de chaque section, taille du fichier, `minReader` = 2), magic « OGBL » suivi de l'entier 2 (là où la version 1 écrit
// sa version : un lecteur de la version 1 répond kVersionMismatch). Sections, dans cet ordre :
//   - « OGIV » (0 à kMaxGiVolumes, M10 bis L12) : les grilles dans l'ordre d'ajout (`volume` puis `additionalVolumes`), chacune au
//     format « OGIV » v1 de probe_volume.hpp (inchangé). Un fichier à une grille est le même qu'avant L12 (mêmes octets) ; un
//     moteur d'avant L12 refuse un fichier à plusieurs grilles (kParse, « two irradiance volumes ») ;
//   - « OGIR » (0 à kMaxReflectionProbes) : une sonde de reflet chacune, au format « OGIR » v1 (inchangé) ;
//   - « LMPG » (une par page de lightmap) : u32 côté, u32 format (1 = RGBA16F), puis côté² × 4 demi-flottants, ligne 0 = v nul ;
//   - « LMOB » (avec les pages) : u32 nombre d'objets, puis par objet u32 page et 4 f32 `scaleOffset` ;
//   - « SCNH » (avec les pages) : u32 nombre d'objets, puis par objet l'empreinte `LightmapObjectFingerprint` : u64 géométrie,
//     u32 sommets, u32 index, 16 f32 transformation (par colonnes), f32 échelle, u32 résolution.
// « LMDR » (lightmaps directionnelles) est réservée et pas écrite (A138). Une section inconnue est ignorée si elle est marquée
// optionnelle (`core::kSectionOptional`), refusée sinon (kUnsupported). Écriture déterministe : mêmes données, mêmes octets.
//
// Version 1 (M10 L7, toujours lue) : « OGBL », version, présence de la grille, nombre de sondes de reflet, puis chaque bloc précédé
// de sa taille (64 bits) : la grille puis chaque sonde de reflet. Pas de lightmaps, pas de CRC.
//
// Décodage : kParse pour un fichier tronqué, abîmé (CRC) ou incohérent, kVersionMismatch pour une version plus récente,
// kUnsupported pour une section obligatoire inconnue ou un format de page inconnu.
std::vector<std::byte> encodeBakedLighting(const BakedLighting &data);
// Ancien format (version 1), sans les lightmaps ni les grilles suivantes (M10 bis L12 : seulement `volume`) : pour relire avec un
// moteur d'avant L7c-6 et pour les tests de compatibilité.
std::vector<std::byte> encodeBakedLightingV1(const BakedLighting &data);
core::Result<BakedLighting> decodeBakedLighting(std::span<const std::byte> bytes);
// kInvalidArgument pour des données incohérentes ou vides ; kIo si le fichier ne s'écrit pas. Lecture : kNotFound sans fichier.
core::Result<> saveBakedLighting(const std::filesystem::path &path, const BakedLighting &data);
core::Result<BakedLighting> loadBakedLighting(const std::filesystem::path &path);

// Direct de `light` ajouté aux sondes valides de la grille (cuisson d'une lumière Baked). Directionnelle, ponctuelle, projecteur,
// rectangle et disque (facteur de forme au centre de la sonde) ; ambiante et vide : rien (l'ambiante est déjà le ciel des
// captures). Une sonde cachée de la lumière (Chebyshev sur ses moments de distance, à la distance de la lumière bornée à 98 % de
// la distance maximale gardée) n'en reçoit rien ; une directionnelle est vue d'une sonde qui ne touche rien dans sa direction.
void addDirectLight(IrradianceVolumeData &data, const Light &light);

// Réglages de la cuisson (`GiBake`).
struct GiBakeSettings
{
    std::uint32_t bounces = 4;            // passes complètes de la grille (1 à 64) : chacune ajoute un rebond de lumière
    std::uint32_t captureResolution = 32; // côté d'une face capturée (4 à 64) : plus fin que le temps réel, fait une seule fois
    std::uint32_t probesPerFrame = kMaxGiProbesPerFrame; // sondes capturées par image (1 à kMaxGiProbesPerFrame)
    // M10 L7d : grille remise à vide au début (`IrradianceVolumeData::empty`) : la cuisson ne dépend pas de la grille d'avant (le
    // keyframed bake cuit ses keyframes l'une après l'autre). Faux par défaut : la cuisson d'une scène part de la grille du moment,
    // comme en L7.
    bool startEmpty = false;
};

// Cuisson hors ligne, pilotée image par image par l'appelant (l'application, un test) :
//
//     auto bake = GiBake::begin(gi, lights, {.bounces = 4});   // la grille et les sondes de reflet de la scène sont posées
//     while (!bake->update()) renderFrame();                   // images de la scène, sans fenêtre de préférence
//     auto data = bake->finish();                              // lu sur le GPU, direct des lumières Baked ajouté
//     saveBakedLighting("scene.oglight", *data);
//
// `begin` règle le plugin (captures à chaque image, sans hystérésis, `captureResolution`, sondes de reflet coupées, M10 bis L12 :
// cascades coupées, tous les volumes manuels cuits ensemble, tour à tour), recapture tout et met les lumières en cuisson
// (`BakedLightingState::kBaking` : seules les Static et Stationary éclairent les captures). Phase 1 : `bounces` passes de la grille ; phase
// 2 : chaque sonde de reflet capturée une fois, la grille convergée. `finish` (ou la destruction) rend au plugin ses réglages et aux
// lumières leur état d'avant.
class GiBake
{
  public:
    // kUnsupported : plugin sans capture (pas de compute) ; kInvalidArgument : ni grille ni sonde de reflet, réglages hors bornes.
    static core::Result<GiBake> begin(GiFeature &gi, LightManager &lights, const GiBakeSettings &settings = {});
    GiBake(GiBake &&other) noexcept;
    GiBake &operator=(GiBake &&) = delete;
    GiBake(const GiBake &) = delete;
    GiBake &operator=(const GiBake &) = delete;
    ~GiBake();

    // À appeler après chaque image rendue (ou plus souvent : lit les compteurs cumulés du plugin). Vrai : tout est capturé.
    bool update();
    bool done() const noexcept { return phase_ == Phase::kDone; }
    // Images prévues au total (estimation de départ, une image capture `probesPerFrame` sondes et une sonde de reflet).
    std::uint32_t plannedFrames() const noexcept { return plannedFrames_; }
    // Lecture (attend le GPU), direct des lumières Baked ajouté à la grille, réglages rendus. kBusy si `update` n'a pas fini.
    core::Result<BakedLighting> finish();

  private:
    enum class Phase : std::uint8_t
    {
        kVolume,
        kReflections,
        kDone,
        kFinished,
    };
    GiBake(GiFeature &gi, LightManager &lights) noexcept : gi_(&gi), lights_(&lights) {}
    void restore() noexcept;
    core::Result<> startReflections();

    GiFeature *gi_ = nullptr;
    LightManager *lights_ = nullptr;
    GiSettings saved_{};
    GiCascadeSettings savedCascades_{}; // M10 bis L12 : cascades coupées pendant la cuisson
    bool savedEnabled_ = true;
    BakedLightingState savedState_ = BakedLightingState::kNone;
    Phase phase_ = Phase::kVolume;
    std::uint64_t probeTarget_ = 0;      // `GiStats::probeUpdates` à atteindre (phase 1)
    std::uint64_t reflectionTarget_ = 0; // `GiStats::reflectionUpdates` à atteindre (phase 2)
    std::uint32_t plannedFrames_ = 0;
};

// Chargement : grilles (M10 bis L12 : toutes, à la place des volumes manuels du plugin) et sondes de reflet renvoyées au plugin sans
// capture (`dynamicUpdates` faux ; pas de compute nécessaire),
// sondes de reflet de `data` ajoutées (celles déjà posées sont gardées : à retirer avant si besoin), taille des reflets du plugin
// réglée sur celle des données. `lights` (facultatif) passe en `BakedLightingState::kLoaded` : les lumières Baked n'éclairent plus
// en temps réel. Rend les identifiants des sondes de reflet ajoutées. kInvalidArgument : données incohérentes ; kOutOfRange : plus
// de place pour les sondes de reflet.
core::Result<std::vector<GiFeature::ReflectionProbeId>> applyBakedLighting(GiFeature &gi, LightManager *lights, const BakedLighting &data);

// ── M10 L7d : keyframed bake d'une lumière sur un chemin connu ──────────────────────────────────────────────────────────
//
// Une lumière Baked ou Mixed dont le mouvement est connu (même chemin à chaque fois, aller-retour possible) est cuite à N positions
// du chemin (keyframes, t = k / (N - 1)), un fichier « OGBL » v1 complet par keyframe (`bakedKeyframePath` : salle.k0.oglight…),
// les autres lumières restant fixes. Au jeu, les deux keyframes voisines de la position t ∈ [0, 1] de la lumière sur son chemin
// sont mélangées (blend linéaire des harmoniques sphériques des sondes et des texels des sondes de reflet) sur le processeur, puis
// renvoyées au plugin (`updateBakedLighting`) : ni `GiFeature` ni gi.glsl ne changent, aucune passe GPU de plus.
//
// Pourquoi des grilles complètes et non « partie fixe + apport de la lumière seule » : la cuisson est linéaire en la lumière, donc
// lerp(fixe + kᵢ, fixe + kᵢ₊₁, f) = fixe + lerp(kᵢ, kᵢ₊₁, f) : même résultat pour une lumière sur un chemin, sans cuisson à part
// de la partie fixe (ciel, émissifs, ambiante, qu'il faudrait retirer des captures). Contrepartie : N grilles complètes sur le
// disque, et une seule lumière sur un chemin par scène (G1045).
//
// La position et la visibilité des sondes (état, moments de distance) ne dépendent que de la géométrie : celles de la keyframe la
// plus proche sont gardées. À t = k / (N - 1) exactement, les données sont celles de la keyframe k, octet pour octet.
inline constexpr std::uint32_t kMaxBakedKeyframes = 64;

// Keyframes voisines de t (borné à [0, 1], NaN : 0) : `first` et `second` = `first + 1`, `weight` celui de la seconde (0 à 1).
struct KeyframeBlend
{
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    float weight = 0.0f;
};
// `keyframes` : 2 à kMaxBakedKeyframes (sinon : {0, 0, 0}).
KeyframeBlend keyframeBlend(float t, std::uint32_t keyframes) noexcept;

// Fichier de la keyframe k : « salle.oglight » → « salle.k0.oglight » (sans extension : « salle.k0 »).
std::filesystem::path bakedKeyframePath(const std::filesystem::path &file, std::uint32_t keyframe);

// Deux données cuites de la même scène : mêmes grilles (boîte, pas ; M10 bis L12 : toutes) ou aucune, mêmes sondes de reflet
// (description, taille, niveaux).
bool compatibleBakedLighting(const BakedLighting &a, const BakedLighting &b) noexcept;

// `out` = a × (1 − weight) + b × weight : harmoniques sphériques des sondes et texels des sondes de reflet (demi-flottants) ;
// état et visibilité de la plus proche (weight < 0,5 : a). `weight` borné à [0, 1] ; à 0 ou 1, la keyframe exacte. `out` est
// réutilisé (pas d'allocation d'une image à l'autre). kInvalidArgument : données incompatibles ou incohérentes.
core::Result<> blendBakedLighting(const BakedLighting &a, const BakedLighting &b, float weight, BakedLighting &out);

// Les `keyframes` fichiers de `file` (`bakedKeyframePath`), compatibles entre eux. kInvalidArgument : moins de 2 ou plus de
// kMaxBakedKeyframes ; kNotFound : un fichier manque (son nom est dans le message) ; kInvalidArgument : keyframes incompatibles.
core::Result<std::vector<BakedLighting>> loadBakedLightingKeyframes(const std::filesystem::path &file, std::uint32_t keyframes);

// Données déjà appliquées (`applyBakedLighting`) renvoyées au plugin : grille et sondes de reflet `reflections` (dans l'ordre de
// `data.reflections`), sans en ajouter. kInvalidArgument : nombre de sondes différent ; erreurs de `GiFeature` (sonde retirée).
core::Result<> updateBakedLighting(GiFeature &gi, std::span<const GiFeature::ReflectionProbeId> reflections, const BakedLighting &data);

} // namespace orosmo::renderer
