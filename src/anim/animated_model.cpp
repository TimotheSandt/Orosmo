#include "orosmo/anim/animated_model.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace orosmo::anim
{

using core::ErrorCode;
using core::makeError;

namespace
{

// Handles des textures liées par les matériaux d'un modèle dessinable (pour voir si un rechargement en a recréé une).
std::vector<rhi::TextureHandle> textureHandles(const assets::RenderModel &render)
{
    std::vector<rhi::TextureHandle> out;
    for (const auto &material : render.materials())
    {
        for (const auto &map : material->desc().maps)
        {
            out.push_back(map ? map->handle() : rhi::TextureHandle{});
        }
    }
    return out;
}

} // namespace

AnimatedModel::~AnimatedModel()
{
    // Le skinning référence le modèle dessinable, qui lie les textures du chargeur.
    skinned_.reset();
    render_.reset();
}

core::Result<std::unique_ptr<AnimatedModel>> AnimatedModel::create(const renderer::RenderContext &context,
                                                                   const std::filesystem::path &path, const AnimatedModelOptions &options)
{
    auto loader = assets::ModelLoader::create(context);
    if (!loader)
    {
        return std::unexpected(loader.error());
    }
    auto owned = std::make_unique<assets::ModelLoader>(std::move(*loader));
    auto model = create(context, *owned, path, options);
    if (model)
    {
        (*model)->ownedLoader_ = std::move(owned);
    }
    return model;
}

core::Result<std::unique_ptr<AnimatedModel>> AnimatedModel::create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                                   const std::filesystem::path &path, const AnimatedModelOptions &options)
{
    auto model = loader.loadShared(path);
    if (!model)
    {
        return std::unexpected(model.error());
    }
    return create(context, loader, std::move(*model), options);
}

core::Result<std::unique_ptr<AnimatedModel>> AnimatedModel::create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                                   assets::Model model, const AnimatedModelOptions &options)
{
    auto own = std::make_shared<assets::Model>(std::move(model));
    auto out = create(context, loader, std::shared_ptr<const assets::Model>(own), options);
    if (out)
    {
        (*out)->ownModel_ = std::move(own);
    }
    return out;
}

assets::Model &AnimatedModel::ownModel()
{
    if (ownModel_ == nullptr)
    {
        ownModel_ = std::make_shared<assets::Model>(*model_);
        replacedModel_ = std::exchange(model_, ownModel_); // une référence déjà rendue par `model()` reste valable
    }
    return *ownModel_;
}

core::Result<std::unique_ptr<AnimatedModel>> AnimatedModel::create(const renderer::RenderContext &context, assets::ModelLoader &loader,
                                                                   std::shared_ptr<const assets::Model> model,
                                                                   const AnimatedModelOptions &options)
{
    if (model == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel: no model data");
    }
    std::unique_ptr<AnimatedModel> out(new AnimatedModel());
    out->context_ = &context;
    out->loader_ = &loader;
    out->options_ = options;
    out->model_ = std::move(model);
    out->parents_ = nodeParents(*out->model_);
    out->rest_ = restPose(*out->model_);
    out->pose_ = out->rest_;
    out->base_ = out->rest_;
    for (std::size_t i = 0; i < out->model_->animations.size(); ++i)
    {
        auto clip = Clip::fromModel(*out->model_, i);
        if (!clip)
        {
            return std::unexpected(clip.error());
        }
        out->clips_.push_back(std::move(*clip));
    }
    out->layers_ = LayerStack(*out->model_, out->clips_); // `clips_` ne change plus : la pile peut la garder
    if (auto built = out->buildRender(); !built)
    {
        return std::unexpected(built.error());
    }
    return out;
}

