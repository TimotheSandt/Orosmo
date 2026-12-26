# site : vitrine et documentation d'Orosmo (M14, M15)

Site statique construit avec **Astro** : une **vitrine** en pages Astro (charte « Argile », M15) et la **documentation**
en **Starlight** (`WEB-01`, `WEB-02`), servi par nginx dans une image Docker (`WEB-03`), contrôlé par
`.github/workflows/site.yml` (`WEB-04`). Hébergement et procédure : [`docs/DEPLOIEMENT_SITE.md`](../docs/DEPLOIEMENT_SITE.md),
décision `A74` (`docs/QUESTIONS.md`). Charte graphique et règles de mouvement : [`CHARTE.md`](CHARTE.md).

## Commandes

Node 22.23.4 ou plus récent (vérifié : Node 24.20.0, npm 11.19.0).

```bash
npm ci                 # dépendances exactes de package-lock.json
npm run dev            # serveur d'édition, http://localhost:4321
npm run build          # site statique dans dist/
npm run check-links    # liens internes de dist/ (après build)
npm run check-anchors  # ancres (#id) des liens internes de dist/ (après build)
npm run preview        # sert dist/
docker build -t orosmo-site:test .   # image nginx (depuis ce dossier)

# Depuis un clone complet du dépôt (l'image Docker ne contient que site/) :
npm run etat             # recalcule src/data/etat.json (barre d'avancement) depuis docs/02-CHECKLIST_FONCTIONNALITES.md
npm run check-etat       # échoue si src/data/etat.json n'est plus à jour (CI)
npm run check-extraits   # vérifie les extraits de code de l'accueil contre l'exemple complet et l'API simple (CI)
python3 scripts/code-etapes.py > src/data/code-etapes.html   # régénère les 9 étapes du code de l'accueil (source : ce script)
```

`etat.json` est commité (et non calculé au build) parce que le build Docker ne voit que `site/` : lancer `npm run etat`
après chaque changement de `docs/02` ; la CI le vérifie.

## Organisation

