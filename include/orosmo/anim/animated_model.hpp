// Modèle animé prêt à jouer (A75.2, M8-L12a) : un fichier glTF skinné et animé, son `assets::RenderModel`, ses clips, un lecteur
// (clip courant, fondu enchaîné) et la déformation des sommets, en une fabrique. Remplace la dizaine d'objets à créer et relier dans
// un ordre précis (`Model`, `TextureCache`, `PbrShaderCache`, `PbrDefaults`, `RenderModel`, `Clip`s, `StateMachine`, `SkinnedModel`).
//
//     auto context = renderer::RenderContext::create(device, shaderDirectory);
//     auto hero = anim::AnimatedModel::create(*context, "hero.gltf");   // puis, une fois :
//     (*hero)->play("walk");
//     (*hero)->update(dt);               // chaque image : avance le lecteur, pose envoyée
//     (*hero)->dispatch(encoder);        // hors passe, avant SceneRenderer::beginFrame (skinning GPU ; rien en repli CPU)
//     (*hero)->draw(scene, camera);      // entre setCamera et endFrame
//
// Skinning (règle 11) : en compute (`SkinnedModel`) si le périphérique le permet ; sinon repli CPU (`skinVertices`, sommets
// réécrits par `Mesh::updateVertices` à chaque pose), même résultat à 1e-4 près. `AnimatedModelOptions::forceCpuSkinning` force
// le repli. Un maillage dessiné par plusieurs nœuds skinnés n'est déformé que pour le premier (comme `SkinnedModel`, G250).
//
// Lecteur : `play` coupe net, `crossFade` mélange la pose du clip quitté (qui continue d'avancer) vers celle du nouveau pendant
// `seconds` secondes ; même calcul que `StateMachine` (le nouveau clip part de 0, poids = temps écoulé / durée). Pour piloter la
// pose autrement (machine à états, couches), `setPose` l'impose directement. Pas d'événements de clip (G251).
// API-39 : fin d'un clip joué une fois (`finished`), arrêt en fondu vers la pose de repos (`stop(seconds)`), vitesse et mode
// changés sans relancer (`setSpeed`, `setLoop`), pause (`setPaused`), et l'état entier du lecteur (`playback` / `setPlayback`,
// fondu compris) pour le reprendre sur un autre modèle aux mêmes noms de clips (niveaux de détail, G614) ou plus tard.
// API-39 (lot 2) : des couches par-dessus le clip du corps entier (couche 0) : `playLayer(n, clip, fondu, options)` (n >= 1 :
// remplacement ou additif, poids, masque d'os ; `LayerStack`), `stopLayer`, lectures par couche ; `stop` les arrête toutes et
// `playback` / `setPlayback` les portent (une couche dont ce modèle n'a pas le clip reste inerte, gardée par son nom).
// ANIM-07 : niveaux de détail d'un modèle animé. `useClipsOf(base)` donne à un niveau réduit chaque clip de `base` par son nom et
// à la même durée (ses propres clips étirés, ou ceux de `base` sur un squelette aux mêmes noms d'os) ; le changement de niveau passe
// alors l'état entier par `playback` / `setPlayback`, au même temps (qui est aussi le même temps normalisé).
#pragma once

