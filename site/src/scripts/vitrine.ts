/* Script commun de la vitrine (porté de la maquette Argile v3, assets/argile3.js). Sans dépendance ; la page reste complète
   et lisible sans lui. Un bloc par composant : Mouvement, Thème, Menus, Onglets, Copier, Visibilité, Code à renvois,
   Lectures uniques (bande d'état, tampons, couches, terre qui sèche), Rejouer, Terre fraîche, Frise cousue, Terminal.
   Sous mouvement réduit, tout est posé d'emblée dans son état final. Le nom de la mascotte est injecté au build
   (src/config.ts) : plus de remplacement ici. Le thème partage la clé de Starlight (« starlight-theme ») : le choix fait
   dans la vitrine vaut aussi dans la documentation, et inversement. */

import { barre, HAUTEUR, LARGEUR } from '../data/parchemin';

const root = document.documentElement;
const d = document;
root.classList.remove('no-js');
root.classList.add('js');

/* ---------- Mouvement ---------- */
const mq = matchMedia('(prefers-reduced-motion: reduce)');
const reduced = (): boolean => mq.matches;
const subs: ((r: boolean) => void)[] = [];
function syncMotion(): void {
  root.classList.toggle('motion-ok', !reduced());
  subs.forEach((f) => f(reduced()));
}
mq.addEventListener?.('change', syncMotion);
root.classList.toggle('motion-ok', !reduced());
(window as unknown as { Argile: object }).Argile = { reduced, onMotion: (f: (r: boolean) => void) => subs.push(f) };

/* ---------- Thème : auto (système), clair, nuit chaude ; même clé et mêmes valeurs que Starlight ---------- */
type Choix = 'auto' | 'clair' | 'chaude';
const KEY = 'starlight-theme';
const dark = matchMedia('(prefers-color-scheme: dark)');
function choice(): Choix {
  let c: string | null = null;
  try {
    c = localStorage.getItem(KEY);
  } catch {
    /* stockage refusé : auto */
  }
  return c === 'light' ? 'clair' : c === 'dark' ? 'chaude' : 'auto';
}
function applyTheme(c: Choix): void {
  root.dataset.theme = c === 'auto' ? (dark.matches ? 'chaude' : 'clair') : c;
  d.querySelectorAll<HTMLInputElement>('input[data-theme-choice]').forEach((i) => {
    i.checked = i.value === c;
  });
}
d.addEventListener('change', (e) => {
  const i = (e.target as Element).closest?.<HTMLInputElement>('input[data-theme-choice]');
  if (!i) return;
  const c = i.value as Choix;
  try {
    localStorage.setItem(KEY, c === 'clair' ? 'light' : c === 'chaude' ? 'dark' : '');
  } catch {
    /* rien */
  }
  applyTheme(c);
});
dark.addEventListener?.('change', () => {
  if (choice() === 'auto') applyTheme('auto');
});
applyTheme(choice());

/* ---------- Menus déroulants (thème, mobile) : Échap ou clic à côté les ferment ---------- */
const menus = (): NodeListOf<HTMLDetailsElement> => d.querySelectorAll('details.theme-menu[open], details.nav-mobile[open]');
d.addEventListener('keydown', (e) => {
  if (e.key !== 'Escape') return;
  menus().forEach((m) => {
    m.open = false;
    m.querySelector('summary')?.focus();
  });
});
d.addEventListener('click', (e) => {
  menus().forEach((m) => {
    if (!m.contains(e.target as Node)) m.open = false;
  });
});

/* ---------- Visibilité : une fois (lecture) ou en continu (pause hors écran) ---------- */
const once = new Map<Element, (el: Element) => void>();
const io =
  'IntersectionObserver' in window
    ? new IntersectionObserver(
        (es) => {
          es.forEach((e) => {
            if (!e.isIntersecting) return;
            const f = once.get(e.target);
            io!.unobserve(e.target);
            once.delete(e.target);
            f?.(e.target);
          });
        },
        { rootMargin: '0px 0px -12% 0px' },
      )
    : null;
