/* Filtre de la page Fonctionnalités (porté de la maquette Argile v3) : Tout, Fait, Partiel, Pas encore publié.
   Sans JavaScript, le filtre reste masqué et toutes les fonctions sont listées. */
const filtre = document.querySelector<HTMLElement>('[data-filter]');
if (filtre) {
  filtre.hidden = false;
  filtre.addEventListener('click', (ev) => {
    const b = (ev.target as Element).closest<HTMLButtonElement>('button[data-value]');
    if (!b) return;
    filtre.querySelectorAll('button').forEach((x) => x.setAttribute('aria-pressed', x === b ? 'true' : 'false'));
    const v = b.dataset.value;
    let n = 0;
    document.querySelectorAll<HTMLElement>('[data-status]').forEach((li) => {
      const ok = v === 'tout' || li.dataset.status === v;
      li.hidden = !ok;
      if (ok) n++;
    });
    document.querySelectorAll<HTMLElement>('.feat-domain[data-filterable]').forEach((sec) => {
      sec.hidden = !sec.querySelector('[data-status]:not([hidden])');
    });
    const out = document.getElementById('filter-count');
    if (out) out.textContent = `${n} fonction${n > 1 ? 's' : ''} affichée${n > 1 ? 's' : ''}`;
  });
}