core::Result<> AnimatedModel::buildRender()
{
    // Construit à côté puis remplace : un échec (rechargement) laisse le modèle précédent intact.
    const bool gpu = !options_.forceCpuSkinning && SkinnedModel::supportedBy(context_->device().capabilities());
    assets::RenderModelOptions renderOptions = options_.render;
    renderOptions.skinnable = gpu;     // tampon de sommets inscriptible par le compute seulement s'il sert
    renderOptions.shareVertices = gpu; // repli CPU : sommets réécrits à chaque pose, donc propres à cette copie
    auto created = loader_->createRenderModel(*model_, renderOptions);
    if (!created)
    {
        return makeError(created.error().code, "AnimatedModel: " + created.error().message);
    }
    auto render = std::make_unique<assets::RenderModel>(std::move(*created));
    render->setRootTransform(transform_);

    std::optional<SkinnedModel> skinned;
    std::vector<CpuEntry> cpu;
    if (gpu)
    {
        auto made = SkinnedModel::create(*context_, *model_, *render);
        if (!made)
        {
            return makeError(made.error().code, "AnimatedModel: skinning: " + made.error().message);
        }
        skinned.emplace(std::move(*made));
    }
    else
    {
        // Repli CPU : mêmes maillages que `SkinnedModel` (premier nœud skinné de chaque maillage GPU), sommets au repos gardés.
        std::vector<char> seen(render->meshCount(), 0);
        for (const assets::RenderModel::Item &item : render->items())
        {
            const int skin = model_->nodes[static_cast<std::size_t>(item.node)].skin;
            if (skin < 0 || seen[item.mesh] != 0)
            {
                continue;
            }
            const assets::RenderModel::MeshSource &src = render->meshSource(item.mesh);
            const assets::MeshPrimitive &source = model_->meshes[src.mesh].primitives[src.primitive];
            const std::optional<assets::MeshPrimitive> flat = assets::flatShaded(source);
            const assets::MeshPrimitive &prim = flat ? *flat : source; // comme RenderModel
            if (prim.joints.empty())
            {
                continue;
            }
            seen[item.mesh] = 1;
            const std::size_t joints = model_->skins[static_cast<std::size_t>(skin)].joints.size();
            for (const glm::u16vec4 &j : prim.joints)
            {
                if (j.x >= joints || j.y >= joints || j.z >= joints || j.w >= joints)
                {
                    return makeError(ErrorCode::kInvalidArgument,
                                     "AnimatedModel: mesh '" + model_->meshes[src.mesh].name + "' uses a joint beyond its skin");
                }
            }
            CpuEntry e;
            e.mesh = item.mesh;
            e.node = item.node;
            e.skin = skin;
            e.rest = assets::pbrVertices(prim);
            e.joints = prim.joints;
            e.weights.assign(prim.weights.begin(), prim.weights.end());
            if (e.weights.size() != e.joints.size() || render->mesh(item.mesh).vertexBufferSize() != e.rest.size() * sizeof(float))
            {
                return makeError(ErrorCode::kInvalidArgument,
                                 "AnimatedModel: mesh '" + model_->meshes[src.mesh].name + "' does not match its primitive");
            }
            cpu.push_back(std::move(e));
        }
    }
    skinned_.reset();
    render_ = std::move(render);
    if (skinned)
    {
        skinned_.emplace(std::move(*skinned));
    }
    cpu_ = std::move(cpu);
    installedTextures_ = textureHandles(*render_);
    return applyPose();
}

core::Result<> AnimatedModel::rebuild() { return buildRender(); }

core::Result<> AnimatedModel::setMaterial(std::size_t index, assets::MaterialData material)
{
    auto change = prepareMaterial(index, std::move(material));
    if (!change)
    {
        return std::unexpected(change.error());
    }
    applyMaterial(std::move(*change));
    return {};
}

core::Result<AnimatedModel::MaterialChange> AnimatedModel::prepareMaterial(std::size_t index, assets::MaterialData material) const
{
    if (index >= model_->materials.size() || render_ == nullptr || index >= render_->materials().size())
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::setMaterial: the model has no material " + std::to_string(index));
    }
    // Les textures citées, comme `Model::validate` les vérifie (-1 : aucune ; un autre négatif ferait échouer le prochain `rebuild`).
    const auto known = [this](const assets::TextureRef &ref)
    { return ref.texture >= -1 && ref.texture < static_cast<int>(model_->textures.size()); };
    const bool texturesKnown =
        known(material.baseColor) && known(material.metallicRoughness) && known(material.normal) && known(material.occlusion) &&
        known(material.emissive) &&
        (!material.clearcoat ||
         (known(material.clearcoat->texture) && known(material.clearcoat->roughnessTexture) && known(material.clearcoat->normalTexture))) &&
        (!material.sheen || (known(material.sheen->colorTexture) && known(material.sheen->roughnessTexture))) &&
        (!material.transmission || known(material.transmission->texture)) &&
        (!material.volume || known(material.volume->thicknessTexture)) && (!material.parallax || known(material.parallax->heightMap));
    if (!texturesKnown)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "AnimatedModel::setMaterial: a texture of material " + std::to_string(index) + " is not in the model");
    }
    auto desc = assets::pbrMaterialDesc(*model_, material, loader_->textures(), options_.render.sourceKey);
    if (!desc)
    {
        return makeError(desc.error().code, "AnimatedModel::setMaterial: " + desc.error().message);
    }
    auto made = renderer::PbrMaterial::create(context_->device(), std::move(*desc), loader_->defaults(), options_.render.shadows);
    if (!made)
    {
        return makeError(made.error().code, "AnimatedModel::setMaterial: " + made.error().message);
    }
    auto render = render_->prepareMaterial(index, std::move(*made), loader_->shaders());
    if (!render)
    {
        return makeError(render.error().code, "AnimatedModel::setMaterial: " + render.error().message);
    }
    // Les textures que le groupe préparé lie, notées maintenant : `applyMaterial` ne relit pas les poignées (revue de #156).
    std::vector<rhi::TextureHandle> textures;
    for (const auto &map : render->material->desc().maps)
    {
        textures.push_back(map ? map->handle() : rhi::TextureHandle{});
    }
    return MaterialChange{.data = std::move(material), .render = std::move(*render), .textures = std::move(textures)};
}

