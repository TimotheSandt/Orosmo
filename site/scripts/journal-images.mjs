// Journal de développement : convertit les captures PNG du moteur en WebP pour le site, sans retouche (même taille, mêmes
// pixels à la compression près). Usage, depuis site/ :
//   node scripts/journal-images.mjs <dossier des PNG> <dossier de sortie> [--prefixe m10-] [--qualite 90] [--sans-perte]
// --sans-perte : WebP sans perte, mêmes pixels exactement (pour les petites captures de test agrandies sans lissage).
// Chaque <nom>.png devient <nom sans le préfixe>.webp. Échoue si une image dépasse 150 Ko (règle du journal, site/README.md).
import { mkdir, readdir, stat } from 'node:fs/promises';
import { basename, join } from 'node:path';
import sharp from 'sharp';

const LIMITE = 150 * 1024;
const args = process.argv.slice(2);
const options = { prefixe: '', qualite: 90, sansPerte: false };
const dossiers = [];
for (let i = 0; i < args.length; i++) {
  if (args[i] === '--prefixe') options.prefixe = args[++i] ?? '';
  else if (args[i] === '--qualite') options.qualite = Number(args[++i]);
  else if (args[i] === '--sans-perte') options.sansPerte = true;
  else dossiers.push(args[i]);
}
if (dossiers.length !== 2 || !(options.qualite > 0 && options.qualite <= 100)) {
  console.error('usage : node scripts/journal-images.mjs <entrée> <sortie> [--prefixe m10-] [--qualite 90] [--sans-perte]');
  process.exit(2);
}
const [entree, sortie] = dossiers;
const pngs = (await readdir(entree)).filter((n) => n.endsWith('.png')).sort();
if (pngs.length === 0) {
  console.error(`aucun PNG dans ${entree}`);
  process.exit(1);
}
await mkdir(sortie, { recursive: true });
let total = 0;
let trop = 0;
for (const nom of pngs) {
  let base = basename(nom, '.png');
  if (options.prefixe && base.startsWith(options.prefixe)) base = base.slice(options.prefixe.length);
  const cible = join(sortie, `${base}.webp`);
  const webp = options.sansPerte ? { lossless: true, effort: 6 } : { quality: options.qualite, effort: 6 };
  await sharp(join(entree, nom)).webp(webp).toFile(cible);
  const { size } = await stat(cible);
  total += size;
  if (size > LIMITE) trop++;
  console.log(`${cible}  ${(size / 1024).toFixed(1)} Ko${size > LIMITE ? '  (plus de 150 Ko)' : ''}`);
}
console.log(`${pngs.length} images, ${(total / 1024).toFixed(1)} Ko en tout`);
process.exit(trop > 0 ? 1 : 0);
