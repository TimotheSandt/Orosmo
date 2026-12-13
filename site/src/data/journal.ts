// Journal de développement (site/README.md, « Journal de développement ») : les entrées de la collection `journal`, rangées
// par jalon (le plus récent en haut) puis par lot (`ordre`, la synthèse d'abord). Sert à la barre latérale du journal, à sa
// page d'accueil et au bloc « Journal » de l'accueil de la vitrine (qui montre le premier jalon de la liste).
import { getCollection, type CollectionEntry } from 'astro:content';

export type EntreeJournal = CollectionEntry<'journal'>;

export interface GroupeJalon {
  jalon: string;
  /** La page de synthèse du jalon ; obligatoire (contrôlé au build). */
  synthese: EntreeJournal;
  /** Synthèse puis lots, dans l'ordre. */
  entrees: EntreeJournal[];
  /** Vrai si le jalon a des pages de lot (M10 et suivants) ; les anciens jalons n'ont que leur synthèse. */
  aDesLots: boolean;
  /** Date de la dernière mise à jour d'une entrée du jalon. */
  maj: Date;
}

export const adresse = (e: EntreeJournal) => `/journal/${e.id}/`;

/** Identifiant HTML d'un jalon (« M1 bis » → « M1-bis »). */
export const ancre = (jalon: string) => jalon.replace(/\s+/g, '-');

/**
 * Place d'un jalon, du plus récent au plus ancien : un jalon en cours (ou en relecture) avant tous, puis la date de fin
 * (fusion dans `main`) ; un jalon sans fin (en attente) se range à sa date de début.
 */
const rang = (g: GroupeJalon) => {
  const d = g.synthese.data;
  if (d.etat === 'en cours' || d.etat === 'en relecture') return Number.POSITIVE_INFINITY;
  return new Date(d.fin ?? d.debut ?? 0).getTime();
};

export async function jalons(): Promise<GroupeJalon[]> {
  const toutes = await getCollection('journal');
  const parJalon = new Map<string, EntreeJournal[]>();
  for (const e of toutes) parJalon.set(e.data.jalon, [...(parJalon.get(e.data.jalon) ?? []), e]);
  const groupes: GroupeJalon[] = [];
  for (const [jalon, entrees] of parJalon) {
    entrees.sort((a, b) => a.data.ordre - b.data.ordre);
    const synthese = entrees.find((e) => e.data.lot === undefined);
    if (!synthese) throw new Error(`journal : le jalon ${jalon} n'a pas de page de synthèse (<jalon>/index.mdx, sans « lot »)`);
    if (!synthese.data.debut)
      throw new Error(`journal : la synthèse du jalon ${jalon} n'a pas de « debut » (premier commit, tiré de git)`);
    if (!synthese.data.fin && (synthese.data.etat === 'terminé' || synthese.data.etat === 'fusionné'))
      throw new Error(`journal : le jalon ${jalon} est « ${synthese.data.etat} » sans « fin » (fusion dans main, tirée de git)`);
    const maj = new Date(Math.max(...entrees.map((e) => e.data.maj.getTime())));
    groupes.push({ jalon, synthese, entrees, aDesLots: entrees.some((e) => e.data.lot), maj });
  }
  return groupes.sort((a, b) => rang(b) - rang(a) || b.maj.getTime() - a.maj.getTime());
}

/** « 10 décembre 2026 ». */
export const dateLongue = (d: Date) =>
  d.toLocaleDateString('fr-FR', { day: 'numeric', month: 'long', year: 'numeric', timeZone: 'UTC' });

/** Jour d'une date git (« 2026-11-21T16:38:41-05:00 » → « 21 novembre 2026 »), tel que git l'écrit (`--date=short`). */
export const jourGit = (instant: string) => dateLongue(new Date(`${instant.slice(0, 10)}T00:00:00Z`));

/** Attribut `datetime` du jour d'une date git. */
export const jourIso = (instant: string) => instant.slice(0, 10);

/** Pastille de l'état (classes .pill de argile.css). */
export const pastille = (etat: EntreeJournal['data']['etat']) =>
  ({
    'en cours': 'pill--partiel',
    'en relecture': 'pill--nouveau',
    fusionné: 'pill--fait',
    terminé: 'pill--fait',
    'en attente': 'pill--prevu',
  })[etat];
