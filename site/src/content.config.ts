import { defineCollection } from 'astro:content';
import { glob } from 'astro/loaders';
import { z } from 'astro/zod';
import { docsLoader, i18nLoader } from '@astrojs/starlight/loaders';
import { docsSchema, i18nSchema } from '@astrojs/starlight/schema';

// Journal de développement (site/README.md, « Journal de développement ») : une partie de la vitrine, hors de la
// documentation Starlight. Une page de synthèse par jalon (`<jalon>/index.mdx`, sans `lot`) et une page par lot
// (`<jalon>/l<n>-<sujet>.mdx`). Adresses : /journal/<jalon>/ et /journal/<jalon>/l<n>-<sujet>/. Les jalons d'avant M10 n'ont
// que leur synthèse, plus courte (pas de lots).

/** Date et heure d'un commit, telles que git les écrit (`git log --format=%aI` ou `%cI`) : « 2026-11-21T16:38:41-05:00 ». */
const instantGit = z
  .string()
  .regex(/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(Z|[+-]\d{2}:\d{2})$/, 'date git attendue, entre guillemets : « 2026-11-21T16:38:41-05:00 »');

const journal = defineCollection({
  loader: glob({
    pattern: '**/*.{md,mdx}',
    base: './src/content/journal',
    generateId: ({ entry }) => entry.replace(/\.mdx?$/, '').replace(/(^|\/)index$/, ''),
  }),
  schema: ({ image }) =>
    z.object({
      title: z.string(),
      description: z.string(),
      /** Jalon, par exemple « M10 ». */
      jalon: z.string(),
      /** Lot, par exemple « L1 » ; absent sur la page de synthèse du jalon. */
      lot: z.string().optional(),
      /** Nom court dans la barre latérale du journal (« Synthèse », « L1 · Ombres des ponctuelles »). */
      libelle: z.string(),
      /** Place dans le groupe du jalon : 0 pour la synthèse, <n> pour le lot Ln ; décimal pour un lot glissé entre deux
       *  autres (L8b : 8.5), sans renuméroter les suivants. */
      ordre: z.number(),
      /** `en attente` : jalon fait mais gardé hors de `dev` et de `main` (M9, en attente d'un essai sur un vrai Mac). */
      etat: z.enum(['en cours', 'en relecture', 'fusionné', 'terminé', 'en attente']),
      /** Dernière mise à jour ; le jalon le plus récent est en haut du journal et sur l'accueil. */
      maj: z.coerce.date(),
      /**
       * Synthèse seulement, obligatoire (contrôlé au build) : premier commit du jalon, tiré de git. Affiché au jour écrit par
       * git (`git log --date=short`).
       */
      debut: instantGit.optional(),
      /**
       * Synthèse seulement : fusion du jalon dans `main` (ou dans `dev` pour M00), tirée de git ; absente tant que le jalon
       * n'est pas terminé. Range les jalons dans le journal : le plus récent en haut, un jalon en cours avant tous.
       */
      fin: instantGit.optional(),
      /** Synthèse seulement : version publiée à la fin du jalon (« v0.7.0 »), s'il y en a une. */
      version: z.string().optional(),
      /** Synthèse seulement : nom du jalon (« Éclairage avancé »). */
      nom: z.string().optional(),
      /** Synthèse seulement : 3 ou 4 lignes très simples, en tête de la page et sur l'accueil de la vitrine. */
      enBref: z.array(z.string()).min(3).max(4).optional(),
      /** Synthèse seulement : la paire avant / après montrée sur l'accueil. */
      apercu: z
        .object({
          avant: image(),
          apres: image(),
          altAvant: z.string(),
          altApres: z.string(),
          avantNom: z.string().optional(),
          apresNom: z.string().optional(),
          legende: z.string(),
        })
        .optional(),
    }),
});

export const collections = {
  docs: defineCollection({ loader: docsLoader(), schema: docsSchema() }),
  i18n: defineCollection({ loader: i18nLoader(), schema: i18nSchema() }),
  journal,
};
