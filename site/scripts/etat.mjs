// Totaux de la checklist (docs/02-CHECKLIST_FONCTIONNALITES.md) pour la bande d'état de la vitrine.
// Une seule source : la dernière colonne (« État ») de chaque ligne d'identifiant des tableaux de docs/02.
//   npm run etat           écrit src/data/etat.json (à committer : l'image Docker ne voit que site/)
//   npm run etat -- --check   échoue si src/data/etat.json ne correspond plus à docs/02 (CI)
import { readFileSync, writeFileSync, existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const checklist = fileURLToPath(new URL('../../docs/02-CHECKLIST_FONCTIONNALITES.md', import.meta.url));
const sortie = fileURLToPath(new URL('../src/data/etat.json', import.meta.url));

if (!existsSync(checklist)) {
  console.error(`etat : ${checklist} absent (lancer depuis un clone complet du dépôt)`);
  process.exit(2);
}

// États de docs/02 (en-tête du fichier) ; une ligne dont l'état n'est pas reconnu arrête le script.
const etats = ['Fait', 'Partiel', 'Absent', 'Archivé', 'Hors moteur', 'Incompatible'];
const totaux = Object.fromEntries(etats.map((e) => [e, 0]));
const inconnus = [];
for (const ligne of readFileSync(checklist, 'utf8').split('\n')) {
  const m = ligne.match(/^\|\s*([A-Z][A-Z0-9]*-\d+[a-z]?)\s*\|/);
  if (!m) continue;
  const cellules = ligne.split('|').slice(1, -1);
  const etat = cellules[cellules.length - 1].trim().replace(/^\*+|~~/g, '');
  const trouve = etats.find((e) => etat.startsWith(e));
  if (trouve) totaux[trouve]++;
  else inconnus.push(`${m[1]} : ${etat.slice(0, 40)}`);
}
if (inconnus.length > 0) {
  console.error(`etat : ${inconnus.length} ligne(s) sans état reconnu :\n  ${inconnus.join('\n  ')}`);
  process.exit(1);
}

const donnees = {
  source: 'docs/02-CHECKLIST_FONCTIONNALITES.md',
  fait: totaux['Fait'],
  partiel: totaux['Partiel'],
  absent: totaux['Absent'],
  // Les trois états de la bande ; Archivé, Hors moteur et Incompatible n'y figurent pas (docs/STATUS.md les compte à part).
  suivies: totaux['Fait'] + totaux['Partiel'] + totaux['Absent'],
  autres: { archive: totaux['Archivé'], horsMoteur: totaux['Hors moteur'], incompatible: totaux['Incompatible'] },
};
const texte = `${JSON.stringify(donnees, null, 2)}\n`;

if (process.argv.includes('--check')) {
  const actuel = existsSync(sortie) ? readFileSync(sortie, 'utf8') : '';
  if (actuel !== texte) {
    console.error('etat : src/data/etat.json ne correspond plus à docs/02 ; lancer npm run etat et committer');
    process.exit(1);
  }
  console.log(`etat : à jour (Fait ${donnees.fait}, Partiel ${donnees.partiel}, Absent ${donnees.absent})`);
} else {
  writeFileSync(sortie, texte);
  console.log(`etat : src/data/etat.json écrit (Fait ${donnees.fait}, Partiel ${donnees.partiel}, Absent ${donnees.absent})`);
}
