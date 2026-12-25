#include "orosmo/assets/object_desc.hpp"

#include "orosmo/core/log.hpp"
#include "orosmo/core/serialization.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <glm/gtc/quaternion.hpp>

namespace orosmo::assets
{

using core::ErrorCode;
using core::Json;
using core::makeError;

namespace
{

// ── Chemins ──
bool hasDrive(std::string_view s) { return s.size() >= 2 && s[1] == ':' && std::isalpha(static_cast<unsigned char>(s[0])); }

// ── Analyse ──
struct Ctx
{
    std::string file;
    std::vector<std::string> *warnings;
    std::string baseDir; // dossier du fichier, sans `/` final
};

std::string dirOf(std::string_view file)
{
    const auto slash = file.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(file.substr(0, slash));
}

core::Error err(const Ctx &c, ErrorCode code, const std::string &path, const std::string &what)
{
    return core::Error{code, c.file + ": " + (path.empty() ? "" : path + ": ") + what, std::source_location::current()};
}
#define FAIL_AT(c, code, path, what) return std::unexpected(err(c, code, path, what))

std::string sub(const std::string &path, const char *key) { return path.empty() ? std::string(key) : path + "." + key; }
std::string idx(const std::string &path, std::size_t i) { return path + "[" + std::to_string(i) + "]"; }

void warn(const Ctx &c, const std::string &path, const std::string &key)
{
    const std::string msg = c.file + ": " + sub(path, key.c_str()) + ": unknown field, ignored";
    LOG_WARNING(msg);
    if (c.warnings)
        c.warnings->push_back(msg);
}

// Refuse les champs inconnus de `j` (avertissement) ; `known` : noms permis.
void checkKeys(const Ctx &c, const Json &j, const std::string &path, std::initializer_list<const char *> known)
{
    for (auto it = j.begin(); it != j.end(); ++it)
    {
        bool ok = false;
        for (const char *k : known)
            ok = ok || it.key() == k;
        if (!ok)
            warn(c, path, it.key());
    }
}

core::Result<const Json *> field(const Ctx &c, const Json &obj, const char *key, const std::string &path)
{
    const auto it = obj.find(key);
    if (it == obj.end())
        return static_cast<const Json *>(nullptr);
    if (it->is_null())
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "null is not allowed (omit the field instead)");
    return &*it;
}

core::Result<const Json *> object(const Ctx &c, const Json &obj, const char *key, const std::string &path)
{
    auto f = field(c, obj, key, path);
    if (f && *f && !(*f)->is_object())
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "expected an object");
    return f;
}

core::Result<std::optional<std::string>> getString(const Ctx &c, const Json &obj, const char *key, const std::string &path)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<std::string>();
    if (!(*f)->is_string() || (*f)->template get<std::string>().empty())
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "expected a non-empty string");
    return std::optional<std::string>((*f)->template get<std::string>());
}

core::Result<std::optional<bool>> getBool(const Ctx &c, const Json &obj, const char *key, const std::string &path)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<bool>();
    if (!(*f)->is_boolean())
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "expected true or false");
    return std::optional<bool>((*f)->template get<bool>());
}

core::Result<float> numberAt(const Ctx &c, const Json &j, const std::string &path)
{
    if (!j.is_number())
        FAIL_AT(c, ErrorCode::kParse, path, "expected a number");
    const double d = j.template get<double>();
    if (!std::isfinite(d) || std::abs(d) > 1e30)
        FAIL_AT(c, ErrorCode::kParse, path, "number out of range");
    return static_cast<float>(d);
}

core::Result<std::optional<float>> getNumber(const Ctx &c, const Json &obj, const char *key, const std::string &path, float min,
                                             bool minExclusive)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<float>();
    auto v = numberAt(c, **f, sub(path, key));
    if (!v)
        return std::unexpected(v.error());
    if (minExclusive ? !(*v > min) : !(*v >= min))
        FAIL_AT(c, ErrorCode::kParse, sub(path, key),
                std::string("must be ") + (minExclusive ? "greater than " : "at least ") + std::to_string(min));
    return std::optional<float>(*v);
}

// Nombre dans [min, max] (M10 bis L3).
core::Result<std::optional<float>> getInRange(const Ctx &c, const Json &obj, const char *key, const std::string &path, float min, float max)
{
    auto v = getNumber(c, obj, key, path, min, false);
    if (v && *v && **v > max)
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "must be at most " + std::to_string(max));
    return v;
}

// Entier dans [min, max] (M10 bis L3).
core::Result<std::optional<int>> getInt(const Ctx &c, const Json &obj, const char *key, const std::string &path, int min, int max)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<int>();
    if (!(*f)->is_number_integer())
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "expected an integer");
    const auto v = (*f)->template get<std::int64_t>();
    if (v < min || v > max)
        FAIL_AT(c, ErrorCode::kParse, sub(path, key), "must be between " + std::to_string(min) + " and " + std::to_string(max));
    return std::optional<int>(static_cast<int>(v));
}

template <int N>
core::Result<std::optional<glm::vec<N, float>>> getVec(const Ctx &c, const Json &obj, const char *key, const std::string &path, float min,
                                                       bool minExclusive, bool checkMin)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    using V = glm::vec<N, float>;
    if (!*f)
        return std::optional<V>();
    const std::string p = sub(path, key);
    if (!(*f)->is_array() || (*f)->size() != static_cast<std::size_t>(N))
        FAIL_AT(c, ErrorCode::kParse, p, "expected an array of " + std::to_string(N) + " numbers");
    V out{};
    for (int i = 0; i < N; ++i)
    {
        auto v = numberAt(c, (**f)[static_cast<std::size_t>(i)], idx(p, static_cast<std::size_t>(i)));
        if (!v)
            return std::unexpected(v.error());
        if (checkMin && (minExclusive ? !(*v > min) : !(*v >= min)))
            FAIL_AT(c, ErrorCode::kParse, idx(p, static_cast<std::size_t>(i)), "value out of range");
        out[i] = *v;
    }
    return std::optional<V>(out);
}