function whenVisible(el: Element, f: (el: Element) => void): void {
  if (!io) {
    f(el);
    return;
  }
  once.set(el, f);
  io.observe(el);
}
if ('IntersectionObserver' in window) {
  const vis = new IntersectionObserver((es) => {
    es.forEach((e) => e.target.classList.toggle('is-paused', !e.isIntersecting));
  });
  d.querySelectorAll('[data-anim]').forEach((el) => vis.observe(el));
}
d.querySelectorAll('.reveal, .fold').forEach((el) => whenVisible(el, (x) => x.classList.add('is-in')));

/* ---------- Bloc de code à renvois : lignes posées comme des briques, renvois qui éclairent leurs lignes ---------- */
function wrapLines(pre: HTMLElement): void {
  const code = pre.querySelector('code');
  if (!code || code.dataset.wrapped) return;
  code.innerHTML = code.innerHTML
    .split('\n')
    .map((l, i) => `<span class="ln" style="--n:${i}">${l || ' '}</span>`)
    .join('\n');
  code.dataset.wrapped = '1';
}
function build(pre: HTMLElement, replay = false): void {
  if (reduced()) {
    pre.classList.add('is-built');
    return;
  }
  if (replay) {
    pre.classList.remove('is-built');
    void pre.offsetWidth;
  }
  pre.classList.add('is-built');
}
d.querySelectorAll<HTMLElement>('pre[data-assemble]').forEach((pre) => {
  wrapLines(pre);
  whenVisible(pre.closest('.code') || pre, () => build(pre));
});
const eclaire = new Map<HTMLElement, (on: boolean) => void>();
d.querySelectorAll<HTMLElement>('.renvois').forEach((list) => {
  list.querySelectorAll<HTMLElement>('li[data-lines]').forEach((li) => {
    const pre = d.getElementById(li.dataset.pre || '');
    if (!pre) return;
    const hl = (on: boolean): void => {
      li.classList.toggle('is-hl', on);
      (li.dataset.lines || '').split(',').forEach((n) => pre.querySelectorAll('.ln')[+n - 1]?.classList.toggle('is-hl', on));
    };
    eclaire.set(li, hl);
    li.tabIndex = 0;
    ['mouseenter', 'focus'].forEach((ev) => li.addEventListener(ev, () => hl(true)));
    ['mouseleave', 'blur'].forEach((ev) => li.addEventListener(ev, () => hl(false)));
  });
});

/* Les numéros du code deviennent des boutons : sur écran large, ils éclairent leur renvoi à côté ; sur écran étroit (la
   liste est masquée), ils ouvrent le renvoi dans une bulle posée par-dessus le bas de l'écran. */