void AnimatedModel::applyMaterial(MaterialChange change)
{
    const std::size_t index = change.render.index;
    if (render_ == nullptr || index >= model_->materials.size() || change.render.material == nullptr)
    {
        return; // pas préparé par `prepareMaterial`
    }
    // Seules les textures de ce matériau sont notées à jour (revue de #156) : un instantané de tout le modèle cacherait une
    // texture rechargée d'un autre matériau, dont le groupe lie encore l'ancienne, et `reloadChanged` ne le referait pas.
    // Ce sont les poignées relevées à `prepareMaterial` (celles que lie le groupe préparé), pas celles d'aujourd'hui.
    const std::size_t count = change.textures.size();
    const std::size_t first = index * count;
    render_->applyMaterial(std::move(change.render));
    ownModel().materials[index] = std::move(change.data);
    if (installedTextures_.size() == render_->materials().size() * count)
    {
        for (std::size_t m = 0; m < count; ++m)
        {
            installedTextures_[first + m] = change.textures[m];
        }
    }
}

int AnimatedModel::addTexture(assets::ImageData image)
{
    if (!image.path.empty() && image.encoded.empty())
    {
        for (std::size_t t = 0; t < model_->textures.size(); ++t)
        {
            const assets::TextureData &texture = model_->textures[t];
            if (texture.sampler == -1 && texture.image >= 0 && static_cast<std::size_t>(texture.image) < model_->images.size() &&
                model_->images[static_cast<std::size_t>(texture.image)].path == image.path &&
                model_->images[static_cast<std::size_t>(texture.image)].encoded.empty())
            {
                return static_cast<int>(t); // le même fichier : sa texture d'avant
            }
        }
    }
    assets::Model &own = ownModel();
    own.images.push_back(std::move(image));
    own.textures.push_back({.image = static_cast<int>(own.images.size() - 1), .sampler = -1});
    return static_cast<int>(own.textures.size() - 1);
}

core::Result<std::size_t> AnimatedModel::reloadChanged()
{
    const std::size_t reloaded = loader_->reloadChanged();
    if (texturesStale())
    {
        // Texture recréée (par cet appel ou par un autre modèle du même chargeur) : les groupes des matériaux lient encore
        // l'ancienne (images en vol comprises).
        context_->device().waitIdle();
        if (auto rebuilt = buildRender(); !rebuilt)
        {
            return std::unexpected(rebuilt.error());
        }
    }
    return reloaded;
}

bool AnimatedModel::texturesStale() const
{
    // `textureHandles(*render_) != installedTextures_`, sans tableau : lu à chaque dessin de chaque modèle.
    if (!render_)
    {
        return false;
    }
    std::size_t i = 0;
    for (const auto &material : render_->materials())
    {
        for (const auto &map : material->desc().maps)
        {
            if (i >= installedTextures_.size() || installedTextures_[i] != (map ? map->handle() : rhi::TextureHandle{}))
            {
                return true;
            }
            ++i;
        }
    }
    return i != installedTextures_.size();
}

int AnimatedModel::clipIndex(std::string_view name) const noexcept
{
    const auto it = std::ranges::find_if(clips_, [&](const Clip &c) { return c.name() == name; });
    return it != clips_.end() ? static_cast<int>(it - clips_.begin()) : -1;
}

const std::string &AnimatedModel::current() const noexcept
{
    static const std::string kNone;
    return currentClip_ >= 0 ? clips_[static_cast<std::size_t>(currentClip_)].name() : kNone;
}

float AnimatedModel::blendWeight() const noexcept
{
    if (!previous_)
    {
        return 1.0f;
    }
    return fadeDuration_ > 0.0f ? std::clamp(fadeElapsed_ / fadeDuration_, 0.0f, 1.0f) : 1.0f;
}

std::size_t AnimatedModel::skinnedVertexCount() const noexcept
{
    if (skinned_)
    {
        return skinned_->skinnedVertexCount();
    }
    std::size_t n = 0;
    for (const CpuEntry &e : cpu_)
    {
        n += e.joints.size();
    }
    return n;
}

