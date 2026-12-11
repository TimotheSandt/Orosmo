---
title: Guide de style
description: "Page de référence pour les rédacteurs, avec les composants du wiki et le format d'une option."
draft: true
sidebar:
  hidden: true
---

Cette page montre les composants à utiliser. Les règles sont dans `site/CHARTE.md`.

## Paragraphe et code

Un paragraphe court, une idée. Le nom d'un symbole s'écrit en code en ligne, par exemple `orosmo::Logger`.

```cpp title="exemple.cpp"
#include <cstdio>

int main() {
    std::puts("bonjour");
    return 0;
}
```

## Tableau d'options

| Option | Type | Défaut | Effet |
|---|---|---|---|
| `--api` | `vulkan` ou `opengl` | `vulkan` | Choisit le backend graphique. |
| `--size` | `WxH` | `1280x720` | Taille de la fenêtre. |

```bash
apps/demo/orosmo --api opengl --size 800x600
```

## Encadrés

:::note
Une information utile qui ne change pas le résultat.
:::

:::caution
Un piège ou un risque de perte de données.
:::

## Journal de développement

Une entrée par lot (ce qui a été modifié, expliqué) et une par jalon (la synthèse de ses lots, réécrite). Le journal est une
partie de la vitrine, hors de cette documentation : pages `.mdx` sous `src/content/journal/<jalon>/` (collection `journal`),
avec leur frontmatter (`jalon`, `lot`, `libelle`, `ordre`, `etat`, `maj` ; pour la synthèse, `nom`, `enBref` et `apercu`,
repris par l'accueil de la vitrine, et `debut`, `fin`, `version`, tirés de git). Les jalons d'avant M10 n'ont qu'une synthèse
courte, écrite après coup : dates et version, apports, chiffres, limites, liens. Modèle complet, règles des images et des mesures : `site/README.md`, « Journal de
développement ». Ordre des sections d'un lot : Ce qui change, Comment ça marche, Performances, Limites, Preuves. Les encadrés
`:::note` n'y marchent pas : `<aside class="encadre">`.

### Comparaison avant / après

Deux captures du moteur de même taille, même caméra et mêmes objets, seul l'effet change (`src/assets/journal/<jalon>/`,
WebP, moins de 150 Ko). Curseur par défaut : « avant » à gauche du séparateur, « après » à droite, le séparateur suit la
souris, le doigt et les flèches du clavier ; `mode="cote"` pour deux images côte à côte. La légende dit la scène, ce qui diffère, le backend et la taille ; la commande qui
refait les images suit, en commentaire.

```mdx
import Comparaison from '../../../components/journal/Comparaison.astro';
import avant from '../../../assets/journal/m10/l4-pcss-avant.webp';
import apres from '../../../assets/journal/m10/l4-pcss-apres.webp';

<Comparaison
  avant={avant}
  apres={apres}
  altAvant="Ce qu'on voit sur l'image avant."
  altApres="Ce qu'on voit sur l'image après."
  avantNom="Bord fixe (PCF)"
  apresNom="setSoftShadows(true)"
>
  La scène, ce qui change entre les deux images. Vulkan, 960 × 540.
</Comparaison>

{/* Capture : OROSMO_JOURNAL_DIR=<dossier> ENGINE_TEST_BACKENDS=vulkan apps/demo/bin/tests/tests --no-skip
    --test-suite=journal/gpu --test-case='*M10-L4*', puis node scripts/journal-images.mjs <dossier> src/assets/journal/m10 --prefixe m10- */}
```

Dans une entrée de lot, une comparaison seulement si le lot change le rendu ; dans l'entrée de jalon, toujours, avec les mêmes
fichiers que les lots.

### Tableau de mesures

Le tableau Markdown va dans le composant, qui ajoute la légende : machine, résolution, méthode, source, et « valeurs
indicatives » avec `partage`. Une ligne en blanc avant et après le tableau.

```mdx
import Mesures from '../../../components/journal/Mesures.astro';

<Mesures
  gpu="Intel Arc (Mesa 26.1.6), release"
  resolution="1280 × 720"
  methode="minuteries GPU du profileur par passe, médiane de 10 images"
  source="docs/STATUS.md, M10 lot L3"
  partage
>

| Passe | Vulkan | OpenGL |
| --- | --- | --- |
| Marche Hi-Z | 1,46 ms | 1,50 ms |

</Mesures>
```
