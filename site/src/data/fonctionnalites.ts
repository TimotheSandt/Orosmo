// Page « Fonctionnalités » de la vitrine. Une fonction n'est marquée « Fait » que si elle l'est dans docs/02 avec sa
// preuve dans docs/STATUS.md ; « Partiel » de même. « Nouveau en 0.11.0 » : les modules et addons de M11 (MOD-01 à MOD-04,
// MOD-09 à MOD-11 ; docs/STATUS.md, « M11 lot … »). L'API simple (lots API-01 à API-42, publiée en 0.8.0,
// sans ligne à elle dans docs/02) est marquée « Fait » : développée et testée (docs/STATUS.md, « API simple »). Contenu repris de la maquette Argile v3 et
// de la page de documentation qui listait les mêmes fonctions (site/src/content/docs/projet/fonctionnalites.md, avant M15),
// avec le lien de chaque guide.

export type Etat = 'fait' | 'partiel' | 'nouveau';

export interface Fonction {
  /** Texte (HTML court : code, kbd). */
  html: string;
  etat: Etat;
  /** Guide de la documentation. */
  guide: string;
}

export interface Domaine {
  id: string;
  titre: string;
  /** Contenu du pictogramme (viewBox 0 0 32 32). */
  icone: string;
  note?: string;
  fonctions: Fonction[];
}

const API = '/guides/application/api-simple/';

