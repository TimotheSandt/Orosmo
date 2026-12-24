// Repères de l'histoire du projet, tirés de l'historique Git et des étiquettes de version (maquette Argile v3).
// Dates à confirmer par l'auteur : docs/QUESTIONS.md A114 (questions ouvertes, point 4).

/** Frise cousue de l'accueil : une date par période, et le tampon de la période. */
export const FRISE_ACCUEIL = [
  { datetime: '2025-08-19', date: 'août 2025', texte: 'Commencé par l’auteur, avec OpenGL.', tampon: 'L’auteur', classe: '', classeTampon: '' },
  { datetime: '2026-05-16', date: 'mai 2026', texte: 'Arrêté : l’IA utilisée sans cadre, un code sans cohérence.', tampon: 'En pause', classe: 'is-pause', classeTampon: 'pause' },
  { datetime: '2026-11-16', date: '16 nov. 2026', texte: 'Repris avec Claude, sous sa direction, avec des règles écrites.', tampon: 'Auteur + Claude', classe: 'is-repris', classeTampon: 'ia' },
  { datetime: '2026-12', date: 'déc. 2026', texte: 'L’API simple en 0.8.0, puis l’éclairage avancé : ombres de toutes les lumières, lumières de surface, reflets, éclairage global et précalculé (0.9.0), la finition du rendu, bien plus rapide (0.10.0), puis les modules et addons (0.11.0).', tampon: 'En cours', classe: 'is-now', classeTampon: '' },
];

/** Couture de la page Histoire : plus de repères (code en ligne autorisé dans `html`). */
export const FRISE_HISTOIRE = [
  { datetime: '2025-08-19', date: 'août 2025', html: 'premier commit, OpenGL', classe: '' },
  { datetime: '2025-09', date: '2025 → 2026', html: 'activité irrégulière', classe: '' },
  { datetime: '2026-05-16', date: 'mai 2026', html: 'dernier commit avant l’arrêt', classe: 'is-pause' },
  { datetime: '2026-06', date: 'mai → nov. 2026', html: 'pause, puis arrêt', classe: 'is-pause' },
  { datetime: '2026-11-16', date: '16 nov. 2026', html: 'reprise : nettoyage, spécification écrite', classe: '' },
  { datetime: '2026-11-28', date: '18 → 28 nov.', html: 'de <code>v0.1.0</code> à <code>v0.7.0</code>', classe: '' },
  { datetime: '2026-12-09', date: '9 déc.', html: 'API simple, son, objets en fichiers : <code>v0.8.0</code>', classe: '' },
  { datetime: '2026-12', date: 'déc. 2026', html: 'éclairage avancé : <code>v0.9.0</code> ; finition et vitesse du rendu : <code>v0.10.0</code> ; modules et addons : <code>v0.11.0</code>', classe: 'is-now' },
];
