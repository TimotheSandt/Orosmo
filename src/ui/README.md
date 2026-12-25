# ui (`orosmo::ui`)

Interface du moteur selon `docs/03` §12 : arbre de widgets, mise en page, thèmes JSON, événements nommés ; produit des listes de
dessin (`orosmo::renderer::DrawList`, UI-02) et ne connaît ni le RHI ni le backend. Aucun singleton : chaque application possède
son `Ui` (l'interface héritée `UI::`, son singleton `UI::Manager` et `src/ui/legacy/` ont été supprimés le 2026-11-20, la démo
utilise ce module).

- **Couche** : `ui` (`docs/03` §1) ; dépend de `core`, de `renderer` (liste de dessin, texte) et, pour l'inspecteur d'entités seulement (`debug_tools.cpp`), de `scene` (couche 6, en dessous).
- **Image** : `ui.update(input, viewport)` (rechargement du thème ; entrées appliquées à la mise en page AFFICHÉE ; écritures des
  liaisons puis événements, dans l'ordre ; nouvelle mise en page), puis `ui.draw(list)` et `CanvasRenderer::render(list)`.
- **API publique** : `include/orosmo/ui/`.

| En-tête | Contenu |
| --- | --- |
| `theme.hpp` | UI-07 : `Theme` (jetons, `numberToken`, propriétés par widget et par état, `extends`, erreurs `fichier: chemin.json: message`), `Style`, `WidgetState`, `ThemeHost` (thème courant, rechargement à chaud par `core::FileWatcher`, dernier thème valide gardé) |
| `widget.hpp` | `Widget` (arbre, identifiant, type de style et surcharges locales, tailles `fit` / `fixed` / `fill` avec min et max, marges, alignement, `columnSpan`, visibilité et activation liées, infobulle, événements `onClick` / `onChange` / `onHover` / `onFocus`), `Binding<T>` (liaison dans les deux sens, écriture différée), `numberBinding`, `handler` |
| `layout.hpp` | UI-06 : `VBox`, `HBox`, `Panel`, `Grid` (colonnes, `fill`, `columnSpan`), `Overlay`, `ScrollView` (molette, barre, défilement au focus, découpage) |
| `widgets.hpp` | UI-03 : `Label`, `Button`, `Checkbox`, `Slider`, `Dropdown` (fenêtre surgissante), `TextField`, `NumberField`, `ColorPicker` (le carré d'aperçu ouvre la roue `ColorEditor` en fenêtre surgissante), `Plot`, `Tabs`, `Section`, `Separator` ; infobulles par `Widget::setTooltip` |
| `controls.hpp` | UI-03 : `RadioButton`, `RangeSlider` (deux poignées), `SpinBox` (champ numérique à − / +), `TextArea` (éditeur multiligne, numéros de ligne, lecture seule) ; `TextEditState` (sélection, presse-papiers) partagé avec `TextField` |
| `color.hpp` | UI-03 : conversions RGB / HSV / HSL / hexadécimal ; `Gradient`, `Curve` (données évaluables par le jeu) ; `ColorWheel`, `ColorEditor` (formats, alpha, hexadécimal), `GradientEditor`, `CurveEditor` |
| `gamepad_navigation.hpp` | `GamepadNavigator` (UI-09) : état d'une manette (`platform::GamepadState`) → `InputFrame::navigation` (croix et stick gauche = flèches répétées, A = Entrée, B = Échap, RB / LB = Tab / Maj+Tab) ; réglages `GamepadNavigationSettings` (zone morte, répétition) |
| `window_input.hpp` | `readWindowInput(window, dt)` : entrées de l'image lues sur une fenêtre `platform` (souris, texte, touches répétées, raccourcis) ; `useSystemClipboard(ui, window)` |
| `menus.hpp` | UI-03 : `Dialog` (fenêtre modale), `MenuBar`, `Menu` (sous-menus), `MenuItem` (raccourci, case cochée), `ContextMenu` (clic droit), `Notifications` (nombre et hauteur maximaux), `DynamicImage` + `ImageView` (image produite par le jeu : mini-carte, boussole) |
| `ui.hpp` | `Ui` : racine, thème, police, `ActionRegistry` (actions par nom), entrées de l'image (`InputFrame`, `Key`), survol / appui / focus / tabulation / `scrollIntoView`, pile de fenêtres surgissantes (menus, sous-menus), fenêtres modales, notifications (`notify`), presse-papiers (`setClipboard`), infobulle, `wantsMouse` / `wantsKeyboard`, écritures et événements différés |
| `view_state.hpp` | UI-08 (A79 L8) : `replaceRoot(ui, racine)` remplace l'arbre en gardant, par identifiant de widget, focus et anneau visible, défilement (ScrollView, TextArea), section ouverte, onglet non lié (`Widget::saveRetained` / `restoreRetained`, `RetainedState`) ; `captureViewState`, `restoreViewState`, `countWidgets` |
| `view_entry.hpp` | UI-08 : point d'entrée exporté par le C++ généré de chaque vue (`orosmoCuiView_<Vue>` → `CuiViewEntry` : ABI, empreinte `cui_bindings`, taille, construction), `OROSMO_CUI_VIEW_EXPORT`, `OROSMO_CUI_VIEW_LOCAL` (structure cachée) |
| `font.hpp` | `Font` ; `FixedFont` (tests, sans GPU) ; `TextRendererFont` (adapte `TextRenderer` à `Font`) |
| `text_renderer.hpp` | `TextRenderer` : polices FreeType, atlas MSDF construit à la demande (ASCII, puis Latin-1 / Latin étendu A au premier texte qui en contient) ; un atlas par taille de police, glyphes MTSDF calculés en parallèle (`core::TaskSystem`, FreeType reste séquentiel), mesure, mise en page (retour à la ligne, alignement, débordement), séries de glyphes ajoutées à la `DrawList` donnée par `setDrawListSink` |
| `nine_slice.hpp` | UI-07 : fonds en neuf parties (`ImageStyle` du thème : coins fixes, bords et centre étirés, répétés ou supprimés) → `DrawImage` |
| `reflect.hpp` | UI-12 : `reflectedPanel(objet)` : une structure `core::Reflect<T>` en widgets adaptés au type et à la plage ; `fieldLabel` ; `core::EnumNames<E>` pour les listes ; variante à l'exécution `reflectedPanel(locate, fields)` sur `core::FieldDesc` (type C++ inconnu : composants par nom, A79 L10) |
| `debug_tools.hpp` | UI-04, UI-10 : `debug::DebugTools` (outils de debug, F12) : console, inspecteur d'interface (`describeWidgetTree`, tailles calculées, surlignage), inspecteur d'entités (`entityPanel` sur un `scene::World`), profileur ; rien quand ils sont fermés. API-25 : `setEntityLabel` (nom d'une entité donné par l'application) et `setProfilerLines` (lignes de l'application en tête du profileur) |
| `debug_console.hpp` | UI-04 : `debug::Console` : commandes enregistrées par nom (`add`, `execute`, `core::Result`), journal du moteur recopié (`pollLog`), `splitCommandLine` |
| `frame_history.hpp` | UI-04 : `FrameHistory` (anneau des temps d'image, `FpsStats`), repris du panneau de la démo |

Thèmes livrés : `res/themes/base.json` (structure : chaque propriété de chaque widget renvoie à un jeton), `dark.json` et
`light.json` (jetons seulement), `framed.json` (hérite de `dark.json` et ajoute des cadres en neuf parties, `res/themes/images/`),
`hud.json` (hérite de `dark.json` : panneau de performances de la démo, styles `hud`, `hudTitle`, `hudMetric`), `argile.json`
(hérite de `base.json` : la « nuit chaude » de la charte du site, `site/CHARTE.md` ; fond `#1C1A18`, surfaces brun chaud, accent
terre cuite `#EE9A68`, mousse `#9CCBA9` pour les succès, texte crème `#EFE8E0` ; polices de la section `fonts` : Atkinson
Hyperlegible Next pour le texte, en gras pour les boutons, onglets et menus, Fraunces pour les titres ; coins de 8 à 18 px,
anneau de focus de 3 px. Contrastes WCAG vérifiés par `tests/ui/theme_tests.cpp` : texte 8,9:1 (contrôle survolé) à 15,1:1 (champ),
texte secondaire 5,2:1 ou plus, texte sur l'accent 7,8:1, texte d'un curseur sur sa partie remplie (`color.fill` `#A8401F`)
5,1:1, anneau de focus 7:1 et bords de contrôle 3,1:1 sur le panneau). `base.json` donne aussi `color.danger` / `color.onDanger` (bouton Quit de la
démo, `#c0392b` / `#ffffff` dans les autres thèmes), ainsi que les jetons numériques lus directement par les widgets
(`textField.minChars` = 10, `scroll.stepLines` = 3, `tooltip.offsetX` = 12, `tooltip.offsetY` = 18 ; un thème qui les omet
garde ces valeurs par défaut). `plot.width` / `plot.height` sont optionnels et absents de `base.json` : la taille par défaut de
`Plot` est `style.width × 6` / `× 3` (108 × 54 avec `control.size` = 18) et suit `control.size` ou `widgets.plot.width`.
Rechargement : `ThemeHost::load` qui échoue garde le thème courant mais observe le thème demandé (et les parents qu'il cherchait) ;
`ThemeHost::set` installe un thème sans fichier à recharger. Format : `docs/UI_LANGUAGE.md`, section « Thèmes ».

```cpp
orosmo::ui::ThemeHost themes;
if (auto r = themes.load("res/themes/dark.json"); !r) { /* r.error().message : "res/themes/dark.json: widgets.button.radius: ..." */ }
themes.watch(watcher);                       // watcher.poll() puis themes.reloadIfChanged() à chaque image
const orosmo::ui::Style &s = themes.current().style("button", orosmo::ui::WidgetState::kHover);
```

Le canevas (`CanvasRenderer`) dessine les formes du thème : `DrawRect::radius` (coins arrondis), `borderWidth` / `borderColor`
(bordure intérieure), `softness` (ombre portée).

```cpp
orosmo::ui::FixedFont font;               // ou TextRendererFont(textRenderer)
orosmo::ui::Ui ui(font);
auto panel = std::make_unique<orosmo::ui::Panel>();
panel->emplace<orosmo::ui::Slider>(orosmo::ui::numberBinding(params.heightScale), 0.0, 500.0).onChange(regenerate);
panel->add(orosmo::ui::reflectedPanel(params));     // UI-12
ui.setRoot(std::move(panel));
// chaque image : ui.update(input, viewport) ; ui.draw(list)
```

Image du jeu : le jeu écrit les pixels d'une `DynamicImage` puis appelle `commit()` ; la texture est mise à jour en place à la
prochaine image (même taille). Le presse-papiers du système est branché par l'application (`ui.setClipboard(get, set)`, par
exemple `platform::Window::getClipboardText` / `setClipboardText`) ; sans lui, un presse-papiers interne.

```cpp
orosmo::ui::DynamicImage minimap(128, 128);
root->emplace<orosmo::ui::ImageView>([&] { return minimap.image(); }, orosmo::ui::ImageFit::kContain);
// chaque image : minimap.setPixel(x, y, couleur)... ; minimap.commit();
ui.notify("Terrain enregistré", orosmo::ui::NotificationKind::kSuccess);   // affichée par un widget Notifications
```

Clavier : `InputFrame::shortcuts` porte les combinaisons de l'image (« Ctrl+S », forme de `normalizeShortcut`). Avec le focus dans
un champ de texte, Ctrl+A / C / X / V / Z / Y et Ctrl+Maj+Z (sur macOS : Super+A / C / X / V / Z et Super+Maj+Z pour rétablir)
y sont des commandes d'édition (`TextEditState` : sélection, presse-papiers, annuler / rétablir par mots ; un `TextArea` en lecture
seule ou lié sans setter garde la sélection et la copie, `Widget::handlesEditCommands`) ; sinon l'interface les propose aux widgets (`Widget::onShortcut`) : les `MenuItem`
(raccourci affiché ET installé, menu fermé compris) et les boutons (`Button::setShortcut`). Les menus se parcourent au clavier
(flèches, Entrée, Échap). `InputFrame::events` (rempli par `readWindowInput`) garde l'ordre réel du texte et des touches, et
l'état de Maj de chaque appui.

Navigation (UI-09) : Tab suit l'ordre de tabulation (`Widget::setTabIndex` : positif d'abord, croissant ; 0 dans l'ordre de
l'arbre ; négatif hors de l'ordre ; `setFocusable(false)` : jamais de focus). Une flèche que le widget focalisé n'utilise pas
(`Widget::usesArrowKey`) passe le focus au voisin dans sa direction (`Ui::moveFocus` : plus proche bord à bord, décalage
perpendiculaire pénalisé, sans boucler) ; sans focus, les flèches du clavier ne font rien (l'application peut s'en servir). La
manette passe par `InputFrame::navigation` (`GamepadNavigator`) : sans focus, une direction le donne au premier widget ; un
curseur horizontal y laisse Haut et Bas à la navigation, comme un titre fermé d'une barre de menus (seul A l'ouvre) ; LB / RB sortent même d'un éditeur qui garde Tab. Un `RangeSlider` passe d'une poignée à l'autre avec Entrée (A à la manette) ; Début / Fin restent au clavier. Quand le focus change au clavier ou à la manette (`Ui::scrollIntoView`, `ScrollView::scrollChildIntoView`), chaque `ScrollView` ancêtre défile au minimum pour rendre le widget visible (ou aligner son haut s'il dépasse la hauteur de la vue sans la couvrir déjà), vues imbriquées comprises ; la souris ne fait pas défiler. Après une navigation au
clavier ou à la manette (`Ui::focusVisible`), l'anneau de focus du style `focusRing` du thème est dessiné autour du widget ; un clic
l'éteint. Un thème sans `focusRing` n'en dessine pas.