export const DOMAINES: Domaine[] = [
  {
    id: 'jeu',
    titre: 'Écrire un jeu',
    icone: '<path d="M8 4h11l6 6v18H8z"/><path d="M19 4v6h6"/><path d="M13 17l-2 2.5 2 2.5M19 17l2 2.5-2 2.5"/>',
    note: 'L’API simple <code>oro::Game</code> / <code>oro::Scene</code>. Développée et testée (lots API-01 à API-42, OpenGL et Vulkan, sous Linux), elle est publiée avec la version 0.8.0.',
    fonctions: [
      { html: 'Un seul en-tête <code>&lt;orosmo/orosmo.hpp&gt;</code> ; un jeu, ce sont des scènes (<code>start</code>, <code>fixedUpdate</code>, <code>update</code>, <code>stop</code>)', etat: 'fait', guide: `${API}#une-scène` },
      { html: 'Formes (<code>cube</code>, <code>sphere</code>, <code>plane</code>), lumières, caméra', etat: 'fait', guide: `${API}#un-jeu-complet` },
      { html: 'Actions et axes : clavier, souris, manette', etat: 'fait', guide: `${API}#actions` },
      { html: 'Données conservées entre scènes (<code>data&lt;T&gt;()</code>), <code>Monitor</code>, <code>Service</code>, <code>parallelFor</code>', etat: 'fait', guide: `${API}#monitor--le-surveillant` },
      { html: 'Ombres réglables par objet ou par groupe, niveaux de détail', etat: 'fait', guide: `${API}#ombres` },
      { html: 'Objets et groupes décrits en fichiers (<code>*.object.json</code>, <code>*.group.json</code>), compilés pour la version finale', etat: 'fait', guide: '/guides/contenus/objets-et-groupes/' },
      { html: 'Sons déclarés par leur nom, <code>playSound</code>, sons 3D, musique (testés sans carte son, pas encore écoutés en fenêtre)', etat: 'fait', guide: `${API}#son` },
      { html: 'Préparer une scène à l’avance (<code>static void preload</code>, <code>prepareScene</code>), écran de chargement', etat: 'fait', guide: `${API}#préparer-une-scène-sans-figer-le-jeu` },
      { html: 'Modifier les scènes en direct : <kbd>F5</kbd> recompile et recharge, <code>OROSMO_KEEP</code> garde les valeurs', etat: 'fait', guide: `${API}#modifier-les-scènes-en-direct` },
      { html: 'Charger en arrière-plan (<code>desyncStart</code>, <code>inBackground</code>), préchargement appris en debug', etat: 'fait', guide: `${API}#préparer-une-scène-sans-figer-le-jeu` },
      { html: 'Objet, groupe ou scène sans effet (<code>setActive</code>) ; minuteries (<code>after</code>, <code>repeat</code>, <code>every</code>) ; hasard (<code>oro::random</code>, <code>oro::Random</code>)', etat: 'fait', guide: `${API}#garder-un-objet-sans-effet--setactive` },
      { html: 'Lumières : soleil, point, projecteur, éteintes et rallumées ; objets qui luisent (émission glTF, <code>setGlow</code>) et bloom automatique', etat: 'fait', guide: `${API}#projecteurs-lueur-et-bloom-api-40` },
      { html: 'Animations des modèles : <code>play</code>, animation par défaut, <code>playWhile</code> avec priorité, plusieurs couches', etat: 'fait', guide: `${API}#animer-un-modèle` },
      { html: 'Calcul sur le GPU : <code>compute</code>, <code>gpuBuffer</code>, <code>gpuImage</code>, plan déplacé par une image (<code>heightPlane</code>), effets d’écran', etat: 'fait', guide: '/guides/application/calcul-gpu/' },
    ],
  },
  {
    id: 'rendu',
    titre: 'Rendu 3D',
    icone: '<path d="M16 4 27 10v12L16 28 5 22V10z"/><path d="M5 10l11 6 11-6M16 16v12"/>',
    note: 'Le rendu passe par une couche d’abstraction graphique, le RHI, avec deux backends.',
    fonctions: [
      { html: 'Backend OpenGL 4.3 et backend Vulkan 1.3 (Vulkan vérifié sous Linux avec un GPU seulement)', etat: 'fait', guide: '/guides/application/peripherique/' },
      { html: 'Pipelines graphiques et de calcul ; calcul, rendu vers plusieurs cibles et dispatch indirect vérifiés avec OpenGL', etat: 'fait', guide: '/interne/rhi/' },
      { html: 'Capacités optionnelles (ray tracing, bindless, mesh shaders…) lues dans <code>Capabilities</code>, à <code>false</code> tant qu’elles ne sont pas implémentées', etat: 'fait', guide: '/interne/rhi/' },
      { html: 'Graphe de passes et plugins de rendu', etat: 'fait', guide: '/guides/avance/plugin-de-rendu/' },
      { html: 'Éclairage forward+ en grappes, mobilité et mode d’ombre des lumières', etat: 'fait', guide: '/guides/rendu-3d/lumieres/' },
      { html: 'Ombres en cascade', etat: 'fait', guide: '/guides/rendu-3d/ombres/' },
      { html: 'Matériaux PBR, éclairage par environnement (IBL) et sondes de lumière', etat: 'fait', guide: '/guides/rendu-3d/materiaux-pbr/' },
      { html: 'HDR, tonemapping et post-traitements : bloom, exposition automatique, étalonnage par LUT, vignettage', etat: 'fait', guide: '/guides/rendu-3d/post-traitement/' },
      { html: 'Instancing et culling sur le CPU ; culling et dessin indirect sur le GPU', etat: 'fait', guide: '/guides/rendu-3d/instancing-culling/' },
      { html: 'Tri des objets transparents et ombres des transparents', etat: 'fait', guide: '/guides/rendu-3d/transparence/' },
      { html: 'Dessin de debug : lignes, boîtes, sphères, repères', etat: 'fait', guide: '/guides/rendu-3d/debug-visuel/' },
      { html: 'Ombres des lumières ponctuelles et des projecteurs larges, pénombre variable (ombres douces), ombres dédiées sous toutes les lumières, ombres des foules', etat: 'fait', guide: '/guides/rendu-3d/ombres/' },
      { html: 'Lumières de surface (rectangle, disque) et objets lumineux qui éclairent leurs voisins', etat: 'fait', guide: '/guides/rendu-3d/lumieres/' },
      { html: 'Réflexions écran ; éclairage global par sondes, mises à jour au changement, et sondes de reflet (à valider par l’auteur)', etat: 'partiel', guide: '/guides/rendu-3d/eclairage-global/' },
      { html: 'Éclairage précalculé : sondes cuites, lightmaps (UV2, traceur de rayons, rebonds, débruitage), <code>orosmo bake</code>, lumière cuite le long d’un chemin (à valider par l’auteur)', etat: 'partiel', guide: '/guides/rendu-3d/eclairage-precalcule/' },
      { html: 'Verre qui réfracte, vernis et reflet de tissu (extensions glTF) ; relief simulé (fichiers d’objet)', etat: 'fait', guide: '/guides/rendu-3d/materiaux-pbr/' },
      { html: 'Profondeur de champ et flou de mouvement par objet', etat: 'fait', guide: '/guides/rendu-3d/post-traitement/' },
      { html: 'Résolution dynamique et agrandissement de l’image : FSR1 ou TAAU ; SMAA complet', etat: 'fait', guide: '/guides/rendu-3d/anticrenelage/' },
      { html: 'Transparence indépendante de l’ordre (OIT)', etat: 'fait', guide: '/guides/rendu-3d/transparence/' },
      { html: 'Coût mesuré de chaque effet ; ombres, éclairage global et lampes calculés à demi-résolution', etat: 'fait', guide: '/guides/rendu-3d/cout-des-effets/' },
    ],
  },
  {
    id: 'deux-d',
    titre: '2D',
    icone: '<rect x="5" y="5" width="22" height="22" rx="4"/><circle cx="12" cy="12" r="3"/><path d="M5 22l7-6 5 4 4-3 6 5"/>',
    fonctions: [
      { html: 'Sprites dessinés par lots et caméra 2D', etat: 'fait', guide: '/guides/rendu-2d/sprites-formes/' },
      { html: 'Formes, lignes et texte', etat: 'fait', guide: '/guides/rendu-2d/texte/' },
      { html: 'Mélange 2D et 3D dans une même image, plusieurs vues', etat: 'fait', guide: '/guides/rendu-2d/melange-2d-3d/' },
    ],
  },
  {
    id: 'contenus',
    titre: 'Contenus et animation',
    icone: '<circle cx="16" cy="8" r="3.5"/><path d="M16 12v8M10 16h12M16 20l-5 7M16 20l5 7"/>',
    fonctions: [
      { html: 'Import et export glTF 2.0', etat: 'fait', guide: '/guides/contenus/gltf/' },
      { html: 'Textures PNG et JPG avec mips, en sRGB ou linéaire ; textures compressées KTX2', etat: 'fait', guide: '/guides/contenus/textures/' },
      { html: 'Cuisson des maillages (format <code>.omesh</code>)', etat: 'fait', guide: '/guides/contenus/cuisson/' },
      { html: 'Squelettes et skinning sur le GPU, clips, mélange et machine à états', etat: 'fait', guide: '/guides/animation/squelettes/' },
      { html: 'Animation de propriétés par courbes', etat: 'fait', guide: '/guides/animation/proprietes/' },
      { html: 'Foules instanciées', etat: 'fait', guide: '/guides/animation/foules/' },
    ],
  },
  {
    id: 'interface',
    titre: 'Interface et langage .cui',
    icone: '<rect x="4" y="6" width="24" height="20" rx="4"/><path d="M4 11h24"/><rect x="9" y="15" width="14" height="3.5" rx="1.75"/>',
    fonctions: [
      { html: 'Widgets de base et mise en page : boîtes, grille, superposition, marges, tailles fixes, flexibles et minimales', etat: 'fait', guide: '/guides/interface/widgets/' },
      { html: 'Langage <code>.cui</code> compilé en C++ ; les événements appellent des fonctions C++ ; grammaire spécifiée et testée', etat: 'fait', guide: '/guides/interface/langage-cui/' },
      { html: 'Panneau de réglages généré depuis une structure réfléchie', etat: 'fait', guide: '/guides/noyau/configuration/' },
      { html: 'Vues <code>.cui</code> rechargées à chaud en développement', etat: 'fait', guide: '/guides/interface/rechargement-vues/' },
      { html: 'Navigation au clavier et à la manette, ordre de tabulation, anneau de focus', etat: 'fait', guide: '/guides/interface/navigation/' },
      { html: 'Outils de debug (<kbd>F12</kbd>) : console, inspecteurs des widgets et des entités, profileur', etat: 'fait', guide: '/guides/interface/outils-debug/' },
    ],
  },
  {
    id: 'scene',
    titre: 'Scène, simulation et logique de jeu',
    icone: '<circle cx="9" cy="9" r="3.5"/><circle cx="23" cy="9" r="3.5"/><circle cx="16" cy="23" r="3.5"/><path d="M11.5 11.5l3 8.5M20.5 11.5l-3 8.5M12.5 9h7"/>',
    fonctions: [
      { html: 'Entités, composants enregistrés par nom, hiérarchie et transformations en <code>double</code>', etat: 'fait', guide: '/guides/scene/entites-composants/' },
      { html: 'Sauvegarde et chargement de scène en JSON ou MessagePack, avec versions', etat: 'fait', guide: '/guides/scene/sauvegarde/' },
      { html: 'Simulation à pas fixe, rejouable avec la même graine, thread de simulation optionnel', etat: 'fait', guide: '/guides/scene/simulation/' },
      { html: 'Logique de jeu rechargée sans redémarrage ni perte d’état (projet <code>orosmo init</code>), version finale statique', etat: 'fait', guide: '/guides/scene/logique-rechargeable/' },
      { html: 'Façade d’application <code>app::Application</code> : fenêtre, périphérique, rendu, interface, boucle', etat: 'fait', guide: '/guides/application/facade/' },
    ],
  },
  {
    id: 'noyau',
    titre: 'Noyau',
    icone: '<circle cx="16" cy="16" r="5"/><path d="M16 4v4M16 24v4M4 16h4M24 16h4M7.5 7.5l2.8 2.8M21.7 21.7l2.8 2.8M7.5 24.5l2.8-2.8M21.7 10.3l2.8-2.8"/>',
    fonctions: [
      { html: 'Journal avec pile d’appels', etat: 'fait', guide: '/guides/noyau/erreurs-journal/' },
      { html: 'Tâches en parallèle et allocateurs (arène, pool d’objets)', etat: 'fait', guide: '/guides/noyau/taches/' },
      { html: 'Configuration, réflexion des champs et sérialisation JSON ou binaire', etat: 'fait', guide: '/guides/noyau/configuration/' },
      { html: 'Temps à pas fixe, bus d’événements, mathématiques (positions mondiales en <code>double</code>)', etat: 'fait', guide: '/guides/noyau/temps-evenements/' },
      { html: 'Système de fichiers virtuel et gestionnaire de ressources', etat: 'fait', guide: '/guides/noyau/fichiers-ressources/' },
    ],
  },
  {
    id: 'addons',
    titre: 'Modules et addons',
    icone: '<rect x="4" y="13" width="15" height="15" rx="3"/><path d="M11 13v-2a3 3 0 0 1 6 0v2M19 18h2a3 3 0 0 1 0 6h-2"/>',
    fonctions: [
      { html: 'Ajouter une fonction à un jeu en une commande : <code>orosmo addon add</code>, depuis un dossier, une archive ou une adresse', etat: 'nouveau', guide: '/reference/commande-orosmo/' },
      { html: 'Un addon se compile avec le jeu et se branche tout seul au démarrage, aussi rapide que le code du moteur', etat: 'nouveau', guide: '/reference/manifeste-module/' },
      { html: 'Écrire son propre rendu en addon : calcul, culling et dessin indirect sur la carte graphique', etat: 'nouveau', guide: '/guides/avance/addon-de-rendu/' },
      { html: 'Un premier module livré avec le moteur : un grain de film', etat: 'nouveau', guide: '/reference/commande-orosmo/' },
      { html: 'Plusieurs modèles de départ pour un nouveau jeu, dont vos propres projets', etat: 'nouveau', guide: '/demarrer/premier-projet/' },
    ],
  },
  {
    id: 'outils',
    titre: 'Outils et SDK',
    icone: '<rect x="4" y="7" width="24" height="18" rx="4"/><path d="M10 13l3 2.5-3 2.5M15.5 18h5"/>',
    note: 'Ces éléments sont « Partiel » dans la checklist : ils sont vérifiés sous Linux seulement.',
    fonctions: [
      { html: 'Outil <code>orosmo</code> : <code>install</code>, <code>init</code>, <code>build</code>, <code>run</code>, <code>doctor</code>, <code>update</code>, <code>migrate</code>', etat: 'partiel', guide: '/reference/commande-orosmo/' },
      { html: 'Moteur précompilé avec ses dépendances, installé une fois par machine', etat: 'partiel', guide: '/demarrer/installation/' },
      { html: 'Compilation d’un projet avec Make ou CMake', etat: 'partiel', guide: '/reference/construction/' },
    ],
  },
];

export const ETATS: Record<Etat, { nom: string; pill: string }> = {
  fait: { nom: 'Fait', pill: 'pill--fait' },
  partiel: { nom: 'Partiel', pill: 'pill--partiel' },
  nouveau: { nom: 'Nouveau en 0.11.0', pill: 'pill--nouveau' },
};

/** Prévu (docs/05-PLAN_PAR_JALONS.md). */
export const PREVU = [
  { m: 'M9', texte: 'Validation sur macOS et backend Metal.' },
  { m: 'M12', texte: 'Registre d’addons : chercher, publier et installer un addon par son nom.' },
  { m: 'M13', texte: 'Effets livrés comme modules : brouillard, particules, occlusion ambiante, eau, réfraction.' },
  { m: 'M16', texte: 'Un éditeur de scènes, en fin de plan.' },
  { m: 'plus tard', texte: 'Manettes au-delà de la navigation de l’interface (vibrations, remappage).' },
];
