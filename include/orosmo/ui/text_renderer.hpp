// Rendu de texte de l'interface : polices FreeType, atlas MSDF construit à la demande, mise en page (retour à la ligne,
// alignement, débordement) et séries de glyphes ajoutées à une `renderer::DrawList` (dessinées par `CanvasRenderer`).
// Utilisé par `TextRendererFont` (font.hpp) ; aucun appel graphique ici.
#pragma once

#include <string>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <memory>
#include <glm/glm.hpp>
#include <ft2build.h>
#include "orosmo/renderer/draw_list.hpp"
#include FT_FREETYPE_H

namespace orosmo::ui
{

// Ancrage du texte
enum class TextAnchor : std::uint8_t
{
    TopLeft,
    TopCenter,
    TopRight,
    CenterLeft,
    Center,
    CenterRight,
    BottomLeft,
    BottomCenter,
    BottomRight
};

// Représentation d'un caractère
struct Character
{
    glm::ivec2 size;
    glm::ivec2 bearing;
    glm::vec2 uvMin = {0.0f, 0.0f};
    glm::vec2 uvMax = {0.0f, 0.0f};
    unsigned int advance;
    unsigned int glyphIndex = 0;
};

// Options de débordement
enum class TextOverflow : std::uint8_t
{
    Visible,  // Texte visible même en dehors des limites
    Hidden,   // Coupé aux limites
    Ellipsis, // "..." à la fin
    Scroll    // Scrollable
};

// Alignement horizontal
enum class TextAlign : std::uint8_t
{
    Left,
    Center,
    Right
};

// Alignement vertical
enum class VerticalAlign : std::uint8_t
{
    Top,
    Middle,
    Bottom
};

// Paramètres de layout
struct TextLayoutParams
{
    float maxWidth = 0.0f;  // 0 = illimité
    float maxHeight = 0.0f; // 0 = illimité
    bool wordWrap = false;  // Retour à la ligne auto
    TextOverflow overflow = TextOverflow::Visible;
    TextAlign horizontalAlign = TextAlign::Left;
    VerticalAlign verticalAlign = VerticalAlign::Top;
    float lineSpacing = 1.2f;   // Espacement lignes
    glm::vec2 padding = {0, 0}; // Padding interne
};

// Ligne de texte calculée
struct TextLine
{
    std::string text;
    float width;
    float height;
    float x, y; // Position relative
};

// Résultat du calcul de layout
struct TextLayout
{
    std::vector<TextLine> lines;
    float totalWidth = 0.0f;
    float totalHeight = 0.0f;
    bool hasOverflow = false;
    glm::vec2 scrollOffset = {0, 0};
    glm::vec2 maxScroll = {0, 0};
};

// Classe principale
class TextRenderer
{
  public:
    TextRenderer();
    ~TextRenderer();

    // Initialisation (FreeType ; aucun contexte graphique requis)
    bool init(unsigned int screenWidth, unsigned int screenHeight);

    // Chargement de polices
    bool loadFont(const std::string &fontPath, const std::string &fontName, unsigned int fontSize = 48);
    void setActiveFont(const std::string &fontName);

    // Mise à jour taille écran
    void updateScreenSize(unsigned int width, unsigned int height);

    // === RENDU SIMPLE ===
    // Couleur RGB : opaque (alpha 1). Couleur RGBA : l'alpha multiplie la couverture des glyphes (DrawGlyphs::alpha).
    void renderText(const std::string &text, float x, float y, float scale = 1.0f, const glm::vec3 &color = glm::vec3(1.0f),
                    TextAnchor anchor = TextAnchor::TopLeft);
    void renderText(const std::string &text, float x, float y, float scale, const glm::vec4 &color,
                    TextAnchor anchor = TextAnchor::TopLeft);

    // === RENDU AVANCÉ AVEC LAYOUT ===
    // Liste de dessin (UI-02) : `renderText` et `renderTextAdvanced` y ajoutent des séries de glyphes (le dessin est fait par
    // `orosmo::renderer::CanvasRenderer`). Sans liste donnée, ils ne produisent rien.
    void setDrawListSink(orosmo::renderer::DrawList *list) { drawSink = list; }