| Chemin | Rôle |
| --- | --- |
| `astro.config.mjs` | configuration : titre, langue (français), barre latérale, redirections, surcharges de Starlight, `SITE_URL` |
| `src/config.ts` | constantes de la vitrine : nom de la mascotte (`MASCOTTE`, écrit une seule fois), dépôt, version, commandes d'installation (partagées par `Install` et `Terminal`) |
| `src/pages/` | vitrine : accueil (`index.astro`), `fonctionnalites.astro`, `histoire.astro`, `installation.astro`, `404.astro` (servie par nginx pour toute adresse inconnue) |
| `src/layouts/Vitrine.astro` | gabarit de la vitrine : en-tête, pied de page, thème (même clé que Starlight), favicon, image sociale |
| `src/components/vitrine/` | composants de la vitrine (en-tête, logo, héros, étapes de code, captures, bande d'avancement, frise, installation, terminal) ; `MadeWith.astro` : emplacement « Fait avec Orosmo », à remonter quand il y aura des projets (mode d'emploi en commentaire dans le fichier) |
| `src/scripts/` | scripts de la vitrine (`vitrine.ts`, `logo-anim.ts`, `filtre.ts`, `couture.ts`) et de la doc (`horloge.ts`) |
| `src/data/` | données de la vitrine : `etat.json` (généré), `code-etapes.html` (9 étapes de code, vérifiées), `frise.ts` (dates), `fonctionnalites.ts` (domaines et liens vers les guides), `journal.ts` (entrées du journal rangées par jalon puis par lot) |
| `src/styles/` | `vitrine/argile.css` (charte, portée de la maquette), `vitrine/m15.css` (ajouts du portage), `vitrine/journal.css` (journal de développement), polices (`fonts-texte.css`, `vitrine/fonts-titres.css`), `custom.css` (habillage de Starlight) |
| `src/content/docs/docs/index.mdx` | accueil de la documentation (`/docs/`) : état, parcours « Commencer » et « Je veux… » |
| `src/content/docs/demarrer/` | parcours de départ : créer un projet, boucle d'une application et conventions des exemples, tutoriel, démo, compiler le moteur |
| `src/content/docs/guides/<thème>/` | un guide par système : `application`, `rendu-3d`, `rendu-2d`, `contenus`, `animation`, `interface`, `noyau`, `avance` |
| `src/content/docs/reference/` | listes exhaustives : options de la démo, commande `orosmo`, construction, variables d'environnement, formats, `.cui`, thèmes, GLSL, en-têtes |
| `src/content/docs/interne/` | pour les contributeurs : couches, RHI, renderer, interface, compilateur `.cui`, shaders, tests |
| `src/content/docs/projet/` | état du moteur, à propos, contribuer (Histoire et Fonctionnalités sont des pages de la vitrine) |
| `src/content/journal/` | journal de développement (collection `journal`, hors de Starlight, schéma dans `src/content.config.ts`) : un dossier par jalon (`m10/`) avec sa synthèse (`index.mdx`) et une page par lot (`l1-<sujet>.mdx`…) ; les jalons d'avant M10 (`m00/` à `m15/`, `api/`) n'ont que leur synthèse ; voir « Journal de développement » |
| `src/content/docs/guide-style.md` | page de style des rédacteurs, en brouillon (absente du build) ; règles : `CHARTE.md` |
| `src/components/` | surcharges de Starlight : `Footer.astro`, `SiteTitle.astro` (logo à visage, étiquette « Documentation »), `SocialIcons.astro` (liens vers la vitrine) ; `doc/Horloge.astro` (horloge à pas fixe du guide de l'API simple) ; `journal/Comparaison.astro`, `journal/Mesures.astro` et `journal/Figure.astro` (journal et accueil : images avant / après, tableau de mesures, image seule avec sa légende) ; `vitrine/` : sections de la vitrine, dont `JournalApercu.astro` (accueil : le dernier jalon du journal) |
| `src/assets/captures/` | captures de la démo (images de référence de `docs/BASELINE/reference/`, en WebP) |
| `src/assets/rendus/` | rendus d'Orosmo pour la vitrine (voir « Images ») |
| `src/assets/journal/<jalon>/` | captures avant / après du journal (WebP, voir « Journal de développement ») ; pour M4, M5 et M8, images de référence de `docs/BASELINE/reference/` converties en WebP |
| `public/` | fichiers servis tels quels : polices et licences (`fonts/`), animation d'Oro (`captures/`), favicons, image sociale, installeurs, `_redirects`, `robots.txt` |
| `src/content/i18n/fr.json` | textes de l'interface de Starlight remplacés |
| `scripts/check-links.mjs`, `scripts/check-anchors.mjs` | vérification des liens internes et de leurs ancres |
| `scripts/etat.mjs` | totaux Fait / Partiel / Absent de `docs/02` vers `src/data/etat.json` |
| `scripts/check-extraits.mjs` | chaque ligne des extraits de l'accueil existe dans l'exemple complet, dans l'ordre ; chaque nom de fonction existe dans `include/orosmo/app/simple*.hpp` ou dans l'exemple ; de même pour les blocs du guide « Écrire un addon de rendu » et l'exemple `render-addon` |
| `scripts/reduire-webp-anime.py` | allège un WebP animé (Pillow) |
| `scripts/journal-images.mjs` | captures PNG du journal → WebP (`sharp`, qualité 90, ou `--sans-perte`), refuse une image de plus de 150 Ko |
| `Dockerfile`, `nginx.conf`, `.dockerignore` | image de production |

## Adresses

La vitrine est à la racine (`/`, `/fonctionnalites/`, `/histoire/`, `/installation/`) ; la documentation garde ses
adresses (`/demarrer/…`, `/guides/…`, `/reference/…`) et son accueil est `/docs/` ; le journal de développement est
sous `/journal/` (`/journal/m10/`, `/journal/m10/l1-ombres-ponctuelles/`…), pages de la vitrine. Redirections (`astro.config.mjs`) :
`/projet/histoire` → `/histoire/`, `/projet/fonctionnalites` → `/fonctionnalites/`, en plus de celles de M14.

## Règles de contenu

- Une fonction n'apparaît comme disponible que si elle est « Fait » dans `docs/02` avec sa preuve (`docs/STATUS.md`) ;
  le reste est dit « partiel », « absent » ou « en préparation ».
- Les nombres de la barre d'avancement viennent de `docs/02` (`npm run etat`), jamais recopiés à la main.
- Les extraits de code de l'accueil sont des lignes de l'exemple complet (`tools/engine-sdk/examples/complet/`), courtes
  (chaque étape tient dans un écran, 1440×900 comme 390×844) : `// …` remplace des lignes, `…` du code dans une ligne
  (`sphere({…})`), et le commentaire de fin d'une ligne peut être retiré ; `npm run check-extraits` le vérifie. Sur écran
  étroit, les renvois ne sont plus listés : toucher un numéro du code ouvre le renvoi dans une bulle.
- Les exemples suivent les conventions de `demarrer/premiere-application.md` (noms, `Result`, chemins).
- Les pages résument `docs/` et les `README.md` des modules, et citent leurs sources ; aucune API inventée.
- Pas de faux projets, chiffres ou témoignages : « Fait avec Orosmo » reste un emplacement « bientôt ».
- Pas de gros binaires : images en WebP, chacune sous 250 Ko environ (exception : l'animation d'Oro, allégée).

## Images

Toutes les images de la vitrine sont des **captures** : sorties du moteur Orosmo, sans retouche. Les illustrations
(rendus Blender `blender-*` des propositions) ne sont pas utilisées.

Légendes de la vitrine : une phrase qui dit l'effet à voir (HDR et bloom, ombres, interface, instanciation, squelette), sans
commande ; les commandes qui refont chaque image sont dans ce tableau. Les numéros « Fig. N » ne servent qu'aux discussions :
ils ne s'affichent qu'avec `npm run dev` (`src/components/vitrine/FigLabel.astro`) ; seul le mot « Illustration » reste
dans le site construit, sous une image qui n'est pas une capture.

| Fichier | Provenance | Traitement |
| --- | --- | --- |
| `src/assets/rendus/orosmo-mascotte-{clair,sombre}-1600x900.webp` | rendus d'Oro en low poly, version 3D du logo (14 faces planes, chaque facette peinte pour rendre l'un des 5 tons du logo sous l'éclairage du moteur ; sans branche : c'est le modèle de la foule, au repos, sans ses bras ni ses jambes, avec sa pousse : feuille plate de 2 facettes, tige à 3 pans ; 941 sommets, 480 triangles, dont 44 pour le caillou) par Orosmo 0.7.0 (paquet debug, commit `919a43cd`), Vulkan, Intel Arc, Mesa 26.1.6, dans un projet de l'API simple fait par `orosmo init` : `RENDU_THEME=clair RENDU_CADRAGE=large ./bin/debug/main --api vulkan --headless --size 1600x900 --capture DIR --capture-frames 8` (sources et commandes : `Orosmo-rapports/M15-propositions/commun/rendus/README.md`, hors du dépôt) | WebP sans perte d'origine, copié (7,0 et 5,6 Ko) |
| `src/assets/rendus/orosmo-instances-{clair,sombre}-1600x900.webp` | même projet, scène `instances` (48 × 48 formes, compteur `frameStats()`), `--capture-frames 10`, fichier `ui.png` | ré-encodé depuis le PNG d'origine, Pillow, qualité 85 (202 et 209 Ko ; le WebP d'origine faisait 253 et 261 Ko) |
| `src/assets/rendus/orosmo-oro-salut-{clair,sombre}-960x960-fixe.webp` | même projet, scène `salut` (un caillou à squelette avec bras et jambes low poly : 1 445 sommets, 720 triangles, 12 primitives, 15 os dont 2 de pied, 2 os au plus par sommet ; clips `marche`, `arret`, `salut`, `depart` ; `model()`, `play`, `position`, `setRotation`, `setVisible`), carré 960 × 960, caméra et soleil tournés de 46° (vue de 3/4 avant ; `RENDU_SCENE=salut RENDU_DIR=-0.300,-0.75,-0.985 RENDU_CAM_POS=2.77,1.29,3.96 RENDU_CAM_VISE=0.0,0.95,0.0`, script `sources/salut_prod.sh`), image 118 (milieu du salut) | copié ; montré sous `prefers-reduced-motion: reduce` |
| `public/captures/orosmo-oro-salut-{clair,sombre}-720x720.webp` | WebP animés sans perte de la même série (960 × 960, 6,87 s, 30 i/s : Oro entre par la gauche, s'arrête, salue, repart à droite ; images vides au début et à la fin, boucle propre ; 1,24 et 1,14 Mo) | `python3 scripts/reduire-webp-anime.py <source>.webp <sortie>.webp 720 2 55` : 720 × 720, une image sur deux (15 i/s, 6,67 s : l'image vide de la fin est raccourcie), qualité 55 → **331 et 282 Ko** ; chargés en `loading="lazy"` |
| `src/assets/captures/ecran-reglages.webp` | Fig. 4 : écran de réglages de l'exemple complet (`src/scenes/reglages.hpp`, `src/ReglagesView.cui`), thème `argile`, Vulkan (0 message de validation ; OpenGL : 10 pixels sur 921 600 diffèrent, de 3/255 au plus), Intel Arc, Mesa 26.1.6 : `make exemple`, puis dans `build/exemple/projet` : `printf 'general 80\nmusique 65\neffets 90\nombres 2\nvsync 0\ncompteur 0\n' > reglages.txt` et `bin/debug/main --api vulkan --headless --size 1280x720 --scene reglages --capture DIR --capture-frames 10`, fichier `ui.png` (1280 × 720, non recadré) | Pillow, qualité 85, `method=6` (20,8 Ko) |
| `src/assets/captures/vallee-crepuscule.webp` (Fig. 2) et `vallee-ombres.webp` (Fig. 3) | démo, paysage low poly généré par le code (graine 7, `apps/demo/src/scene/valley_layout.cpp`), Vulkan, Intel Arc, Mesa 26.1.6 : `apps/demo/bin/debug/main --api vulkan --headless --ui off --scene valley-dusk --shadows on --post full --size 1600x900 --capture DIR --capture-frames 240` (et `--scene valley` pour la Fig. 3), fichier `scene.png` (240 images : l'exposition automatique a convergé, G746). OpenGL donne la même image à 1 pixel près (tolérance 8) | Pillow, qualité 85, `method=6` (105 et 106 Ko) |
| autres `src/assets/captures/*.webp` | images de référence de `docs/BASELINE/reference/` (M14) | — |
| `public/favicon.svg`, `favicon-32.png` | logo à visage de la maquette Argile v3 (`logos/favicon-visage-32.*`) | copiés |
| `public/apple-touch-icon.png` | `logos/caillou-visage-sur-clair.svg`, sans coins arrondis | rendu en 180 × 180 par Chrome sans tête |
| `public/og-orosmo.png` | logo à visage et titre en Fraunces, sur le papier `#FBF6EF` | page HTML rendue en 1200 × 630 par Chrome sans tête (45 Ko) |

## Journal de développement

Le journal (`/journal/`) montre l'avancement : **une entrée par lot**, qui dit ce qui a été modifié et l'explique, et **une
entrée par jalon**, qui réécrit en synthèse ce qu'ont dit ses lots (elle ne se contente pas d'y renvoyer). C'est une partie de
la vitrine (charte « Argile », gabarit `src/layouts/Journal.astro`), pas une rubrique de la documentation : sa barre latérale
ne contient que le journal, du jalon le plus récent au plus ancien : un jalon à lots (M10…) a son groupe (synthèse et lots),
les jalons d'avant M10 sont une seule liste, « Jalons précédents » ; la documentation garde la sienne.
Lien « Journal » dans l'en-tête et le pied de page de la vitrine et de la documentation ; l'accueil de la vitrine montre le
dernier jalon (`JournalApercu.astro`). Méthode : `docs/06-WORKFLOW_GIT_ET_NETTOYAGE.md` (chaque PR de lot ajoute ou complète
son entrée, la fin de jalon conclut la synthèse).

