#include "orosmo/assets/object_asset.hpp"

#include "orosmo/assets/image_loader.hpp"
#include "orosmo/core/hash.hpp"
#include "orosmo/core/log.hpp"
#include "orosmo/core/serialization.hpp"
#include "orosmo/core/system.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace orosmo::assets
{

using core::ErrorCode;
using core::Json;
using core::makeError;
namespace fs = std::filesystem;

namespace
{

constexpr std::uint32_t kTagMeta = core::fourcc("META");
constexpr std::uint32_t kTagMesh = core::fourcc("MESH");
constexpr std::uint32_t kTagText = core::fourcc("TEXT");
constexpr std::uint32_t kTagGltf = core::fourcc("GLTF");
// Version du JSON de META d'un objet. 2 (M10 bis L3) : extensions de matériau glTF dans `materials` (structure), réglages
// `material` et `heightMap` (formes, objets animés), `emissiveLighting`. Une META de version 1 reste lue (champs absents : défauts).
constexpr int kObjectMetaVersion = 2;

using Bytes = std::vector<std::byte>;

Bytes toBytes(const std::string &s)
{
    Bytes out(s.size());
    std::transform(s.begin(), s.end(), out.begin(), [](char c) { return static_cast<std::byte>(c); });
    return out;
}

core::Result<Bytes> readFile(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return makeError(fs::exists(path) ? ErrorCode::kIo : ErrorCode::kNotFound, "cannot read " + path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return toBytes(ss.str());
}

std::string hex16(std::uint64_t v)
{
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i, v >>= 4)
        out[static_cast<std::size_t>(i)] = kHex[v & 0xFu];
    return out;
}

std::uint64_t fnv(std::span<const std::byte> bytes)
{
    core::Fnv1a h;
    for (const std::byte b : bytes)
        h.byte(std::to_integer<std::uint8_t>(b));
    return h.value();
}

// ── JSON ──
Json jv(const core::Vec3 &v) { return Json::array({v.x, v.y, v.z}); }
Json jv(const core::Vec4 &v) { return Json::array({v.x, v.y, v.z, v.w}); }

struct Bad
{
    std::string what;
};

// Lecture défensive : tout accès fautif lève `Bad`, converti en kParse à la frontière.
const Json &at(const Json &j, const char *key)
{
    const auto it = j.find(key);
    if (!j.is_object() || it == j.end())
        throw Bad{std::string("missing field ") + key};
    return *it;
}
float num(const Json &j)
{
    if (!j.is_number())
        throw Bad{"expected a number"};
    return j.get<float>();
}
int integer(const Json &j)
{
    if (!j.is_number_integer())
        throw Bad{"expected an integer"};
    return j.get<int>();
}
core::Vec3 vec3(const Json &j)
{
    if (!j.is_array() || j.size() != 3)
        throw Bad{"expected 3 numbers"};
    return {num(j[0]), num(j[1]), num(j[2])};
}
core::Vec4 vec4(const Json &j)
{
    if (!j.is_array() || j.size() != 4)
        throw Bad{"expected 4 numbers"};
    return {num(j[0]), num(j[1]), num(j[2]), num(j[3])};
}
bool boolean(const Json &j)
{
    if (!j.is_boolean())
        throw Bad{"expected a boolean"};
    return j.get<bool>();
}
std::string str(const Json &j)
{
    if (!j.is_string())
        throw Bad{"expected a string"};
    return j.get<std::string>();
}
template <typename F> auto guarded(const std::string &name, F &&f) -> decltype(f())
{
    try
    {
        return f();
    }
    catch (const Bad &b)
    {
        return makeError(ErrorCode::kParse, name + ": META: " + b.what);
    }
    catch (const Json::exception &e)
    {
        return makeError(ErrorCode::kParse, name + ": META: " + e.what());
    }
}

// ── Images -> KTX2 ──
struct TextStore
{
    std::vector<Bytes> ktx;
    std::map<std::pair<std::uint64_t, int>, int> index;
};

core::Result<int> addImage(TextStore &store, const ImageData &image, TextureRole role, const CompileOptions &opt)
{
    if (!image.encoded.empty() && isKtx2(image.encoded)) // déjà cuite : telle quelle
    {
        const std::pair<std::uint64_t, int> key{fnv(image.encoded), -1};
        if (const auto it = store.index.find(key); it != store.index.end())
            return it->second;
        store.ktx.push_back(image.encoded);
        return store.index[key] = static_cast<int>(store.ktx.size() - 1);
    }
    core::Result<DecodedImage> decoded = image.encoded.empty() ? loadImage(image.path) : decodeImage(image.encoded, image.name);
    if (!decoded)
        return std::unexpected(decoded.error());
    core::Fnv1a h;
    h.u64(decoded->width);
    h.u64(decoded->height);
    for (const std::byte b : decoded->rgba8)
        h.byte(std::to_integer<std::uint8_t>(b));
    const std::pair<std::uint64_t, int> key{h.value(), static_cast<int>(role)};
    if (const auto it = store.index.find(key); it != store.index.end())
        return it->second;
    Ktx2EncodeOptions k = opt.texture;
    k.role = role;
    auto ktx = encodeKtx2(*decoded, k);
    if (!ktx)
        return std::unexpected(ktx.error());
    store.ktx.push_back(std::move(*ktx));
    return store.index[key] = static_cast<int>(store.ktx.size() - 1);
}

// ── Structure d'un modèle (sans la géométrie) ──
core::Result<Json> encodeStructure(const Model &m, TextStore &store, const CompileOptions &opt)
{
    if (auto ok = m.validate(); !ok)
        return std::unexpected(ok.error());
    Json out = Json::object();
    Json meshes = Json::array();
    for (const MeshData &mesh : m.meshes)
    {
        Json mj{{"name", mesh.name}, {"prims", mesh.primitives.size()}};
        // M10 bis (G1090) : empreinte des sources de chaque primitive, [hachage, sommets, index] (clé absente si une manque ; un
        // lecteur d'avant l'ignore).
        if (!mesh.primitives.empty() &&
            std::ranges::all_of(mesh.primitives, [](const MeshPrimitive &p) { return p.sourceFingerprint.has_value(); }))
        {
            Json sources = Json::array();
            for (const MeshPrimitive &p : mesh.primitives)
                sources.push_back(
                    Json::array({p.sourceFingerprint->hash, p.sourceFingerprint->vertexCount, p.sourceFingerprint->indexCount}));
            mj["sources"] = std::move(sources);
        }
        meshes.push_back(std::move(mj));
    }
    out["meshes"] = meshes;

    std::map<std::pair<int, int>, int> remap; // (texture d'origine, usage) -> texture du résultat
    Json textures = Json::array();
    Json samplers = Json::array();
    for (const SamplerData &s : m.samplers)
        samplers.push_back(Json{{"wrapS", static_cast<int>(s.wrapS)}, {"wrapT", static_cast<int>(s.wrapT)}, {"nearest", s.nearest}});
    out["samplers"] = samplers;

    core::Result<> failure;
    auto slot = [&](Json &mj, const char *key, const TextureRef &ref, TextureRole role)
    {
        if (!failure || !ref.valid())
            return;
        if (ref.texture >= static_cast<int>(m.textures.size()))
        {
            failure = makeError(ErrorCode::kParse, "material references a missing texture");
            return;
        }
        const auto k = std::make_pair(ref.texture, static_cast<int>(role));
        int mapped;
        if (const auto it = remap.find(k); it != remap.end())
            mapped = it->second;
        else
        {
            const TextureData &t = m.textures[static_cast<std::size_t>(ref.texture)];
            if (t.image < 0 || t.image >= static_cast<int>(m.images.size()))
            {
                failure = makeError(ErrorCode::kParse, "texture without image");
                return;
            }
            auto img = addImage(store, m.images[static_cast<std::size_t>(t.image)], role, opt);
            if (!img)
            {
                failure = std::unexpected(img.error());
                return;
            }
            textures.push_back(Json{{"image", *img}, {"sampler", t.sampler}});
            mapped = static_cast<int>(textures.size() - 1);
            remap[k] = mapped;
        }
        mj[key] = Json{{"texture", mapped}, {"texCoord", ref.texCoord}, {"scale", ref.scale}};
    };
    Json mats = Json::array();
    for (const MaterialData &mat : m.materials)
    {
        Json mj = Json{{"name", mat.name},
                       {"baseColorFactor", jv(mat.baseColorFactor)},
                       {"metallic", mat.metallicFactor},
                       {"roughness", mat.roughnessFactor},
                       {"emissiveFactor", jv(mat.emissiveFactor)},
                       {"emissiveStrength", mat.emissiveStrength},
                       {"alphaMode", static_cast<int>(mat.alphaMode)},
                       {"alphaCutoff", mat.alphaCutoff},
                       {"doubleSided", mat.doubleSided},
                       {"unlit", mat.unlit}};
        slot(mj, "baseColor", mat.baseColor, TextureRole::kColor);
        slot(mj, "metallicRoughness", mat.metallicRoughness, TextureRole::kData);
        slot(mj, "normal", mat.normal, TextureRole::kNormal);
        slot(mj, "occlusion", mat.occlusion, TextureRole::kData);
        slot(mj, "emissive", mat.emissive, TextureRole::kColor);
        // M10 bis L3 : extensions (clés seulement si présentes : un modèle sans extension garde la même structure).
        if (mat.clearcoat)
        {
            Json e{{"factor", mat.clearcoat->factor}, {"roughnessFactor", mat.clearcoat->roughnessFactor}};
            slot(e, "texture", mat.clearcoat->texture, TextureRole::kData);
            slot(e, "roughnessTexture", mat.clearcoat->roughnessTexture, TextureRole::kData);
            slot(e, "normalTexture", mat.clearcoat->normalTexture, TextureRole::kNormal);
            mj["clearcoat"] = std::move(e);
        }
        if (mat.sheen)
        {
            Json e{{"colorFactor", jv(mat.sheen->colorFactor)}, {"roughnessFactor", mat.sheen->roughnessFactor}};
            slot(e, "colorTexture", mat.sheen->colorTexture, TextureRole::kColor);
            // M10 bis L8 : couleur (RGB) et rugosité (A) dans la même texture glTF, au même jeu d'UV (exemples de Khronos) : une seule
            // texture du résultat (l'alpha d'une texture sRGB est linéaire), comme `pbrMaterialDesc` le fait des sources ; sinon une
            // liaison de plus serait réservée au rendu.
            const TextureRef &color = mat.sheen->colorTexture, &rough = mat.sheen->roughnessTexture;
            const bool shared = color.valid() && rough.texture == color.texture && rough.texCoord == color.texCoord;
            slot(e, "roughnessTexture", rough, shared ? TextureRole::kColor : TextureRole::kData);
            mj["sheen"] = std::move(e);
        }
        if (mat.transmission)
        {
            Json e{{"factor", mat.transmission->factor}};
            slot(e, "texture", mat.transmission->texture, TextureRole::kData);
            mj["transmission"] = std::move(e);
        }
        if (mat.volume)
        {
            Json e{{"thicknessFactor", mat.volume->thicknessFactor},
                   {"attenuationDistance", mat.volume->attenuationDistance},
                   {"attenuationColor", jv(mat.volume->attenuationColor)}};
            slot(e, "thicknessTexture", mat.volume->thicknessTexture, TextureRole::kData);
            mj["volume"] = std::move(e);
        }
        if (mat.ior != kDefaultIor)
            mj["ior"] = mat.ior;
        if (mat.parallax)
        {
            Json e{{"heightScale", mat.parallax->heightScale}, {"minSteps", mat.parallax->minSteps}, {"maxSteps", mat.parallax->maxSteps}};
            slot(e, "heightMap", mat.parallax->heightMap, TextureRole::kData);
            mj["parallax"] = std::move(e);
        }
        mats.push_back(std::move(mj));
    }
    if (!failure)
        return std::unexpected(failure.error());
    out["materials"] = mats;
    out["textures"] = textures;
    Json nodes = Json::array();
    for (const NodeData &n : m.nodes)
        nodes.push_back(Json{{"name", n.name},
                             {"parent", n.parent},
                             {"children", n.children},
                             {"t", jv(n.translation)},
                             {"r", jv(core::Vec4{n.rotation.x, n.rotation.y, n.rotation.z, n.rotation.w})},
                             {"s", jv(n.scale)},
                             {"mesh", n.mesh}});
    out["nodes"] = nodes;
    Json scenes = Json::array();
    for (const SceneData &s : m.scenes)
        scenes.push_back(Json{{"name", s.name}, {"roots", s.roots}});
    out["scenes"] = scenes;
    out["defaultScene"] = m.defaultScene;
    return out;
}

TextureRef refOf(const Json &mj, const char *key)
{
    TextureRef r;
    const auto it = mj.find(key);
    if (it == mj.end())
        return r;
    r.texture = integer(at(*it, "texture"));
    r.texCoord = integer(at(*it, "texCoord"));
    r.scale = num(at(*it, "scale"));
    return r;
}

// M10 bis L3 : extensions d'un matériau de la structure (clés facultatives).
void readExtensions(const Json &mj, MaterialData &d)
{
    if (const auto it = mj.find("clearcoat"); it != mj.end())
    {
        ClearcoatData c;
        c.factor = num(at(*it, "factor"));
        c.roughnessFactor = num(at(*it, "roughnessFactor"));
        c.texture = refOf(*it, "texture");
        c.roughnessTexture = refOf(*it, "roughnessTexture");
        c.normalTexture = refOf(*it, "normalTexture");
        d.clearcoat = c;
    }
    if (const auto it = mj.find("sheen"); it != mj.end())
    {
        SheenData sd;
        sd.colorFactor = vec3(at(*it, "colorFactor"));
        sd.roughnessFactor = num(at(*it, "roughnessFactor"));
        sd.colorTexture = refOf(*it, "colorTexture");
        sd.roughnessTexture = refOf(*it, "roughnessTexture");
        d.sheen = sd;
    }
    if (const auto it = mj.find("transmission"); it != mj.end())
        d.transmission = TransmissionData{num(at(*it, "factor")), refOf(*it, "texture")};
    if (const auto it = mj.find("volume"); it != mj.end())
    {
        VolumeData v;
        v.thicknessFactor = num(at(*it, "thicknessFactor"));
        v.attenuationDistance = num(at(*it, "attenuationDistance"));
        v.attenuationColor = vec3(at(*it, "attenuationColor"));
        v.thicknessTexture = refOf(*it, "thicknessTexture");
        d.volume = v;
    }
    if (const auto it = mj.find("ior"); it != mj.end())
        d.ior = num(*it);
    if (const auto it = mj.find("parallax"); it != mj.end())
    {
        ParallaxData px;
        px.heightScale = num(at(*it, "heightScale"));
        px.minSteps = integer(at(*it, "minSteps"));
        px.maxSteps = integer(at(*it, "maxSteps"));
        px.heightMap = refOf(*it, "heightMap");
        d.parallax = px;
    }
}

// M10 bis L3 : réglages de matériau d'un objet (`material` de META, formes et objets animés).
Json extrasJson(const MaterialExtras &e)
{
    Json j = Json::object();
    const auto put = [&](Json &o, const char *k, const auto &v)
    {
        if (v)
            o[k] = *v;
    };
    const auto putVec = [&](Json &o, const char *k, const std::optional<core::Vec3> &v)
    {
        if (v)
            o[k] = jv(*v);
    };
    Json cc = Json::object();
    put(cc, "factor", e.clearcoat.factor);
    put(cc, "roughnessFactor", e.clearcoat.roughnessFactor);
    Json sh = Json::object();
    putVec(sh, "colorFactor", e.sheen.colorFactor);
    put(sh, "roughnessFactor", e.sheen.roughnessFactor);
    Json tr = Json::object();
    put(tr, "factor", e.transmission.factor);
    Json vo = Json::object();
    put(vo, "thicknessFactor", e.volume.thicknessFactor);
    put(vo, "attenuationDistance", e.volume.attenuationDistance);
    putVec(vo, "attenuationColor", e.volume.attenuationColor);
    for (auto &[k, v] : {std::pair<const char *, Json *>{"clearcoat", &cc}, {"sheen", &sh}, {"transmission", &tr}, {"volume", &vo}})
        if (!v->empty())
            j[k] = std::move(*v);
    put(j, "ior", e.ior);
    if (e.parallax)
        j["parallax"] =
            Json{{"heightScale", e.parallax->heightScale}, {"minSteps", e.parallax->minSteps}, {"maxSteps", e.parallax->maxSteps}};
    return j;
}

MaterialExtras extrasOf(const Json &j)
{
    MaterialExtras e;
    const auto optNum = [](const Json &o, const char *k) -> std::optional<float>
    {
        const auto it = o.find(k);
        return it == o.end() ? std::nullopt : std::optional<float>(num(*it));
    };
    const auto optVec = [](const Json &o, const char *k) -> std::optional<core::Vec3>
    {
        const auto it = o.find(k);
        return it == o.end() ? std::nullopt : std::optional<core::Vec3>(vec3(*it));
    };
    const Json empty = Json::object();
    const auto part = [&](const char *k) -> const Json &
    {
        const auto it = j.find(k);
        return it == j.end() ? empty : *it;
    };
    e.clearcoat = ClearcoatDesc{optNum(part("clearcoat"), "factor"), optNum(part("clearcoat"), "roughnessFactor")};
    e.sheen = SheenDesc{optVec(part("sheen"), "colorFactor"), optNum(part("sheen"), "roughnessFactor")};
    e.transmission = TransmissionDesc{optNum(part("transmission"), "factor")};
    e.volume = VolumeDesc{optNum(part("volume"), "thicknessFactor"), optNum(part("volume"), "attenuationDistance"),
                          optVec(part("volume"), "attenuationColor")};
    e.ior = optNum(j, "ior");
    if (const auto it = j.find("parallax"); it != j.end())
        e.parallax = ParallaxSettings{num(at(*it, "heightScale")), integer(at(*it, "minSteps")), integer(at(*it, "maxSteps"))};
    return e;
}

// M10 bis (G1090) : `sources` d'un maillage de `n` primitives : un [hachage, sommets, index] par primitive, entiers non signés,
// compteurs sur 32 bits.
bool validSources(const Json &sources, std::size_t n)
{
    const auto count = [](const Json &v) { return v.is_number_unsigned() && v.get<std::uint64_t>() <= 0xFFFFFFFFu; };
    return sources.is_array() && sources.size() == n &&
           std::ranges::all_of(sources, [&count](const Json &f)
                               { return f.is_array() && f.size() == 3 && f[0].is_number_unsigned() && count(f[1]) && count(f[2]); });
}

core::Result<Model> decodeStructure(const Json &s, std::span<const BakedPrimitive> prims, std::size_t lod,
                                    const std::vector<std::span<const std::byte>> &text)
{
    Model m;
    std::map<int, int> imageOf; // index TEXT -> image du modèle
    std::size_t next = 0;
    for (const Json &mj : at(s, "meshes"))
    {
        MeshData mesh;
        mesh.name = str(at(mj, "name"));
        const std::size_t n = at(mj, "prims").get<std::size_t>();
        if (n > prims.size() - next)
            return makeError(ErrorCode::kParse, "mesh section has fewer primitives than META");
        // M10 bis (G1090) : empreintes des sources (maillage complet seulement : un niveau simplifié est une autre géométrie). Donnée
        // accessoire : mal formée, elle est ignorée (un avertissement) et les lightmaps se comparent à la géométrie compilée.
        const Json *sources = nullptr;
        if (const auto found = mj.find("sources"); lod == 0 && found != mj.end())
        {
            if (validSources(*found, n))
                sources = &*found;
            else
                LOG_WARNING("mesh ", mesh.name,
                            ": malformed source fingerprints in the .asset, ignored (its baked lightmaps are compared with "
                            "its compiled geometry) : compile it again with orosmo build-assets");
        }
        for (std::size_t i = 0; i < n; ++i, ++next)
        {
            const BakedPrimitive &b = prims[next];
            if (b.lods.empty())
                return makeError(ErrorCode::kParse, "mesh section has a primitive without indices");
            auto p = unbake(b, std::min(lod, b.lods.size() - 1));
            if (!p)
                return std::unexpected(p.error());
            if (sources != nullptr)
            {
                const Json &f = (*sources)[i];
                p->sourceFingerprint = GeometryFingerprint{f[0].get<std::uint64_t>(), f[1].get<std::uint32_t>(), f[2].get<std::uint32_t>()};
            }
            mesh.primitives.push_back(std::move(*p));
        }
        m.meshes.push_back(std::move(mesh));
    }
    if (next != prims.size())
        return makeError(ErrorCode::kParse, "mesh section has more primitives than META");
    for (const Json &sj : at(s, "samplers"))
    {
        SamplerData d;
        d.wrapS = static_cast<WrapMode>(std::clamp(integer(at(sj, "wrapS")), 0, 2));
        d.wrapT = static_cast<WrapMode>(std::clamp(integer(at(sj, "wrapT")), 0, 2));
        d.nearest = boolean(at(sj, "nearest"));
        m.samplers.push_back(d);
    }
    for (const Json &tj : at(s, "textures"))
    {
        const int idx = integer(at(tj, "image"));
        if (idx < 0 || static_cast<std::size_t>(idx) >= text.size())
            return makeError(ErrorCode::kParse, "texture refers to a missing TEXT section");
        auto [it, added] = imageOf.try_emplace(idx, static_cast<int>(m.images.size()));
        if (added)
        {
            ImageData img;
            img.name = "texture" + std::to_string(idx);
            img.mimeType = "image/ktx2";
            img.encoded.assign(text[static_cast<std::size_t>(idx)].begin(), text[static_cast<std::size_t>(idx)].end());
            m.images.push_back(std::move(img));
        }
        m.textures.push_back(TextureData{it->second, integer(at(tj, "sampler"))});
    }
    for (const Json &mj : at(s, "materials"))
    {
        MaterialData d;
        d.name = str(at(mj, "name"));
        d.baseColorFactor = vec4(at(mj, "baseColorFactor"));
        d.metallicFactor = num(at(mj, "metallic"));
        d.roughnessFactor = num(at(mj, "roughness"));
        d.emissiveFactor = vec3(at(mj, "emissiveFactor"));
        d.emissiveStrength = num(at(mj, "emissiveStrength"));
        d.alphaMode = static_cast<AlphaMode>(std::clamp(integer(at(mj, "alphaMode")), 0, 2));
        d.alphaCutoff = num(at(mj, "alphaCutoff"));
        d.doubleSided = boolean(at(mj, "doubleSided"));
        d.unlit = boolean(at(mj, "unlit"));
        d.baseColor = refOf(mj, "baseColor");
        d.metallicRoughness = refOf(mj, "metallicRoughness");
        d.normal = refOf(mj, "normal");
        d.occlusion = refOf(mj, "occlusion");
        d.emissive = refOf(mj, "emissive");
        readExtensions(mj, d); // M10 bis L3 : absentes d'une META de version 1
        m.materials.push_back(std::move(d));
    }
    for (const Json &nj : at(s, "nodes"))
    {
        NodeData n;
        n.name = str(at(nj, "name"));
        n.parent = integer(at(nj, "parent"));
        for (const Json &c : at(nj, "children"))
            n.children.push_back(integer(c));
        n.translation = vec3(at(nj, "t"));
        const core::Vec4 r = vec4(at(nj, "r"));
        n.rotation = core::Quat(r.w, r.x, r.y, r.z);
        n.scale = vec3(at(nj, "s"));
        n.mesh = integer(at(nj, "mesh"));
        m.nodes.push_back(std::move(n));
    }
    for (const Json &sj : at(s, "scenes"))
    {
        SceneData d;
        d.name = str(at(sj, "name"));
        for (const Json &r : at(sj, "roots"))
            d.roots.push_back(integer(r));
        m.scenes.push_back(std::move(d));
    }
    m.defaultScene = integer(at(s, "defaultScene"));
    if (auto ok = m.validate(); !ok)
        return std::unexpected(ok.error());
    return m;
}

bool isAnimated(const Model &m) { return !m.skins.empty() || !m.animations.empty(); }

fs::path under(const fs::path &root, const std::string &rel) { return root / fs::path(rel); }

// glb d'un modèle animé : le fichier tel quel s'il est déjà en .glb, sinon converti (déterministe, images incluses).
core::Result<Bytes> glbBytes(const fs::path &file, const Model &model)
{
    if (file.extension() == ".glb")
        return readFile(file);
    static std::atomic<std::uint64_t> counter{0};
    const fs::path tmp = fs::temp_directory_path() / ("orosmo_assets_" + std::to_string(core::system::processId()) + "_" +
                                                      std::to_string(counter.fetch_add(1)) + ".glb");
    if (auto ok = saveGltf(model, tmp); !ok)
        return std::unexpected(ok.error());
    auto bytes = readFile(tmp);
    std::error_code ec;
    fs::remove(tmp, ec);
    return bytes;
}

struct Level
{
    std::string mesh;
    float distance = 0.0f;
};

} // namespace

std::string assetPathFor(const std::string &sourcePath)
{
    for (const char *suffix : {".object.json", ".group.json"})
    {
        const std::string s = suffix;
        if (sourcePath.size() > s.size() && sourcePath.compare(sourcePath.size() - s.size(), s.size(), s) == 0)
            return sourcePath.substr(0, sourcePath.size() - s.size()) + ".asset";
    }
    const auto dot = sourcePath.rfind('.');
    const auto slash = sourcePath.rfind('/');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        return sourcePath.substr(0, dot) + ".asset";
    return sourcePath + ".asset";
}

void applyMaterialOverride(Model &model, const ImageData *image, TextureMode mode, const core::Vec4 &tint)
{
    int texture = -1;
    if (image && !model.materials.empty())
    {
        model.images.push_back(*image);
        model.textures.push_back(TextureData{static_cast<int>(model.images.size() - 1), -1});
        texture = static_cast<int>(model.textures.size() - 1);
    }
    for (MaterialData &mat : model.materials)
    {
        if (texture >= 0 && (mode == TextureMode::kOverride || !mat.baseColor.valid()))
            mat.baseColor = TextureRef{texture, 0, 1.0f};
        mat.baseColorFactor *= tint;
    }
}

void applyMaterialExtras(Model &model, const MaterialExtras &e, const ImageData *heightMap)
{
    int texture = -1;
    if (heightMap && e.parallax && !model.materials.empty())
    {
        model.images.push_back(*heightMap);
        model.textures.push_back(TextureData{static_cast<int>(model.images.size() - 1), -1});
        texture = static_cast<int>(model.textures.size() - 1);
    }
    const auto set = [](auto &field, const auto &value)
    {
        if (value)
            field = *value;
    };
    for (MaterialData &mat : model.materials)
    {
        if (e.clearcoat.factor || e.clearcoat.roughnessFactor)
        {
            ClearcoatData &c = mat.clearcoat ? *mat.clearcoat : mat.clearcoat.emplace();
            set(c.factor, e.clearcoat.factor);
            set(c.roughnessFactor, e.clearcoat.roughnessFactor);
        }
        if (e.sheen.colorFactor || e.sheen.roughnessFactor)
        {
            SheenData &sh = mat.sheen ? *mat.sheen : mat.sheen.emplace();
            set(sh.colorFactor, e.sheen.colorFactor);
            set(sh.roughnessFactor, e.sheen.roughnessFactor);
        }
        if (e.transmission.factor)
        {
            TransmissionData &t = mat.transmission ? *mat.transmission : mat.transmission.emplace();
            set(t.factor, e.transmission.factor);
        }
        if (e.volume.thicknessFactor || e.volume.attenuationDistance || e.volume.attenuationColor)
        {
            VolumeData &v = mat.volume ? *mat.volume : mat.volume.emplace();
            set(v.thicknessFactor, e.volume.thicknessFactor);
            set(v.attenuationDistance, e.volume.attenuationDistance);
            set(v.attenuationColor, e.volume.attenuationColor);
        }
        set(mat.ior, e.ior);
        if (texture >= 0)
            mat.parallax = ParallaxData{TextureRef{texture, 0, 1.0f}, e.parallax->heightScale, e.parallax->minSteps, e.parallax->maxSteps};
    }
}

// ── Compilation ───────────────────────────────────────────────────────────────

core::Result<Bytes> compileObject(const ResolvedObject &r, const fs::path &root, const CompileOptions &opt)
{
    TextStore store;
    Json meta = Json::object();
    meta["version"] = kObjectMetaVersion;
    meta["name"] = r.name;
    meta["scale"] = jv(r.scale);
    if (r.cast)
        meta["cast"] = *r.cast;
    if (r.mode)
        meta["mode"] = static_cast<int>(*r.mode);
    if (r.importance)
        meta["importance"] = static_cast<int>(*r.importance);
    if (r.maxDistance)
        meta["maxDistance"] = *r.maxDistance;
    if (r.isStatic)
        meta["static"] = *r.isStatic;
    if (r.receive)
        meta["receive"] = *r.receive;
    if (!r.defaultAnimation.empty()) // API-41
    {
        meta["defaultAnimation"] = r.defaultAnimation;
        meta["defaultAnimationFade"] = r.defaultAnimationFade;
    }
    if (r.endPose)
        meta["animationEndPose"] = static_cast<int>(*r.endPose);
    if (r.glow) // API-40 : facultatif, comme `receive` (les anciens moteurs l'ignorent)
        meta["glow"] = jv(*r.glow);
    if (r.emissiveLighting) // A133 (M10 bis L3)
        meta["emissiveLighting"] = true;
    // M10 bis L3 : réglages de matériau et carte de hauteur d'une forme ou d'un objet animé (un maillage cuit les porte dans ses
    // matériaux, comme `tint`).
    const auto putExtras = [&]() -> core::Result<>
    {
        if (!r.materialExtras.empty())
            meta["material"] = extrasJson(r.materialExtras);
        if (!r.heightMap.empty())
        {
            ImageData img;
            img.name = r.heightMap;
            img.path = under(root, r.heightMap);
            auto idx = addImage(store, img, TextureRole::kData, opt);
            if (!idx)
                return std::unexpected(idx.error());
            meta["heightMap"] = *idx;
        }
        return {};
    };

    std::vector<Bytes> meshes, gltfs;
    const auto texImage = [&]() -> core::Result<ImageData>
    {
        ImageData img;
        img.name = r.texture;
        img.path = under(root, r.texture);
        return img;
    };

    if (r.shape)
    {
        meta["shape"] = static_cast<int>(*r.shape);
        meta["tint"] = jv(r.tint);
        if (!r.texture.empty())
        {
            auto img = texImage();
            auto idx = addImage(store, *img, TextureRole::kColor, opt);
            if (!idx)
                return std::unexpected(idx.error());
            meta["texture"] = *idx;
        }
        if (auto ok = putExtras(); !ok)
            return std::unexpected(ok.error());
    }
    else
    {
        // Niveaux sources : 0 = base ; puis `lod`, `shadow.lod`, copies simplifiées de la base pour `autoLod` d'ombre.
        std::vector<std::string> sources{r.mesh};
        for (const LodEntry &e : r.lod)
            sources.push_back(e.mesh);
        for (const LodEntry &e : r.shadowLod)
            sources.push_back(e.mesh);
        std::vector<Model> loaded;
        for (const std::string &s : sources)
        {
            auto m = loadGltf(under(root, s));
            if (!m)
                return makeError(m.error().code, s + ": " + m.error().message);
            loaded.push_back(std::move(*m));
        }
        const bool animated = std::any_of(loaded.begin(), loaded.end(), isAnimated);
        if (animated && (r.autoLod || r.shadowAutoLod))
            return makeError(ErrorCode::kUnsupported, r.name + ": autoLod is not supported for an animated object (skins or animations)");
        meta["animated"] = animated;
        if (animated && r.generateLightmapUvs) // M10 L7c-8 : une lightmap est faite pour un objet qui ne bouge pas
            LOG_WARNING(r.name,
                        ": generateLightmapUvs is ignored for an animated object (skins or animations) : lightmaps are for static objects");

        Json models = Json::array();
        const std::size_t explicitCount = sources.size();
        std::size_t shadowAutoModel = 0;
        if (r.shadowAutoLod)
        {
            loaded.push_back(loaded[0]); // copie de la base, simplifiée avec les ratios de l'ombre
            shadowAutoModel = loaded.size() - 1;
        }
        std::vector<Json> lodTmp, shadowTmp;
        for (std::size_t i = 0; i < loaded.size(); ++i)
        {
            const std::string &source = sources[i < explicitCount ? i : 0];
            if (animated)
            {
                // Le glTF d'origine est embarqué tel quel ; texture et teinte sont appliquées à la lecture.
                auto glb = glbBytes(under(root, source), loaded[i]);
                if (!glb)
                    return std::unexpected(glb.error());
                gltfs.push_back(std::move(*glb));
                models.push_back(Json{{"gltf", gltfs.size() - 1}});
                continue;
            }
            Model model = loaded[i];
            ImageData override_;
            const bool hasTexture = !r.texture.empty();
            if (hasTexture)
            {
                override_.name = r.texture;
                override_.path = under(root, r.texture);
            }
            applyMaterialOverride(model, hasTexture ? &override_ : nullptr, r.textureMode, r.tint);
            ImageData height;
            height.name = r.heightMap;
            height.path = under(root, r.heightMap);
            applyMaterialExtras(model, r.materialExtras, r.heightMap.empty() ? nullptr : &height); // M10 bis L3

            const bool baseAuto = i == 0 && r.autoLod;
            const bool shadowAuto = r.shadowAutoLod && i == shadowAutoModel;
            BakeOptions bo;
            bo.optimize = opt.optimizeMesh;
            bo.quantize = opt.quantizeMesh;
            bo.lodRatios = baseAuto ? r.autoLod->ratios : shadowAuto ? r.shadowAutoLod->ratios : std::vector<float>{};
            bo.lodError = baseAuto ? r.autoLod->error : shadowAuto ? r.shadowAutoLod->error : 0.01f;
            // M10 L7c-1 : un objet statique peut recevoir une lightmap ; ses UV2 sont générées ici une fois (sans TEXCOORD_1).
            // M10 L7c-8 : de même pour un objet qui les demande (`generateLightmapUvs`, lu par `Entity::setContributeGI`).
            // Dépliées ici pour tout le modèle (`generateModelLightmapUvs`, mêmes réglages que `bakePrimitive`, mêmes octets) : une
            // primitive refusée (dégénérée) reste sans UV2, avec un avertissement, sans faire échouer la compilation ni priver les
            // suivantes de leurs UV2 (`bakePrimitive` n'a alors plus rien à déplier).
            if (r.isStatic.value_or(false) || r.generateLightmapUvs)
                if (auto made = generateModelLightmapUvs(model, bo.lightmapUv, source); !made)
                    return makeError(made.error().code, source + ": " + made.error().message);
            // M10 bis (G1090) : empreinte de la géométrie avant `bakePrimitive` (qui réordonne et quantifie les sommets), la même
            // que celle que pose la lecture des sources (`loadSourceModel`) : gardée dans la META (`encodeStructure`).
            stampSourceFingerprints(model);
            std::vector<BakedPrimitive> baked;
            for (const MeshData &mesh : model.meshes)
                for (const MeshPrimitive &p : mesh.primitives)
                {
                    auto b = bakePrimitive(p, bo);
                    if (!b)
                        return makeError(b.error().code, source + ": " + b.error().message);
                    baked.push_back(std::move(*b));
                }
            auto omesh = writeBakedMesh(baked);
            if (!omesh)
                return std::unexpected(omesh.error());
            meshes.push_back(std::move(*omesh));
            auto structure = encodeStructure(model, store, opt);
            if (!structure)
                return makeError(structure.error().code, source + ": " + structure.error().message);
            models.push_back(std::move(*structure));

            // Niveaux simplifiés réellement obtenus (au plus le nombre de ratios).
            std::size_t got = 0;
            for (const BakedPrimitive &b : baked)
                got = std::max(got, b.lods.size() - 1);
            const auto autoLevels = [&](const ResolvedAutoLod &a, std::vector<Json> &into)
            {
                const std::size_t n = std::min(got, a.ratios.size());
                if (n < a.ratios.size())
                    LOG_WARNING(r.name, ": autoLod keeps ", n, " of ", a.ratios.size(),
                                " levels (the next ones cannot be simplified enough)");
                for (std::size_t k = 0; k < n; ++k)
                    into.push_back(Json{{"model", i}, {"lod", k + 1}, {"distance", a.distances[k]}});
            };
            if (baseAuto)
                autoLevels(*r.autoLod, lodTmp);
            if (shadowAuto)
                autoLevels(*r.shadowAutoLod, shadowTmp);
        }
        meta["models"] = models;
        if (animated)
        {
            if (!r.texture.empty())
            {
                ImageData img;
                img.name = r.texture;
                img.path = under(root, r.texture);
                auto idx = addImage(store, img, TextureRole::kColor, opt);
                if (!idx)
                    return std::unexpected(idx.error());
                meta["override"] = Json{{"image", *idx}, {"mode", static_cast<int>(r.textureMode)}};
            }
            meta["tint"] = jv(r.tint);
            if (auto ok = putExtras(); !ok)
                return std::unexpected(ok.error());
        }
        // Niveaux explicites : modèle = leur indice de source (1.. pour lod, puis shadow.lod).
        for (std::size_t k = 0; k < r.lod.size(); ++k)
            lodTmp.push_back(Json{{"model", 1 + k}, {"lod", 0}, {"distance", r.lod[k].distance}});
        for (std::size_t k = 0; k < r.shadowLod.size(); ++k)
            shadowTmp.push_back(Json{{"model", 1 + r.lod.size() + k}, {"lod", 0}, {"distance", r.shadowLod[k].distance}});
        const auto byDistance = [](const Json &a, const Json &b) { return a.at("distance").get<float>() < b.at("distance").get<float>(); };
        std::stable_sort(lodTmp.begin(), lodTmp.end(), byDistance);
        std::stable_sort(shadowTmp.begin(), shadowTmp.end(), byDistance);
        meta["lod"] = lodTmp;
        meta["shadowLod"] = shadowTmp;
    }

    core::ContainerInfo info;
    info.formatVersion = kAssetFormatVersion;
    info.minReader = kAssetFormatVersion;
    info.kind = kAssetKindObject;
    core::ContainerWriter w(info);
    w.add(kTagMeta, toBytes(meta.dump()));
    for (const Bytes &m : meshes)
        w.add(kTagMesh, m);
    for (const Bytes &g : gltfs)
        w.add(kTagGltf, g);
    for (const Bytes &t : store.ktx)
        w.add(kTagText, t);
    return w.finish();
}

// ── Lecture ───────────────────────────────────────────────────────────────────

core::Result<std::uint8_t> assetKind(std::span<const std::byte> bytes)
{
    // M10 L7c-1 : lit l'en-tête des .asset de version 2 (le préchargement, version 1, reste en dessous).
    core::ContainerReadOptions ro;
    ro.readerVersion = kAssetFormatVersion;
    auto r = core::ContainerReader::open(bytes, ro, "asset");
    if (!r)
        return std::unexpected(r.error());
    return r->kind();
}

namespace
{

core::Result<Json> readMeta(const core::ContainerReader &r, const std::string &name)
{
    const core::SectionView *meta = r.find(kTagMeta);
    if (!meta)
        return makeError(ErrorCode::kParse, name + ": no META section");
    const std::string text(reinterpret_cast<const char *>(meta->data.data()), meta->data.size());
    Json j = Json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object())
        return makeError(ErrorCode::kParse, name + ": META is not valid JSON");
    const auto v = j.find("version");
    if (v == j.end() || !v->is_number_integer())
        return makeError(ErrorCode::kParse, name + ": META has no version");
    if (v->get<int>() > kObjectMetaVersion)
        return makeError(ErrorCode::kVersionMismatch,
                         name + ": META version " + std::to_string(v->get<int>()) +
                             " is newer than this engine reads: recompile the assets with orosmo build-assets");
    return j;
}

void readOptional(LoadedObject &o, const Json &meta)
{
    const auto get = [&](const char *k)
    {
        const auto it = meta.find(k);
        return it == meta.end() ? nullptr : &*it;
    };
    if (const Json *j = get("cast"))
        o.cast = boolean(*j);
    if (const Json *j = get("mode"))
        o.mode = static_cast<ShadowMode>(std::clamp(integer(*j), 0, 1));
    if (const Json *j = get("importance"))
        o.importance = static_cast<ShadowImportance>(std::clamp(integer(*j), 0, 2));
    if (const Json *j = get("maxDistance"))
        o.maxDistance = num(*j);
    if (const Json *j = get("static"))
        o.isStatic = boolean(*j);
    if (const Json *j = get("receive")) // API-24 : absent des fichiers plus anciens
        o.receive = boolean(*j);
    if (const Json *j = get("defaultAnimation"); j != nullptr && j->is_string()) // API-41 : absents des fichiers plus anciens
        o.defaultAnimation = j->get<std::string>();
    if (const Json *j = get("defaultAnimationFade"))
        o.defaultAnimationFade = std::max(num(*j), 0.0f);
    if (const Json *j = get("animationEndPose"))
        o.endPose = static_cast<EndPose>(std::clamp(integer(*j), 0, 1));
    if (const Json *j = get("glow")) // API-40 : absent des fichiers plus anciens
        o.glow = vec4(*j);
    if (const Json *j = get("emissiveLighting")) // A133 (M10 bis L3) : absent des fichiers plus anciens
        o.emissiveLighting = boolean(*j);
}

// M10 bis L3 : réglages de matériau de META (absents : aucun).
MaterialExtras metaExtras(const Json &meta)
{
    const auto it = meta.find("material");
    return it == meta.end() ? MaterialExtras{} : extrasOf(*it);
}

// M10 bis L3 : carte de hauteur (index TEXT de META) ; vide si absente.
core::Result<std::vector<std::byte>> heightMapOf(const Json &meta, const std::vector<std::span<const std::byte>> &text,
                                                 const std::string &name)
{
    const auto it = meta.find("heightMap");
    if (it == meta.end())
        return std::vector<std::byte>{};
    const int idx = integer(*it);
    if (idx < 0 || static_cast<std::size_t>(idx) >= text.size())
        return makeError(ErrorCode::kParse, name + ": heightMap refers to a missing TEXT section");
    return std::vector<std::byte>(text[static_cast<std::size_t>(idx)].begin(), text[static_cast<std::size_t>(idx)].end());
}

} // namespace