const etroit = matchMedia('(max-width: 900px)');
let bulle: HTMLElement | null = null;
let ouvert: { b: HTMLButtonElement; li: HTMLElement } | null = null;
function fermeBulle(rendFocus = false): void {
  if (!ouvert || !bulle) return;
  eclaire.get(ouvert.li)?.(false);
  ouvert.b.setAttribute('aria-expanded', 'false');
  if (rendFocus) ouvert.b.focus();
  bulle.hidden = true;
  bulle.classList.remove('is-open');
  ouvert = null;
}
function ouvreBulle(b: HTMLButtonElement, li: HTMLElement): void {
  if (ouvert?.b === b) return fermeBulle();
  fermeBulle();
  if (!bulle) {
    bulle = d.createElement('div');
    bulle.className = 'rv-bulle';
    bulle.id = 'rv-bulle';
    bulle.setAttribute('role', 'dialog');
    bulle.hidden = true;
    bulle.innerHTML = '<span class="rv" aria-hidden="true"></span><div class="rv-bulle__txt"></div><button class="rv-bulle__x" type="button" aria-label="Fermer le renvoi">×</button>';
    bulle.querySelector('.rv-bulle__x')?.addEventListener('click', () => fermeBulle(true));
    d.body.append(bulle);
  }
  const n = b.textContent || '';
  bulle.setAttribute('aria-label', `Renvoi ${n}`);
  (bulle.querySelector('.rv') as HTMLElement).textContent = n;
  (bulle.querySelector('.rv-bulle__txt') as HTMLElement).innerHTML = li.querySelector('p')?.innerHTML || '';
  bulle.hidden = false;
  void bulle.offsetWidth;
  bulle.classList.add('is-open');
  b.setAttribute('aria-expanded', 'true');
  ouvert = { b, li };
  eclaire.get(li)?.(true);
  // La bulle ne doit pas cacher la ligne : on fait remonter la page si besoin.
  const bas = b.getBoundingClientRect().bottom + 12;
  const haut = bulle.getBoundingClientRect().top;
  if (bas > haut) window.scrollBy({ top: bas - haut, behavior: reduced() ? 'auto' : 'smooth' });
}
d.querySelectorAll<HTMLElement>('pre[data-assemble]').forEach((pre) => {
  const lis = [...d.querySelectorAll<HTMLElement>(`.renvois li[data-pre="${pre.id}"]`)];
  pre.querySelectorAll<HTMLElement>('.rv').forEach((rv) => {
    const n = rv.textContent || '';
    const li = lis.find((x) => x.querySelector('.rv')?.textContent === n);
    if (!li) return;
    const b = d.createElement('button');
    b.type = 'button';
    b.className = 'rv';
    b.textContent = n;
    b.setAttribute('aria-label', `Renvoi ${n}`);
    b.setAttribute('aria-controls', 'rv-bulle');
    b.setAttribute('aria-expanded', 'false');
    rv.replaceWith(b);
    const hl = eclaire.get(li);
    b.addEventListener('mouseenter', () => !etroit.matches && hl?.(true));
    b.addEventListener('mouseleave', () => !etroit.matches && hl?.(false));
    b.addEventListener('click', () => (etroit.matches ? ouvreBulle(b, li) : li.focus()));
  });
});
d.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && ouvert) fermeBulle(true);
});
d.addEventListener('click', (e) => {
  const t = e.target as Element;
  if (ouvert && !t.closest('.rv-bulle, pre .rv')) fermeBulle();
});
etroit.addEventListener('change', () => fermeBulle());

/* ---------- Onglets (WAI-ARIA) ; le parcours du code a aussi « Étape suivante » ---------- */
type TabList = HTMLElement & { selectTab?: (tab: HTMLElement, focus: boolean) => void };
function initTabs(list: TabList): void {
  const tabs = [...list.querySelectorAll<HTMLElement>('[role="tab"]')];
  function select(tab: HTMLElement, focus: boolean): void {
    fermeBulle();
    tabs.forEach((t) => {
      const on = t === tab;
      const p = d.getElementById(t.getAttribute('aria-controls') || '');
      t.setAttribute('aria-selected', on ? 'true' : 'false');
      t.tabIndex = on ? 0 : -1;
      if (!p) return;
      if (on) {
        const was = p.hidden;
        p.hidden = false;
        if (was && !reduced()) {
          p.classList.remove('is-entering');
          void p.offsetWidth;
          p.classList.add('is-entering');
        }
        if (was) p.querySelectorAll<HTMLElement>('pre[data-assemble]').forEach((pre) => build(pre, true));
      } else p.hidden = true;
    });
    if (focus) tab.focus();
    list.dispatchEvent(new CustomEvent('tabchange', { detail: tab }));
  }
  list.selectTab = select;
  tabs.forEach((t, i) => {
    t.addEventListener('click', () => select(t, false));
    t.addEventListener('keydown', (e) => {
      const n =
        e.key === 'ArrowRight' || e.key === 'ArrowDown'
          ? tabs[(i + 1) % tabs.length]
          : e.key === 'ArrowLeft' || e.key === 'ArrowUp'
            ? tabs[(i - 1 + tabs.length) % tabs.length]
            : e.key === 'Home'
              ? tabs[0]
              : e.key === 'End'
                ? tabs[tabs.length - 1]
                : null;
      if (n) {
        e.preventDefault();
        select(n, true);
      }
    });
  });
}
d.querySelectorAll<TabList>('[role="tablist"]').forEach(initTabs);
d.addEventListener('click', (e) => {
  const b = (e.target as Element).closest<HTMLElement>('[data-step-go]');
  if (!b) return;
  const list = b.closest('.code-steps')?.querySelector<TabList>('[role="tablist"]');
  const t = list?.querySelector<HTMLElement>(`[data-step="${b.dataset.stepGo}"]`);
  if (list && t) {
    list.selectTab?.(t, true);
    if (list.getBoundingClientRect().top < 0) list.scrollIntoView({ block: 'start', behavior: reduced() ? 'auto' : 'smooth' });
  }
});