core::Result<> AnimatedModel::play(std::string_view clip, PlayOptions options)
{
    if (!std::isfinite(options.speed))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::play: the speed is not finite");
    }
    const int index = clipIndex(clip);
    if (index < 0)
    {
        return makeError(ErrorCode::kNotFound, "AnimatedModel::play: no clip named '" + std::string(clip) + "'");
    }
    currentClip_ = index;
    currentTime_ = 0.0f;
    currentOptions_ = options;
    previous_.reset();
    fadeElapsed_ = 0.0f;
    fadeDuration_ = 0.0f;
    if (auto r = evaluate(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::crossFade(std::string_view clip, float seconds, PlayOptions options)
{
    const int index = clipIndex(clip);
    if (index < 0)
    {
        return makeError(ErrorCode::kNotFound, "AnimatedModel::crossFade: no clip named '" + std::string(clip) + "'");
    }
    if (!std::isfinite(seconds) || !std::isfinite(options.speed))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::crossFade: the duration or the speed is not finite");
    }
    if (currentClip_ < 0 || !(seconds > 0.0f))
    {
        return play(clip, options);
    }
    // Comme une transition de `StateMachine` : l'état quitté garde son temps et continue d'avancer pendant le fondu.
    previous_ = Playing{currentClip_, currentTime_, currentOptions_};
    fadeElapsed_ = 0.0f;
    fadeDuration_ = seconds;
    currentClip_ = index;
    currentTime_ = 0.0f;
    currentOptions_ = options;
    if (auto r = evaluate(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::followPlayer(const AnimatedModel &other)
{
    const int clip = other.currentClip_ >= 0 ? clipIndex(other.current()) : -1;
    if (clip < 0)
    {
        return {};
    }
    const std::string name = other.current(); // `other` peut être ce modèle : lu avant que `play` ne remette le temps à zéro
    const PlayOptions options = other.currentOptions_;
    const float time = other.currentTime_;
    if (auto played = play(name, options); !played)
    {
        return played;
    }
    // Un clip bouclé plus court reprend à la même phase (`update` enroule) ; un clip joué une fois tient sa dernière pose.
    currentTime_ = options.loop == LoopMode::kLoop ? time : std::min(time, clips_[static_cast<std::size_t>(clip)].duration());
    return update(0.0f);
}

core::Result<LevelClips> AnimatedModel::useClipsOf(const AnimatedModel &base)
{
    auto change = prepareClipsOf(base);
    if (!change)
    {
        return std::unexpected(change.error());
    }
    const LevelClips done = change->summary;
    applyClips(std::move(*change));
    return done;
}

core::Result<AnimatedModel::ClipsChange> AnimatedModel::prepareClipsOf(const AnimatedModel &base) const
{
    ClipsChange change;
    LevelClips &done = change.summary;
    for (const Clip &clip : base.clips_)
    {
        if (!std::isfinite(clip.duration()))
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "AnimatedModel::useClipsOf: clip '" + clip.name() + "' of the model has a duration that is not finite");
        }
    }
    for (const Clip &clip : clips_)
    {
        if (!std::isfinite(clip.duration()))
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "AnimatedModel::useClipsOf: clip '" + clip.name() + "' of the level has a duration that is not finite");
        }
    }
    std::vector<const Clip *> missing; // clips de `base` que ce modèle n'a pas (cas a)
    for (std::size_t c = 0; c < base.clips_.size(); ++c)
    {
        const Clip &clip = base.clips_[c];
        if (clipIndex(clip.name()) < 0 && base.clipIndex(clip.name()) == static_cast<int>(c)) // un nom : le premier clip, comme `play`
        {
            missing.push_back(&clip);
        }
    }

    // Cas (a) : nœuds de `base` -> nœuds de ce modèle, par noms (le premier de chaque nom ; un nom vide ne s'apparie pas).
    std::vector<int> nodeMap(base.model_->nodes.size(), -1);
    std::vector<Clip> shared;
    std::string problem;
    if (!missing.empty())
    {
        const auto byName = [](const assets::Model &model)
        {
            std::unordered_map<std::string, int> out;
            for (std::size_t n = 0; n < model.nodes.size(); ++n)
            {
                if (!model.nodes[n].name.empty())
                {
                    out.try_emplace(model.nodes[n].name, static_cast<int>(n));
                }
            }
            return out;
        };
        const std::unordered_map<std::string, int> mineByName = byName(*model_);
        const std::unordered_map<std::string, int> baseByName = byName(*base.model_);
        const auto firstNamed = [&](const assets::Model &model, const std::string &name)
        {
            const auto &names = &model == model_.get() ? mineByName : baseByName;
            const auto found = names.find(name);
            return found != names.end() ? found->second : -1;
        };
        // « Pas de parent » (racine) est distinct d'un « parent sans nom » : sinon un os racine d'un côté et pendu à un nœud anonyme
        // de l'autre serait jugé au même endroit.
        const auto parentName = [](const assets::Model &model, int node) -> std::optional<std::string>
        {
            const int parent = model.nodes[static_cast<std::size_t>(node)].parent;
            if (parent < 0)
            {
                return std::nullopt;
            }
            return model.nodes[static_cast<std::size_t>(parent)].name;
        };
        const auto describe = [](const std::optional<std::string> &parent)
        {
            if (!parent)
            {
                return std::string("nothing");
            }
            return parent->empty() ? std::string("an unnamed node") : "'" + *parent + "'";
        };
        for (std::size_t b = 0; b < base.model_->nodes.size(); ++b)
        {
            const int mine = firstNamed(*model_, base.model_->nodes[b].name);
            if (mine >= 0 && firstNamed(*base.model_, base.model_->nodes[b].name) == static_cast<int>(b))
            {
                nodeMap[b] = mine;
            }
        }
        // Nœuds qui doivent suivre `base` : les os des peaux de ce modèle, et ceux qui recevront des pistes.
        std::vector<char> checked(model_->nodes.size(), 0);
        for (const assets::SkinData &skin : model_->skins)
        {
            for (const int joint : skin.joints)
            {
                if (joint >= 0 && static_cast<std::size_t>(joint) < checked.size())
                {
                    checked[static_cast<std::size_t>(joint)] = 1;
                }
            }
        }
        std::size_t landed = 0;
        for (const Clip *clip : missing)
        {
            for (const assets::AnimationChannel &ch : clip->data().channels)
            {
                // A kWeights track is not played and its node is not checked by Clip::fromData (as in remapped / sample).
                if (ch.path == assets::AnimationPath::kWeights || ch.node < 0 || static_cast<std::size_t>(ch.node) >= nodeMap.size())
                {
                    continue;
                }
                if (const int to = nodeMap[static_cast<std::size_t>(ch.node)]; to >= 0)
                {
                    checked[static_cast<std::size_t>(to)] = 1;
                    ++landed;
                }
            }
        }
        std::vector<std::string> absent;
        std::vector<std::string> moved;
        for (std::size_t n = 0; n < model_->nodes.size(); ++n)
        {
            if (checked[n] == 0)
            {
                continue;
            }
            const std::string &name = model_->nodes[n].name;
            const int other = firstNamed(*base.model_, name);
            if (other < 0)
            {
                absent.push_back(name.empty() ? "(node " + std::to_string(n) + ", no name)" : "'" + name + "'");
                continue;
            }
            const std::optional<std::string> here = parentName(*model_, static_cast<int>(n));
            const std::optional<std::string> there = parentName(*base.model_, other);
            if (here != there)
            {
                moved.push_back("'" + name + "' hangs from " + describe(here) + " here, from " + describe(there) + " in the model");
            }
        }
        const auto listed = [](const std::vector<std::string> &items)
        {
            std::string out;
            for (std::size_t i = 0; i < items.size() && i < 8; ++i)
            {
                out += (i == 0 ? "" : ", ") + items[i];
            }
            if (items.size() > 8)
            {
                out += " and " + std::to_string(items.size() - 8) + " more";
            }
            return out;
        };
        if (!absent.empty())
        {
            problem = "bones missing from the model: " + listed(absent);
        }
        if (!moved.empty())
        {
            problem += (problem.empty() ? "" : "; ") + listed(moved);
        }
        if (problem.empty() && landed == 0)
        {
            problem = "no node of the same name as those the clips animate";
        }
        if (problem.empty())
        {
            for (const Clip *clip : missing)
            {
                auto made = clip->remapped(nodeMap, model_->nodes.size());
                if (!made)
                {
                    return makeError(made.error().code, "AnimatedModel::useClipsOf: clip '" + clip->name() + "': " + made.error().message);
                }
                shared.push_back(std::move(*made));
            }
        }
        else
        {
            std::vector<std::string> names;
            for (const Clip *clip : missing)
            {
                names.push_back("'" + clip->name() + "'");
            }
            return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::useClipsOf: the level has neither the clips " + listed(names) +
                                                              " of the model nor a skeleton that can play them (" + problem + ")");
        }
    }

    // Cas (b) : ses clips aux noms de ceux de `base`, à la même durée. Les indices ne changent pas (la pile de couches les garde).
    for (std::size_t c = 0; c < base.clips_.size(); ++c)
    {
        const Clip &clip = base.clips_[c];
        const int index = clipIndex(clip.name());
        if (index < 0 || base.clipIndex(clip.name()) != static_cast<int>(c))
        {
            continue;
        }
        ++done.own;
        const Clip &own = clips_[static_cast<std::size_t>(index)];
        // Une autre durée, nulle comprise (`Clip::stretched` tient alors la pose, ou ramène tout à 0) : la même que celle de `base`.
        if (&own != &clip && own.duration() != clip.duration())
        {
            change.replaced.emplace_back(static_cast<std::size_t>(index), own.stretched(clip.duration()));
            ++done.stretched;
        }
    }
    done.shared = shared.size();
    change.added = std::move(shared);
    return change;
}