**Où.** Collection de contenu `journal` (`src/content.config.ts`), en MDX : `src/content/journal/<jalon>/index.mdx`
(synthèse, `/journal/<jalon>/`) et `src/content/journal/<jalon>/l<n>-<sujet>.mdx` (lot, `/journal/<jalon>/l<n>-<sujet>/`).
Les pages sont faites par `src/pages/journal/index.astro` (accueil du journal) et `src/pages/journal/[...slug].astro` (une
entrée), à partir du frontmatter : rien à ajouter ailleurs pour un nouveau jalon ou un nouveau lot, la barre latérale,
l'accueil du journal et le bloc de l'accueil de la vitrine suivent.

**Frontmatter.** Commun : `title`, `description`, `jalon` (`M10`), `libelle` (nom dans la barre latérale :
`Synthèse`, `"L4 · Pénombre variable"`), `ordre` (0 pour la synthèse, `<n>` pour le lot ; décimal pour un lot glissé entre deux autres, `8.5` pour L8b, sans
renuméroter les suivants), `etat` (`en cours`,
`en relecture` pour un lot dont la PR n'est pas fusionnée, `fusionné`, `terminé` pour un jalon conclu), `maj` (date de la
dernière mise à jour). Lot : `lot` (`L4`). Synthèse seulement : `nom` (`Éclairage avancé`), `enBref` (3 ou 4 lignes très
simples, pour tous, sans nom d'API : en tête de la synthèse et sur l'accueil de la vitrine) et `apercu` (la paire avant /
après de l'accueil : `avant`, `apres` en chemins relatifs vers `src/assets/journal/<jalon>/`, `altAvant`, `altApres`,
`avantNom`, `apresNom`, `legende`). Synthèse encore : `debut` (premier commit du jalon, obligatoire) et `fin` (fusion dans `main`,
obligatoire pour un jalon `terminé` ou `fusionné`), dates git **entre guillemets**, telles que `git log --format=%aI` (ou
`%cI` pour un commit de fusion) les écrit (`"2026-11-21T16:38:41-05:00"`), affichées au jour de git ; `version` (`v0.7.0`) si
une version est publiée. État `en attente` : jalon fait mais gardé hors de `dev` et de `main` (M9). **Ordre** : un jalon `en
cours` (ou `en relecture`) en haut, puis les autres de la `fin` la plus récente à la plus ancienne (sans `fin` : leur `debut`).
L'accueil de la vitrine montre le premier de cette liste : le jalon en cours, sinon le dernier terminé, jamais un ancien jalon
relu plus tard. **À chaque jalon**, mettre à jour `nom`, `enBref` et `apercu` de sa synthèse suffit pour changer l'accueil.

