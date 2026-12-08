// Cache de textures par chemin et par usage (ASSET-02) : une image chargée deux fois avec le même usage donne la même texture ;
// la couleur est créée en sRGB, les données en linéaire ; les mips sont générés sur le GPU (filtrage dans l'espace linéaire).
#pragma once

#include "orosmo/assets/image_loader.hpp"
#include "orosmo/assets/ktx2.hpp"
#include "orosmo/core/error.hpp"
#include "orosmo/renderer/texture.hpp"
#include "orosmo/rhi/device.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

namespace orosmo::assets
{

struct TextureRequest
{
    TextureRole role = TextureRole::kColor;
    renderer::FilterMode filter = renderer::FilterMode::kLinear; // kLinear : mips générés
    rhi::AddressMode address = rhi::AddressMode::kRepeat;
};

// Crée une texture à partir d'une image déjà décodée (format choisi par `request.role`).
core::Result<renderer::Texture> createTexture(rhi::Device &device, const DecodedImage &image, const TextureRequest &request,
                                              std::string debugName);
// Crée une texture à partir de niveaux déjà prêts (KTX2 : compressés ou RGBA8) ; le format vient du fichier, pas de l'usage.
core::Result<renderer::Texture> createTexture(rhi::Device &device, const TextureLevels &levels, const TextureRequest &request,
                                              std::string debugName);

// API-27 : une image lue et décodée d'avance (préparation d'une scène, sur un autre fil) : PNG, JPG, TGA, BMP en RGBA8, ou les
// niveaux d'un KTX2 (transcodés pour `caps`).
struct DecodedTexture
{
    std::optional<DecodedImage> image;
    std::optional<TextureLevels> levels;
};
// Décode `encoded` comme le fait le cache (KTX2 reconnu à son en-tête). Sans GPU : sûr depuis n'importe quel fil. `name` sert
// aux messages.
core::Result<DecodedTexture> decodeTexture(std::span<const std::byte> encoded, const rhi::Capabilities &caps, std::string_view name);

class TextureCache
{
  public:
    explicit TextureCache(rhi::Device &device) : device_(&device) {}

    // Fichier image (PNG, JPG, TGA, BMP, ou KTX2 reconnu à son en-tête, ASSET-03). La clé est le chemin rendu absolu et normalisé
    // (`weakly_canonical`), plus l'usage, le filtre et l'adressage.
    core::Result<std::shared_ptr<renderer::Texture>> load(const std::filesystem::path &path, const TextureRequest &request = {});
    // Image encodée en mémoire (par exemple incluse dans un .glb) ; `key` l'identifie dans le cache.
    core::Result<std::shared_ptr<renderer::Texture>> loadFromMemory(const std::string &key, std::span<const std::byte> encoded,
                                                                    const TextureRequest &request = {});

    // ASSET-05 : relit les fichiers modifiés sur le disque depuis le dernier appel (date et taille) et remplace leur contenu dans la
    // texture partagée. Même taille et même nombre de niveaux : envoi en place (handle conservé, les matériaux voient le nouveau
    // contenu sans être recréés) ; sinon la texture partagée est recréée et ses matériaux doivent reconstruire leur groupe. Un fichier
    // illisible garde l'ancienne texture et l'erreur est journalisée. Renvoie le nombre de textures rechargées.
    std::size_t reloadChanged();

    // API-27 : images décodées d'avance (`decodeTexture`). Tant qu'elles sont fournies, `load` de ce fichier (chemin normalisé
    // comme la clé) ou `loadFromMemory` de ces octets (reconnus à leur taille et à leur empreinte FNV-1a 64 bits) crée la texture
    // sans lire ni décoder, quel que soit l'usage demandé. `withdrawProvided` les retire ; les textures créées restent au cache.
    void provide(const std::filesystem::path &file, std::shared_ptr<const DecodedTexture> decoded);
    void provide(std::span<const std::byte> encoded, std::shared_ptr<const DecodedTexture> decoded);
    // Même chose avec `encodedKey(encoded)` calculée ailleurs (sur le fil qui a décodé l'image).
    void provideEncoded(std::string key, std::shared_ptr<const DecodedTexture> decoded);
    static std::string encodedKey(std::span<const std::byte> encoded);
    void withdrawProvided() noexcept;
    // Textures créées à partir d'une image fournie, depuis la création du cache.
    std::size_t providedUsed() const noexcept { return providedUsed_; }

    std::size_t size() const noexcept { return entries_.size(); }
    // Oublie les textures que plus personne ne tient (seul le cache les garde). Renvoie le nombre d'entrées retirées.
    std::size_t purgeUnused();
    void clear() noexcept { entries_.clear(); }

  private:
    using Key = std::tuple<std::string, TextureRole, renderer::FilterMode, rhi::AddressMode>;
    struct Entry
    {
        std::shared_ptr<renderer::Texture> texture;
        std::filesystem::path file; // vide pour une image en mémoire
        std::filesystem::file_time_type time{};
        std::uintmax_t size = 0;
    };
    core::Result<renderer::Texture> build(std::span<const std::byte> encoded, const TextureRequest &request, const std::string &name);
    core::Result<renderer::Texture> buildDecoded(const DecodedTexture &decoded, const TextureRequest &request, const std::string &name);

    rhi::Device *device_;
    std::map<Key, Entry> entries_;
    std::map<std::string, std::shared_ptr<const DecodedTexture>> providedFiles_;     // par chemin normalisé
    std::map<std::string, std::shared_ptr<const DecodedTexture>> providedEncoded_;   // par taille et empreinte
    std::size_t providedUsed_ = 0;
};

} // namespace orosmo::assets