core::Result<LoadedObject> loadObject(std::span<const std::byte> bytes, std::string_view nameView)
{
    const std::string name(nameView);
    core::ContainerReadOptions ro;
    ro.readerVersion = kAssetFormatVersion;
    auto reader = core::ContainerReader::open(bytes, ro, name);
    if (!reader)
        return std::unexpected(reader.error());
    if (reader->kind() != kAssetKindObject)
        return makeError(ErrorCode::kInvalidArgument, name + ": this is a group, not an object");
    auto meta = readMeta(*reader, name);
    if (!meta)
        return std::unexpected(meta.error());

    return guarded(
        name,
        [&]() -> core::Result<LoadedObject>
        {
            LoadedObject o;
            o.name = str(at(*meta, "name"));
            o.scale = vec3(at(*meta, "scale"));
            readOptional(o, *meta);
            std::vector<std::span<const std::byte>> text;
            for (const core::SectionView *t : reader->findAll(kTagText))
                text.push_back(t->data);

            if (const auto it = meta->find("shape"); it != meta->end())
            {
                o.shape = static_cast<ShapeKind>(std::clamp(integer(*it), 0, 2));
                o.tint = vec4(at(*meta, "tint"));
                if (const auto t = meta->find("texture"); t != meta->end())
                {
                    const int idx = integer(*t);
                    if (idx < 0 || static_cast<std::size_t>(idx) >= text.size())
                        return makeError(ErrorCode::kParse, name + ": texture refers to a missing TEXT section");
                    o.shapeTexture.assign(text[static_cast<std::size_t>(idx)].begin(), text[static_cast<std::size_t>(idx)].end());
                }
                o.materialExtras = metaExtras(*meta); // M10 bis L3
                auto height = heightMapOf(*meta, text, name);
                if (!height)
                    return std::unexpected(height.error());
                o.heightMap = std::move(*height);
                return o;
            }

            o.animated = boolean(at(*meta, "animated"));
            const Json &models = at(*meta, "models");
            if (!models.is_array() || models.empty())
                return makeError(ErrorCode::kParse, name + ": META has no model");
            const auto meshSections = reader->findAll(kTagMesh);
            const auto gltfSections = reader->findAll(kTagGltf);
            std::vector<std::vector<BakedPrimitive>> baked(models.size());
            std::map<std::pair<std::size_t, std::size_t>, std::shared_ptr<const Model>> built;

            const auto build = [&](std::size_t model, std::size_t lod) -> core::Result<std::shared_ptr<const Model>>
            {
                if (model >= models.size())
                    return makeError(ErrorCode::kParse, name + ": level refers to a missing model");
                const auto key = std::make_pair(model, lod);
                if (const auto it = built.find(key); it != built.end())
                    return it->second;
                Model m;
                if (o.animated)
                {
                    const Json &g = at(models[model], "gltf");
                    const std::size_t gi = g.get<std::size_t>();
                    if (gi >= gltfSections.size())
                        return makeError(ErrorCode::kParse, name + ": missing GLTF section");
                    auto parsed = parseGltf(gltfSections[gi]->data, fs::path(), name);
                    if (!parsed)
                        return std::unexpected(parsed.error());
                    m = std::move(*parsed);
                    ImageData img;
                    const ImageData *imgPtr = nullptr;
                    TextureMode mode = TextureMode::kOverride;
                    if (const auto ov = meta->find("override"); ov != meta->end())
                    {
                        const int idx = integer(at(*ov, "image"));
                        if (idx < 0 || static_cast<std::size_t>(idx) >= text.size())
                            return makeError(ErrorCode::kParse, name + ": override refers to a missing TEXT section");
                        img.name = "override";
                        img.mimeType = "image/ktx2";
                        img.encoded.assign(text[static_cast<std::size_t>(idx)].begin(), text[static_cast<std::size_t>(idx)].end());
                        imgPtr = &img;
                        mode = static_cast<TextureMode>(std::clamp(integer(at(*ov, "mode")), 0, 1));
                    }
                    applyMaterialOverride(m, imgPtr, mode, vec4(at(*meta, "tint")));
                    auto height = heightMapOf(*meta, text, name); // M10 bis L3
                    if (!height)
                        return std::unexpected(height.error());
                    ImageData heightImg;
                    heightImg.name = "heightMap";
                    heightImg.mimeType = "image/ktx2";
                    heightImg.encoded = std::move(*height);
                    applyMaterialExtras(m, metaExtras(*meta), heightImg.encoded.empty() ? nullptr : &heightImg);
                }
                else
                {
                    if (model >= meshSections.size())
                        return makeError(ErrorCode::kParse, name + ": missing MESH section");
                    if (baked[model].empty())
                    {
                        auto b = readBakedMesh(meshSections[model]->data);
                        if (!b)
                            return makeError(b.error().code, name + ": " + b.error().message);
                        baked[model] = std::move(*b);
                    }
                    auto decoded = decodeStructure(models[model], baked[model], lod, text);
                    if (!decoded)
                        return makeError(decoded.error().code, name + ": " + decoded.error().message);
                    m = std::move(*decoded);
                }
                auto ptr = std::make_shared<const Model>(std::move(m));
                built[key] = ptr;
                return ptr;
            };

            auto base = build(0, 0);
            if (!base)
                return std::unexpected(base.error());
            o.model = *base;
            const auto levels = [&](const char *key, std::vector<LoadedLevel> &into) -> core::Result<>
            {
                float previous = 0.0f;
                for (const Json &l : at(*meta, key))
                {
                    const std::size_t model = at(l, "model").get<std::size_t>();
                    const std::size_t lod = at(l, "lod").get<std::size_t>();
                    const float distance = num(at(l, "distance"));
                    if (!(distance > previous))
                        return makeError(ErrorCode::kParse, name + ": " + key + " distances must be increasing");
                    previous = distance;
                    auto m = build(model, lod);
                    if (!m)
                        return std::unexpected(m.error());
                    into.push_back(LoadedLevel{*m, distance});
                }
                return {};
            };
            if (auto ok = levels("lod", o.lod); !ok)
                return std::unexpected(ok.error());
            if (auto ok = levels("shadowLod", o.shadowLod); !ok)
                return std::unexpected(ok.error());
            return o;
        });
}