template <typename E>
core::Result<std::optional<E>> getEnum(const Ctx &c, const Json &obj, const char *key, const std::string &path,
                                       std::initializer_list<std::pair<const char *, E>> names)
{
    auto s = getString(c, obj, key, path);
    if (!s)
        return std::unexpected(s.error());
    if (!*s)
        return std::optional<E>();
    std::string all;
    for (const auto &[n, v] : names)
    {
        if (**s == n)
            return std::optional<E>(v);
        all += (all.empty() ? "" : ", ") + std::string(n);
    }
    FAIL_AT(c, ErrorCode::kParse, sub(path, key), "unknown value \"" + **s + "\" (expected: " + all + ")");
}

core::Result<std::string> assetPath(const Ctx &c, const std::string &path, const std::string &rel)
{
    auto joined = joinAssetPath(c.file, rel);
    if (!joined)
        FAIL_AT(c, joined.error().code, path, joined.error().message);
    return *joined;
}

core::Result<std::optional<std::string>> getPath(const Ctx &c, const Json &obj, const char *key, const std::string &path)
{
    auto s = getString(c, obj, key, path);
    if (!s)
        return std::unexpected(s.error());
    if (!*s)
        return s;
    auto p = assetPath(c, sub(path, key), **s);
    if (!p)
        return std::unexpected(p.error());
    return std::optional<std::string>(*p);
}

