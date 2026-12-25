#include "orosmo/assets/render_model.hpp"

#include "orosmo/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace orosmo::assets
{

using core::ErrorCode;
using core::makeError;

renderer::BlendMode blendModeForAlpha(AlphaMode mode) noexcept
{
    switch (mode)
    {
        case AlphaMode::kMask:
            return renderer::BlendMode::kMask;
        case AlphaMode::kBlend:
            return renderer::BlendMode::kBlend;
        default:
            return renderer::BlendMode::kOpaque;
    }
}

namespace
{

rhi::AddressMode addressOf(WrapMode mode) noexcept
{
    switch (mode)
    {
        case WrapMode::kClampToEdge:
            return rhi::AddressMode::kClampToEdge;
        case WrapMode::kMirroredRepeat:
            return rhi::AddressMode::kMirroredRepeat;
        default:
            return rhi::AddressMode::kRepeat;
    }
}

template <typename T> bool inBounds(int index, const std::vector<T> &items) noexcept
{
    return index >= 0 && static_cast<std::size_t>(index) < items.size();
}

// Identité d'une image incluse : ses octets (FNV-1a 64 bits) et sa taille. Deux modèles de même `sourceKey` dont l'image N
// diffère n'ont pas la même clé ; deux références à la même image la partagent.
std::string embeddedImageKey(const std::string &sourceKey, int image, std::span<const std::byte> bytes)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const std::byte b : bytes)
    {
        hash = (hash ^ std::to_integer<std::uint64_t>(b)) * 1099511628211ull;
    }
    char digest[17];
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i, hash >>= 4)
    {
        digest[i] = kHex[hash & 0xF];
    }
    digest[16] = '\0';
    return sourceKey + "#image" + std::to_string(image) + "#" + std::to_string(bytes.size()) + "-" + digest;
}

core::Result<std::shared_ptr<const renderer::Texture>> textureFor(const Model &model, const TextureRef &ref, TextureRole role,
                                                                  TextureCache &cache, const std::string &sourceKey)
{
    if (!ref.valid())
    {
        return std::shared_ptr<const renderer::Texture>();
    }
    // `pbrMaterialDesc` est publique : le modèle n'est pas forcément passé par `Model::validate`.
    if (!inBounds(ref.texture, model.textures))
    {
        return makeError(ErrorCode::kOutOfRange, "glTF: " + sourceKey + ": texture " + std::to_string(ref.texture) + " does not exist");
    }
    const TextureData &tex = model.textures[static_cast<std::size_t>(ref.texture)];
    if (tex.image < 0)
    {
        return std::shared_ptr<const renderer::Texture>(); // texture sans image utilisable (ex. KTX2 seul, lot G)
    }
    if (!inBounds(tex.image, model.images))
    {
        return makeError(ErrorCode::kOutOfRange, "glTF: " + sourceKey + ": image " + std::to_string(tex.image) + " does not exist");
    }
    if (tex.sampler >= 0 && !inBounds(tex.sampler, model.samplers))
    {
        return makeError(ErrorCode::kOutOfRange, "glTF: " + sourceKey + ": sampler " + std::to_string(tex.sampler) + " does not exist");
    }
    if (ref.texCoord != 0)
    {
        LOG_WARNING("glTF: ", sourceKey, ": texture uses TEXCOORD_", ref.texCoord, ", read with TEXCOORD_0 (one UV set in PBR meshes)");
    }
    TextureRequest request;
    request.role = role;
    if (tex.sampler >= 0)
    {
        const SamplerData &s = model.samplers[static_cast<std::size_t>(tex.sampler)];
        request.address = addressOf(s.wrapS); // un seul mode pour U et V (TextureCache)
        request.filter = s.nearest ? renderer::FilterMode::kNearest : renderer::FilterMode::kLinear;
    }
    const ImageData &image = model.images[static_cast<std::size_t>(tex.image)];
    core::Result<std::shared_ptr<renderer::Texture>> loaded =
        !image.encoded.empty() ? cache.loadFromMemory(embeddedImageKey(sourceKey, tex.image, image.encoded), image.encoded, request)
                               : cache.load(image.path, request);
    if (!loaded)
    {
        return std::unexpected(loaded.error());
    }
    return std::shared_ptr<const renderer::Texture>(*loaded);
}

} // namespace