// ── Développement : sans compiler ─────────────────────────────────────────────

namespace
{

core::Result<std::shared_ptr<const Model>> loadSourceModel(const fs::path &root, const std::string &mesh, const ResolvedObject &r)
{
    auto m = loadGltf(under(root, mesh));
    if (!m)
        return makeError(m.error().code, mesh + ": " + m.error().message);
    ImageData img;
    if (!r.texture.empty())
    {
        img.name = r.texture;
        img.path = under(root, r.texture);
    }
    applyMaterialOverride(*m, r.texture.empty() ? nullptr : &img, r.textureMode, r.tint);
    ImageData height; // M10 bis L3
    if (!r.heightMap.empty())
    {
        height.name = r.heightMap;
        height.path = under(root, r.heightMap);
    }
    applyMaterialExtras(*m, r.materialExtras, r.heightMap.empty() ? nullptr : &height);
    // M10 L7c-8 : UV2 demandées par le fichier (`generateLightmapUvs`) : générées ici aussi, à la lecture des sources, avec les
    // mêmes réglages que la compilation (`BakeOptions::lightmapUv` par défaut). Un modèle animé n'en reçoit pas.
    if (r.generateLightmapUvs)
    {
        if (isAnimated(*m))
            LOG_WARNING(mesh,
                        ": generateLightmapUvs is ignored for an animated model (skins or animations) : lightmaps are for static objects");
        else if (auto made = generateModelLightmapUvs(*m, {}, mesh); !made) // primitive refusée : sans UV2, un avertissement
            return makeError(made.error().code, mesh + ": " + made.error().message);
    }
    // M10 bis (G1090) : empreinte de la géométrie lue (UV2 comprises), celle que la compilation garde dans le `.asset`.
    if (!isAnimated(*m))
        stampSourceFingerprints(*m);
    return std::make_shared<const Model>(std::move(*m));
}

// Copie de `base` dont les primitives viennent du niveau `lod` des primitives cuites.
core::Result<std::shared_ptr<const Model>> simplifiedCopy(const Model &base, const std::vector<BakedPrimitive> &baked, std::size_t lod)
{
    Model m = base;
    std::size_t next = 0;
    for (MeshData &mesh : m.meshes)
        for (MeshPrimitive &p : mesh.primitives)
        {
            const BakedPrimitive &b = baked[next++];
            auto u = unbake(b, std::min(lod, b.lods.size() - 1));
            if (!u)
                return std::unexpected(u.error());
            p = std::move(*u);
        }
    return std::make_shared<const Model>(std::move(m));
}

core::Result<> addAutoLevels(const ResolvedAutoLod &a, const Model &base, const std::string &who, std::vector<LoadedLevel> &into)
{
    BakeOptions bo;
    bo.lodRatios = a.ratios;
    bo.lodError = a.error;
    std::vector<BakedPrimitive> baked;
    std::size_t got = 0;
    for (const MeshData &mesh : base.meshes)
        for (const MeshPrimitive &p : mesh.primitives)
        {
            auto b = bakePrimitive(p, bo);
            if (!b)
                return std::unexpected(b.error());
            got = std::max(got, b->lods.size() - 1);
            baked.push_back(std::move(*b));
        }
    const std::size_t n = std::min(got, a.ratios.size());
    if (n < a.ratios.size())
        LOG_WARNING(who, ": autoLod keeps ", n, " of ", a.ratios.size(), " levels (the next ones cannot be simplified enough)");
    for (std::size_t k = 0; k < n; ++k)
    {
        auto copy = simplifiedCopy(base, baked, k + 1);
        if (!copy)
            return std::unexpected(copy.error());
        into.push_back(LoadedLevel{*copy, a.distances[k]});
    }
    return {};
}

} // namespace