/* ---------- Copier (sans les renvois numérotés) ---------- */
d.addEventListener('click', (ev) => {
  const b = (ev.target as Element).closest<HTMLElement>('[data-copy]');
  if (!b) return;
  const src = d.getElementById(b.getAttribute('data-copy') || '');
  if (!src) return;
  const c = src.cloneNode(true) as HTMLElement;
  c.querySelectorAll('.rv').forEach((r) => r.remove());
  const text = (c.textContent || '').replace(/[ \t]+$/gm, '');
  const label = b.querySelector('span') || b;
  const old = label.textContent;
  const done = (): void => {
    label.textContent = 'Copié';
    b.setAttribute('aria-live', 'polite');
    setTimeout(() => {
      label.textContent = old;
    }, 1600);
  };
  if (navigator.clipboard) navigator.clipboard.writeText(text).then(done, done);
  else done();
});

/* ---------- Lectures uniques : bande d'état, tampons, couches, terre qui sèche ---------- */
/* cubic-bezier(.3, .1, .2, 1) (--e-unroll) : le papier qui se déroule, freiné à la fin */
function deroule(k: number): number {
  const bz = (t: number, a: number, c: number): number => 3 * a * t * (1 - t) ** 2 + 3 * c * t * t * (1 - t) + t ** 3;
  let lo = 0;
  let hi = 1;
  for (let i = 0; i < 24; i++) {
    const m = (lo + hi) / 2;
    if (bz(m, 0.3, 0.2) < k) lo = m;
    else hi = m;
  }
  return bz((lo + hi) / 2, 0.1, 1);
}
const plays: Record<string, (el: HTMLElement) => void> = {
  // Le rouleau se pose (260 ms), puis le parchemin se déroule (1,9 s) : texte et barres se découvrent avec le papier. Dans
  // la même image, on place le bord découvert (polygone), le rouleau et les reflets : le papier ondule de 2 à 3 px près du
  // rouleau, l'ondulation s'éteint en s'éloignant et à la fin (bords droits, le masque des bords irréguliers reste).
  bande(el) {
    const T = 1900;
    const b = el.querySelector<HTMLElement>('.bande');
    const pap = b?.querySelector<HTMLElement>('.bande__papier');
    const rol = b?.querySelector<HTMLElement>('.bande__rouleau');
    const st = el.querySelector('[data-stamp]');
    const stamp = (): void => {
      if (!st) return;
      st.classList.add('is-stamped');
      if (!reduced()) {
        el.classList.add('is-thud');
        setTimeout(() => el.classList.remove('is-thud'), 400);
      }
    };
    if (!b || !pap || !rol || reduced()) {
      b?.classList.add('is-landing', 'is-open');
      stamp();
      return;
    }
    b.classList.add('is-landing');
    setTimeout(() => {
      const W = pap.offsetWidth;
      const H = pap.offsetHeight;
      const N = 28;
      const barres = [...pap.querySelectorAll<SVGPathElement>('.bande__barre')];
      const draw = (k: number, t: number): void => {
        const p = deroule(k);
        const x = p * W;
        const A = 2.6 * Math.min(1, k / 0.1) * Math.pow(1 - k, 1.3); // amplitude (px), nulle au départ et à la fin
        const ph = t * 0.006;
        const env = (xi: number): number => (xi > x ? 0 : A * Math.exp(-(x - xi) / 220)); // plus fort près du rouleau
        const leveBas = (xi: number): number => env(xi) * (1 + Math.sin(xi / 34 - ph + 1.1)); // px relevés en bas
        const haut: string[] = [];
        const bas: string[] = [];
        for (let i = 0; i <= N; i++) {
          const xi = (x * i) / N;
          haut.push(`${xi.toFixed(1)}px ${(env(xi) * (1 + Math.sin(xi / 34 - ph))).toFixed(2)}px`);
          bas.push(`${xi.toFixed(1)}px ${(H - leveBas(xi)).toFixed(2)}px`);
        }
        pap.style.clipPath = `polygon(${haut.join(',')},${bas.reverse().join(',')})`;
        // les barres suivent le bord bas, ondulation comprise (repère 1000 × 100 du SVG)
        const leve = (xv: number): number => (leveBas((xv * W) / LARGEUR) * HAUTEUR) / H;
        barres.forEach((b) => b.setAttribute('d', barre(+(b.dataset.x0 || 0), +(b.dataset.x1 || 0), leve)));
        pap.style.setProperty('--onde-a', (A / 2.6).toFixed(3));
        pap.style.setProperty('--onde-x', `${(ph * 34).toFixed(1)}px`);
        pap.style.setProperty('--onde-m', `${x.toFixed(1)}px`);
        rol.style.left = `${x.toFixed(1)}px`;
        rol.style.transform = `scaleX(${(1.45 - 0.45 * p).toFixed(3)})`;
      };
      draw(0, 0);
      b.classList.add('is-unrolling', 'is-open');
      let t0 = 0;
      const frame = (t: number): void => {
        if (!t0) t0 = t;
        const k = Math.min(1, (t - t0) / T);
        draw(k, t - t0);
        if (k < 1) requestAnimationFrame(frame);
        else {
          pap.style.clipPath = '';
          barres.forEach((b) => b.setAttribute('d', barre(+(b.dataset.x0 || 0), +(b.dataset.x1 || 0))));
          ['--onde-a', '--onde-x', '--onde-m'].forEach((v) => pap.style.removeProperty(v));
          rol.style.left = '';
          rol.style.transform = '';
          b.classList.remove('is-unrolling');
          setTimeout(stamp, 250);
        }
      };
      requestAnimationFrame(frame);
    }, 260);
  },
  stamp: (el) => el.classList.add('is-stamped'),
  slabs: (el) => el.classList.add('is-played'),
  dry: (el) => el.classList.add('is-dry'),
};
d.querySelectorAll<HTMLElement>('[data-play]').forEach((el) => whenVisible(el, () => plays[el.dataset.play || '']?.(el)));
d.querySelectorAll<HTMLElement>('.feat[data-stamp]').forEach((ul) => {
  ul.querySelectorAll<HTMLElement>('.pill').forEach((p, i) => p.style.setProperty('--n', String(i)));
  whenVisible(ul, (x) => plays.stamp(x as HTMLElement));
});
d.querySelectorAll<HTMLElement>('.roles [data-stamp], .tampon[data-stamp]').forEach((s) => {
  if (!s.closest('[data-play]') && !s.closest('.frise3')) whenVisible(s, (x) => plays.stamp(x as HTMLElement));
});

