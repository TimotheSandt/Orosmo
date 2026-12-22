# Charte graphique du site : « Argile » (M15)

La vitrine et la documentation partagent une charte, **Argile** : de la terre cuite, du papier, de la mousse et une
encre bleue. La vitrine est chaleureuse et un peu animée ; la documentation est **sobre** : mêmes couleurs, deux polices,
aucune animation. Source : maquette **Argile v3** (`Orosmo-rapports/M15-propositions/F-argile-v3/`, hors du dépôt),
portée en Astro au jalon M15 ; les écarts sont listés à la fin. Décisions par défaut et questions ouvertes :
`docs/QUESTIONS.md`, A114.

Le style vit dans `src/styles/vitrine/argile.css` et `vitrine/m15.css` (vitrine), et dans `src/styles/custom.css`
(documentation, variables `--sl-*` de Starlight). Exemple de chaque composant de la doc : page `/guide-style/` (brouillon :
visible avec `npm run dev`, absente du build, du plan du site et de la recherche).

## Thèmes

Deux thèmes, choisis par le système, ou par le visiteur (menu de la vitrine, sélecteur de Starlight) ; le choix est le
même des deux côtés (clé `starlight-theme` du `localStorage` : `light`, `dark` ou vide pour « selon le système »).

| Jeton | Rôle | Clair | Nuit chaude |
| --- | --- | --- | --- |
| `--bg` | fond de page | `#FBF6EF` | `#1C1A18` |
| `--card` | cartes | `#FFFDF9` | `#24211F` |
| `--surface` | surfaces, survols | `#F3EADD` | `#2B2825` |
| `--code-bg` | fond du code | `#F4ECE1` | `#161412` |
| `--text` | texte | `#2B2118` | `#EFE8E0` |
| `--muted` | texte secondaire | `#66533F` | `#BDB2A6` |
| `--accent` / `--on-accent` | terre cuite (agir) / texte sur l'accent | `#A8401F` / `#FFFFFF` | `#EE9A68` / `#1C1A18` |
| `--second` | mousse (Fait) | `#3F6B4F` | `#9CCBA9` |
| `--partiel` | ocre (Partiel) | `#7A5200` | `#E8C07C` |
| `--cote` | encre des annotations | `#3E5A8C` | `#A9BEEA` |
| `--border` / `--line` | bord de contrôle / filet | `#8F7A64` / `#E3D5C3` | `#8A8075` / `#3A3632` |
| `--clay-1…5` | le caillou du logo | `#F2CDB6 #E3A383 #C8693F #A8401F #7A2D14` | `#F5B597 #E88F68 #C9663E #A04423 #86391C` |

Le thème sombre est la **nuit chaude** `#1C1A18` (charbon doux et braise) ; les variantes « cendre » et « veillée » de la
maquette ne sont pas portées. Dans la documentation, les mêmes valeurs sont posées sur l'échelle de Starlight
(`--sl-color-white` à `--sl-color-black`, `--sl-color-accent*`).

**Contrastes** (WCAG 2.x) : tout le texte est AA dans les deux thèmes (plus petit ratio : 5,2:1 en clair, accent sur
surface ; 6,3:1 en nuit chaude) ; les bords de contrôle font au moins 3:1. Le tableau complet est dans la charte de la
maquette ; les couples propres à la doc sont recalculés dans `docs/STATUS.md` (M15).

## Typographie

- **Fraunces** pour les titres de la vitrine ; **Atkinson Hyperlegible Next** pour le texte (vitrine et doc) ;
  **JetBrains Mono** pour le code. Toutes sous SIL Open Font License 1.1, auto-hébergées (`public/fonts/`, sous-ensemble
  latin). La doc ne charge pas Fraunces : ses titres sont en Atkinson gras.
- Corps 17 px, interligne 1,65 ; texte de la doc sur 46 rem au plus. Pas de majuscules forcées, sauf les étiquettes en
  petites capitales de code (« Documentation »).
- Le logo est **tracé** (SVG, sans police) : le caillou à visage remplace le « o » central (`Wordmark.astro`).

## Logo et mascotte

- Le caillou à visage s'appelle **Oro** (provisoire) : le nom n'est écrit qu'une fois, `MASCOTTE` dans `src/config.ts`.
- Logo à visage partout, documentation comprise ; favicon `public/favicon.svg` (le même caillou en 32 px).
- Les images de la mascotte sur la vitrine sont des **captures** du moteur, légendées « Fig. · Capture : … » ; une image
  qui ne sort pas d'Orosmo (Blender, dessin) serait légendée « Fig. · Illustration » et ne va pas sur l'accueil.

## Mouvement

1. Chaque animation raconte quelque chose du moteur ou du projet : construire, vérifier, coudre une histoire, taper une
   commande.
2. Elle joue **une fois**, à l'arrivée à l'écran (`IntersectionObserver`), sauf si on la rejoue (bouton « Rejouer »).
3. Le logo « **il roule** » joue **une fois par session** (`sessionStorage`, clé `orosmo-logo-vu`), à la première page de
   la vitrine chargée ; jamais dans la documentation. `?intro` dans l'adresse la force.
4. **Aucune boucle**, sauf une vraie attente et la capture animée de la foule (une vidéo du moteur, pas un ornement), qui
   n'est chargée qu'à l'approche (`loading="lazy"`).
5. Sous `prefers-reduced-motion: reduce`, tout est montré dans son **état final** : la classe `.motion-ok` n'est posée
   que si le mouvement est permis, et les états « avant animation » n'existent que sous elle. La foule animée est
   remplacée par une image fixe (`<picture>` avec `media="(prefers-reduced-motion: reduce)"`).