core::Result<renderer::PbrMaterialDesc> pbrMaterialDesc(const Model &model, const MaterialData &material, TextureCache &textures,
                                                        const std::string &sourceKey)
{
    renderer::PbrMaterialDesc desc;
    desc.name = material.name.empty() ? sourceKey + ".material" : material.name;
    desc.params.baseColorFactor = material.baseColorFactor;
    desc.params.metallic = material.metallicFactor;
    desc.params.roughness = material.roughnessFactor;
    desc.params.normalScale = material.normal.scale;
    desc.params.occlusionStrength = material.occlusion.scale;
    desc.params.emissive = material.emissiveFactor * material.emissiveStrength;
    desc.params.alphaCutoff = material.alphaCutoff;
    desc.blend = blendModeForAlpha(material.alphaMode);
    desc.doubleSided = material.doubleSided;
    desc.unlit = material.unlit;
    const std::pair<const TextureRef *, TextureRole> maps[renderer::kPbrCoreMapCount] = {
        {&material.baseColor, TextureRole::kColor}, {&material.metallicRoughness, TextureRole::kData},
        {&material.normal, TextureRole::kNormal},   {&material.occlusion, TextureRole::kData},
        {&material.emissive, TextureRole::kColor},
    };
    for (std::size_t i = 0; i < renderer::kPbrCoreMapCount; ++i)
    {
        auto texture = textureFor(model, *maps[i].first, maps[i].second, textures, sourceKey);
        if (!texture)
        {
            return std::unexpected(texture.error());
        }
        desc.maps[i] = std::move(*texture);
    }
    // M10 bis L8 (REN-12b) : vernis, tissu et parallaxe (G1020 résolu pour eux ; transmission et volume : L9).
    const auto map = [&](renderer::PbrMap slot, const TextureRef &ref, TextureRole role) -> core::Result<>
    {
        auto texture = textureFor(model, ref, role, textures, sourceKey);
        if (!texture)
        {
            return std::unexpected(texture.error());
        }
        desc.maps[static_cast<std::size_t>(slot)] = std::move(*texture);
        return {};
    };
    // Même texture glTF pour deux réglages (canaux partagés : facteur R et rugosité G du vernis, couleur RGB et rugosité A du
    // tissu) : la même texture du moteur, donc une seule liaison.
    const auto sameTexture = [](const TextureRef &a, const TextureRef &b)
    { return a.valid() && a.texture == b.texture && a.texCoord == b.texCoord; };
    if (material.clearcoat && !material.unlit)
    {
        const ClearcoatData &c = *material.clearcoat;
        desc.clearcoat = true;
        desc.params.clearcoat = c.factor;
        desc.params.clearcoatRoughness = c.roughnessFactor;
        desc.params.clearcoatNormalScale = c.normalTexture.scale;
        if (auto r = map(renderer::PbrMap::kClearcoat, c.texture, TextureRole::kData); !r)
            return std::unexpected(r.error());
        if (auto r = map(renderer::PbrMap::kClearcoatRoughness, c.roughnessTexture, TextureRole::kData);
            !r) // même rôle : même entrée du cache
            return std::unexpected(r.error());
        if (auto r = map(renderer::PbrMap::kClearcoatNormal, c.normalTexture, TextureRole::kNormal); !r)
            return std::unexpected(r.error());
    }
    if (material.sheen && !material.unlit)
    {
        const SheenData &sh = *material.sheen;
        desc.sheen = true;
        desc.params.sheenColor = sh.colorFactor;
        desc.params.sheenRoughness = sh.roughnessFactor;
        if (auto r = map(renderer::PbrMap::kSheenColor, sh.colorTexture, TextureRole::kColor); !r)
            return std::unexpected(r.error());
        if (sameTexture(sh.roughnessTexture, sh.colorTexture))
        {
            // L'alpha d'une texture sRGB est linéaire : la rugosité se lit dans la texture de couleur.
            desc.maps[static_cast<std::size_t>(renderer::PbrMap::kSheenRoughness)] =
                desc.maps[static_cast<std::size_t>(renderer::PbrMap::kSheenColor)];
        }
        else if (auto r = map(renderer::PbrMap::kSheenRoughness, sh.roughnessTexture, TextureRole::kData); !r)
            return std::unexpected(r.error());
    }
    if (material.parallax && material.parallax->heightMap.valid())
    {
        const ParallaxData &px = *material.parallax;
        desc.params.heightScale = px.heightScale;
        const int minSteps = std::clamp(px.minSteps, 1, 256);
        desc.params.parallaxMinSteps = static_cast<std::uint32_t>(minSteps);
        desc.params.parallaxMaxSteps = static_cast<std::uint32_t>(std::clamp(px.maxSteps, minSteps, 256));
        if (auto r = map(renderer::PbrMap::kHeight, px.heightMap, TextureRole::kData); !r)
            return std::unexpected(r.error());
    }
    // M10 bis L9 (REN-12c) : transmission, volume et ior (G1020 résolu). Facteur 0 : pas de transmission, le matériau garde sa
    // variante et sa passe d'avant (même image). Transmission (R) et épaisseur (G) : la même texture glTF donne la même texture du
    // moteur (même rôle, même entrée du cache), donc une seule liaison.
    if (material.transmission && material.transmission->factor > 0.0f && !material.unlit)
    {
        const TransmissionData &t = *material.transmission;
        desc.transmission = true;
        desc.params.transmission = std::clamp(t.factor, 0.0f, 1.0f);
        desc.params.ior = std::isfinite(material.ior) ? std::max(material.ior, 1.0f) : kDefaultIor;
        if (auto r = map(renderer::PbrMap::kTransmission, t.texture, TextureRole::kData); !r)
            return std::unexpected(r.error());
        if (material.volume)
        {
            const VolumeData &v = *material.volume;
            desc.params.thickness = std::isfinite(v.thicknessFactor) ? std::max(v.thicknessFactor, 0.0f) : 0.0f;
            desc.params.attenuationDistance =
                std::isfinite(v.attenuationDistance) ? std::max(v.attenuationDistance, 0.0f) : 0.0f; // +inf ou 0 : infinie
            desc.params.attenuationColor = glm::clamp(glm::vec3(v.attenuationColor), glm::vec3(0.0f), glm::vec3(1.0f));
            if (auto r = map(renderer::PbrMap::kThickness, v.thicknessTexture, TextureRole::kData); !r)
                return std::unexpected(r.error());
        }
    }
    return desc;
}