core::Result<LoadedObject> loadObjectSource(const ResolvedObject &r, const fs::path &root)
{
    LoadedObject o;
    o.name = r.name;
    o.scale = r.scale;
    o.cast = r.cast;
    o.mode = r.mode;
    o.importance = r.importance;
    o.maxDistance = r.maxDistance;
    o.isStatic = r.isStatic;
    o.receive = r.receive;
    o.defaultAnimation = r.defaultAnimation; // API-41
    o.defaultAnimationFade = r.defaultAnimationFade;
    o.endPose = r.endPose;
    o.glow = r.glow;
    o.emissiveLighting = r.emissiveLighting; // A133 (M10 bis L3)
    if (r.shape)
    {
        o.materialExtras = r.materialExtras; // M10 bis L3 : une forme les garde à part (comme `tint`)
        if (!r.heightMap.empty())
        {
            auto bytes = readFile(under(root, r.heightMap));
            if (!bytes)
                return makeError(bytes.error().code, r.heightMap + ": " + bytes.error().message);
            o.heightMap = std::move(*bytes);
        }
        o.shape = r.shape;
        o.tint = r.tint;
        if (!r.texture.empty())
        {
            auto bytes = readFile(under(root, r.texture));
            if (!bytes)
                return makeError(bytes.error().code, r.texture + ": " + bytes.error().message);
            o.shapeTexture = std::move(*bytes);
        }
        return o;
    }
    auto base = loadSourceModel(root, r.mesh, r);
    if (!base)
        return std::unexpected(base.error());
    o.model = *base;
    o.animated = isAnimated(**base);
    if (o.animated && (r.autoLod || r.shadowAutoLod))
        return makeError(ErrorCode::kUnsupported, r.name + ": autoLod is not supported for an animated object (skins or animations)");
    const auto fill = [&](const std::vector<LodEntry> &explicitLevels, const std::optional<ResolvedAutoLod> &a,
                          std::vector<LoadedLevel> &into) -> core::Result<>
    {
        for (const LodEntry &e : explicitLevels)
        {
            auto m = loadSourceModel(root, e.mesh, r);
            if (!m)
                return std::unexpected(m.error());
            into.push_back(LoadedLevel{*m, e.distance});
        }
        if (a)
            if (auto ok = addAutoLevels(*a, **base, r.name, into); !ok)
                return ok;
        std::stable_sort(into.begin(), into.end(), [](const LoadedLevel &x, const LoadedLevel &y) { return x.distance < y.distance; });
        return {};
    };
    if (auto ok = fill(r.lod, r.autoLod, o.lod); !ok)
        return std::unexpected(ok.error());
    if (auto ok = fill(r.shadowLod, r.shadowAutoLod, o.shadowLod); !ok)
        return std::unexpected(ok.error());
    return o;
}