    void renderTextAdvanced(const std::string &text, float x, float y, const TextLayoutParams &params,
                            const glm::vec3 &color = glm::vec3(1.0f), float scale = 1.0f);

    // === MESURES ===
    float measureTextWidth(const std::string &text, float scale = 1.0f);
    glm::vec2 measureText(const std::string &text, float scale = 1.0f);

    // Calcul du layout complet
    TextLayout calculateLayout(const std::string &text, float scale, const TextLayoutParams &params);

    // Calcul taille minimale pour contenir le texte
    glm::vec2 calculateMinSize(const std::string &text, float scale = 1.0f, bool wordWrap = false);

    // === HELPERS POUR UI ===
    // Centrer texte dans un rectangle
    glm::vec2 getCenteredPosition(const std::string &text, float scale, float rectX, float rectY, float rectWidth, float rectHeight);

    // Trouver la taille de police optimale pour un rectangle
    float findOptimalScale(const std::string &text, float maxWidth, float maxHeight, float minScale = 0.3f, float maxScale = 2.0f);

  private:
    FT_Library ft;

    struct FontData
    {
        FT_Face face = nullptr;
        std::unordered_map<char32_t, Character> characters;  // point de code Unicode -> glyphe
        bool extended = false;                               // glyphes au-delà de l'ASCII chargés (au premier texte qui en contient)
        std::shared_ptr<orosmo::renderer::AtlasImage> atlas; // pixels de l'atlas, partagés avec le dessinateur (CanvasRenderer)
        unsigned int fontSize = 0;
        int atlasWidth = 0;
        int atlasHeight = 0;
        float visibleAscender = 0.0f;
        float visibleDescender = 0.0f;
        float visibleLineHeight = 0.0f;
        // Mesures déjà faites (largeur de la plus longue ligne à la taille de l'atlas, nombre de lignes) : une interface mesure les
        // mêmes textes à chaque image. Vidé avec l'atlas, et au-delà de kMaxMeasuredTexts.
        struct Measured
        {
            float width = 0.0f;
            int lines = 0;
        };
        std::unordered_map<std::string, Measured> measured;
    };
    static constexpr std::size_t kMaxMeasuredTexts = 1024;

    struct FontRegistration
    {
        std::string path;
        unsigned int baseSize = 48;
    };

    struct ResolvedFont
    {
        FontData *data = nullptr;
        float scale = 1.0f;
    };

    std::unordered_map<std::string, FontData> fonts;
    std::unordered_map<std::string, FontRegistration> fontRegistrations;
    std::string activeFontName;

    unsigned int screenWidth, screenHeight;
    std::vector<float> batchedVertices;
    orosmo::renderer::DrawList *drawSink = nullptr;

    // Méthodes privées
    void computeFontMetrics(FontData &fontData);
    glm::vec2 calculateAnchorOffset(const std::string &text, float scale, TextAnchor anchor);
    bool ensureFontLoaded(const std::string &fontName, unsigned int fontSize);
    // Construit l'atlas de `fontData` : l'ASCII, plus les lettres accentuées et la ponctuation courante si `extended`.
    void buildAtlas(FontData &fontData, bool extended);
    // Charge les glyphes étendus si `text` contient un caractère non ASCII (une seule fois par police et par taille).
    void ensureGlyphs(FontData &fontData, const std::string &text);
    ResolvedFont resolveFont(float scale);
    std::string makeFontCacheKey(const std::string &fontName, unsigned int fontSize) const;

    // Layout helpers
    std::vector<std::string> wrapText(const std::string &text, float scale, float maxWidth);
    float measureLineWidth(const std::string &line, float scale);
    void applyHorizontalAlignment(TextLayout &layout, const TextLayoutParams &params);
    void applyVerticalAlignment(TextLayout &layout, const TextLayoutParams &params);
    void handleOverflow(TextLayout &layout, const TextLayoutParams &params);
};

} // namespace orosmo::ui