std::optional<MeshPrimitive> flatShaded(const MeshPrimitive &p)
{
    if (!p.normals.empty() && p.normals.size() == p.positions.size())
    {
        return std::nullopt;
    }
    const std::size_t n = p.positions.size();
    MeshPrimitive out;
    out.material = p.material;
    out.boundsMin = p.boundsMin;
    out.boundsMax = p.boundsMax;
    std::vector<std::uint32_t> corners; // sommets source des triangles gardés (un triangle hors bornes est ignoré)
    corners.reserve(p.indices.size());
    for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3)
    {
        if (p.indices[t] < n && p.indices[t + 1] < n && p.indices[t + 2] < n)
        {
            corners.insert(corners.end(), {p.indices[t], p.indices[t + 1], p.indices[t + 2]});
        }
    }
    const std::size_t count = corners.size();
    auto copy = [&](const auto &from, auto &to)
    {
        if (from.size() == n)
        {
            to.reserve(count);
            for (const std::uint32_t c : corners)
            {
                to.push_back(from[c]);
            }
        }
    };
    copy(p.positions, out.positions);
    copy(p.uv0, out.uv0);
    copy(p.uv1, out.uv1);
    copy(p.colors, out.colors);
    copy(p.joints, out.joints);
    copy(p.weights, out.weights);
    out.normals.reserve(count);
    out.indices.reserve(count);
    for (std::size_t t = 0; t < count; t += 3)
    {
        const core::Vec3 &a = out.positions[t];
        const core::Vec3 face = glm::cross(out.positions[t + 1] - a, out.positions[t + 2] - a);
        const core::Vec3 normal = glm::dot(face, face) > 0.0f ? glm::normalize(face) : core::Vec3(0.0f, 1.0f, 0.0f);
        out.normals.insert(out.normals.end(), {normal, normal, normal});
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        out.indices.push_back(static_cast<std::uint32_t>(i));
    }
    return out;
}