core::Result<std::optional<std::vector<LodEntry>>> getLod(const Ctx &c, const Json &obj, const std::string &path)
{
    auto f = field(c, obj, "lod", path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<std::vector<LodEntry>>();
    const std::string p = sub(path, "lod");
    if (!(*f)->is_array())
        FAIL_AT(c, ErrorCode::kParse, p, "expected an array");
    std::vector<LodEntry> out;
    for (std::size_t i = 0; i < (*f)->size(); ++i)
    {
        const Json &e = (**f)[i];
        const std::string ep = idx(p, i);
        if (!e.is_object())
            FAIL_AT(c, ErrorCode::kParse, ep, "expected an object { \"mesh\", \"distance\" }");
        checkKeys(c, e, ep, {"mesh", "distance"});
        auto mesh = getPath(c, e, "mesh", ep);
        if (!mesh)
            return std::unexpected(mesh.error());
        if (!*mesh)
            FAIL_AT(c, ErrorCode::kParse, sub(ep, "mesh"), "required field is missing");
        auto dist = getNumber(c, e, "distance", ep, 0.0f, true);
        if (!dist)
            return std::unexpected(dist.error());
        if (!*dist)
            FAIL_AT(c, ErrorCode::kParse, sub(ep, "distance"), "required field is missing");
        if (!out.empty() && !(**dist > out.back().distance))
            FAIL_AT(c, ErrorCode::kParse, sub(ep, "distance"), "distances must be strictly increasing");
        out.push_back(LodEntry{**mesh, **dist});
    }
    return std::optional<std::vector<LodEntry>>(std::move(out));
}

core::Result<std::optional<std::vector<float>>> getFloats(const Ctx &c, const Json &obj, const char *key, const std::string &path,
                                                          float min, bool exclusiveMin, float max, bool strictOrderUp, bool strictOrderDown)
{
    auto f = field(c, obj, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return std::optional<std::vector<float>>();
    const std::string p = sub(path, key);
    if (!(*f)->is_array())
        FAIL_AT(c, ErrorCode::kParse, p, "expected an array of numbers");
    std::vector<float> out;
    for (std::size_t i = 0; i < (*f)->size(); ++i)
    {
        auto v = numberAt(c, (**f)[i], idx(p, i));
        if (!v)
            return std::unexpected(v.error());
        if ((exclusiveMin ? !(*v > min) : !(*v >= min)) || *v > max)
            FAIL_AT(c, ErrorCode::kParse, idx(p, i), "value out of range");
        if (!out.empty() && ((strictOrderUp && !(*v > out.back())) || (strictOrderDown && !(*v < out.back()))))
            FAIL_AT(c, ErrorCode::kParse, idx(p, i),
                    strictOrderUp ? "values must be strictly increasing" : "values must be strictly decreasing");
        out.push_back(*v);
    }
    return std::optional<std::vector<float>>(std::move(out));
}

core::Result<AutoLodDesc> getAutoLod(const Ctx &c, const Json &obj, const std::string &path)
{
    AutoLodDesc out;
    auto f = object(c, obj, "autoLod", path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return out;
    const std::string p = sub(path, "autoLod");
    checkKeys(c, **f, p, {"ratios", "distances", "error"});
    auto ratios = getFloats(c, **f, "ratios", p, 0.0f, true, 1.0f, false, true);
    if (!ratios)
        return std::unexpected(ratios.error());
    auto dists = getFloats(c, **f, "distances", p, 0.0f, true, 1e30f, true, false);
    if (!dists)
        return std::unexpected(dists.error());
    auto error = getNumber(c, **f, "error", p, 0.0f, true);
    if (!error)
        return std::unexpected(error.error());
    out.ratios = std::move(*ratios);
    out.distances = std::move(*dists);
    out.error = *error;
    return out;
}

// M10 bis L3 (REN-12a) : `clearcoat`, `sheen`, `transmission`, `volume`, `ior`, `parallax` de `material`.
core::Result<> getMaterialExtensions(const Ctx &c, const Json &m, const std::string &p, MaterialDesc &out)
{
    // Vecteur de trois composantes dans [0, 1].
    const auto color01 = [&](const Json &obj, const char *key, const std::string &path) -> core::Result<std::optional<core::Vec3>>
    {
        auto v = getVec<3>(c, obj, key, path, 0.0f, false, true);
        if (v && *v)
            for (int i = 0; i < 3; ++i)
                if ((**v)[i] > 1.0f)
                    FAIL_AT(c, ErrorCode::kParse, idx(sub(path, key), static_cast<std::size_t>(i)), "value out of range (0 to 1)");
        return v;
    };
    if (auto f = object(c, m, "clearcoat", p); !f)
        return std::unexpected(f.error());
    else if (*f)
    {
        const std::string q = sub(p, "clearcoat");
        checkKeys(c, **f, q, {"factor", "roughnessFactor"});
        auto factor = getInRange(c, **f, "factor", q, 0.0f, 1.0f);
        if (!factor)
            return std::unexpected(factor.error());
        auto rough = getInRange(c, **f, "roughnessFactor", q, 0.0f, 1.0f);
        if (!rough)
            return std::unexpected(rough.error());
        out.clearcoat = ClearcoatDesc{*factor, *rough};
    }
    if (auto f = object(c, m, "sheen", p); !f)
        return std::unexpected(f.error());
    else if (*f)
    {
        const std::string q = sub(p, "sheen");
        checkKeys(c, **f, q, {"colorFactor", "roughnessFactor"});
        auto color = color01(**f, "colorFactor", q);
        if (!color)
            return std::unexpected(color.error());
        auto rough = getInRange(c, **f, "roughnessFactor", q, 0.0f, 1.0f);
        if (!rough)
            return std::unexpected(rough.error());
        out.sheen = SheenDesc{*color, *rough};
    }
    if (auto f = object(c, m, "transmission", p); !f)
        return std::unexpected(f.error());
    else if (*f)
    {
        const std::string q = sub(p, "transmission");
        checkKeys(c, **f, q, {"factor"});
        auto factor = getInRange(c, **f, "factor", q, 0.0f, 1.0f);
        if (!factor)
            return std::unexpected(factor.error());
        out.transmission = TransmissionDesc{*factor};
    }
    if (auto f = object(c, m, "volume", p); !f)
        return std::unexpected(f.error());
    else if (*f)
    {
        const std::string q = sub(p, "volume");
        checkKeys(c, **f, q, {"thicknessFactor", "attenuationDistance", "attenuationColor"});
        auto thickness = getNumber(c, **f, "thicknessFactor", q, 0.0f, false);
        if (!thickness)
            return std::unexpected(thickness.error());
        auto distance = getNumber(c, **f, "attenuationDistance", q, 0.0f, true);
        if (!distance)
            return std::unexpected(distance.error());
        auto color = color01(**f, "attenuationColor", q);
        if (!color)
            return std::unexpected(color.error());
        out.volume = VolumeDesc{*thickness, *distance, *color};
    }
    auto ior = getNumber(c, m, "ior", p, 1.0f, false);
    if (!ior)
        return std::unexpected(ior.error());
    out.ior = *ior;
    if (auto f = object(c, m, "parallax", p); !f)
        return std::unexpected(f.error());
    else if (*f)
    {
        const std::string q = sub(p, "parallax");
        checkKeys(c, **f, q, {"heightMap", "heightScale", "parallaxMinSteps", "parallaxMaxSteps"});
        auto map = getPath(c, **f, "heightMap", q);
        if (!map)
            return std::unexpected(map.error());
        auto scale = getNumber(c, **f, "heightScale", q, 0.0f, false);
        if (!scale)
            return std::unexpected(scale.error());
        auto minSteps = getInt(c, **f, "parallaxMinSteps", q, 1, kMaxParallaxSteps);
        if (!minSteps)
            return std::unexpected(minSteps.error());
        auto maxSteps = getInt(c, **f, "parallaxMaxSteps", q, 1, kMaxParallaxSteps);
        if (!maxSteps)
            return std::unexpected(maxSteps.error());
        if (*minSteps && *maxSteps && **minSteps > **maxSteps)
            FAIL_AT(c, ErrorCode::kParse, sub(q, "parallaxMinSteps"), "must not exceed parallaxMaxSteps");
        out.parallax = ParallaxDesc{std::move(*map), *scale, *minSteps, *maxSteps};
    }
    return {};
}

core::Result<MaterialDesc> getMaterial(const Ctx &c, const Json &obj, const std::string &path)
{
    MaterialDesc out;
    auto f = object(c, obj, "material", path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return out;
    const std::string p = sub(path, "material");
    checkKeys(c, **f, p, {"texture", "textureMode", "tint", "glow", "clearcoat", "sheen", "transmission", "volume", "ior", "parallax"});
    auto tex = getPath(c, **f, "texture", p);
    if (!tex)
        return std::unexpected(tex.error());
    auto mode =
        getEnum<TextureMode>(c, **f, "textureMode", p, {{"override", TextureMode::kOverride}, {"fallback", TextureMode::kFallback}});
    if (!mode)
        return std::unexpected(mode.error());
    auto tint = getVec<4>(c, **f, "tint", p, 0.0f, false, true);
    if (!tint)
        return std::unexpected(tint.error());
    out.texture = std::move(*tex);
    out.textureMode = *mode;
    out.tint = *tint;
    // API-40 : `glow` : { "color": [r, g, b], "strength": s }.
    auto g = object(c, **f, "glow", p);
    if (!g)
        return std::unexpected(g.error());
    if (*g)
    {
        const std::string gp = sub(p, "glow");
        checkKeys(c, **g, gp, {"color", "strength", "emissiveLighting"});
        auto color = getVec<3>(c, **g, "color", gp, 0.0f, false, true);
        if (!color)
            return std::unexpected(color.error());
        auto strength = getNumber(c, **g, "strength", gp, 0.0f, false);
        if (!strength)
            return std::unexpected(strength.error());
        auto lighting = getBool(c, **g, "emissiveLighting", gp); // A133
        if (!lighting)
            return std::unexpected(lighting.error());
        out.glow.color = *color;
        out.glow.strength = *strength;
        out.glow.emissiveLighting = *lighting;
    }
    if (auto ok = getMaterialExtensions(c, **f, p, out); !ok)
        return std::unexpected(ok.error());
    return out;
}

core::Result<ShadowDesc> getShadow(const Ctx &c, const Json &obj, const std::string &path)
{
    ShadowDesc out;
    auto f = object(c, obj, "shadow", path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return out;
    const std::string p = sub(path, "shadow");
    checkKeys(c, **f, p, {"cast", "mode", "importance", "maxDistance", "static", "receive", "lod", "autoLod"});
    auto cast = getBool(c, **f, "cast", p);
    if (!cast)
        return std::unexpected(cast.error());
    auto mode = getEnum<ShadowMode>(c, **f, "mode", p, {{"ordinary", ShadowMode::kOrdinary}, {"dedicated", ShadowMode::kDedicated}});
    if (!mode)
        return std::unexpected(mode.error());
    auto imp = getEnum<ShadowImportance>(
        c, **f, "importance", p,
        {{"hero", ShadowImportance::kHero}, {"normal", ShadowImportance::kNormal}, {"minor", ShadowImportance::kMinor}});
    if (!imp)
        return std::unexpected(imp.error());
    auto maxd = getNumber(c, **f, "maxDistance", p, 0.0f, false);
    if (!maxd)
        return std::unexpected(maxd.error());
    auto st = getBool(c, **f, "static", p);
    if (!st)
        return std::unexpected(st.error());
    auto receive = getBool(c, **f, "receive", p);
    if (!receive)
        return std::unexpected(receive.error());
    auto lod = getLod(c, **f, p);
    if (!lod)
        return std::unexpected(lod.error());
    auto autoLod = getAutoLod(c, **f, p);
    if (!autoLod)
        return std::unexpected(autoLod.error());
    out.cast = *cast;
    out.mode = *mode;
    out.importance = *imp;
    out.maxDistance = *maxd;
    out.isStatic = *st;
    out.receive = *receive;
    out.lod = std::move(*lod);
    out.autoLod = std::move(*autoLod);
    return out;
}

// Champs communs à l'objet et aux `defaults` d'un groupe.
core::Result<ObjectDesc> getCommon(const Ctx &c, const Json &j, const std::string &path)
{
    ObjectDesc out;
    auto mat = getMaterial(c, j, path);
    if (!mat)
        return std::unexpected(mat.error());
    auto scale = getVec<3>(c, j, "scale", path, 0.0f, true, true);
    if (!scale)
        return std::unexpected(scale.error());
    auto lod = getLod(c, j, path);
    if (!lod)
        return std::unexpected(lod.error());
    auto autoLod = getAutoLod(c, j, path);
    if (!autoLod)
        return std::unexpected(autoLod.error());
    auto shadow = getShadow(c, j, path);
    if (!shadow)
        return std::unexpected(shadow.error());
    auto lightmapUvs = getBool(c, j, "generateLightmapUvs", path); // M10 L7c-8
    if (!lightmapUvs)
        return std::unexpected(lightmapUvs.error());
    out.generateLightmapUvs = *lightmapUvs;
    out.material = std::move(*mat);
    out.scale = *scale;
    out.lod = std::move(*lod);
    out.autoLod = std::move(*autoLod);
    out.shadow = std::move(*shadow);
    return out;
}

core::Result<Json> parseDocument(const Ctx &c, std::string_view text)
{
    Json j = Json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded())
        FAIL_AT(c, ErrorCode::kParse, "", "invalid JSON");
    if (!j.is_object())
        FAIL_AT(c, ErrorCode::kParse, "", "expected a JSON object at the root");
    const auto v = j.find("version");
    if (v == j.end())
        FAIL_AT(c, ErrorCode::kParse, "version", "required field is missing");
    if (!v->is_number_integer())
        FAIL_AT(c, ErrorCode::kParse, "version", "expected an integer");
    const auto n = v->template get<std::int64_t>();
    if (n < 1)
        FAIL_AT(c, ErrorCode::kParse, "version", "must be at least 1");
    if (n > kObjectSchemaVersion)
        FAIL_AT(c, ErrorCode::kVersionMismatch, "version",
                "schema version " + std::to_string(n) + " is newer than this engine reads (" + std::to_string(kObjectSchemaVersion) + ")");
    return j;
}

core::Result<Placement> getPlacement(const Ctx &c, const Json &j, const std::string &path)
{
    Placement out;
    auto pos = getVec<3>(c, j, "position", path, 0, false, false);
    if (!pos)
        return std::unexpected(pos.error());
    auto rot = getVec<3>(c, j, "rotation", path, 0, false, false);
    if (!rot)
        return std::unexpected(rot.error());
    auto scale = getVec<3>(c, j, "scale", path, 0.0f, true, true);
    if (!scale)
        return std::unexpected(scale.error());
    out.position = *pos;
    out.rotation = *rot;
    out.scale = *scale;
    return out;
}

core::Result<std::vector<GroupRef>> getRefs(const Ctx &c, const Json &j, const char *key, const std::string &path)
{
    std::vector<GroupRef> out;
    auto f = field(c, j, key, path);
    if (!f)
        return std::unexpected(f.error());
    if (!*f)
        return out;
    const std::string p = sub(path, key);
    if (!(*f)->is_array())
        FAIL_AT(c, ErrorCode::kParse, p, "expected an array");
    for (std::size_t i = 0; i < (*f)->size(); ++i)
    {
        const Json &e = (**f)[i];
        const std::string ep = idx(p, i);
        GroupRef ref;
        if (e.is_string())
        {
            auto path2 = assetPath(c, ep, e.template get<std::string>());
            if (!path2)
                return std::unexpected(path2.error());
            ref.ref = *path2;
        }
        else if (e.is_object())
        {
            checkKeys(c, e, ep, {"ref", "position", "rotation", "scale"});
            auto r = getPath(c, e, "ref", ep);
            if (!r)
                return std::unexpected(r.error());
            if (!*r)
                FAIL_AT(c, ErrorCode::kParse, sub(ep, "ref"), "required field is missing");
            ref.ref = **r;
            auto pl = getPlacement(c, e, ep);
            if (!pl)
                return std::unexpected(pl.error());
            ref.placement = *pl;
        }
        else
            FAIL_AT(c, ErrorCode::kParse, ep, "expected a file name or an object { \"ref\", ... }");
        out.push_back(std::move(ref));
    }
    return out;
}

std::string stemOf(std::string_view file)
{
    std::string_view name = file.substr(file.rfind('/') == std::string_view::npos ? 0 : file.rfind('/') + 1);
    const auto dot = name.find('.');
    return std::string(name.substr(0, dot));
}

template <typename T> std::optional<T> pick(const std::optional<T> &a, const std::optional<T> &b) { return a ? a : b; }

AutoLodDesc mergeAuto(const AutoLodDesc &a, const AutoLodDesc &b)
{
    return AutoLodDesc{pick(a.ratios, b.ratios), pick(a.distances, b.distances), pick(a.error, b.error)};
}

core::Result<std::optional<ResolvedAutoLod>> resolveAuto(const AutoLodDesc &a, const std::vector<LodEntry> &explicitLod,
                                                         std::string_view what, const char *field)
{
    if (!a.ratios && !a.distances && !a.error)
        return std::optional<ResolvedAutoLod>();
    const std::string where = std::string(what) + ": " + field;
    if (!a.ratios || !a.distances)
        return makeError(ErrorCode::kInvalidArgument, where + ": ratios and distances are both required");
    if (a.ratios->size() != a.distances->size())
        return makeError(ErrorCode::kInvalidArgument, where + ": ratios and distances must have the same length");
    for (const float d : *a.distances)
        for (const LodEntry &e : explicitLod)
            if (e.distance == d)
                return makeError(ErrorCode::kInvalidArgument, where + ": a level at " + std::to_string(d) + " m already exists in lod");
    ResolvedAutoLod r;
    r.ratios = *a.ratios;
    r.distances = *a.distances;
    r.error = a.error.value_or(0.01f);
    return std::optional<ResolvedAutoLod>(std::move(r));
}

} // namespace

core::Result<std::string> joinAssetPath(std::string_view file, std::string_view rel)
{
    if (rel.empty())
        return makeError(ErrorCode::kInvalidArgument, "empty path");
    if (rel.find('\\') != std::string_view::npos)
        return makeError(ErrorCode::kInvalidArgument, "path \"" + std::string(rel) + "\": use / as the separator");
    if (rel.front() == '/' || hasDrive(rel))
        return makeError(ErrorCode::kInvalidArgument,
                         "path \"" + std::string(rel) + "\": absolute paths and drive letters are not allowed");
    std::vector<std::string> parts;
    const auto addParts = [&](std::string_view s) -> bool
    {
        std::size_t i = 0;
        while (i <= s.size())
        {
            const auto j = s.find('/', i);
            const std::string_view part = s.substr(i, j == std::string_view::npos ? std::string_view::npos : j - i);
            if (part == "..")
            {
                if (parts.empty())
                    return false;
                parts.pop_back();
            }
            else if (!part.empty() && part != ".")
                parts.emplace_back(part);
            if (j == std::string_view::npos)
                break;
            i = j + 1;
        }
        return true;
    };
    addParts(dirOf(file));
    if (!addParts(rel))
        return makeError(ErrorCode::kInvalidArgument, "path \"" + std::string(rel) + "\": goes above the assets folder");
    if (parts.empty())
        return makeError(ErrorCode::kInvalidArgument, "path \"" + std::string(rel) + "\": names no file");
    std::string out;
    for (const std::string &p : parts)
        out += (out.empty() ? "" : "/") + p;
    return out;
}

core::Result<ObjectDesc> parseObject(std::string_view text, std::string_view file, std::vector<std::string> *warnings)
{
    const Ctx c{std::string(file), warnings, dirOf(file)};
    auto j = parseDocument(c, text);
    if (!j)
        return std::unexpected(j.error());
    checkKeys(c, *j, "",
              {"version", "name", "mesh", "shape", "material", "scale", "lod", "autoLod", "shadow", "defaultAnimation",
               "defaultAnimationFade", "animationEndPose", "generateLightmapUvs"});
    auto common = getCommon(c, *j, "");
    if (!common)
        return std::unexpected(common.error());
    ObjectDesc out = std::move(*common);
    auto name = getString(c, *j, "name", "");
    if (!name)
        return std::unexpected(name.error());
    auto mesh = getPath(c, *j, "mesh", "");
    if (!mesh)
        return std::unexpected(mesh.error());
    auto shape =
        getEnum<ShapeKind>(c, *j, "shape", "", {{"cube", ShapeKind::kCube}, {"sphere", ShapeKind::kSphere}, {"plane", ShapeKind::kPlane}});
    if (!shape)
        return std::unexpected(shape.error());
    if (!*mesh && !*shape)
        FAIL_AT(c, ErrorCode::kParse, "mesh", "one of \"mesh\" or \"shape\" is required");
    if (*mesh && *shape)
        FAIL_AT(c, ErrorCode::kParse, "shape", "\"mesh\" and \"shape\" cannot both be set");
    out.name = *name ? *name : std::optional<std::string>(stemOf(file));
    out.mesh = std::move(*mesh);
    out.shape = *shape;
    // API-41 : animation (the object's own file only).
    auto clip = getString(c, *j, "defaultAnimation", "");
    if (!clip)
        return std::unexpected(clip.error());
    auto fade = getNumber(c, *j, "defaultAnimationFade", "", 0.0f, false);
    if (!fade)
        return std::unexpected(fade.error());
    auto end = getEnum<EndPose>(c, *j, "animationEndPose", "", {{"hold", EndPose::kHold}, {"rest", EndPose::kRest}});
    if (!end)
        return std::unexpected(end.error());
    out.defaultAnimation = std::move(*clip);
    out.defaultAnimationFade = *fade;
    out.endPose = *end;
    return out;
}

core::Result<GroupDesc> parseGroup(std::string_view text, std::string_view file, std::vector<std::string> *warnings)
{
    const Ctx c{std::string(file), warnings, dirOf(file)};
    auto j = parseDocument(c, text);
    if (!j)
        return std::unexpected(j.error());
    checkKeys(c, *j, "", {"version", "name", "position", "rotation", "scale", "defaults", "objects", "groups"});
    GroupDesc out;
    auto name = getString(c, *j, "name", "");
    if (!name)
        return std::unexpected(name.error());
    out.name = *name ? *name : std::optional<std::string>(stemOf(file));
    auto pl = getPlacement(c, *j, "");
    if (!pl)
        return std::unexpected(pl.error());
    out.placement = *pl;
    auto defs = object(c, *j, "defaults", "");
    if (!defs)
        return std::unexpected(defs.error());
    if (*defs)
    {
        for (const char *forbidden : {"name", "mesh", "shape"})
            if ((*defs)->contains(forbidden))
                FAIL_AT(c, ErrorCode::kParse, sub("defaults", forbidden), "not allowed in defaults (it belongs to one object)");
        checkKeys(c, **defs, "defaults", {"material", "scale", "lod", "autoLod", "shadow", "generateLightmapUvs"});
        auto d = getCommon(c, **defs, "defaults");
        if (!d)
            return std::unexpected(d.error());
        out.defaults = std::move(*d);
    }
    auto objs = getRefs(c, *j, "objects", "");
    if (!objs)
        return std::unexpected(objs.error());
    auto groups = getRefs(c, *j, "groups", "");
    if (!groups)
        return std::unexpected(groups.error());
    out.objects = std::move(*objs);
    out.groups = std::move(*groups);
    return out;
}

ObjectDesc mergeObjectDesc(const ObjectDesc &h, const ObjectDesc &l)
{
    ObjectDesc o;
    o.name = pick(h.name, l.name);
    o.mesh = pick(h.mesh, l.mesh);
    o.shape = pick(h.shape, l.shape);
    o.material.texture = pick(h.material.texture, l.material.texture);
    o.material.textureMode = pick(h.material.textureMode, l.material.textureMode);
    o.material.tint = pick(h.material.tint, l.material.tint);
    o.material.glow.color = pick(h.material.glow.color, l.material.glow.color);
    o.material.glow.strength = pick(h.material.glow.strength, l.material.glow.strength);
    o.material.glow.emissiveLighting = pick(h.material.glow.emissiveLighting, l.material.glow.emissiveLighting);
    // M10 bis L3 : chaque champ est une feuille.
    o.material.clearcoat = ClearcoatDesc{pick(h.material.clearcoat.factor, l.material.clearcoat.factor),
                                         pick(h.material.clearcoat.roughnessFactor, l.material.clearcoat.roughnessFactor)};
    o.material.sheen = SheenDesc{pick(h.material.sheen.colorFactor, l.material.sheen.colorFactor),
                                 pick(h.material.sheen.roughnessFactor, l.material.sheen.roughnessFactor)};
    o.material.transmission = TransmissionDesc{pick(h.material.transmission.factor, l.material.transmission.factor)};
    o.material.volume = VolumeDesc{pick(h.material.volume.thicknessFactor, l.material.volume.thicknessFactor),
                                   pick(h.material.volume.attenuationDistance, l.material.volume.attenuationDistance),
                                   pick(h.material.volume.attenuationColor, l.material.volume.attenuationColor)};
    o.material.ior = pick(h.material.ior, l.material.ior);
    o.material.parallax = ParallaxDesc{pick(h.material.parallax.heightMap, l.material.parallax.heightMap),
                                       pick(h.material.parallax.heightScale, l.material.parallax.heightScale),
                                       pick(h.material.parallax.minSteps, l.material.parallax.minSteps),
                                       pick(h.material.parallax.maxSteps, l.material.parallax.maxSteps)};
    o.scale = pick(h.scale, l.scale);
    o.lod = pick(h.lod, l.lod);
    o.autoLod = mergeAuto(h.autoLod, l.autoLod);
    o.shadow.cast = pick(h.shadow.cast, l.shadow.cast);
    o.shadow.mode = pick(h.shadow.mode, l.shadow.mode);
    o.shadow.importance = pick(h.shadow.importance, l.shadow.importance);
    o.shadow.maxDistance = pick(h.shadow.maxDistance, l.shadow.maxDistance);
    o.shadow.isStatic = pick(h.shadow.isStatic, l.shadow.isStatic);
    o.shadow.receive = pick(h.shadow.receive, l.shadow.receive);
    o.shadow.lod = pick(h.shadow.lod, l.shadow.lod);
    o.shadow.autoLod = mergeAuto(h.shadow.autoLod, l.shadow.autoLod);
    o.defaultAnimation = pick(h.defaultAnimation, l.defaultAnimation);
    o.defaultAnimationFade = pick(h.defaultAnimationFade, l.defaultAnimationFade);
    o.endPose = pick(h.endPose, l.endPose);
    o.generateLightmapUvs = pick(h.generateLightmapUvs, l.generateLightmapUvs);
    return o;
}

core::Result<ResolvedObject> resolveObject(const ObjectDesc &object, std::span<const ObjectDesc *const> defaults, std::string_view what)
{
    ObjectDesc m = object;
    for (const ObjectDesc *d : defaults)
        m = mergeObjectDesc(m, *d);
    const std::string w(what);
    if (!m.mesh && !m.shape)
        return makeError(ErrorCode::kParse, w + ": one of \"mesh\" or \"shape\" is required");
    if (m.mesh && m.shape)
        return makeError(ErrorCode::kParse, w + ": \"mesh\" and \"shape\" cannot both be set");
    ResolvedObject r;
    r.name = m.name.value_or("");
    r.mesh = m.mesh.value_or("");
    r.shape = m.shape;
    r.texture = m.material.texture.value_or("");
    r.textureMode = m.material.textureMode.value_or(TextureMode::kOverride);
    r.tint = m.material.tint.value_or(core::Vec4{1.0f});
    if (m.material.glow.color || m.material.glow.strength)
        r.glow = core::Vec4(m.material.glow.color.value_or(core::Vec3{1.0f}), m.material.glow.strength.value_or(1.0f));
    r.emissiveLighting = m.material.glow.emissiveLighting.value_or(false); // A133
    // M10 bis L3 : extensions de matériau ; la parallaxe demande une carte de hauteur.
    r.materialExtras.clearcoat = m.material.clearcoat;
    r.materialExtras.sheen = m.material.sheen;
    r.materialExtras.transmission = m.material.transmission;
    r.materialExtras.volume = m.material.volume;
    r.materialExtras.ior = m.material.ior;
    const ParallaxDesc &px = m.material.parallax;
    if (px.heightMap || px.heightScale || px.minSteps || px.maxSteps)
    {
        if (!px.heightMap)
            return makeError(ErrorCode::kInvalidArgument, w + ": material.parallax needs a heightMap");
        ParallaxSettings ps;
        ps.heightScale = px.heightScale.value_or(ps.heightScale);
        // Un seul des deux donné : l'autre défaut s'y range (min 40 seul -> max 40 ; max 4 seul -> min 4).
        ps.minSteps = px.minSteps.value_or(px.maxSteps ? std::min(ps.minSteps, *px.maxSteps) : ps.minSteps);
        ps.maxSteps = px.maxSteps.value_or(std::max(ps.maxSteps, ps.minSteps));
        if (ps.minSteps > ps.maxSteps)
            return makeError(ErrorCode::kInvalidArgument, w + ": material.parallax: parallaxMinSteps (" + std::to_string(ps.minSteps) +
                                                              ") exceeds parallaxMaxSteps (" + std::to_string(ps.maxSteps) + ")");
        r.materialExtras.parallax = ps;
        r.heightMap = *px.heightMap;
    }
    r.scale = m.scale.value_or(core::Vec3{1.0f});
    r.lod = m.lod.value_or(std::vector<LodEntry>{});
    r.cast = m.shadow.cast;
    r.mode = m.shadow.mode;
    r.importance = m.shadow.importance;
    r.maxDistance = m.shadow.maxDistance;
    r.isStatic = m.shadow.isStatic;
    r.receive = m.shadow.receive;
    r.shadowLod = m.shadow.lod.value_or(std::vector<LodEntry>{});
    r.defaultAnimation = m.defaultAnimation.value_or("");
    r.defaultAnimationFade = m.defaultAnimationFade.value_or(0.0f);
    r.endPose = m.endPose;
    r.generateLightmapUvs = m.generateLightmapUvs.value_or(false);
    if (r.shape && (!r.lod.empty() || m.autoLod.ratios || m.autoLod.distances))
        return makeError(ErrorCode::kInvalidArgument, w + ": a primitive shape has no levels of detail (lod / autoLod need a \"mesh\")");
    auto a = resolveAuto(m.autoLod, r.lod, w, "autoLod");
    if (!a)
        return std::unexpected(a.error());
    r.autoLod = std::move(*a);
    auto s = resolveAuto(m.shadow.autoLod, r.shadowLod, w, "shadow.autoLod");
    if (!s)
        return std::unexpected(s.error());
    r.shadowAutoLod = std::move(*s);
    return r;
}

bool sameGeometry(const ResolvedObject &a, const ResolvedObject &b)
{
    return a.mesh == b.mesh && a.shape == b.shape && a.texture == b.texture && a.textureMode == b.textureMode && a.tint == b.tint &&
           a.glow == b.glow && a.emissiveLighting == b.emissiveLighting && a.materialExtras == b.materialExtras &&
           a.heightMap == b.heightMap && a.lod == b.lod && a.autoLod == b.autoLod && a.shadowLod == b.shadowLod &&
           a.shadowAutoLod == b.shadowAutoLod && a.generateLightmapUvs == b.generateLightmapUvs;
}

Transform toTransform(const Placement &p)
{
    return Transform{p.position.value_or(core::Vec3{0.0f}), p.rotation.value_or(core::Vec3{0.0f}), p.scale.value_or(core::Vec3{1.0f})};
}

Transform compose(const Transform &outer, const Transform &inner)
{
    const glm::quat ro(glm::radians(outer.rotation));
    const glm::quat ri(glm::radians(inner.rotation));
    Transform t;
    t.position = outer.position + ro * (outer.scale * inner.position);
    t.rotation = glm::degrees(glm::eulerAngles(glm::normalize(ro * ri)));
    t.scale = outer.scale * inner.scale;
    return t;
}

Transform placeEntry(const Placement &fromFile, const Transform &local, const Placement &fromCode)
{
    Placement p;
    p.position = fromCode.position ? fromCode.position : fromFile.position;
    p.rotation = fromCode.rotation ? fromCode.rotation : fromFile.rotation;
    p.scale = fromCode.scale ? fromCode.scale : fromFile.scale;
    return compose(toTransform(p), local);
}

Transform entryWorldTransform(const ResolvedGroup &group, const ResolvedEntry &entry, const Placement &fromCode)
{
    return placeEntry(group.placement, entry.local, fromCode);
}

ReadText fileReader(std::string root)
{
    return [root = std::move(root)](const std::string &path) -> core::Result<std::string>
    {
        const std::string full = root.empty() ? path : root + "/" + path;
        std::ifstream in(full, std::ios::binary);
        if (!in)
            return makeError(std::filesystem::exists(full) ? ErrorCode::kIo : ErrorCode::kNotFound, "cannot read " + full);
        std::ostringstream ss;
        ss << in.rdbuf();
        return ss.str();
    };
}

namespace
{

struct Walk
{
    const ReadText &read;
    std::vector<std::string> *warnings;
    std::vector<std::string> stack;

    core::Result<> add(const std::string &groupPath, const std::vector<const ObjectDesc *> &defaultsInner, const Transform &base,
                       ResolvedGroup &out, bool top)
    {
        if (std::find(stack.begin(), stack.end(), groupPath) != stack.end())
        {
            std::string cycle;
            for (const std::string &s : stack)
                cycle += s + " -> ";
            return makeError(ErrorCode::kInvalidArgument, "group cycle: " + cycle + groupPath);
        }
        if (stack.size() >= static_cast<std::size_t>(kMaxGroupDepth))
            return makeError(ErrorCode::kInvalidArgument,
                             groupPath + ": groups nested more than " + std::to_string(kMaxGroupDepth) + " deep");
        auto text = read(groupPath);
        if (!text)
            return std::unexpected(text.error());
        auto group = parseGroup(*text, groupPath, warnings);
        if (!group)
            return std::unexpected(group.error());
        stack.push_back(groupPath);
        if (top)
        {
            out.name = group->name.value_or("");
            out.path = groupPath;
            out.placement = group->placement;
            out.defaults = group->defaults;
        }
        std::vector<const ObjectDesc *> chain;
        chain.push_back(&group->defaults);
        chain.insert(chain.end(), defaultsInner.begin(), defaultsInner.end());
        // `defaultsInner` : défauts des groupes qui contiennent celui-ci (le plus proche d'abord) ; ils sont plus lointains.
        // Le groupe courant est le plus proche de ses objets : il passe devant.
        const Transform own = top ? Transform{} : compose(base, toTransform(group->placement));
        for (const GroupRef &o : group->objects)
        {
            auto otext = read(o.ref);
            if (!otext)
                return std::unexpected(otext.error());
            auto desc = parseObject(*otext, o.ref, warnings);
            if (!desc)
                return std::unexpected(desc.error());
            auto resolved = resolveObject(*desc, chain, o.ref);
            if (!resolved)
                return std::unexpected(resolved.error());
            auto alone = resolveObject(*desc, {}, o.ref);
            const bool shared = alone && sameGeometry(*alone, *resolved);
            out.entries.push_back(ResolvedEntry{o.ref, std::move(*resolved), compose(own, toTransform(o.placement)), shared,
                                                alone ? *alone : ResolvedObject{}});
        }
        for (const GroupRef &g : group->groups)
        {
            auto status = add(g.ref, chain, compose(own, toTransform(g.placement)), out, false);
            if (!status)
                return status;
        }
        stack.pop_back();
        return {};
    }
};

} // namespace

core::Result<ResolvedGroup> resolveGroup(const std::string &path, const ReadText &read, std::vector<std::string> *warnings)
{
    Walk walk{read, warnings, {}};
    ResolvedGroup out;
    auto status = walk.add(path, {}, Transform{}, out, true);
    if (!status)
        return std::unexpected(status.error());
    return out;
}

core::Result<ResolvedObject> resolveObjectFile(const std::string &path, const ReadText &read, std::vector<std::string> *warnings)
{
    auto text = read(path);
    if (!text)
        return std::unexpected(text.error());
    auto desc = parseObject(*text, path, warnings);
    if (!desc)
        return std::unexpected(desc.error());
    return resolveObject(*desc, {}, path);
}

} // namespace orosmo::assets
