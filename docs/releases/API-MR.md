# API simple : jeux en scènes (`oro::Game`, `oro::Scene`), ombres, niveaux de détail et son (`milestone/API` → `dev`)

## Résumé

Une couche au-dessus de la façade (`<orosmo/orosmo.hpp>`, espace de noms `oro`, A100) : un jeu fait de scènes, physique à
rythme fixe avec lissage, entrées et actions, services et monitors, boucles parallèles, textures et modèles glTF, ombres
(qualité, distance, niveaux de détail, ombres dédiées, deux résolutions) et son (WAV, MP3, FLAC, OGG, 3D, obstacles).
Avec un exemple complet et `orosmo init --simple`. 15 lots : PR #54 à #57 puis #67. Détail : `docs/releases/API.md`.

## Changements à connaître

- Module neuf `audio` (`libaudio.a`) et dépendance neuve **miniaudio** : relancer `~/vcpkg/vcpkg install` à la racine.
- `docs/01` : le son de base entre dans le périmètre.
- Version inchangée (`0.7.0`) ; démo unique `apps/demo` inchangée.

## À confirmer par l'auteur

A100 (`showMenu`, navigation manette désactivée par défaut), A101 (`--simple` reste une option), A102 (ombres dédiées, deux
résolutions réduites par l'atlas), A103 (place du module `audio`, `playSoundOn`, sons arrêtés au changement de scène),
A104 (proposition pour la ligne d'ombres de M10), numéro de version du jalon. Détail : `docs/QUESTIONS.md`.

## Commande de démo

```bash
make all-debug && make e2e-init   # exemple complet et « orosmo init --simple » construits et capturés hors écran
```

## Tests

MR_TESTS

## Non prouvé

**Aucun son écouté** (échantillons vérifiés, carte son ouverte avec un silence seulement) ; **aucun essai visuel dans une
fenêtre** ; clavier, souris et manette réels non essayés (G604) ; Windows et macOS par la CI seulement ; un seul GPU
(Intel, Mesa) ; coût GPU des ombres dédiées non mesuré (G622). Limites : G600 à G647 de `docs/GAPS.md`.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