// ── Groupes ───────────────────────────────────────────────────────────────────

ShadowParams shadowParamsOf(const ResolvedObject &o)
{
    return ShadowParams{o.cast, o.mode, o.importance, o.maxDistance, o.isStatic, o.receive};
}
ShadowParams shadowParamsOf(const LoadedObject &o)
{
    return ShadowParams{o.cast, o.mode, o.importance, o.maxDistance, o.isStatic, o.receive};
}
ShadowParams shadowParamsOf(const ShadowDesc &d)
{
    return ShadowParams{d.cast, d.mode, d.importance, d.maxDistance, d.isStatic, d.receive};
}

namespace
{
Json shadowJson(const ShadowParams &o)
{
    Json p = Json::object();
    if (o.cast)
        p["cast"] = *o.cast;
    if (o.mode)
        p["mode"] = static_cast<int>(*o.mode);
    if (o.importance)
        p["importance"] = static_cast<int>(*o.importance);
    if (o.maxDistance)
        p["maxDistance"] = *o.maxDistance;
    if (o.isStatic)
        p["static"] = *o.isStatic;
    if (o.receive)
        p["receive"] = *o.receive;
    return p;
}

ShadowParams readShadow(const Json &j)
{
    LoadedObject tmp;
    readOptional(tmp, j);
    return shadowParamsOf(tmp);
}

Json paramsJson(const ResolvedObject &o)
{
    Json p = Json::object();
    p["scale"] = jv(o.scale);
    if (o.cast)
        p["cast"] = *o.cast;
    if (o.mode)
        p["mode"] = static_cast<int>(*o.mode);
    if (o.importance)
        p["importance"] = static_cast<int>(*o.importance);
    if (o.maxDistance)
        p["maxDistance"] = *o.maxDistance;
    if (o.isStatic)
        p["static"] = *o.isStatic;
    if (o.receive)
        p["receive"] = *o.receive;
    return p;
}
} // namespace