std::vector<float> pbrVertices(const MeshPrimitive &p)
{
    const std::size_t n = p.positions.size();
    std::vector<core::Vec3> normals = p.normals;
    if (normals.size() != n)
    {
        normals.assign(n, core::Vec3(0.0f));
        for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3)
        {
            const auto a = p.indices[t], b = p.indices[t + 1], c = p.indices[t + 2];
            const core::Vec3 face = glm::cross(p.positions[b] - p.positions[a], p.positions[c] - p.positions[a]); // pondérée par l'aire
            normals[a] += face;
            normals[b] += face;
            normals[c] += face;
        }
        for (auto &v : normals)
        {
            v = glm::dot(v, v) > 0.0f ? glm::normalize(v) : core::Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    std::vector<core::Vec4> tangents = p.tangents;
    if (tangents.size() != n)
    {
        tangents.assign(n, core::Vec4(1.0f, 0.0f, 0.0f, 1.0f));
        if (p.uv0.size() == n)
        {
            std::vector<core::Vec3> tan(n, core::Vec3(0.0f));
            std::vector<core::Vec3> bitan(n, core::Vec3(0.0f));
            for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3)
            {
                const auto a = p.indices[t], b = p.indices[t + 1], c = p.indices[t + 2];
                const core::Vec3 e1 = p.positions[b] - p.positions[a];
                const core::Vec3 e2 = p.positions[c] - p.positions[a];
                const core::Vec2 d1 = p.uv0[b] - p.uv0[a];
                const core::Vec2 d2 = p.uv0[c] - p.uv0[a];
                const float det = d1.x * d2.y - d2.x * d1.y;
                if (std::abs(det) < 1e-12f)
                {
                    continue;
                }
                const float r = 1.0f / det;
                const core::Vec3 sdir = (e1 * d2.y - e2 * d1.y) * r;
                const core::Vec3 tdir = (e2 * d1.x - e1 * d2.x) * r;
                for (auto v : {a, b, c})
                {
                    tan[v] += sdir;
                    bitan[v] += tdir;
                }
            }
            for (std::size_t v = 0; v < n; ++v)
            {
                const core::Vec3 nv = normals[v];
                core::Vec3 t = tan[v] - nv * glm::dot(nv, tan[v]);
                if (glm::dot(t, t) < 1e-12f)
                {
                    continue;
                }
                t = glm::normalize(t);
                const float w = glm::dot(glm::cross(nv, t), bitan[v]) < 0.0f ? -1.0f : 1.0f;
                tangents[v] = core::Vec4(t, w);
            }
        }
    }
    std::vector<float> out;
    out.reserve(n * renderer::kPbrVertexFloats);
    for (std::size_t v = 0; v < n; ++v)
    {
        const core::Vec3 &pos = p.positions[v];
        const core::Vec2 uv = p.uv0.size() == n ? p.uv0[v] : core::Vec2(0.0f);
        const core::Vec4 color = p.colors.size() == n ? p.colors[v] : core::Vec4(1.0f);
        out.insert(out.end(), {pos.x, pos.y, pos.z, normals[v].x, normals[v].y, normals[v].z, uv.x, uv.y, tangents[v].x, tangents[v].y,
                               tangents[v].z, tangents[v].w, color.r, color.g, color.b, color.a});
    }
    return out;
}

