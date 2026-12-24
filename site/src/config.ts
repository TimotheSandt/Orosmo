// Réglages partagés de la vitrine (M15). Un seul endroit pour ce qui revient sur plusieurs pages.

/** Nom de la mascotte, le caillou à visage du logo. Provisoire (docs/QUESTIONS.md A114) : le changer ici suffit. */
export const MASCOTTE = 'Oro';

/** Dépôt GitHub du moteur. */
export const REPO = 'https://github.com/TimotheSandt/Orosmo';

/** Exemple complet de l'API simple (source des extraits de code de l'accueil, vérifiés par `npm run check-extraits`). */
export const EXEMPLE_COMPLET = `${REPO}/tree/dev/tools/engine-sdk/examples/complet`;

/** Version de la release en préparation ou publiée la plus récente (docs/STATUS.md, G1151). L'API simple est publiée depuis 0.8.0. */
export const VERSION = '0.11.0';

/** Adresse de la documentation (Starlight). */
export const DOCS = '/docs/';

/** Les deux étapes d'installation, par système. Partagées par le bloc « Installer » et le terminal de l'accueil.
 *  Source : site/src/content/docs/demarrer/installation.md et README.md (une commande par ligne à l'étape 2 :
 *  Windows PowerShell 5.1 refuse `&&`). */
export type Systeme = 'linux' | 'macos' | 'windows';

export interface Installation {
  sys: Systeme;
  nom: string;
  /** Où taper l'étape 1. */
  ou: string;
  /** Étape 1 : installer l'outil `orosmo` et le moteur précompilé. */
  installer: string;
}

const RELEASES = `${REPO}/releases/latest/download`;

export const INSTALLATIONS: Installation[] = [
  { sys: 'linux', nom: 'Linux', ou: 'dans un terminal', installer: `curl -fsSL ${RELEASES}/install.sh | sh` },
  { sys: 'macos', nom: 'macOS', ou: 'dans un terminal', installer: `curl -fsSL ${RELEASES}/install.sh | sh` },
  { sys: 'windows', nom: 'Windows', ou: 'dans PowerShell', installer: `irm ${RELEASES}/install.ps1 | iex` },
];

/** Étape 2, la même partout. */
export const PREMIER_PROJET = ['orosmo init mygame', 'cd mygame', 'orosmo run'];

/** Ce qu'ouvre `orosmo run` (site/src/content/docs/demarrer/premier-projet.md). */
export const APRES_RUN = 'une fenêtre s’ouvre : un cube coloré, une lumière et un petit panneau .cui';
