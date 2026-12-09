/* Logo animé « il roule » (porté de la maquette Argile v3, assets/logo-anim.js ; seule la version retenue est gardée).
   Le caillou (la mascotte) roule de gauche à droite et dépose chaque lettre, puis revient d'un bond à sa place et cligne
   des yeux (2,4 s). L'état final est toujours le logo statique ; sous mouvement réduit, rien ne se joue.
   Jouée UNE fois par session, à la première page de la vitrine chargée : sur le logo du héros s'il y en a un
   (svg[data-intro], accueil), sinon sur celui de l'en-tête. ?intro dans l'adresse la force. Jamais dans la documentation
   (ce script n'y est pas chargé). Web Animations, sans dépendance. */

interface Centre {
  x: number;
  y: number;
  w: number;
  h: number;
  b: DOMRect;
}

function center(e: SVGGraphicsElement): Centre {
  const b = e.getBBox();
  const x = b.x + b.width / 2;
  const y = b.y + b.height / 2;
  const t = e.transform?.baseVal.consolidate();
  if (t) {
    const m = t.matrix;
    return { x: m.a * x + m.c * y + m.e, y: m.b * x + m.d * y + m.f, w: b.width, h: b.height, b };
  }
  return { x, y, w: b.width, h: b.height, b };
}

const tr = (x: number, y: number, r: number): string => `translate(${x.toFixed(1)}px,${y.toFixed(1)}px) rotate(${r.toFixed(1)}deg)`;

function roule(svg: SVGSVGElement): void {
  const letters = [...svg.querySelectorAll<SVGGraphicsElement>('.l')]
    .map((e) => ({ e, c: center(e) }))
    .sort((a, b) => a.c.x - b.c.x);
  const rock = svg.querySelector<SVGGElement>('.caillou');
  if (!rock || letters.length === 0) return;
  const rc = center(rock);
  const k = 57.3 / (rc.h / 2);
  const last = letters[letters.length - 1];
  const x0 = letters[0].c.b.x - 70 - rc.x;
  const x1 = last.c.b.x + last.c.w + 60 - rc.x;
  const T1 = 1500;
  const T2 = 650;
  const TT = T1 + T2 + 260;
  rock.style.transformBox = 'fill-box';
  rock.style.transformOrigin = 'center';
  // Roule jusqu'au bout (T1), puis un saut parabolique de 90 jusqu'à sa place (T2), puis s'écrase un peu.
  const kf: Keyframe[] = [{ transform: tr(x0, 0, x0 * k), offset: 0, easing: 'cubic-bezier(.35,.1,.45,1)' }];
  for (let i = 0; i <= 10; i++) {
    const u = i / 10;
    const x = x1 * (1 - u);
    const y = -4 * 90 * u * (1 - u);
    kf.push({ transform: tr(x, y, x * k), offset: (T1 + u * T2) / TT });
  }
  kf.push({ transform: 'translate(0px,3px) scale(1.14,.84)', offset: (T1 + T2 + 110) / TT }, { transform: 'none', offset: 1 });
  rock.animate(kf, { duration: TT, fill: 'backwards' });
  letters.forEach((l) => {
    const u = (l.c.x - rc.x - x0) / (x1 - x0);
    l.e.style.strokeDasharray = '1 1';
    l.e.animate([{ strokeDashoffset: 1 }, { strokeDashoffset: 0 }], {
      delay: Math.max(0, u * T1 - 60),
      duration: 380,
      easing: 'cubic-bezier(.3,.1,.3,1)',
      fill: 'backwards',
    });
  });
  svg.querySelectorAll<SVGElement>('.eye').forEach((e) => {
    e.style.transformBox = 'fill-box';
    e.style.transformOrigin = 'center';
    e.animate([{ transform: 'none' }, { transform: 'scaleY(.1)', offset: 0.5 }, { transform: 'none' }], { delay: TT + 160, duration: 260 });
  });
}

const reduced = (): boolean => matchMedia('(prefers-reduced-motion: reduce)').matches;
const stop = (svg: Element): void => svg.getAnimations?.({ subtree: true }).forEach((a) => a.cancel());

function start(): void {
  const KEY = 'orosmo-logo-vu';
  const force = /[?&]intro\b/.test(location.search);
  let seen: string | null = '1';
  try {
    seen = sessionStorage.getItem(KEY);
    sessionStorage.setItem(KEY, '1');
  } catch {
    /* stockage refusé : on ne joue pas */
  }
  if ((seen && !force) || reduced()) return;
  const svg = document.querySelector<SVGSVGElement>('svg[data-intro]') || document.querySelector<SVGSVGElement>('.site-header .wordmark');
  if (svg) roule(svg);
  matchMedia('(prefers-reduced-motion: reduce)').addEventListener?.('change', (e) => {
    if (e.matches) document.querySelectorAll('svg.wordmark').forEach(stop);
  });
}

if (document.fonts?.ready) document.fonts.ready.then(start);
else start();