core::Result<RenderModel> RenderModel::create(rhi::Device &device, const Model &model, TextureCache &textures,
                                              renderer::PbrShaderCache &shaders, std::shared_ptr<const renderer::PbrDefaults> defaults,
                                              const RenderModelOptions &options)
{
    if (auto valid = model.validate(); !valid)
    {
        return std::unexpected(valid.error());
    }
    RenderModel out;
    out.extraDefines_ = options.extraDefines;
    GeometryCache own; // sans cache donné : partage entre les nœuds de ce modèle seulement
    GeometryCache &geometry = options.geometry != nullptr ? *options.geometry : own;
    // Matériaux : un par matériau du fichier, plus le matériau par défaut de glTF (blanc, métal 1, rugosité 1) en dernier.
    for (const MaterialData &material : model.materials)
    {
        auto desc = pbrMaterialDesc(model, material, textures, options.sourceKey);
        if (!desc)
        {
            return std::unexpected(desc.error());
        }
        auto created = geometry.materials().create(device, std::move(*desc), defaults, options.shadows);
        if (!created)
        {
            return std::unexpected(created.error());
        }
        out.materials_.push_back(std::move(*created));
    }
    renderer::PbrMaterialDesc fallback;
    fallback.name = options.sourceKey + ".default";
    auto defaultMaterial = geometry.materials().create(device, fallback, defaults, options.shadows);
    if (!defaultMaterial)
    {
        return std::unexpected(defaultMaterial.error());
    }
    out.materials_.push_back(std::move(*defaultMaterial));

    // Un maillage GPU par primitive ; `suffix` distingue la copie d'un nœud skinné (sa propre sortie de skinning). `skin` : la peau
    // qui le déforme (-1 : au repos).
    auto buildMesh = [&](std::size_t m, std::size_t p, const std::string &suffix, int skin) -> core::Result<std::size_t>
    {
        const MeshPrimitive &prim = model.meshes[m].primitives[p];
        const std::string name = options.sourceKey + "." + model.meshes[m].name + "." + std::to_string(p) + suffix;
        auto shared = options.shareVertices ? geometry.primitive(device, prim, options.skinnable, name)
                                            : GeometryCache{}.primitive(device, prim, options.skinnable, name);
        if (!shared)
        {
            return std::unexpected(shared.error());
        }
        std::shared_ptr<renderer::SkinnedGeometry::Output> output; // avant le maillage : elle lit ses sommets au repos
        if (skin >= 0)
        {
            const std::size_t joints = model.skins[static_cast<std::size_t>(skin)].joints.size();
            auto place = (*shared)->acquireSkin(device, static_cast<std::uint32_t>(joints), name);
            if (!place)
            {
                return std::unexpected(place.error());
            }
            output = std::move(*place);
        }
        core::Result<renderer::Mesh> mesh = options.shareVertices ? (*shared)->mesh.share(name) : std::move((*shared)->mesh);
        if (!mesh)
        {
            return std::unexpected(mesh.error());
        }
        if (output != nullptr)
        {
            mesh->setVertexSource(output->vertices(), output->firstVertex(), output);
            mesh->setDeformedBounds(output->bounds()); // au repos
        }
        const auto &material = prim.material >= 0 ? out.materials_[static_cast<std::size_t>(prim.material)] : out.materials_.back();
        auto program = shaders.program(material->features(), options.extraDefines);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        mesh->setProgram(*program);
        // M10 bis L9 (G1101) : un matériau mélangé est posé sur le maillage (le renderer en tire la variante OIT ; le programme imposé
        // reste). Pas les autres : leur groupe reste celui de setMaterialGroup, qu'une instance (`PbrMaterial::instantiate`) peut
        // remplacer.
        if (material->blend() == renderer::BlendMode::kBlend || material->blend() == renderer::BlendMode::kPremultiplied)
        {
            mesh->setMaterial(material);
        }
        mesh->setMaterialGroup(material->group());
        out.materialGroups_.push_back(material->group());
        out.skinOutputs_.push_back(std::move(output));
        out.geometries_.push_back(options.shareVertices ? std::move(*shared) : nullptr);
        mesh->setAovMaterial({material->blend(), {}});
        mesh->setCullMode(material->doubleSided() ? rhi::CullMode::kNone : rhi::CullMode::kBack);
        out.meshMaterials_.push_back(prim.material >= 0 ? static_cast<std::size_t>(prim.material) : out.materials_.size() - 1);
        out.sources_.push_back({m, p});
        out.meshes_.push_back(std::make_unique<renderer::Mesh>(std::move(*mesh)));
        return out.meshes_.size() - 1;
    };
    struct GpuPrimitive
    {
        std::size_t primitive = 0;
        std::size_t mesh = 0; // dans meshes_
        bool skinned = false; // tampon écrit par le skinning GPU
        bool claimed = false; // déjà la sortie de skinning d'un nœud
    };
    // Nœuds dessinés : ceux de la scène choisie (parcours en profondeur), ou tous si le fichier n'a pas de scène.
    const int sceneIndex = options.scene >= 0 ? options.scene : model.defaultScene;
    if (sceneIndex >= static_cast<int>(model.scenes.size()))
    {
        return makeError(ErrorCode::kOutOfRange, "RenderModel: scene " + std::to_string(sceneIndex) + " does not exist");
    }
    std::vector<int> nodes;
    if (sceneIndex >= 0)
    {
        std::vector<int> stack(model.scenes[static_cast<std::size_t>(sceneIndex)].roots.rbegin(),
                               model.scenes[static_cast<std::size_t>(sceneIndex)].roots.rend());
        while (!stack.empty())
        {
            const int n = stack.back();
            stack.pop_back();
            nodes.push_back(n);
            const auto &children = model.nodes[static_cast<std::size_t>(n)].children;
            stack.insert(stack.end(), children.rbegin(), children.rend());
        }
    }
    else
    {
        for (std::size_t n = 0; n < model.nodes.size(); ++n)
        {
            nodes.push_back(static_cast<int>(n));
        }
    }
    // Maillages glTF dessinés aussi par un nœud statique : leur jeu de tampons de base reste au repos (le skinning n'y écrit pas).
    std::vector<char> staticUse(model.meshes.size(), 0);
    std::vector<int> firstSkin(model.meshes.size(), -1); // peau du premier nœud skinné qui dessine le maillage
    for (int n : nodes)
    {
        const NodeData &node = model.nodes[static_cast<std::size_t>(n)];
        if (node.mesh >= 0 && node.skin < 0)
        {
            staticUse[static_cast<std::size_t>(node.mesh)] = 1;
        }
        else if (node.mesh >= 0 && firstSkin[static_cast<std::size_t>(node.mesh)] < 0)
        {
            firstSkin[static_cast<std::size_t>(node.mesh)] = node.skin;
        }
    }
    std::vector<std::vector<GpuPrimitive>> meshPrimitives(model.meshes.size());
    for (std::size_t m = 0; m < model.meshes.size(); ++m)
    {
        for (std::size_t p = 0; p < model.meshes[m].primitives.size(); ++p)
        {
            const MeshPrimitive &source = model.meshes[m].primitives[p];
            if (source.indices.empty())
            {
                continue;
            }
            const bool skinned = options.skinnable && !source.joints.empty();
            auto gpu = buildMesh(m, p, "", skinned && staticUse[m] == 0 ? firstSkin[m] : -1);
            if (!gpu)
            {
                return std::unexpected(gpu.error());
            }
            meshPrimitives[m].push_back({p, *gpu, skinned, false});
        }
    }
    for (int n : nodes)
    {
        const int mesh = model.nodes[static_cast<std::size_t>(n)].mesh;
        if (mesh < 0)
        {
            continue;
        }
        const bool skinnedNode = model.nodes[static_cast<std::size_t>(n)].skin >= 0;
        for (GpuPrimitive &gpu : meshPrimitives[static_cast<std::size_t>(mesh)])
        {
            std::size_t index = gpu.mesh;
            // ANIM-01 : chaque nœud skinné a sa propre sortie de skinning (sa pose) ; la géométrie au repos vient de la primitive.
            // Les nœuds statiques gardent un seul jeu de tampons, au repos : un nœud skinné ne prend le jeu de base que si aucun
            // nœud statique ne le dessine.
            if (gpu.skinned && skinnedNode)
            {
                if (gpu.claimed || staticUse[static_cast<std::size_t>(mesh)] != 0)
                {
                    auto copy = buildMesh(static_cast<std::size_t>(mesh), gpu.primitive, ".node" + std::to_string(n),
                                          model.nodes[static_cast<std::size_t>(n)].skin);
                    if (!copy)
                    {
                        return std::unexpected(copy.error());
                    }
                    index = *copy;
                }
                gpu.claimed = true;
            }
            out.items_.push_back({n, index});
        }
    }
    // REN-21 : un emplacement d'historique de mouvement par dessin d'un même maillage GPU (rang du nœud parmi ceux qui le
    // dessinent), pour que chaque nœud garde sa propre matrice précédente.
    std::vector<std::uint32_t> drawsPerMesh(out.meshes_.size(), 0);
    out.historySlots_.reserve(out.items_.size());
    for (const Item &item : out.items_)
    {
        out.historySlots_.push_back(drawsPerMesh[item.mesh]++);
    }
    out.world_ = model.worldMatrices();
    return out;
}