**Modèle d'une entrée de lot** (titres dans cet ordre ; une section sans objet est omise) :

```mdx
---
title: "M10 · L4 : pénombre variable"
description: "Une phrase : ce que le lot apporte."
jalon: M10
lot: L4
libelle: "L4 · Pénombre variable"
ordre: 4
etat: fusionné
maj: AAAA-MM-JJ
---

import Comparaison from '../../../components/journal/Comparaison.astro';
import Mesures from '../../../components/journal/Mesures.astro';
import avant from '../../../assets/journal/m10/l4-pcss-avant.webp';
import apres from '../../../assets/journal/m10/l4-pcss-apres.webp';

Lot fusionné dans `milestone/M10` le AAAA-MM-JJ (PR #N). Identifiants : REN-….

## Ce qui change
{/* pour l'utilisateur : avant / maintenant, extrait de l'API simple, noms exacts */}
<Comparaison avant={avant} apres={apres} altAvant="…" altApres="…" avantNom="…" apresNom="…">Légende : la scène, ce qui
diffère, backend, taille.</Comparaison>
{/* Capture : la commande exacte qui refait les deux images. */}
## Comment ça marche
{/* la technique en quelques phrases, sans jargon non expliqué */}
## Performances
{/* <Mesures> + tableau, ou « non mesuré » et pourquoi */}
## Limites
{/* une puce par limite, avec son numéro G */}
## Preuves
{/* tests et commandes, renvoi à docs/STATUS.md */}
```