/* ---------- Terre fraîche : on y laisse son empreinte (décoratif, rien n'est envoyé) ---------- */
d.querySelectorAll<HTMLElement>('.tablette').forEach((t) => {
  const svg = t.querySelector('svg');
  if (!svg) return;
  let n = 0;
  t.addEventListener('pointerdown', (e) => {
    if ((e.target as Element).closest('a')) return;
    const r = svg.getBoundingClientRect();
    const vb = svg.viewBox.baseVal;
    const x = ((e.clientX - r.left) / r.width) * vb.width;
    const y = ((e.clientY - r.top) / r.height) * vb.height;
    const g = d.createElementNS('http://www.w3.org/2000/svg', 'g');
    g.setAttribute('class', `print${reduced() ? '' : ' is-new'}`);
    g.setAttribute('transform', `translate(${x.toFixed(1)} ${y.toFixed(1)}) rotate(${((n * 47) % 60) - 30})`);
    let s = '';
    for (let k = 1; k <= 5; k++) s += `<ellipse rx="${k * 2.6}" ry="${k * 3.4}"/>`;
    g.innerHTML = s;
    svg.appendChild(g);
    const all = svg.querySelectorAll('.print');
    if (all.length > 6) all[0].remove();
    n++;
  });
});

/* ---------- Frise cousue (accueil) : le fil se trace de date en date, le fil se relâche pendant la pause, chaque date
   reçoit son tampon. Jouée une fois à l'arrivée (3,4 s) ; sous mouvement réduit : cousue, tamponnée. ---------- */