void AnimatedModel::applyClips(ClipsChange change)
{
    for (auto &[index, clip] : change.replaced)
    {
        if (index < clips_.size())
        {
            clips_[index] = std::move(clip);
        }
    }
    for (Clip &clip : change.added)
    {
        clips_.push_back(std::move(clip));
    }
}

core::Result<> AnimatedModel::update(float dt)
{
    if (!std::isfinite(dt))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::update: the time step is not finite");
    }
    dt = paused_ ? 0.0f : std::max(dt, 0.0f);
    layers_.advance(dt);                // API-39 (lot 2)
    if (currentClip_ >= 0 || previous_) // API-39 : un fondu vers la pose de repos avance aussi
    {
        if (currentClip_ >= 0)
        {
            const Clip &cur = clips_[static_cast<std::size_t>(currentClip_)];
            currentTime_ = advanceClipTime(currentTime_, dt * currentOptions_.speed, cur.duration(), currentOptions_.loop).time;
        }
        if (previous_)
        {
            const Clip &prev = clips_[static_cast<std::size_t>(previous_->clip)];
            previous_->time =
                advanceClipTime(previous_->time, dt * previous_->options.speed, prev.duration(), previous_->options.loop).time;
            fadeElapsed_ += dt;
            if (fadeElapsed_ >= fadeDuration_)
            {
                previous_.reset();
            }
        }
        if (auto r = evaluateBase(); !r)
        {
            return r;
        }
    }
    if (auto r = compose(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::stop()
{
    currentTime_ = 0.0f;
    return setPose(rest_); // les couches aussi
}

void AnimatedModel::restBase()
{
    // Comme `stop()` (avant les couches) pour la base seule.
    currentTime_ = 0.0f;
    currentClip_ = -1;
    previous_.reset();
    base_ = rest_;
}

core::Result<> AnimatedModel::stop(float seconds)
{
    if (!std::isfinite(seconds))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::stop: the duration is not finite");
    }
    if (!(seconds > 0.0f))
    {
        return stop();
    }
    if (auto r = layers_.stopAll(seconds); !r)
    {
        return r;
    }
    return stopBase(seconds);
}

core::Result<> AnimatedModel::stopBase(float seconds)
{
    if (currentClip_ < 0 && previous_ && seconds > 0.0f)
    {
        // déjà en fondu vers la pose de repos (les couches ont pu changer)
        if (auto r = compose(); !r)
        {
            return r;
        }
        return applyPose();
    }
    if (currentClip_ < 0 || !(seconds > 0.0f))
    {
        restBase();
        if (auto r = compose(); !r)
        {
            return r;
        }
        return applyPose();
    }
    previous_ = Playing{currentClip_, currentTime_, currentOptions_};
    fadeElapsed_ = 0.0f;
    fadeDuration_ = seconds;
    currentClip_ = -1;
    currentTime_ = 0.0f;
    if (auto r = evaluate(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::setSpeed(float speed)
{
    if (!std::isfinite(speed))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::setSpeed: the speed is not finite");
    }
    if (currentClip_ >= 0)
    {
        currentOptions_.speed = speed;
    }
    return {};
}

void AnimatedModel::setLoop(LoopMode loop) noexcept
{
    if (currentClip_ >= 0)
    {
        currentOptions_.loop = loop;
    }
}

bool AnimatedModel::finished() const noexcept
{
    if (currentClip_ < 0 || currentOptions_.loop != LoopMode::kOnce)
    {
        return false;
    }
    const float duration = clips_[static_cast<std::size_t>(currentClip_)].duration();
    return duration <= 0.0f || currentTime_ >= duration;
}

Playback AnimatedModel::playback() const
{
    Playback out;
    out.clip = current();
    out.time = currentTime_;
    out.options = currentOptions_;
    if (previous_)
    {
        out.from = clips_[static_cast<std::size_t>(previous_->clip)].name();
        out.fromTime = previous_->time;
        out.fromOptions = previous_->options;
        out.fadeElapsed = fadeElapsed_;
        out.fadeDuration = fadeDuration_;
    }
    out.paused = paused_;
    out.layers = layers_.playback();
    return out;
}

core::Result<> AnimatedModel::setPlayback(const Playback &state)
{
    for (const float value :
         {state.time, state.options.speed, state.fromTime, state.fromOptions.speed, state.fadeElapsed, state.fadeDuration})
    {
        if (!std::isfinite(value))
        {
            return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::setPlayback: a value is not finite");
        }
    }
    // Les couches d'abord : refusées (valeur non finie), rien ne change.
    if (auto r = layers_.setPlayback(state.layers); !r)
    {
        return makeError(r.error().code, "AnimatedModel::setPlayback: " + r.error().message);
    }
    paused_ = state.paused;
    const int clip = state.clip.empty() ? -1 : clipIndex(state.clip);
    const int from = state.from.empty() ? -1 : clipIndex(state.from);
    const bool fading = from >= 0 && state.fadeElapsed < state.fadeDuration;
    if (clip < 0 && (!state.clip.empty() || !fading))
    {
        restBase(); // un clip que ce modèle n'a pas, ou rien : pose de repos (sous les couches)
        if (auto r = compose(); !r)
        {
            return r;
        }
        return applyPose();
    }
    // Temps ramené dans le clip de ce modèle (un clip plus court en boucle reprend à la même phase, comme `followPlayer`).
    const auto within = [this](int index, float time, const PlayOptions &options)
    { return advanceClipTime(time, 0.0f, clips_[static_cast<std::size_t>(index)].duration(), options.loop).time; };
    currentClip_ = clip;
    currentOptions_ = state.options;
    currentTime_ = clip >= 0 ? within(clip, state.time, state.options) : 0.0f;
    if (fading)
    {
        previous_ = Playing{from, within(from, state.fromTime, state.fromOptions), state.fromOptions};
        fadeElapsed_ = std::max(state.fadeElapsed, 0.0f);
        fadeDuration_ = state.fadeDuration;
    }
    else
    {
        previous_.reset();
        fadeElapsed_ = 0.0f;
        fadeDuration_ = 0.0f;
    }
    if (auto r = evaluate(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::setPose(const Pose &pose)
{
    if (pose.nodes.size() != rest_.nodes.size())
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::setPose: the pose does not have one transform per node");
    }
    currentClip_ = -1;
    previous_.reset();
    layers_.clear();
    base_ = pose;
    pose_ = pose;
    return applyPose();
}

core::Result<> AnimatedModel::evaluate()
{
    if (auto r = evaluateBase(); !r)
    {
        return r;
    }
    return compose();
}

core::Result<> AnimatedModel::compose()
{
    pose_ = base_;
    return layers_.apply(pose_);
}

core::Result<> AnimatedModel::playLayer(int layer, std::string_view clip, float seconds, const LayerOptions &options)
{
    if (layer < 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::playLayer: the layer is negative");
    }
    if (layer == 0)
    {
        if (options.blend != LayerBlend::kReplace || options.weight != 1.0f || options.bones != LayerBones::kAll || !options.only.empty())
        {
            return makeError(ErrorCode::kInvalidArgument,
                             "AnimatedModel::playLayer: layer 0 is the whole body (replace, weight 1, every node)");
        }
        return crossFade(clip, seconds, options.play);
    }
    if (auto r = layers_.play(layer, clip, seconds, options); !r)
    {
        return makeError(r.error().code, "AnimatedModel::playLayer: " + r.error().message);
    }
    if (auto r = compose(); !r)
    {
        return r;
    }
    return applyPose();
}

core::Result<> AnimatedModel::stopLayer(int layer, float seconds)
{
    if (layer < 0 || !std::isfinite(seconds))
    {
        return makeError(ErrorCode::kInvalidArgument, "AnimatedModel::stopLayer: the layer is negative or the duration not finite");
    }
    if (layer == 0)
    {
        return stopBase(seconds);
    }
    if (auto r = layers_.stop(layer, seconds); !r)
    {
        return r;
    }
    if (auto r = compose(); !r)
    {
        return r;
    }
    return applyPose();
}

const std::string &AnimatedModel::layerClip(int layer) const { return layer == 0 ? current() : layers_.clip(layer); }

float AnimatedModel::layerTime(int layer) const
{
    if (layer == 0)
    {
        return currentClip_ >= 0 ? currentTime_ : 0.0f;
    }
    return layers_.time(layer);
}

bool AnimatedModel::layerFinished(int layer) const { return layer == 0 ? finished() : layers_.finished(layer); }

bool AnimatedModel::layerInTransition(int layer) const { return layer == 0 ? inTransition() : layers_.inTransition(layer); }

core::Result<> AnimatedModel::setLayerSpeed(int layer, float speed)
{
    return layer == 0 ? setSpeed(speed) : layers_.setSpeed(layer, speed);
}

void AnimatedModel::setLayerLoop(int layer, LoopMode loop) noexcept
{
    if (layer == 0)
    {
        setLoop(loop);
    }
    else
    {
        layers_.setLoop(layer, loop);
    }
}

core::Result<> AnimatedModel::evaluateBase()
{
    // Même calcul que `StateMachine::evaluate` : chaque clip est échantillonné sur la pose de repos, puis mélangé. Sans clip
    // courant (API-39, `stop(seconds)`) : le fondu va vers la pose de repos.
    Pose &target = target_; // gardée d'une image à l'autre : aucune allocation ; la base ne change qu'en cas de succès
    target = rest_;
    if (currentClip_ >= 0)
    {
        if (auto r = clips_[static_cast<std::size_t>(currentClip_)].sample(currentTime_, target); !r)
        {
            return r;
        }
    }
    if (!previous_)
    {
        std::swap(base_, target_);
        return {};
    }
    Pose source = rest_;
    if (auto r = clips_[static_cast<std::size_t>(previous_->clip)].sample(previous_->time, source); !r)
    {
        return r;
    }
    auto mixed = blendPoses(source, target, blendWeight());
    if (!mixed)
    {
        return std::unexpected(mixed.error());
    }
    base_ = std::move(*mixed);
    return {};
}

core::Result<> AnimatedModel::applyPose()
{
    if (skinned_)
    {
        return skinned_->setPose(pose_);
    }
    auto world = worldMatrices(parents_, pose_);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    for (const CpuEntry &e : cpu_)
    {
        const std::vector<core::Mat4> palette = jointPalette(model_->skins[static_cast<std::size_t>(e.skin)], *world, e.node);
        auto skinned = skinVertices(e.rest, e.joints, e.weights, palette);
        if (!skinned)
        {
            return std::unexpected(skinned.error());
        }
        if (auto r = render_->mesh(e.mesh).updateVertices(*skinned); !r)
        {
            return r;
        }
        renderer::Aabb box = renderer::Aabb::empty(); // G1480
        for (std::size_t v = 0; v + renderer::kPbrVertexFloats <= skinned->size(); v += renderer::kPbrVertexFloats)
        {
            const glm::vec3 p((*skinned)[v], (*skinned)[v + 1], (*skinned)[v + 2]);
            box.merge({p, p});
        }
        render_->mesh(e.mesh).setDeformedBounds(box);
    }
    return render_->setNodeMatrices(std::move(*world));
}

renderer::Aabb AnimatedModel::poseBounds()
{
    if (!boundsParts_)
    {
        boundsParts_ = poseBoundsParts(*model_);
    }
    const auto world = worldMatrices(parents_, pose_);
    return world ? anim::poseBounds(*boundsParts_, *world) : renderer::Aabb::empty();
}

std::uint64_t AnimatedModel::poseHash() const noexcept
{
    // Par paires de flottants : demandée à chaque image par chaque personnage qui projette une ombre.
    std::uint64_t hash = 0;
    const auto mix = [&hash](float a, float b)
    {
        hash = (hash ^ (std::uint64_t{std::bit_cast<std::uint32_t>(a)} << 32 | std::bit_cast<std::uint32_t>(b))) * 0x9E3779B97F4A7C15ull;
        hash ^= hash >> 32;
    };
    for (const Transform &t : pose_.nodes)
    {
        mix(t.translation.x, t.translation.y);
        mix(t.translation.z, t.scale.x);
        mix(t.scale.y, t.scale.z);
        mix(t.rotation.x, t.rotation.y);
        mix(t.rotation.z, t.rotation.w);
    }
    return hash;
}

core::Result<> AnimatedModel::dispatch(rhi::CommandEncoder &encoder) { return skinned_ ? skinned_->dispatch(encoder) : core::Result<>{}; }

core::Result<> AnimatedModel::dispatchAll(rhi::CommandEncoder &encoder, std::span<const AnimatedModel *const> models)
{
    std::vector<const SkinnedModel *> skinned;
    skinned.reserve(models.size());
    for (const AnimatedModel *model : models)
    {
        if (model->skinned_)
        {
            skinned.push_back(&*model->skinned_);
        }
    }
    return SkinnedModel::dispatchAll(encoder, skinned);
}

core::Result<> AnimatedModel::draw(renderer::SceneRenderer &scene, const renderer::Camera &camera)
{
    // Groupes liés à une texture remplacée : ne pas dessiner avant la reconstruction.
    return texturesStale() ? core::Result<>{} : render_->draw(scene, camera);
}

void AnimatedModel::setTransform(const glm::mat4 &world) noexcept
{
    transform_ = world;
    if (render_)
    {
        render_->setRootTransform(world);
    }
}

} // namespace orosmo::anim