Contrats de robustesse : un événement différé dont la source a été détruite n'est pas livré ; les actions différées au-delà de
huit vagues passent à l'image suivante ; le focus quitte un widget inactif, masqué ou hors de la fenêtre modale ;
`clearChildren` garde la structure des widgets composés (Tabs, Section, éditeurs).

Limites (docs/GAPS.md) : `Plot` en barres seulement ; composition IME non affichée (G107) ; détails de géométrie aux flèches et de découpage de l'anneau au bord d'une `ScrollView` (G1277).

## Rendu économe (UI-13)

- Caché = rien : `Widget::draw` retourne dès que `visible()` est faux (onglet inactif, section repliée compris).
- Hors découpage = rien : `Widget::layout` calcule l'englobant du sous-arbre (ombre comprise, descendants découpés exclus) ; `draw`
  l'élimine s'il ne rencontre pas l'intersection de la fenêtre et des zones de découpage des ancêtres (`clipsChildren`/`childClip`,
  `overflow(.hidden)`). Une liste de 1000 lignes dans un `ScrollView` ne produit que les lignes visibles.
- Cache par couche : non livré (voir `docs/GAPS.md`).

## Outils de debug (UI-04, UI-10 ; A79 lot L10)

Construits sur `orosmo::ui`, sans Dear ImGui (A79 choix 6) : un `Ui` propre aux outils, les styles `debug*` du thème
(`res/themes/base.json` : `debugPanel`, `debugRow`, `debugRowSelected`, `debugText`, `debugInput`, `debugInputLine`,
`debugWarning`, `debugError`, `debugHighlight`), le lot 2D habituel.