interface Geom {
  path: SVGPathElement;
  L: number;
  marks: { at: number; li: Element }[];
  mask: SVGPathElement;
}
function friseGeom(f: HTMLElement): Geom {
  const box = f.querySelector('.frise3__liste') as HTMLElement;
  const svg = f.querySelector('svg.frise3__fil') as SVGSVGElement;
  const r0 = box.getBoundingClientRect();
  const pts = [...box.querySelectorAll('.f-pt')].map((p) => {
    const r = p.getBoundingClientRect();
    return { x: r.left + r.width / 2 - r0.left, y: r.top + r.height / 2 - r0.top, li: p.closest('li') as Element };
  });
  svg.setAttribute('viewBox', `0 0 ${r0.width.toFixed(0)} ${r0.height.toFixed(0)}`);
  const x = pts[0].x;
  let dd = `M${x} ${pts[0].y - 26}`;
  for (let i = 0; i < pts.length; i++) {
    const a = i ? pts[i - 1] : { x, y: pts[0].y - 26 };
    const b = pts[i];
    const my = (a.y + b.y) / 2;
    if (b.li.classList.contains('is-repris'))
      // après la pause : le fil se relâche, fait une boucle
      dd += ` C${x + 22} ${a.y + 12} ${x + 26} ${my - 4} ${x + 8} ${my} S${x - 14} ${my + 18} ${x + 2} ${my + 22} S${x} ${b.y - 10} ${x} ${b.y}`;
    else dd += ` C${x + 9} ${a.y + (b.y - a.y) * 0.3} ${x - 9} ${a.y + (b.y - a.y) * 0.7} ${x} ${b.y}`;
  }
  svg.querySelectorAll('path').forEach((p) => p.setAttribute('d', dd));
  const path = svg.querySelector('.fil') as SVGPathElement;
  const L = path.getTotalLength();
  // fraction du fil à laquelle le tracé atteint chaque date
  const marks = pts.map((p) => {
    let best = 0;
    let bd = 1e9;
    for (let s = 0; s <= 200; s++) {
      const q = path.getPointAtLength((L * s) / 200);
      const dist = Math.hypot(q.x - p.x, q.y - p.y);
      if (dist < bd) {
        bd = dist;
        best = s / 200;
      }
    }
    return { at: best, li: p.li };
  });
  return { path, L, marks, mask: svg.querySelector('.fil-masque') as SVGPathElement };
}
function sewFrise(f: HTMLElement): void {
  const g = friseGeom(f);
  f.classList.remove('is-done');
  g.marks.forEach((m) => m.li.classList.remove('is-hit', 'is-stamped'));
  const at = (p: number): void => {
    g.mask.style.strokeDasharray = `${g.L} ${g.L}`;
    g.mask.style.strokeDashoffset = (g.L * (1 - p)).toFixed(1);
    g.marks.forEach((m) => {
      if (p >= m.at && !m.li.classList.contains('is-stamped')) m.li.classList.add('is-hit', 'is-stamped');
    });
  };
  if (reduced()) {
    at(1);
    f.classList.add('is-done');
    return;
  }
  let t0 = 0;
  const T = 3400;
  const step = (t: number): void => {
    if (!t0) t0 = t;
    const k = Math.min(1, (t - t0) / T);
    const e = k < 0.5 ? 2 * k * k : 1 - Math.pow(-2 * k + 2, 2) / 2;
    at(0.04 + 0.96 * (k * 0.35 + e * 0.65));
    if (k < 1) requestAnimationFrame(step);
    else f.classList.add('is-done');
  };
  at(0.04);
  requestAnimationFrame(step);
}
d.querySelectorAll<HTMLElement>('.frise3').forEach((f) => {
  let done = false;
  const settle = (): void => {
    if (!(done || reduced())) return;
    const g = friseGeom(f);
    g.mask.style.strokeDasharray = 'none';
    g.marks.forEach((m) => m.li.classList.add('is-stamped'));
    f.classList.add('is-done');
  };
  friseGeom(f);
  if (reduced()) settle();
  else
    whenVisible(f, () => {
      done = true;
      sewFrise(f);
    });
  addEventListener('resize', () => {
    if (f.classList.contains('is-done')) settle();
  });
  subs.push((r) => {
    if (r) settle();
  });
});