core::Result<CompiledGroup> compileGroup(const ResolvedGroup &group, const fs::path &root, const CompileOptions &options)
{
    CompiledGroup out;
    Json meta = Json::object();
    meta["version"] = 1;
    meta["name"] = group.name;
    Json place = Json::object();
    if (group.placement.position)
        place["position"] = jv(*group.placement.position);
    if (group.placement.rotation)
        place["rotation"] = jv(*group.placement.rotation);
    if (group.placement.scale)
        place["scale"] = jv(*group.placement.scale);
    meta["placement"] = place;
    Json entries = Json::array();
    std::map<std::string, std::uint64_t> written; // chemin -> empreinte
    for (const ResolvedEntry &e : group.entries)
    {
        // Objet partagé : le fichier est celui de l'objet seul (le même que l'outil compile pour lui) ; les réglages du groupe
        // (échelle, ombres) sont dans l'index. Sinon une variante, compilée avec les `defaults` du groupe.
        auto bytes = compileObject(e.shared ? e.standalone : e.object, root, options);
        if (!bytes)
            return makeError(bytes.error().code, e.path + ": " + bytes.error().message);
        const std::uint64_t hash = fnv(*bytes);
        std::string path = assetPathFor(e.path);
        if (!e.shared)
        {
            const std::string stem = path.substr(0, path.size() - 6); // sans ".asset"
            path = stem + "." + hex16(hash).substr(0, 8) + ".asset";
        }
        if (const auto it = written.find(path); it == written.end())
        {
            written[path] = hash;
            out.objects.push_back(CompiledFile{path, *bytes});
        }
        else if (it->second != hash)
            return makeError(ErrorCode::kInvalidArgument, path + ": two different objects compile to the same file");
        entries.push_back(Json{{"asset", path},
                               {"hash", hex16(hash)},
                               {"size", bytes->size()},
                               {"name", e.object.name},
                               {"position", jv(e.local.position)},
                               {"rotation", jv(e.local.rotation)},
                               {"scale", jv(e.local.scale)},
                               {"params", paramsJson(e.object)},
                               {"own", shadowJson(shadowParamsOf(e.standalone))}});
    }
    meta["entries"] = entries;
    meta["defaults"] = shadowJson(shadowParamsOf(group.defaults.shadow));
    core::ContainerInfo info;
    info.formatVersion = kAssetFormatVersion;
    info.minReader = kAssetFormatVersion;
    info.kind = kAssetKindGroup;
    core::ContainerWriter w(info);
    w.add(kTagMeta, toBytes(meta.dump()));
    auto file = w.finish();
    if (!file)
        return std::unexpected(file.error());
    out.group = std::move(*file);
    return out;
}

