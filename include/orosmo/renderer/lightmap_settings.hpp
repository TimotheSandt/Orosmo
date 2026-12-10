// M10 L7c (REN-16, A138) : réglages de la cuisson des lightmaps, avec les noms de la « Progressive Lightmapper » d'Unity
// (`LightingSettings.lightmapResolution` = texels par unité, `lightmapMaxSize`, `lightmapPadding`, `directSampleCount`,
// `indirectSampleCount`, `environmentSampleCount`, `maxBounces`, `denoiser`). Décision de l'auteur (A138) : qualité Medium par
// défaut, préréglages Preview, Medium et High, et chaque champ reste réglable.
//
// Lots qui lisent chaque champ : `texelsPerUnit`, `maxAtlasSize`, `padding` : atlas (L7c-2) ; `directSamples`,
// `environmentSamples`, `seed` : lumière directe et ciel (L7c-3, lightmap_tracer.hpp) ; `indirectSamples`, `bounces` : rebonds
// (L7c-4) ; `denoise` : débruitage (L7c-5).
#pragma once

#include "orosmo/core/error.hpp"

#include <cstdint>

namespace orosmo::renderer
{

enum class LightmapQuality : std::uint8_t
{
    kPreview, // 5 texels/m, 16 échantillons, 1 rebond : aperçu rapide
    kMedium,  // 10 texels/m, 64 échantillons, 2 rebonds (défaut)
    kHigh,    // 20 texels/m, 256 échantillons, 3 rebonds
};

struct LightmapSettings
{
    float texelsPerUnit = 10.0f;            // texels par mètre de surface (L7c-2)
    std::uint32_t maxAtlasSize = 1024;      // côté maximal d'une page de l'atlas, en texels (L7c-2)
    std::uint32_t padding = 2;              // texels libres entre deux îlots d'UV2 (L7c-2)
    std::uint32_t directSamples = 64;       // échantillons par texel et par lumière étendue (surface, soleil, source de rayon > 0)
    std::uint32_t indirectSamples = 64;     // chemins par texel pour les rebonds (L7c-4)
    std::uint32_t environmentSamples = 64;  // rayons par texel vers le ciel (ambiante et environnement)
    std::uint32_t bounces = 2;              // rebonds de la lumière indirecte (L7c-4)
    bool denoise = true;                    // débruitage à-trous après le calcul (L7c-5)
    std::uint64_t seed = 0;                 // graine du hasard haché (lightmapRandom) : même graine, mêmes octets

    // Préréglage : mêmes échantillons pour le direct, l'indirect et le ciel ; les autres champs gardent leur défaut.
    static constexpr LightmapSettings fromQuality(LightmapQuality quality) noexcept
    {
        LightmapSettings s;
        switch (quality)
        {
            case LightmapQuality::kPreview:
                s.texelsPerUnit = 5.0f;
                s.directSamples = s.indirectSamples = s.environmentSamples = 16;
                s.bounces = 1;
                break;
            case LightmapQuality::kMedium: break;
            case LightmapQuality::kHigh:
                s.texelsPerUnit = 20.0f;
                s.directSamples = s.indirectSamples = s.environmentSamples = 256;
                s.bounces = 3;
                break;
        }
        return s;
    }

    // kInvalidArgument hors des bornes : `texelsPerUnit` fini dans (0, 1000] ; `maxAtlasSize` dans [16, 16384] ; `padding` au plus
    // 64 ; échantillons de 1 à 65536 ; `bounces` au plus 16.
    core::Result<> validate() const;
};

} // namespace orosmo::renderer
