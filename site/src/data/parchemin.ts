// Bords irréguliers du parchemin de l'état du moteur (ProgressBand.astro) et barres qui les suivent. Repère : viewBox
// 1000 × 100, étiré sur le papier (preserveAspectRatio="none"). Déterministe : mêmes bords au build (masque, barres) et
// dans vitrine.ts (barres redessinées pendant l'ondulation).
export const LARGEUR = 1000;
export const HAUTEUR = 100;
/** Épaisseur des barres et papier laissé dessous, en unités du repère (le papier fait 4,75rem : 10,5 unités ≈ 8 px). */
export const EPAISSEUR = 10.5;
export const MARGE = 3.5;

const bord = (y0: number, sens: number, graine: number): number[] => {
  const ys: number[] = [];
  for (let i = 0; i <= 40; i++) {
    const a = 1.6 * Math.sin(i * 1.7 + graine) + 1.1 * Math.sin(i * 0.63 + graine * 2) + 0.7 * Math.sin(i * 3.9);
    ys.push(+(y0 + sens * (2.2 + a * 0.75)).toFixed(2));
  }
  return ys;
};
/** Ordonnées des bords haut et bas, un point toutes les 25 unités. */
export const HAUT = bord(0, 1, 7);
export const BAS = bord(HAUTEUR, -1, 3);
export const PAS = LARGEUR / (BAS.length - 1);

/** Masque SVG du papier (bords irréguliers), en url() de données. */
export function masque(): string {
  const h = HAUT.map((y, i) => `L${(i * PAS).toFixed(0)} ${y}`).join(' ');
  const b = BAS.map((y, i) => `L${(i * PAS).toFixed(0)} ${y}`)
    .reverse()
    .join(' ');
  const svg = `<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 ${LARGEUR} ${HAUTEUR}' preserveAspectRatio='none'><path d='M${h.slice(1)} ${b}Z'/></svg>`;
  return `url("data:image/svg+xml,${encodeURIComponent(svg).replace(/'/g, '%27')}")`;
}

/** Bord bas en x (interpolé), éventuellement relevé par l'ondulation leve(x) (unités du repère). */
const basEn = (x: number, leve?: (x: number) => number): number => {
  const i = Math.min(BAS.length - 2, Math.floor(x / PAS));
  const t = (x - i * PAS) / PAS;
  const y = BAS[i] + (BAS[i + 1] - BAS[i]) * t;
  return leve ? Math.min(y, HAUTEUR - leve(x)) : y;
};

/** Tracé d'une barre de x0 à x1 : une bande d'épaisseur constante qui suit le bord bas du papier. */
export function barre(x0: number, x1: number, leve?: (x: number) => number): string {
  const xs = [x0];
  for (let x = Math.ceil(x0 / PAS) * PAS; x < x1; x += PAS) if (x > x0) xs.push(x);
  xs.push(x1);
  const bas = xs.map((x) => `${x.toFixed(1)} ${(basEn(x, leve) - MARGE).toFixed(2)}`);
  const haut = xs.map((x) => `${x.toFixed(1)} ${(basEn(x, leve) - MARGE - EPAISSEUR).toFixed(2)}`).reverse();
  return `M${haut.join(' L')} L${bas.join(' L')}Z`;
}
