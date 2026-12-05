// Vérifie les extraits de code de l'accueil (src/data/code-etapes.html) contre l'exemple complet du dépôt
// (tools/engine-sdk/examples/complet/) et les en-têtes de l'API simple (include/orosmo/app/simple*.hpp).
//   1. Chaque ligne affichée (hors « // … », lignes omises) existe telle quelle (espaces de début ignorés) dans le fichier
//      nommé par la barre du bloc, et les lignes se suivent dans le même ordre que dans ce fichier. Le commentaire de fin
//      de ligne peut être retiré ; « … » dans une ligne remplace du code omis (sur 12 lignes du fichier au plus).
//   2. Chaque nom coloré comme fonction (tok-fn) dans un bloc C++ existe dans les en-têtes de l'API simple ou dans
//      l'exemple (ou est un nom de la bibliothèque standard listé ici).
//   3. Chaque renvoi (data-pre, data-lines) désigne des lignes qui existent dans son bloc.
// Usage : npm run check-extraits (depuis un clone complet : l'image Docker ne contient que site/).
import { readFileSync, existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const racine = fileURLToPath(new URL('../../', import.meta.url));
const exemple = `${racine}tools/engine-sdk/examples/complet/`;
const source = fileURLToPath(new URL('../src/data/code-etapes.html', import.meta.url));
if (!existsSync(exemple)) {
  console.error(`check-extraits : ${exemple} absent (lancer depuis un clone complet du dépôt)`);
  process.exit(2);
}

const html = readFileSync(source, 'utf8');
const entites = (s) => s.replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&#39;/g, "'").replace(/&amp;/g, '&');
const texte = (s) => entites(s.replace(/<span class="rv"[^>]*>[^<]*<\/span>/g, '').replace(/<[^>]+>/g, ''));
const omise = (l) => /^\/\/ …/.test(l.trim());

const entetes = ['simple.hpp', 'simple_audio.hpp', 'simple_reload.hpp']
  .map((f) => readFileSync(`${racine}include/orosmo/app/${f}`, 'utf8'))
  .join('\n');
const fichiersExemple = new Map();
const lire = (chemin) => {
  if (!fichiersExemple.has(chemin)) fichiersExemple.set(chemin, existsSync(exemple + chemin) ? readFileSync(exemple + chemin, 'utf8') : null);
  return fichiersExemple.get(chemin);
};
// Noms de la bibliothèque standard ou du langage colorés comme fonctions.
const standard = new Set(['main', 'fill', 'begin', 'end', 'size', 'push_back', 'to_string', 'empty', 'clear', 'static_cast']);

const erreurs = [];
let lignes = 0;
let noms = 0;
const blocs = [...html.matchAll(/<span class="file">([^<]+)<\/span>[\s\S]*?<pre id="([^"]+)"[^>]*data-assemble[^>]*><code>([\s\S]*?)<\/code><\/pre>/g)];
const lignesParBloc = new Map();
for (const [, chemin, id, code] of blocs) {
  const contenu = lire(chemin);
  if (contenu === null) {
    erreurs.push(`${id} : fichier ${chemin} absent de l'exemple`);
    continue;
  }
  const lignesFichier = contenu.split('\n').map((l) => l.trim());
  const joint = lignesFichier.join('\n');
  const debuts = [];
  lignesFichier.reduce((o, l) => (debuts.push(o), o + l.length + 1), 0);
  const ligneDe = (offset) => debuts.findLastIndex((o) => o <= offset);
  const affichees = code.split('\n');
  lignesParBloc.set(id, affichees.length);
  let depuis = 0;
  for (const brute of affichees) {
    const l = texte(brute).trim();
    if (l === '' || omise(l)) continue;
    lignes++;
    // Sans « … » : la ligne exacte, ou la ligne suivie de son commentaire de fin.
    const egale = (f) => f === l || (f.startsWith(l) && /^\s*\/\//.test(f.slice(l.length)));
    let i = -1;
    let fin = -1;
    if (!l.includes('…')) {
      i = lignesFichier.findIndex((f, k) => k >= depuis && egale(f));
      fin = i;
    } else {
      const motif = l.split('…').map((p) => p.trim().replace(/[.*+?^${}()|[\]\\]/g, '\\$&')).join('[\\s\\S]*?');
      const re = new RegExp(`^${motif}(?:\\s*//.*)?$`, 'gm');
      re.lastIndex = debuts[depuis] ?? joint.length;
      const m = re.exec(joint);
      if (m) {
        i = ligneDe(m.index);
        fin = ligneDe(m.index + m[0].length);
        if (fin - i > 12) i = -1;
      }
    }
    if (i < 0) {
      const ailleurs = l.includes('…') ? -1 : lignesFichier.findIndex(egale);
      erreurs.push(`${id} (${chemin}) : ${ailleurs < 0 ? 'ligne introuvable' : 'ligne hors d’ordre'} : ${l}`);
    } else depuis = fin + 1;
  }
  if (/\.(hpp|cpp)$/.test(chemin)) {
    for (const [, nom] of code.matchAll(/<span class="tok-fn">([A-Za-z_][A-Za-z0-9_]*)<\/span>/g)) {
      noms++;
      const connu = standard.has(nom) || new RegExp(`\\b${nom}\\b`).test(entetes) || [...fichiersExemple.values()].some((c) => c && new RegExp(`\\b${nom}\\b`).test(c));
      if (!connu) erreurs.push(`${id} : nom ${nom} absent des en-têtes de l'API simple et de l'exemple`);
    }
  }
}
for (const [, pre, ns] of html.matchAll(/data-pre="([^"]+)" data-lines="([^"]+)"/g)) {
  const n = lignesParBloc.get(pre);
  if (n === undefined) erreurs.push(`renvoi vers ${pre} : bloc inconnu`);
  else for (const k of ns.split(',').map(Number)) if (!(k >= 1 && k <= n)) erreurs.push(`renvoi ${pre}:${k} : ligne hors du bloc (${n} lignes)`);
}

if (blocs.length === 0) erreurs.push('aucun bloc trouvé dans src/data/code-etapes.html');
if (erreurs.length > 0) {
  console.error(`check-extraits : ${erreurs.length} problème(s) :\n  ${erreurs.join('\n  ')}`);
  process.exit(1);
}
console.log(`check-extraits : ${blocs.length} blocs, ${lignes} lignes et ${noms} noms vérifiés contre l'exemple complet et l'API simple`);