core::Result<> RenderModel::setNodeMatrices(std::vector<glm::mat4> world) { return exchangeNodeMatrices(world); }

core::Result<> RenderModel::exchangeNodeMatrices(std::vector<glm::mat4> &world)
{
    if (world.size() != world_.size())
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "RenderModel::setNodeMatrices: expected " + std::to_string(world_.size()) + " matrices");
    }
    world_.swap(world);
    return {};
}

core::Result<> RenderModel::rebuildMaterials(const renderer::ShadowFeature *shadows, renderer::PbrShaderCache &shaders)
{
    for (std::size_t i = 0; i < materials_.size(); ++i)
    {
        renderer::PbrMaterial &material = *materials_[i];
        // Variante d'abord : si elle ne se compile pas, le matériau et ses maillages gardent groupe et variante précédents.
        const std::uint32_t features = (material.features() & ~renderer::kPbrShadows) | (shadows != nullptr ? renderer::kPbrShadows : 0u);
        auto program = shaders.program(features, extraDefines_);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        if (auto r = material.rebuild(shadows); !r) // échec : l'ancien groupe reste valide (PbrMaterial::rebuild)
        {
            return r;
        }
        for (std::size_t m = 0; m < meshes_.size(); ++m)
        {
            if (meshMaterials_[m] == i)
            {
                meshes_[m]->setProgram(*program);
                meshes_[m]->setMaterialGroup(material.group()); // l'ancien handle est détruit par rebuild
                materialGroups_[m] = material.group();
            }
        }
    }
    // M10 L7c-8 : les variantes avec lightmap suivent celles des matériaux (réception d'ombres ajoutée ou retirée).
    return lightmapDefines_.empty() ? core::Result<>{} : setLightmapDefines(shaders, lightmapDefines_);
}