6. Tout le texte est là **sans JavaScript** (les animations sont alors à leur état final, les onglets listent tout).
7. **La documentation n'a aucune animation.** L'horloge à pas fixe est un schéma calculé : rien ne bouge tout seul.

Courbes : `--e-settle` (la pâte qui se pose), `--e-squish` (léger rebond), `--e-unroll` (papier freiné). Durées : 160,
320, 640 ms ; bande d'avancement 1,9 s puis 0,5 s pour le tampon ; frise 3,4 s ; logo 2,4 s ; terminal ≈ 7 s.

Budget : **20 Ko de JavaScript minifié au plus** sur l'accueil (mesuré : `docs/STATUS.md`, M15).

## Documentation

### Blocs de code
- Toujours avec le langage (` ```cpp `, ` ```json `, ` ```bash `) et un exemple qui compile. Un titre (`title="..."`) quand le fichier compte.
- Code en ligne pour les noms de types, fonctions, options et chemins, jamais pour de l'emphase.

### Documenter une option
Un tableau par groupe d'options, ces colonnes dans cet ordre, puis un exemple de code :

| Option | Type | Défaut | Effet |
|---|---|---|---|

L'exemple suit le tableau et montre l'option utilisée. Une option absente ou partielle le dit dans la colonne Effet.

### Encadrés
Seulement `:::note` (information utile) et `:::caution` (risque de perte, piège), au plus deux par page. Exception :
l'encadré « Pour voir » d'un schéma interactif (filet bleu `--cote`, `components/doc/Horloge.astro`).

### Images
Captures réelles du moteur uniquement (`src/assets/captures/`, format WebP), avec texte alternatif et légende. Le logo de
l'en-tête et les schémas sont les seuls dessins de la doc ; pas d'illustration ni d'image décorative.

### Schémas
SVG faits à la main, sans Mermaid (A139 Q23), dans `src/assets/schemas/<nom>.svg`, insérés par
`components/doc/Schema.astro` (`<Schema nom="couches">légende</Schema>`, page en `.mdx`) : le SVG est mis dans la page, ses
couleurs suivent le thème choisi. Chaque fichier garde ses couleurs (jetons de la charte, `prefers-color-scheme`) pour rester
lisible seul, par exemple sur GitHub depuis `docs/`. Règles : classe `sch` sur la racine ; couleurs seulement par les
variables `--k-*` (fond `--card`, boîtes `--surface`, traits `--border`, texte `--text` et `--muted`, repères de couleur
`--accent`, `--second`, `--partiel`, `--cote`) ; Atkinson pour le texte, JetBrains Mono pour les noms de code ; un `title` et
un `desc` (texte alternatif complet) ; identifiants préfixés par le nom du schéma (`sch-<nom>-…`) ; le texte reste en noir sur
fond clair ou en clair sur fond sombre, la couleur ne sert qu'aux repères (bordures, barres).

### Rédaction
- Titres courts (quelques mots), un seul `h1` par page, pas de niveau sauté.
- Phrases simples. Le « comment » avec un exemple, le « pourquoi » en une ou deux phrases.
- Pas de gras décoratif : le gras est réservé à un terme défini pour la première fois. Pas d'emojis, pas de formules
  marketing.

## Écarts avec la maquette Argile v3

- **Rendus** : les emplacements « en attente » sont remplacés par les captures d'Orosmo (mascotte, instanciation, foule
  qui danse). Le héros est en 16:9 (1600 × 900) et non en 4:3. Les captures sont rendues sur le fond exact de la page
  (`#FBF6EF` en clair, `#1C1A18` en nuit chaude) : le cadre du héros a la même couleur, sans coupure.
- **Fig. 6** : « animation par squelette » devient la foule de l'API simple (15 cailloux à squelette, WebP animé allégé et
  image fixe sous mouvement réduit).
- **Logo** : seule la construction « il roule » est portée ; « départ » et « pose » restent dans la maquette.
- **Thème** : menu clair / nuit chaude / système sur la même clé que Starlight ; les variantes de fond sombre et
  l'interrupteur « mouvement réduit » de la planche ne sont pas portés.
- **Documentation** : Starlight est gardé (barre latérale, recherche, table des matières, sélecteur de thème) avec les
  couleurs, les polices et le logo d'Argile ; la mise en page de `doc.html` n'est pas recopiée. Les liens vers la vitrine
  sont dans l'en-tête à partir de 72 rem, et dans le pied de page.
- **Mascotte** : le nom est injecté au build depuis `src/config.ts` (plus de remplacement par JavaScript).
- **Pages de travail** (`animations.html`, `charte.html`, `logos.html`) : non portées.
- **Journal de développement** (absent de la maquette) : pages de la vitrine (`/journal/`), avec une barre latérale à elles
  (le journal seul, par jalon puis par lot ; sommaire repliable sur écran étroit) et un texte sobre comme la documentation.
  Comparaisons avant / après par un séparateur que le lecteur déplace (souris, doigt, clavier) : rien n'y bouge tout seul.
- **Accueil** : un bloc « Journal de développement » (le dernier jalon : nom, état, 3 ou 4 lignes pour tous, une comparaison
  avant / après, un lien) suit « Fait, partiel, absent », dans la même tranche teintée. Il est rempli par le frontmatter de la
  synthèse du jalon, pas par du texte dans la page.