```cpp
orosmo::ui::debug::DebugTools tools(font);
tools.ui().themes().load("res/themes/dark.json");
tools.inspect(&appUi);                 // UI-10 : arbre des widgets de cette interface
tools.inspectWorld(&world);            // UI-04 : entités et composants (champs décrits à l'exécution, modifiables)
tools.console().add("hud", "hud <level>", [&](std::span<const std::string> args) -> orosmo::core::Result<std::string> { ... });
// chaque image :
tools.handleToggle(input);             // F12
tools.update(input, viewport);         // fermés : rien
if (tools.wantsMouse()) { /* ne pas donner la souris à l'application */ }
appUi.draw(list); tools.draw(list);    // fermés : aucune commande
tools.frames().push(cpuMs, gpuMs, intervalMs, waitMs);   // profileur
```

- **Console** : `Console::execute("nom arg \"arg 2\"")` ; commande inconnue : `kNotFound` et ligne d'erreur ; `help`, `clear`
  intégrées ; les messages du `core::Logger` arrivés depuis l'ouverture s'y ajoutent (`Logger::RecordsSince`).
- **Widgets** : une ligne par widget (`describeWidget` : « Button #play [button] 5,5 120x30 », type, identifiant, style, rectangle
  de la dernière mise en page) ; survol d'une ligne = surlignage du widget dans l'interface inspectée, clic = surlignage gardé ;
  sinon le widget survolé de l'interface inspectée.
- **Entities** : liste des entités (200 au plus) ; l'entité choisie montre ses composants par `reflectedPanel(locate, fields)` ;
  l'adresse du composant est relue à chaque accès (`World::get`), le panneau est refait quand ses composants changent.
- **Profiler** : historique `FrameHistory` (graphe) et mesures nommées de `core::Profiler` (`Profiler::Names`), rafraîchis 4 fois
  par seconde.
- Démo : F12, `--debug-tools`, `--debug-tab console|widgets|entities|profiler` ; commandes `hud`, `ui`, `camera`, `quit`.

Limites : `docs/GAPS.md` G295 à G299.