core::Result<GroupIndex> readGroupIndex(std::span<const std::byte> bytes, std::string_view nameView)
{
    const std::string name(nameView);
    core::ContainerReadOptions ro;
    ro.readerVersion = kAssetFormatVersion;
    auto reader = core::ContainerReader::open(bytes, ro, name);
    if (!reader)
        return std::unexpected(reader.error());
    if (reader->kind() != kAssetKindGroup)
        return makeError(ErrorCode::kInvalidArgument, name + ": this is an object, not a group");
    auto meta = readMeta(*reader, name);
    if (!meta)
        return std::unexpected(meta.error());
    return guarded(name,
                   [&]() -> core::Result<GroupIndex>
                   {
                       GroupIndex g;
                       g.name = str(at(*meta, "name"));
                       const Json &p = at(*meta, "placement");
                       if (const auto it = p.find("position"); it != p.end())
                           g.placement.position = vec3(*it);
                       if (const auto it = p.find("rotation"); it != p.end())
                           g.placement.rotation = vec3(*it);
                       if (const auto it = p.find("scale"); it != p.end())
                           g.placement.scale = vec3(*it);
                       for (const Json &e : at(*meta, "entries"))
                       {
                           GroupIndexEntry x;
                           x.asset = str(at(e, "asset"));
                           const std::string h = str(at(e, "hash"));
                           if (h.size() != 16 || h.find_first_not_of("0123456789abcdef") != std::string::npos)
                               return makeError(ErrorCode::kParse, name + ": bad hash for " + x.asset);
                           x.hash = std::stoull(h, nullptr, 16);
                           x.size = at(e, "size").get<std::uint64_t>();
                           x.name = str(at(e, "name"));
                           x.local = Transform{vec3(at(e, "position")), vec3(at(e, "rotation")), vec3(at(e, "scale"))};
                           const Json &pj = at(e, "params");
                           x.params.scale = vec3(at(pj, "scale"));
                           LoadedObject tmp;
                           readOptional(tmp, pj);
                           x.params.cast = tmp.cast;
                           x.params.mode = tmp.mode;
                           x.params.importance = tmp.importance;
                           x.params.maxDistance = tmp.maxDistance;
                           x.params.isStatic = tmp.isStatic;
                           x.params.receive = tmp.receive;
                           const auto own = e.find("own");
                           x.own = own != e.end() ? readShadow(*own) : shadowParamsOf(tmp);
                           g.entries.push_back(std::move(x));
                       }
                       if (const auto d = meta->find("defaults"); d != meta->end())
                           g.defaults = readShadow(*d);
                       return g;
                   });
}