Un encadré s'écrit `<aside class="encadre">` (ou `encadre encadre--attention`), une ligne vide avant et après le texte ; les
`:::note` de Starlight ne marchent pas hors de la documentation.

**Entrée de jalon.** Le frontmatter ci-dessus (avec `nom`, `enBref`, `apercu`), puis un tableau des lots (effet, API simple,
défaut), une section par lot qui résume sa technique avec sa comparaison, un tableau de mesures commun, les limites
principales et ce qui reste. Elle réutilise les images des lots (mêmes fichiers, jamais de copie).

**Anciens jalons** (M00 à M8, M14, M15, l'API simple ; M9 en attente ; M7 supprimé n'a qu'une ligne dans `/journal/`).
Écrites après coup, plus courtes, sans lots ni détail interne : dates et version, « En bref », ce que le jalon a apporté (5 à
10 puces), quelques chiffres, les limites à la fin du jalon, liens vers sa note de version (`docs/releases/`) et vers la
documentation. Tout vient des notes de version, de `docs/STATUS.md` ou de git. Images : seulement des images déjà dans le
dépôt (images de référence de `docs/BASELINE/reference/`, captures et rendus de la vitrine), avec une légende qui dit d'où
elles viennent et de quelle date elles sont (`Figure`, ou `Comparaison` pour deux images de référence de même caméra) ; aucune
capture refaite sur une ancienne version.

**Images avant / après.**
- Toujours dans l'entrée de jalon ; dans une entrée de lot, seulement si le lot change le rendu (pas pour un lot de noms d'API,
  de documentation ou d'outillage).
- Ce sont des **captures du moteur**, sans retouche ni recadrage, de même taille (960 × 540 conseillé) et du même backend
  (Vulkan). Les deux images d'une paire ne diffèrent que par l'effet comparé : même caméra (position, cible, champ), même
  résolution, mêmes objets aux mêmes places, même lumière de base. Une seule fonction construit la scène et la caméra, et
  seul le réglage comparé dépend de « avant » ou « après ». « Avant » est l'effet éteint, qui donne l'image d'avant le lot (règle 2 ; le lot le prouve dans ses tests) ; si la
  comparaison est avec autre chose (une ponctuelle à la place d'un néon), la légende le dit.
- Produites par une scène de capture reproductible : pour M10, `tests/journal/m10_captures_tests.cpp` (suite `journal/gpu`,
  ignorée par défaut, rien n'est écrit sans `OROSMO_JOURNAL_DIR`). Chaque paire y est vérifiée (`checkAligned`) : la
  silhouette sur le fond (les pixels de la couleur d'effacement) est la même dans les deux images, et une zone que l'effet
  ne touche pas, choisie pour chaque paire (le haut de l'image, une bande hors de la boîte…), est identique ; une paire mal
  alignée fait échouer le test. Regarder aussi chaque paire avant de la garder. Un jalon suivant ajoute son fichier
  `tests/journal/<jalon>_captures_tests.cpp` sur ce modèle, ou utilise `apps/demo --headless --capture` quand la démo montre
  l'effet. Commandes (après `make demo-test`, qui construit `apps/demo/bin/tests/tests`) :

  ```bash
  OROSMO_JOURNAL_DIR=/tmp/journal ENGINE_TEST_BACKENDS=vulkan apps/demo/bin/tests/tests --no-skip --test-suite=journal/gpu
  cd site && node scripts/journal-images.mjs /tmp/journal src/assets/journal/m10 --prefixe m10-
  ```

- WebP (`scripts/journal-images.mjs`, `sharp`, qualité 90) sous `src/assets/journal/<jalon>/`, nommées
  `l<n>-<sujet>-avant.webp` et `-apres.webp` : **moins de 150 Ko par image** (le script refuse au-delà) et **moins de 3 Mo
  par jalon**. La commande exacte est en commentaire MDX sous chaque `<Comparaison>`.
- Composant `Comparaison` : « avant » à gauche du séparateur, « après » à droite, avec leurs étiquettes de ce côté ; le
  séparateur suit la main (glisser sur l'image à la souris ou au stylet ; au doigt, glissement horizontal seulement, le
  vertical fait défiler la page) et le curseur natif dessous (clavier : flèches, Début, Fin ; lecteur d'écran), au pour cent
  près. Chaque image n'est qu'une fois dans la page : le script superpose les deux. Sans JavaScript ou avec `mode="cote"`, les deux images côte à côte. Texte
  alternatif de chaque image : ce qu'on y voit. Petite capture de test (128 × 128) : `--sans-perte` à la conversion et
  `pixels` sur `Comparaison` (fichier servi tel quel, agrandi sans lissage, 32 rem de large au plus).

**Mesures.**
- Reprises de `docs/STATUS.md` (le lot les y note avec leur preuve) ; jamais inventées ni arrondies au point de changer le
  sens. Temps GPU par les minuteries du profileur (`core::Profiler`, passes du graphe), en build release, médiane de plusieurs
  images ; une passe absente se dit « non mesurée », avec la raison.
- Toujours avec le GPU et le pilote, la résolution, la méthode et la source (props de `Mesures`) ; `partage` quand d'autres
  travaux utilisaient le GPU : les valeurs sont alors dites indicatives, et la fin du jalon (ou son lot de mesures) les refait
  sur un GPU au repos.
- Tableau : une ligne par passe ou par cas, une colonne par backend (`Vulkan`, `OpenGL`), temps en ms avec la virgule
  française, plages « 1,0 à 2,8 ms » quand les passages diffèrent.

## Polices

Auto-hébergées dans `public/fonts/` : sous-ensemble latin des paquets Fontsource 5.3.0, toutes sous **SIL Open Font
License 1.1** (licences à côté des fichiers). Fraunces (titres de la vitrine, 121 Ko), Atkinson Hyperlegible Next (texte,
34 Ko), JetBrains Mono (code, 40 Ko). La documentation ne charge que les deux dernières.

## Dépendances

`astro` 7.4.13, `@astrojs/starlight` 0.43.1, `sharp` 0.35.5 (optimisation des images), versions exactes ; images
`node:24.20.0-alpine3.23` et `nginx:1.30.4-alpine`. Aucune dépendance vers le moteur C++. Les scripts `etat`,
`check-etat` et `check-extraits` lisent `docs/`, `include/` et `tools/` du dépôt : à lancer depuis un clone complet.

## Limites

Rien n'est publié avant le premier tag `v*` posé sur `main` (G203) ; pas de prévisualisation sur PR (WEB-05, G205) ;
contenu à relire à chaque jalon (G206). Limites propres à M15 : `docs/GAPS.md`, G731 et suivants.
