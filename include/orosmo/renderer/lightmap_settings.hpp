// M10 L7c (REN-16, A138) : réglages de la cuisson des lightmaps, avec les noms de la « Progressive Lightmapper » d'Unity
// (`LightingSettings.lightmapResolution` = texels par unité, `lightmapMaxSize`, `lightmapPadding`, `directSampleCount`,
// `indirectSampleCount`, `environmentSampleCount`, `maxBounces`, `denoiser`, et `backfaceTolerance` des Lightmap Parameters).
// Décision de l'auteur (A138) : qualité Medium par défaut, préréglages Preview, Medium et High, et chaque champ reste réglable.
//
// Lots qui lisent chaque champ : `texelsPerUnit`, `maxAtlasSize`, `padding` : atlas (L7c-2) ; `directSamples`,
// `environmentSamples`, `seed` : lumière directe et ciel (L7c-3, lightmap_tracer.hpp) ; `indirectSamples`, `bounces`,
// `backfaceTolerance` : rebonds et texels invalides (L7c-4) ; `denoise` et `denoise*` : débruitage à-trous, `padding` : passes de
// la dilatation (L7c-5, lightmap_denoise.hpp) ; `lightmapper` : traceur CPU ou GPU (M10 bis L14, lightmap_gpu_tracer.hpp).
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

// M10 bis L14 : traceur de la cuisson, nom de Unity (`LightingSettings.lightmapper` : Progressive CPU, Progressive GPU).
//   - kCpu (défaut) : `CpuLightmapTracer`, mêmes octets sur toutes les plateformes (règle 9) ;
//   - kGpu : `GpuLightmapTracer` (compute, tracé de rayons d'EXT-03) ; mêmes données que le CPU à une tolérance près, mêmes octets
//     d'une cuisson à l'autre sur une même machine ; sans compute ni assez de storage buffers : repli sur le CPU, avertissement ;
//   - kAuto : le GPU s'il le peut, sinon le CPU (message d'information).
// Le choix est fait par l'appelant de `bakeLightmaps` (`makeLightmapTracer`, lightmap_gpu_tracer.hpp) : le traceur reçu ne lit
// pas ce champ.
enum class Lightmapper : std::uint8_t
{
    kCpu,
    kGpu,
    kAuto,
};

// "cpu", "gpu", "auto" (journal, ligne de commande).
constexpr const char *lightmapperName(Lightmapper lightmapper) noexcept
{
    switch (lightmapper)
    {
        case Lightmapper::kCpu:
            return "cpu";
        case Lightmapper::kGpu:
            return "gpu";
        case Lightmapper::kAuto:
            return "auto";
    }
    return "?";
}

struct LightmapSettings
{
    float texelsPerUnit = 10.0f;                 // texels par mètre de surface (L7c-2)
    std::uint32_t maxAtlasSize = 1024;           // côté maximal d'une page de l'atlas, en texels (L7c-2)
    std::uint32_t padding = 2;                   // texels libres entre deux îlots d'UV2 (L7c-2)
    std::uint32_t directSamples = 64;            // échantillons par texel et par lumière étendue (surface, soleil, source de rayon > 0)
    std::uint32_t indirectSamples = 64;          // chemins par texel pour les rebonds (L7c-4)
    std::uint32_t environmentSamples = 64;       // rayons par texel vers le ciel (ambiante et environnement)
    std::uint32_t bounces = 2;                   // rebonds de la lumière indirecte (L7c-4) ; 0 : lumière directe seule (L7c-3)
    float backfaceTolerance = 0.9f;              // part minimale des impacts des rayons indirects sur des faces avant (L7c-4) ;
                                                 // en dessous, le texel est invalide (dans un objet), comblé par dilatation (L7c-5)
    bool denoise = true;                         // débruitage à-trous de la lumière indirecte après le calcul (L7c-5)
    std::uint32_t denoiseIterations = 2;         // passes du filtre à-trous (pas 1, 2, 4, 8… texels ; rayon 2 (2^n - 1) texels)
    std::uint32_t denoiseNormalPower = 128;      // poids de normale max(0, n·n')^p (SVGF : σn = 128) ; plus grand : arêtes plus nettes
    float denoisePositionSigma = 0.2f;           // poids de position exp(-|n·(x' - x)| / (σ |x' - x|)) : écart au plan du texel
    float denoiseLuminanceSigma = 2.0f;          // poids de luminance exp(-|l - l'| / (σ √variance)) (SVGF : σl = 4)
    std::uint64_t seed = 0;                      // graine du hasard haché (lightmapRandom) : même graine, mêmes octets
    Lightmapper lightmapper = Lightmapper::kCpu; // traceur de la cuisson (M10 bis L14) ; CPU par défaut (mêmes octets partout)

    // Préréglage : mêmes échantillons pour le direct, l'indirect et le ciel ; passes du débruitage selon le bruit (moins de
    // chemins, plus de passes : 3, 2, 1, les meilleures erreurs mesurées sur la boîte de Cornell, L7c-5) ; les autres champs
    // gardent leur défaut.
    static constexpr LightmapSettings fromQuality(LightmapQuality quality) noexcept
    {
        LightmapSettings s;
        switch (quality)
        {
            case LightmapQuality::kPreview:
                s.texelsPerUnit = 5.0f;
                s.directSamples = s.indirectSamples = s.environmentSamples = 16;
                s.bounces = 1;
                s.denoiseIterations = 3;
                break;
            case LightmapQuality::kMedium:
                break;
            case LightmapQuality::kHigh:
                s.texelsPerUnit = 20.0f;
                s.directSamples = s.indirectSamples = s.environmentSamples = 256;
                s.bounces = 3;
                s.denoiseIterations = 1;
                break;
        }
        return s;
    }

    // kInvalidArgument hors des bornes : `texelsPerUnit` fini dans (0, 1000] ; `maxAtlasSize` dans [16, 16384] ; `padding` au plus
    // 64 ; échantillons de 1 à 65536 ; `bounces` au plus 16 ; `backfaceTolerance` dans [0, 1] ; `denoiseIterations` de 1 à 10 ;
    // `denoiseNormalPower` de 1 à 1024 ; `denoisePositionSigma` et `denoiseLuminanceSigma` finis et > 0 ; `lightmapper` connu.
    core::Result<> validate() const;
};

} // namespace orosmo::renderer