/* ---------- Terminal (illustration) : tape les commandes de l'onglet choisi ; rien n'est exécuté ---------- */
d.querySelectorAll<HTMLElement>('[data-terminal]').forEach((term) => {
  const code = term.querySelector('pre code') as HTMLElement;
  const title = term.querySelector('[data-term-title]');
  const src = d.getElementById(term.dataset.terminal || '');
  let timer = 0;
  let sys = 'linux';
  type Ligne = { k: 'p' | 'c'; t: string };
  const lines = (s: string): Ligne[] => {
    const t = d.getElementById(`term-${s}`);
    return t ? (JSON.parse(t.textContent || '[]') as Ligne[]) : [];
  };
  const esc = (s: string): string => s.replace(/&/g, '&amp;').replace(/</g, '&lt;');
  const render = (ls: Ligne[], upto: number): string => {
    let html = '';
    let n = upto;
    for (let i = 0; i < ls.length && n > 0; i++) {
      const l = ls[i];
      const txt = l.t.slice(0, n);
      n -= l.t.length;
      html +=
        l.k === 'c'
          ? `<span class="t-c"># ${esc(txt)}</span>`
          : `<span class="t-p">${sys === 'windows' ? 'PS&gt; ' : '$ '}</span>${esc(txt)}`;
      if (n > 0) html += '\n';
    }
    return html;
  };
  const play = (): void => {
    clearTimeout(timer);
    const ls = lines(sys);
    const total = ls.reduce((a, l) => a + l.t.length, 0);
    if (title) title.textContent = `Terminal · ${sys === 'windows' ? 'Windows (PowerShell)' : sys === 'macos' ? 'macOS' : 'Linux'}`;
    term.classList.remove('is-done');
    if (reduced()) {
      code.innerHTML = render(ls, total);
      term.classList.add('is-done');
      return;
    }
    let k = 0;
    let li = 0;
    let inLine = 0;
    const tick = (): void => {
      code.innerHTML = `${render(ls, k)}<span class="curseur"></span>`;
      if (k >= total) {
        term.classList.add('is-done');
        return;
      }
      k++;
      inLine++;
      const l = ls[li];
      if (inLine >= l.t.length) {
        li++;
        inLine = 0;
        timer = window.setTimeout(tick, l.k === 'c' ? 500 : 750);
        return;
      }
      timer = window.setTimeout(tick, l.k === 'c' ? 14 : 26);
    };
    tick();
  };
  src?.addEventListener('tabchange', (e) => {
    sys = (e as CustomEvent<HTMLElement>).detail.dataset.sys || 'linux';
    if (term.dataset.started) play();
  });
  term.querySelector('[data-term-replay]')?.addEventListener('click', play);
  whenVisible(term, () => {
    term.dataset.started = '1';
    play();
  });
  subs.push((r) => {
    if (!r) return;
    clearTimeout(timer);
    code.innerHTML = render(lines(sys), 1e9);
    term.classList.add('is-done');
  });
});

/* ---------- Rejouer : data-replay="id" (frise cousue) ---------- */
d.addEventListener('click', (e) => {
  const b = (e.target as Element).closest<HTMLElement>('[data-replay]');
  if (!b) return;
  const el = d.getElementById(b.dataset.replay || '');
  if (el?.classList.contains('frise3')) sewFrise(el);
});

/* Passage en mouvement réduit en cours de lecture : tout ce qui attendait est posé. */
subs.push((r) => {
  if (!r) return;
  d.querySelectorAll<HTMLElement>('[data-play]').forEach((el) => plays[el.dataset.play || '']?.(el));
  d.querySelectorAll('pre[data-assemble], .feat[data-stamp], [data-stamp]').forEach((el) => el.classList.add('is-built', 'is-stamped'));
});
