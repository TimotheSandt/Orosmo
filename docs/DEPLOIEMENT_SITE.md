# Déploiement du site vitrine et du wiki

Jalons M14 et M15 (`WEB-01` à `WEB-05`, `docs/05-PLAN_PAR_JALONS.md`). Code : `site/` (voir `site/README.md`), CI :
`.github/workflows/site.yml`. Choix d'hébergement : **Cloudflare Pages** depuis la branche `main`, confirmé par l'auteur le
2026-12-12 (A158 point 4) ; il remplace la publication d'une image Docker sur GHCR à chaque tag (A74, remplacée).

## Vue d'ensemble

```
site/ (Astro + Starlight)
  │  PR qui touche site/ (ou ce que le build lit) ──▶ CI « Site » (site.yml) : npm ci, astro build, liens, ancres, état,
  │                                                    extraits, shellcheck des installeurs, image Docker construite  (rien n'est publié)
  │  fusion dans main ──────────────────────────────▶ Cloudflare Pages (intégration Git, côté Cloudflare) : build et publication
  ▼
https://orosmo.gasshog.fr/  (adresse par défaut de site/astro.config.mjs)
```

- **Publication** : à chaque fusion dans `main`. Cloudflare Pages suit la branche `main` du dépôt par son intégration Git :
  il construit `site/` et publie le résultat. Ses réglages (commande de build, dossier de sortie, version de Node, variable
  `SITE_URL`, domaine) sont dans le tableau de bord Cloudflare de l'auteur, **pas dans le dépôt** : aucun workflow GitHub ne
  publie le site, et aucun secret Cloudflare n'est dans la CI.
- **Ce que fait `.github/workflows/site.yml`** (depuis le commit `ccf66b33`) : seulement sur une pull request qui touche
  `site/**`, le workflow lui-même, `docs/02-CHECKLIST_FONCTIONNALITES.md`, l'exemple complet ou les en-têtes de l'API simple :
  `npm ci`, `astro build`, liens et ancres internes (`check-links`, `check-anchors`), barre d'avancement de l'accueil contre
  `docs/02` (`check-etat`), extraits de code de l'accueil contre l'exemple complet (`check-extraits`), `shellcheck` de
  `site/public/install.sh`, puis l'image Docker construite comme contrôle (`push: false`). Pas de déclencheur sur `main` ni
  sur un tag.
- **Fichiers propres à Cloudflare Pages** : `site/public/_redirects` (redirection de `/sitemap.xml`). Les en-têtes et le
  domaine sont réglés côté Cloudflare.
- **Image Docker** (`site/Dockerfile`, `node:24.20.0-alpine3.23` puis `nginx:1.30.4-alpine`, `site/nginx.conf`) : gardée
  pour l'hébergement sur un serveur à soi et construite en CI à chaque PR ; plus publiée sur un registre (WEB-03).
- **Prévisualisation sur PR (WEB-05)** : non retenue (G205). Cloudflare Pages sait publier une prévisualisation par branche ;
  l'activer est un réglage de l'auteur côté Cloudflare.

## Coûts

| Poste | Coût | Remarque |
| --- | --- | --- |
| GitHub Actions (CI « Site ») | 0 € | minutes gratuites des dépôts publics |
| Cloudflare Pages | 0 € | offre gratuite (nombre de builds par mois limité, largement au-dessus d'une fusion par lot) |
| Nom de domaine | à la charge de l'auteur | `gasshog.fr` ; certificat fourni par Cloudflare |

## Publier

1. L'auteur fusionne la PR `dev` → `main` (fin de jalon). Rien d'autre : Cloudflare Pages construit et publie `main`.
2. Vérifier la page d'accueil et une page du wiki (par exemple `/docs/`) ; en cas d'échec, le journal du build est dans le
   tableau de bord Cloudflare (seul l'auteur y a accès).
3. Retour arrière : depuis le tableau de bord Cloudflare (publier à nouveau un déploiement précédent), ou par un commit qui
   annule le changement sur `main`.

Les releases du moteur (`build-engine.yml`, tag `v*` posé par l'auteur) sont indépendantes du site : les installeurs que le
site sert (`site/public/install.sh`, `install.ps1`) et les liens de la démo à télécharger visent les fichiers de la dernière
release GitHub.

## Construire et tester en local

```bash
cd site && npm ci                                              # une fois
npx astro build && npm run -s check-links && npm run -s check-anchors && npm run -s check-etat && npm run -s check-extraits
npm run dev                                                    # édition : http://localhost:4321
SITE_URL=http://localhost:4321 npx astro build                 # autre adresse publique (URL canoniques, plan du site)
```

Image Docker (facultatif, hébergement sur un serveur à soi) :

```bash
docker build -t orosmo-site:test site/                         # depuis la racine du dépôt
docker run -d --name orosmo-site-test -p 8089:80 orosmo-site:test
curl -sf localhost:8089/ && curl -sf localhost:8089/docs/
docker rm -f orosmo-site-test && docker rmi orosmo-site:test
```

Si Docker Hub refuse les images de base (limite anonyme, « 429 Too Many Requests »), les récupérer par le miroir de Google
puis les renommer : `docker pull mirror.gcr.io/library/node:24.20.0-alpine3.23 && docker tag mirror.gcr.io/library/node:24.20.0-alpine3.23 node:24.20.0-alpine3.23`
(idem pour `nginx:1.30.4-alpine`).

## Mise à jour par jalon

À chaque fin de jalon, avec `docs/releases/<jalon>.md` :

1. **Contenu** : relire `site/src/content/docs/` contre `docs/STATUS.md` et `docs/02` : la page d'accueil (`index.mdx`)
   ne liste que des fonctions **Fait** ; la page « État du moteur » ; les pages du wiki touchées par le jalon ; le journal
   (`site/src/content/journal/<jalon>/`). Chaque page cite ses sources dans le dépôt.
2. **Captures** : au besoin, régénérer les images de référence (`make demo-capture`) et les convertir en WebP dans
   `site/src/assets/` (quelques dizaines de Ko chacune ; pas de gros binaires).
3. **Version** : `site/package.json` suit `ENGINE_VERSION` (`mk/config.mk`).
4. **Dépendances** : mettre à jour les versions épinglées (npm, images de base) seulement dans une branche dédiée, en
   vérifiant `npm ci && npm run build` et `docker build`.
5. **Vérifier** : les commandes ci-dessus, puis la PR (job `build` de `site.yml`).
6. **Publier** : la fusion dans `main` par l'auteur publie le site (Cloudflare Pages).