ReadBytes fileBytesReader(fs::path root)
{
    return [root = std::move(root)](const std::string &path) { return readFile(root / fs::path(path)); };
}

core::Result<LoadedGroup> loadGroup(std::span<const std::byte> bytes, const ReadBytes &read, std::string_view name)
{
    auto index = readGroupIndex(bytes, name);
    if (!index)
        return std::unexpected(index.error());
    LoadedGroup out;
    std::map<std::string, LoadedObject> cache;
    for (const GroupIndexEntry &e : index->entries)
    {
        auto it = cache.find(e.asset);
        if (it == cache.end())
        {
            auto file = read(e.asset);
            if (!file)
                return makeError(file.error().code, std::string(name) + ": " + e.asset + ": " + file.error().message);
            if (file->size() != e.size || fnv(*file) != e.hash)
                return makeError(ErrorCode::kParse,
                                 std::string(name) + ": " + e.asset +
                                     " changed since the group was compiled: recompile the assets with orosmo build-assets");
            auto obj = loadObject(*file, e.asset);
            if (!obj)
                return std::unexpected(obj.error());
            it = cache.emplace(e.asset, std::move(*obj)).first;
        }
        LoadedObject copy = it->second; // modèles partagés (shared_ptr), réglages de l'entrée par-dessus
        copy.scale = e.params.scale;
        copy.cast = e.params.cast;
        copy.mode = e.params.mode;
        copy.importance = e.params.importance;
        copy.maxDistance = e.params.maxDistance;
        copy.isStatic = e.params.isStatic;
        copy.receive = e.params.receive;
        out.objects.push_back(std::make_shared<const LoadedObject>(std::move(copy)));
    }
    out.index = std::move(*index);
    return out;
}

core::Result<LoadedSourceGroup> loadGroupSource(const std::string &path, const fs::path &root)
{
    auto group = resolveGroup(path, fileReader(root.string()));
    if (!group)
        return std::unexpected(group.error());
    LoadedSourceGroup out;
    for (const ResolvedEntry &e : group->entries)
    {
        auto obj = loadObjectSource(e.object, root);
        if (!obj)
            return makeError(obj.error().code, e.path + ": " + obj.error().message);
        out.objects.push_back(std::make_shared<const LoadedObject>(std::move(*obj)));
    }
    out.group = std::move(*group);
    return out;
}

} // namespace orosmo::assets
