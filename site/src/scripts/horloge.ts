// Horloge à pas fixe (M15, documentation) : quand fixedUpdate est-il appelé ? Schéma calculé, rien ne bouge tout seul.
// Règle du moteur (core::FixedStepper::advance, src/core/time.cpp) : à chaque image, le temps écoulé s'ajoute à une réserve ;
// tant qu'elle contient un pas entier, un pas est exécuté. À une image d'instant t, le moteur exécute donc tous les pas dont
// l'heure (la fin du pas, (k + 1) × dt) est ≤ t : chaque pas est relié à la PREMIÈRE image qui le suit. Plusieurs pas peuvent
// aller à la même image, une image peut n'en avoir aucun. La borne max(8, rythme / 10) pas par image (src/app/simple.cpp)
// n'est jamais atteinte sur ce schéma. Calcul partagé par le rendu au build (Horloge.astro) et par le navigateur.
export type Rythme = '30' | '60' | '144' | 'irr';
interface Image { t: number; n: number }
interface Pas { h: number; image: number }
export interface Horloge { images: Image[]; pas: Pas[]; dt: number }

const IRREGULIER = [9, 31, 14, 6, 40, 17, 11, 26];
export const DUREE = 250;
const X0 = 70;
const X1 = 620;
const x = (ms: number) => X0 + ((X1 - X0) * ms) / DUREE;
const f1 = (v: number) => v.toFixed(1);

export function calculer(fps: Rythme, hz: number): Horloge {
  const dt = 1000 / hz;
  const images: Image[] = [];
  let t = 0;
  let k = 0;
  while (t <= DUREE + 1e-9) {
    images.push({ t, n: 0 });
    t += fps === 'irr' ? IRREGULIER[k++ % IRREGULIER.length] : 1000 / Number(fps);
  }
  let reserve = 0;
  let faits = 0;
  const pas: Pas[] = [];
  images.forEach((img, i) => {
    if (i > 0) reserve += img.t - images[i - 1].t;
    while (reserve >= dt - 1e-6) {
      reserve -= dt;
      faits++;
      pas.push({ h: faits * dt, image: img.t });
      img.n++;
    }
  });
  return { images, pas, dt };
}

export function svg(r: Horloge): string {
  let s = '';
  for (const p of r.pas) {
    s += `<line class="h-link" x1="${f1(x(p.h))}" y1="112" x2="${f1(x(p.image))}" y2="64"/>`;
    s += `<rect class="h-step" x="${f1(x(p.h) - 3)}" y="112" width="6" height="18" rx="2"/>`;
  }
  for (const img of r.images) {
    s += `<line class="h-frame${img.n ? '' : ' h-frame--vide'}" x1="${f1(x(img.t))}" x2="${f1(x(img.t))}" y1="38" y2="62"/>`;
    if (img.n !== 1) s += `<text class="h-n" x="${f1(x(img.t))}" y="32">${img.n}</text>`;
  }
  return s;
}

export function texte(r: Horloge, hz: number): string {
  let sans = 0;
  let plusieurs = 0;
  r.images.forEach((img, i) => {
    if (i === 0) return;
    if (!img.n) sans++;
    if (img.n > 1) plusieurs++;
  });
  const pl = (n: number) => (n > 1 ? 's' : '');
  return (
    `En ${DUREE} ms : ${r.images.length - 1} images après la première, ${r.pas.length} pas de fixedUpdate (dt = 1/${hz} s). ` +
    (sans ? `${sans} image${pl(sans)} sans pas. ` : '') +
    (plusieurs ? `${plusieurs} image${pl(plusieurs)} avec plusieurs pas. ` : '') +
    'Chaque pas va à la première image qui suit son heure ; le calcul de chaque pas reste le même.'
  );
}

export function brancher(racine: ParentNode = document): void {
  racine.querySelectorAll<HTMLElement>('[data-horloge]').forEach((boite) => {
    const g = boite.querySelector('.h-dyn');
    const sortie = boite.querySelector('output');
    const nom = boite.dataset.name;
    if (!g || !sortie || !nom) return;
    boite.addEventListener('change', () => {
      const fps = boite.querySelector<HTMLInputElement>(`input[name="${nom}-fps"]:checked`)?.value as Rythme | undefined;
      const hz = Number(boite.querySelector<HTMLInputElement>(`input[name="${nom}-hz"]:checked`)?.value);
      if (!fps || !hz) return;
      const r = calculer(fps, hz);
      g.innerHTML = svg(r);
      sortie.textContent = texte(r, hz);
    });
  });
}
