// Journal de développement (site/README.md, « Journal de développement ») : les entrées de la collection `journal`, rangées
// par jalon (le plus récemment mis à jour en haut) puis par lot (`ordre`, la synthèse d'abord). Sert à la barre latérale du
// journal, à sa page d'accueil et au bloc « Journal » de l'accueil de la vitrine.
import { getCollection, type CollectionEntry } from 'astro:content';

export type EntreeJournal = CollectionEntry<'journal'>;

export interface GroupeJalon {
  jalon: string;
  /** La page de synthèse du jalon ; obligatoire (contrôlé au build). */
  synthese: EntreeJournal;
  /** Synthèse puis lots, dans l'ordre. */
  entrees: EntreeJournal[];
  /** Date de la dernière mise à jour d'une entrée du jalon. */
  maj: Date;
}

export const adresse = (e: EntreeJournal) => `/journal/${e.id}/`;

export async function jalons(): Promise<GroupeJalon[]> {
  const toutes = await getCollection('journal');
  const parJalon = new Map<string, EntreeJournal[]>();
  for (const e of toutes) parJalon.set(e.data.jalon, [...(parJalon.get(e.data.jalon) ?? []), e]);
  const groupes: GroupeJalon[] = [];
  for (const [jalon, entrees] of parJalon) {
    entrees.sort((a, b) => a.data.ordre - b.data.ordre);
    const synthese = entrees.find((e) => e.data.lot === undefined);
    if (!synthese) throw new Error(`journal : le jalon ${jalon} n'a pas de page de synthèse (<jalon>/index.mdx, sans « lot »)`);
    const maj = new Date(Math.max(...entrees.map((e) => e.data.maj.getTime())));
    groupes.push({ jalon, synthese, entrees, maj });
  }
  return groupes.sort((a, b) => b.maj.getTime() - a.maj.getTime() || b.jalon.localeCompare(a.jalon, 'fr', { numeric: true }));
}

/** « 10 décembre 2026 ». */
export const dateLongue = (d: Date) =>
  d.toLocaleDateString('fr-FR', { day: 'numeric', month: 'long', year: 'numeric', timeZone: 'UTC' });

/** Pastille de l'état (classes .pill de argile.css). */
export const pastille = (etat: EntreeJournal['data']['etat']) =>
  ({ 'en cours': 'pill--partiel', 'en relecture': 'pill--nouveau', fusionné: 'pill--fait', terminé: 'pill--fait' })[etat];