#include "orosmo/anim/clip.hpp"
#include "orosmo/anim/layers.hpp"
#include "orosmo/anim/pose.hpp"
#include "orosmo/anim/pose_bounds.hpp"
#include "orosmo/anim/skinning.hpp"
#include "orosmo/assets/model.hpp"
#include "orosmo/assets/model_loader.hpp"
#include "orosmo/assets/render_model.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/renderer/camera.hpp"
#include "orosmo/renderer/render_context.hpp"
#include "orosmo/renderer/scene_renderer.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace orosmo::anim
{

struct AnimatedModelOptions
{
    // Options du modèle dessinable (ombres, définitions de shader, clé de cache, scène) ; `skinnable` est choisi par la fabrique.
    assets::RenderModelOptions render{};
    bool forceCpuSkinning = false; // repli CPU même si le compute est disponible (tests, comparaison)
};

// API-39 : l'état entier du lecteur, par noms de clips (un autre modèle aux mêmes noms le reprend : niveaux de détail).
struct Playback
{
    std::string clip;  // clip joué ; vide : aucun (pose de repos, ou fondu vers elle si `from` est donné)
    float time = 0.0f; // temps local du clip
    PlayOptions options{};
    std::string from; // pendant un fondu : le clip quitté (vide : pas de fondu)
    float fromTime = 0.0f;
    PlayOptions fromOptions{};
    float fadeElapsed = 0.0f;
    float fadeDuration = 0.0f;
    bool paused = false;
    std::vector<LayerPlayback> layers; // API-39 (lot 2) : les couches >= 1, dans l'ordre
};

// ANIM-07 : ce que `AnimatedModel::useClipsOf` a fait des clips d'un niveau de détail.
struct LevelClips
{
    std::size_t own = 0;       // clips du niveau aux noms de ceux du modèle (cas b : ses propres animations)
    std::size_t stretched = 0; // parmi eux, ceux d'une autre durée, étirés à celle du clip du modèle
    std::size_t shared = 0;    // clips du modèle repris par noms d'os (cas a : même animation, squelette compatible)
};

enum class SkinningPath : std::uint8_t
{
    kGpu, // compute (SkinnedModel)
    kCpu, // skinVertices + Mesh::updateVertices
};

class AnimatedModel
{
  public:
    // Charge `path` avec un chargeur propre au modèle. Le contexte doit survivre à l'objet.
    static core::Result<std::unique_ptr<AnimatedModel>> create(const renderer::RenderContext &context, const std::filesystem::path &path,
                                                               const AnimatedModelOptions &options = {});
    // Même chose avec un chargeur partagé (textures et programmes communs à plusieurs modèles) ; `loader` doit survivre à l'objet.
    static core::Result<std::unique_ptr<AnimatedModel>> create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                               const std::filesystem::path &path, const AnimatedModelOptions &options = {});
    // Depuis un modèle déjà en mémoire (chargeur partagé).
    static core::Result<std::unique_ptr<AnimatedModel>> create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                               assets::Model model, const AnimatedModelOptions &options = {});
    // G1461 : depuis des données partagées avec d'autres copies (`ModelLoader::loadShared`), sans les recopier ; une copie qui change
    // un matériau reçoit d'abord les siennes. Les fabriques par fichier passent par là.
    static core::Result<std::unique_ptr<AnimatedModel>> create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                               std::shared_ptr<const assets::Model> model,
                                                               const AnimatedModelOptions &options = {});

    AnimatedModel(const AnimatedModel &) = delete;
    AnimatedModel &operator=(const AnimatedModel &) = delete;
    ~AnimatedModel();

    // Joue `clip` (nom de l'animation glTF) depuis 0, sans fondu. kNotFound si le clip n'existe pas.
    core::Result<> play(std::string_view clip, PlayOptions options = {});
    // Fondu enchaîné de `seconds` secondes vers `clip` (0 : comme `play`). Sans clip en cours, comme `play`. kNotFound.
    core::Result<> crossFade(std::string_view clip, float seconds, PlayOptions options = {});
    // Avance le lecteur de `dt` secondes (temps fourni : déterministe) et envoie la pose. Sans clip joué : pose de repos.
    // kInvalidArgument pour un `dt` non fini (comme une vitesse ou une durée de fondu non finie dans `play` / `crossFade`).
    core::Result<> update(float dt);
    // ANIM-07 : fait de ce modèle un niveau de détail de `base` : il pourra jouer chaque clip de `base`, par son nom, au même temps.
    // Pour chaque clip de `base` : ce modèle a un clip de ce nom (cas b, ses propres animations) : il le garde, étiré à la durée de
    // celui de `base` s'il dure autrement (même temps normalisé, même fin) ; sinon (cas a, même animation) le clip de `base` est
    // repris, ses pistes posées sur les nœuds de mêmes noms (`Clip::remapped`). Le cas (a) demande un squelette compatible : chaque
    // os (articulation d'une peau) de ce modèle existe dans `base` sous le même nom et pend au même parent (par nom) ; il peut en
    // avoir moins (pistes des os absents retirées) ; au moins un nœud animé est commun. kInvalidArgument sinon, avec les clips et les
    // os en cause ; rien ne change alors. À appeler avant de jouer (un clip en cours garde son temps). `base` sans clip : rien.
    core::Result<LevelClips> useClipsOf(const AnimatedModel &base);
    // `useClipsOf` en deux temps (plusieurs niveaux changés ensemble ou pas du tout, `app::SceneRenderSystem::setCrowdLod`) :
    // `prepareClipsOf` vérifie et prépare sans rien changer (mêmes erreurs ; aussi une durée de clip non finie) ; `applyClips`
    // pose ce qui est préparé et ne peut pas échouer. Un `ClipsChange` sert une fois, sur ce modèle, sans autre changement de clips
    // entre les deux.
    struct ClipsChange
    {
        LevelClips summary;
        std::vector<std::pair<std::size_t, Clip>> replaced; // ses clips étirés, par indice
        std::vector<Clip> added;                            // clips de `base` repris
    };
    core::Result<ClipsChange> prepareClipsOf(const AnimatedModel &base) const;
    void applyClips(ClipsChange change);
    // Reprend le clip, le temps et la vitesse de `other` (même noms de clips : niveaux de détail d'un même objet), sans fondu.
    // Rien si `other` ne joue rien ou si ce modèle n'a pas ce clip.
    core::Result<> followPlayer(const AnimatedModel &other);
    // Arrête le lecteur et rend la pose de repos (couches comprises).
    core::Result<> stop();
    // API-39 : arrêt en fondu de `seconds` secondes vers la pose de repos (le clip quitté continue d'avancer, comme `crossFade`) ;
    // `current()` est vide tout de suite, `inTransition()` vrai jusqu'à la fin du fondu. 0 (ou rien de joué) : comme `stop()`.
    // Déjà en fondu vers le repos : rien ne change. kInvalidArgument pour une durée non finie. API-39 (lot 2) : les couches
    // descendent vers rien dans le même fondu (0 : retirées).
    core::Result<> stop(float seconds);
    // API-39 (lot 2) : couches. `layer` 0 est le clip du corps entier (`crossFade`, et `stop(seconds)` sans toucher aux couches ;
    // seules les options par défaut de remplacement y sont admises) ; `layer` >= 1 : `LayerStack::play` / `stop`, appliquées
    // par-dessus dans l'ordre des numéros. Erreurs : kInvalidArgument (couche négative, valeur non finie), kNotFound (clip ou
    // nœud absent) ; rien ne change alors.
    core::Result<> playLayer(int layer, std::string_view clip, float seconds = 0.0f, const LayerOptions &options = {});
    core::Result<> stopLayer(int layer, float seconds = 0.0f);
    const std::string &layerClip(int layer) const; // vide : aucun (ou en fondu vers rien)
    float layerTime(int layer) const;
    bool layerFinished(int layer) const;
    bool layerInTransition(int layer) const;
    core::Result<> setLayerSpeed(int layer, float speed);
    void setLayerLoop(int layer, LoopMode loop) noexcept;
    std::vector<int> layers() const { return layers_.playing(); }         // couches >= 1 qui jouent un clip
    int freeLayer(int from = 1) const { return layers_.freeLayer(from); } // la plus petite >= from (>= 1) sans rien
    const LayerStack &layerStack() const noexcept { return layers_; }
    // API-39 : vitesse et mode du clip joué, changés sans le relancer (temps et fondu gardés). Sans clip : rien. Une vitesse non
    // finie : kInvalidArgument. Passer de kOnce à kLoop après la fin repart en boucle depuis la fin.
    core::Result<> setSpeed(float speed);
    void setLoop(LoopMode loop) noexcept;
    // API-39 : en pause, `update` n'avance ni le temps des clips ni le fondu (la pose est renvoyée telle quelle). `play`,
    // `crossFade` et `stop` ne la lèvent pas.
    void setPaused(bool paused) noexcept { paused_ = paused; }
    bool paused() const noexcept { return paused_; }
    // API-39 : l'état entier du lecteur, et sa reprise. `setPlayback` : le clip au temps donné (enroulé en boucle, borné à la
    // durée d'un clip joué une fois), ses options, le fondu (sauté si ce modèle n'a pas le clip quitté, ou s'il est fini) et la
    // pause. Un clip que ce modèle n'a pas : pose de repos (comme `stop()`). kInvalidArgument pour une valeur non finie.
    Playback playback() const;
    core::Result<> setPlayback(const Playback &state);
    // Impose une pose (une transformation par nœud du modèle) ; le lecteur est arrêté, couches comprises (le prochain `play` le
    // relance ; une couche jouée ensuite se pose sur cette pose).
    core::Result<> setPose(const Pose &pose);

    // Skinning GPU : enregistre les dispatchs (hors passe de rendu), à soumettre avant les dessins. Rien en repli CPU.
    core::Result<> dispatch(rhi::CommandEncoder &encoder);
    // G1461 : `dispatch` de plusieurs modèles, un envoi et un dispatch pour toutes les copies d'un même personnage.
    static core::Result<> dispatchAll(rhi::CommandEncoder &encoder, std::span<const AnimatedModel *const> models);
    // Un dessin par (nœud, primitive) ; entre `SceneRenderer::setCamera` et `endFrame`.
    // Rien n'est dessiné tant que `texturesStale()` (une texture liée a été remplacée et le modèle pas encore reconstruit).
    core::Result<> draw(renderer::SceneRenderer &scene, const renderer::Camera &camera);
    // Place tout le modèle dans le monde.
    void setTransform(const glm::mat4 &world) noexcept;

    // ASSET-05 : relit les textures modifiées sur le disque ; si une texture du modèle a été recréée (taille ou format changé),
    // le modèle dessinable est reconstruit (le lecteur garde son état). La reconstruction suit `texturesStale()`, pas le compte du
    // cache : un modèle qui partage son chargeur est reconstruit même si un autre a déjà relu le fichier, et une reconstruction
    // qui a échoué est retentée à l'appel suivant. Renvoie le nombre de textures relues par cet appel. Une foule créée depuis ce
    // modèle (`CrowdRenderer::create(context, model, …)`, qui a son propre modèle dessinable) n'est PAS reconstruite : à recréer
    // par l'appelant après un rechargement qui a recréé une texture (G402).
    core::Result<std::size_t> reloadChanged();
    // Vrai si une texture liée par les matériaux n'est plus celle du dernier modèle dessinable installé (texture recréée par le
    // cache) : à reconstruire (`rebuild` ou `reloadChanged`) avant de dessiner.
    bool texturesStale() const;
    // Recrée le modèle dessinable et le skinning (même pose, même lecteur), ex. après un changement de textures ou d'ombres.
    core::Result<> rebuild();
    // M10 bis L20 : matériaux changés sur un modèle déjà fait (verre de l'API simple, `oro::Entity::setTransmission`). `setMaterial`
    // remplace le matériau `index` du fichier (`model().materials`) : le modèle dessinable reçoit tout de suite le nouveau
    // (`RenderModel::setMaterial` : mêmes maillages, casters et lightmaps gardés) et une reconstruction (`rebuild`,
    // `reloadChanged`) le garde, puisqu'il est dans `model()`. Erreurs : indice hors bornes, texture citée inconnue, texture
    // illisible, variante non compilée ; rien n'a changé. Les maillages sans matériau gardent celui par défaut ; une foule
    // (`CrowdRenderer`) faite avant garde les anciens (G402).
    core::Result<> setMaterial(std::size_t index, assets::MaterialData material);
    // `setMaterial` en deux temps (plusieurs matériaux, ou plusieurs modèles, changés ensemble ou pas du tout) : `prepareMaterial`
    // vérifie, lit les textures, crée le matériau et compile ses variantes sans rien changer (mêmes erreurs) ; `applyMaterial`
    // pose ce qui est préparé et ne peut pas échouer. Un `MaterialChange` sert une fois, sur ce modèle, avant un autre
    // `rebuild`, `reloadChanged` ou `addTexture`. Seules les textures du matériau posé sont notées à jour : une texture rechargée
    // d'un autre matériau laisse `texturesStale()` vrai.
    struct MaterialChange
    {
        assets::MaterialData data;
        assets::RenderModel::MaterialChange render;
        // Les textures liées par le groupe préparé, relues à `prepareMaterial` (revue de #156) : `applyMaterial` les note telles
        // quelles, une texture rechargée entre les deux laisse donc `texturesStale()` vrai.
        std::vector<rhi::TextureHandle> textures;
    };
    core::Result<MaterialChange> prepareMaterial(std::size_t index, assets::MaterialData material) const;
    void applyMaterial(MaterialChange change);
    // Ajoute une image (fichier ou octets encodés) et sa texture au modèle, pour un `TextureRef` d'un matériau donné ensuite à
    // `setMaterial` ; rend l'indice de la texture. Un fichier déjà ajouté ainsi (même chemin, sans octets) rend sa texture
    // d'avant : changer de masque plusieurs fois ne fait pas grandir le modèle. Rien n'est lu avant `setMaterial`.
    int addTexture(assets::ImageData image);

    SkinningPath skinningPath() const noexcept { return skinned_ ? SkinningPath::kGpu : SkinningPath::kCpu; }
    // La référence vaut tant que ce personnage vit. Le premier `setMaterial` ou `addTexture` d'une copie lui donne ses propres données :
    // une référence prise avant montre toujours celles d'avant, relire `model()` pour voir le changement.
    const assets::Model &model() const noexcept { return *model_; }
    assets::RenderModel &renderModel() noexcept { return *render_; }
    const assets::RenderModel &renderModel() const noexcept { return *render_; }
    // Chargeur du modèle (le sien ou celui passé à `create`).
    assets::ModelLoader &loader() const noexcept { return *loader_; }
    const AnimatedModelOptions &options() const noexcept { return options_; }
    const std::vector<Clip> &clips() const noexcept { return clips_; }
    // Indice du clip de ce nom, ou -1.
    int clipIndex(std::string_view name) const noexcept;
    const Pose &pose() const noexcept { return pose_; }
    // M10 L8 (G621) : boîte englobante de la pose actuelle, dans le repère du modèle (sans `setTransform`) : boîtes par os calculées
    // à la première demande (pose_bounds.hpp), posées par les matrices de la pose. Vide sans maillage.
    renderer::Aabb poseBounds();
    // M10 L8 (G622) : empreinte de la pose actuelle (transformations des nœuds) : la même tant que la pose ne change pas (révision
    // des casters d'ombre d'un modèle déformé, `ShadowFeature::setCasterRevision`).
    std::uint64_t poseHash() const noexcept;
    // Clip joué (vide si aucun) et son temps local ; fondu en cours et poids du clip joué (1 hors fondu).
    const std::string &current() const noexcept;
    float currentTime() const noexcept { return currentTime_; }
    bool inTransition() const noexcept { return previous_.has_value(); }
    float blendWeight() const noexcept;
    // API-39 : options du clip joué (sans clip : celles du dernier joué).
    const PlayOptions &playOptions() const noexcept { return currentOptions_; }
    // API-39 : le clip joué une fois (kOnce) est arrivé à sa fin (temps = durée ; une durée nulle : tout de suite) ; la dernière
    // pose est tenue. Faux en boucle, sans clip, et pour une vitesse négative (le temps borné à 0 n'est pas une fin).
    bool finished() const noexcept;
    // Os déformés (sommets) par image.
    std::size_t skinnedVertexCount() const noexcept;

  private:
    AnimatedModel() = default;
    struct Playing
    {
        int clip = -1;
        float time = 0.0f;
        PlayOptions options;
    };
    struct CpuEntry
    {
        std::size_t mesh = 0; // maillage GPU du RenderModel
        int node = -1;
        int skin = -1;
        std::vector<float> rest;
        std::vector<glm::u16vec4> joints;
        std::vector<core::Vec4> weights;
    };
    core::Result<> buildRender();
    core::Result<> evaluate();
    core::Result<> evaluateBase(); // le clip du corps entier (et son fondu) dans `base_`
    core::Result<> compose();      // `pose_` = `base_` + les couches
    void restBase();               // plus de clip de base : pose de repos (sans toucher aux couches)
    core::Result<> stopBase(float seconds);
    core::Result<> applyPose();

    const renderer::RenderContext *context_ = nullptr;
    std::unique_ptr<assets::ModelLoader> ownedLoader_;
    assets::ModelLoader *loader_ = nullptr;
    AnimatedModelOptions options_;
    assets::Model &ownModel(); // les données de cette copie, à elle seule (recopiées si elles sont partagées)
    std::shared_ptr<const assets::Model> model_;
    std::shared_ptr<assets::Model> ownModel_;            // `model_` quand il est à cette copie seule, sinon nul
    std::shared_ptr<const assets::Model> replacedModel_; // données communes d'avant `ownModel_`, gardées pour qui en tient une référence
    std::vector<int> parents_;
    std::vector<Clip> clips_;
    Pose rest_;
    Pose pose_;
    Pose target_; // travail d'`evaluateBase`
    Pose base_;   // API-39 (lot 2) : la pose du corps entier, sous les couches
    LayerStack layers_;
    glm::mat4 transform_{1.0f};

    int currentClip_ = -1;
    float currentTime_ = 0.0f;
    PlayOptions currentOptions_;
    std::optional<Playing> previous_;
    float fadeElapsed_ = 0.0f;
    float fadeDuration_ = 0.0f;
    bool paused_ = false;

    // Ordre de destruction : skinning avant le modèle dessinable qu'il référence.
    std::unique_ptr<assets::RenderModel> render_;
    std::optional<SkinnedModel> skinned_;
    std::vector<CpuEntry> cpu_;
    std::vector<rhi::TextureHandle> installedTextures_;      // textures liées par le modèle dessinable installé
    std::optional<std::vector<PoseBoundsPart>> boundsParts_; // poseBounds, calculées à la première demande
};

} // namespace orosmo::anim