core::Result<> RenderModel::setMaterial(std::size_t index, std::shared_ptr<renderer::PbrMaterial> material,
                                        renderer::PbrShaderCache &shaders)
{
    auto change = prepareMaterial(index, std::move(material), shaders);
    if (!change)
    {
        return std::unexpected(change.error());
    }
    applyMaterial(std::move(*change));
    return {};
}

core::Result<RenderModel::MaterialChange> RenderModel::prepareMaterial(std::size_t index, std::shared_ptr<renderer::PbrMaterial> material,
                                                                       renderer::PbrShaderCache &shaders) const
{
    if (index >= materials_.size() || material == nullptr)
    {
        return makeError(ErrorCode::kInvalidArgument,
                         "RenderModel::setMaterial: no material " + std::to_string(index) + " (or a null one)");
    }
    // Variantes d'abord : si l'une ne se compile pas, rien ne change.
    auto program = shaders.program(material->features(), extraDefines_);
    if (!program)
    {
        return std::unexpected(program.error());
    }
    MaterialChange change{.index = index, .material = std::move(material), .program = *program, .lightmapProgram = nullptr};
    if (!lightmapDefines_.empty())
    {
        std::vector<renderer::Define> all = extraDefines_;
        all.insert(all.end(), lightmapDefines_.begin(), lightmapDefines_.end());
        auto withLightmap = shaders.program(change.material->features(), all);
        if (!withLightmap)
        {
            return std::unexpected(withLightmap.error());
        }
        change.lightmapProgram = *withLightmap;
    }
    return change;
}

