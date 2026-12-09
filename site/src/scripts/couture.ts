/* Couture de la page Histoire (portée de la maquette Argile v3) : le fil suit la lecture, chaque date dépassée est piquée.
   Sous mouvement réduit ou sans JavaScript : cousue d'emblée (--p: 1). */
const seams = [...document.querySelectorAll<HTMLElement>('.couture[data-sew="scroll"]')];
const mq = matchMedia('(prefers-reduced-motion: reduce)');
function sew(): void {
  const vh = innerHeight;
  seams.forEach((s) => {
    let p = 1;
    if (!mq.matches) {
      const r = s.getBoundingClientRect();
      p = Math.max(0, Math.min(1, (vh * 0.75 - r.top) / Math.max(1, r.height)));
    }
    s.style.setProperty('--p', p.toFixed(3));
    s.classList.toggle('is-sewn', p >= 1);
    const h = s.getBoundingClientRect().height;
    s.querySelectorAll<HTMLElement>('li').forEach((li) => li.classList.toggle('is-passed', (li.offsetTop + 12) / h <= p + 0.001));
  });
}
if (seams.length) {
  let tk = 0;
  addEventListener(
    'scroll',
    () => {
      if (!tk)
        tk = requestAnimationFrame(() => {
          tk = 0;
          sew();
        });
    },
    { passive: true },
  );
  addEventListener('resize', sew);
  mq.addEventListener?.('change', sew);
  sew();
}