void RenderModel::applyMaterial(MaterialChange change)
{
    if (change.index >= materials_.size() || change.material == nullptr || change.program == nullptr)
    {
        return; // pas préparé par `prepareMaterial`
    }
    const renderer::BlendMode blend = change.material->blend();
    const bool blended = blend == renderer::BlendMode::kBlend || blend == renderer::BlendMode::kPremultiplied;
    for (std::size_t m = 0; m < meshes_.size(); ++m)
    {
        if (meshMaterials_[m] != change.index)
        {
            continue;
        }
        renderer::Mesh &mesh = *meshes_[m];
        mesh.setProgram(change.program);
        mesh.setMaterial(blended ? change.material : nullptr); // comme `create` : posé pour un mélangé seulement (G1101, G1165)
        mesh.setMaterialGroup(change.material->group());
        materialGroups_[m] = change.material->group();
        mesh.setAovMaterial({blend, mesh.aovMaterial().request});
        mesh.setCullMode(change.material->doubleSided() ? rhi::CullMode::kNone : rhi::CullMode::kBack);
        if (change.lightmapProgram != nullptr && mesh.hasLightmapUvs())
        {
            mesh.setLightmapProgram(change.lightmapProgram);
        }
    }
    materials_[change.index] = std::move(change.material);
}

core::Result<> RenderModel::setLightmapDefines(renderer::PbrShaderCache &shaders, std::vector<renderer::Define> defines)
{
    lightmapDefines_ = std::move(defines);
    std::vector<renderer::Define> all = extraDefines_;
    all.insert(all.end(), lightmapDefines_.begin(), lightmapDefines_.end());
    for (std::size_t m = 0; m < meshes_.size(); ++m)
    {
        if (lightmapDefines_.empty() || !meshes_[m]->hasLightmapUvs())
        {
            meshes_[m]->setLightmapProgram(nullptr);
            continue;
        }
        auto program = shaders.program(materials_[meshMaterials_[m]]->features(), all);
        if (!program)
        {
            return std::unexpected(program.error());
        }
        meshes_[m]->setLightmapProgram(*program);
    }
    return {};
}

void RenderModel::followMaterial(std::size_t mesh)
{
    if (const rhi::BindGroupHandle group = materials_[meshMaterials_[mesh]]->group(); group != materialGroups_[mesh])
    {
        renderer::Mesh &target = *meshes_[mesh];
        // Un groupe posé à la main sur le maillage reste ; reposer celui du matériau (`setMaterialGroup(material->group())`) reprend le
        // suivi.
        if (target.material() != nullptr || target.textureGroup() == materialGroups_[mesh])
        {
            target.setMaterialGroup(group);
        }
        materialGroups_[mesh] = group;
    }
}

void RenderModel::placeMeshes() noexcept
{
    for (const Item &item : items_)
    {
        followMaterial(item.mesh);
        meshes_[item.mesh]->setModelMatrix(root_ * world_[static_cast<std::size_t>(item.node)]);
    }
}

core::Result<> RenderModel::draw(renderer::SceneRenderer &scene, const renderer::Camera &camera)
{
    for (std::size_t i = 0; i < items_.size(); ++i)
    {
        const Item &item = items_[i];
        renderer::Mesh &mesh = *meshes_[item.mesh];
        followMaterial(item.mesh);
        mesh.setModelMatrix(root_ * world_[static_cast<std::size_t>(item.node)]);
        mesh.setHistorySlot(historySlots_[i]);
        if (!itemLightmaps_.empty()) // M10 L7c-8 : par dessin (le maillage peut servir à plusieurs nœuds et à plusieurs entités)
        {
            if (i < itemLightmaps_.size() && itemLightmaps_[i].lit)
            {
                mesh.setLightmap(itemLightmaps_[i].page, itemLightmaps_[i].scaleOffset);
            }
            else
            {
                mesh.clearLightmap();
            }
        }
        if (auto r = scene.drawMesh(mesh, camera); !r)
        {
            return r;
        }
    }
    return {};
}

} // namespace orosmo::assets
