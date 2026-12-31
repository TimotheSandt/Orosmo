# Registre d'addons

Un **registre** sert une liste signée d'addons : leurs versions, les moteurs qu'elles acceptent, et l'empreinte de chaque archive. Jalon M12, `docs/05` ;
choix proposés : `docs/QUESTIONS.md`, A168. Format d'un addon : `docs/MODULES_AND_ADDONS.md`.

**État** : l'outil connaît des registres et vérifie leur index (L1) ; il cherche et installe un addon par son nom (L2). Publier vient avec L3. Le registre
officiel n'est pas encore en ligne (L7, G1525).

**Adresse du registre officiel** : donnée à la compilation de l'outil par `OROSMO_REGISTRY` (`https://…/registry`) et `OROSMO_REGISTRY_KEY`
(`ed25519:…`), deux variables du dépôt GitHub (Settings, Secrets and variables, Actions, Variables). Vides : aucun registre officiel. Fausses : la
compilation s'arrête. Changer de domaine se fait donc sans toucher au code, et les outils déjà installés suivent l'annonce du registre.

## Installer par nom

```bash
orosmo addon search grain                 # nom, titre, description et tags, dans tous les registres connus
orosmo addon info film-grain              # versions, licence, auteurs, empreinte
orosmo addon add film-grain               # la plus haute version qui va, avec ses dépendances
orosmo addon add film-grain@1.2.0         # celle-là ; film-grain@1.2 : la plus haute 1.x à partir de 1.2
orosmo addon add mine/film-grain          # dans ce registre
orosmo addon add film-grain --registry https://addons.example.org --key ed25519:3a7f…   # un registre pour cette fois seulement
```

- **Où** : un dossier, une archive ou une adresse d'abord, puis un module livré avec le moteur (sans réseau), puis les registres. Un nom présent dans
  plusieurs registres prend le préféré (`registry default`), l'officiel à moins d'un autre choix ; sans préféré, l'outil demande `registre/nom`.
- **Quelle version** : la plus haute qui accepte le moteur du projet, existe pour la plateforme et satisfait toutes les demandes. Un conflit est refusé, avec
  qui demande quoi. Une version retirée n'est prise que demandée exactement.
- **Dépendances** : installées avec l'addon, cherchées d'abord dans son registre. Une dépendance déjà installée, ou livrée avec le moteur, est gardée si elle
  convient.
- **`orosmo.lock`** garde la provenance : `registry:official`, ou `registry:<adresse>`. `orosmo addon update` y reprend la plus haute version. Un registre
  donné pour une seule commande doit être ajouté (`registry add`) avant un `update`.

## Ce que valent un registre et un auteur

**Un addon est du code qui tourne avec tous les droits du jeu : il faut avoir confiance.** L'outil le rappelle à chaque installation et dit ce qu'il sait :

| Mention | Ce qu'elle veut dire |
| --- | --- |
| `verified` | le propriétaire du registre a vérifié **cette version** |
| `trusted author` | il fait confiance à son auteur ; cette version-là n'a pas été vérifiée. `search` et `info` croient la clé annoncée par l'index ; l'installation contrôle la signature et refuse une fausse |
| rien (`not verified`) | publiée sans que personne l'ait regardée : un avertissement le dit à l'installation |

Un registre sans `trust.json` n'en dit rien. Les mentions sont aussi dans `search`, `info` et leur `--json` (`trust`).

**Clé d'un auteur** (facultative, sauf pour être de confiance) :

```bash
orosmo addon key new      # une fois : écrit $OROSMO_HOME/author.key (secrète, à sauvegarder) et montre la clé publique
orosmo addon pack fog     # l'archive porte alors votre signature (--no-signature : non)
```

- La signature (`signature.json`, dans l'archive) couvre le nom, la version et chaque fichier. Une archive changée ensuite est refusée.
- L'outil garde la clé dans `orosmo.lock` à la première installation. La version suivante doit être signée **par la même** : sinon elle est refusée, même
  si le registre est piraté. Exceptions : `--force`, ou une version vérifiée par le propriétaire du registre (un auteur qui a perdu sa clé).
- Les dépendances annoncées par l'index doivent être dans le `module.json` signé : un serveur piraté ne peut pas en ajouter une à un addon honnête.
- À la première installation, rien ne dit qui est derrière une clé, sauf si le registre la connaît (`trusted author`).

## Changer de domaine

Le registre annonce sa nouvelle adresse dans l'index, avec `"moved_to": "https://nouveau.example.org"`. L'annonce est signée comme le reste : celui
qui reprend un ancien domaine ne peut envoyer personne ailleurs. La clé ne change pas.

1. Mettre le registre en ligne aux deux adresses, avec le même index, `moved_to` compris.
2. À sa prochaine commande, l'outil de chaque utilisateur retient la nouvelle adresse et le dit. Il lit ensuite **les deux à chaque fois** et prend l'index
   le plus récent.
3. L'ancienne adresse est oubliée quand la nouvelle marche **depuis 30 jours** sans échec vu, ou quand l'ancienne est muette **depuis 7 jours** alors que la
   nouvelle marche. Une panne d'un jour ne suffit donc pas. Un index plus ancien que le dernier vu compte comme un silence : gardez
   les deux adresses à jour.
4. Garder l'ancien domaine et l'annonce aussi longtemps que possible : un utilisateur qui n'a rien lancé pendant ce temps ne connaît que l'ancienne adresse.
   Pour le registre officiel, une nouvelle version de l'outil apporte aussi la nouvelle adresse.

Si rien ne répond, rien n'est retenu : c'est sans doute le réseau de l'utilisateur. Retirer `moved_to` avant que la nouvelle adresse marche annule le
déménagement. Un registre sans signature n'est jamais suivi : l'outil montre l'annonce, l'utilisateur décide.

## Ce que contient un registre

Un dossier, ou une adresse `https://`, avec :

```
index.json          la liste des addons
index.json.sig      sa signature : 128 chiffres hexadécimaux
trust.json          facultatif : ce que le propriétaire du registre a vérifié
trust.json.sig      sa signature
archives/…          les archives (ou ailleurs, à une adresse https://)
```

Aucun serveur particulier : tout hébergement de fichiers convient.

## `index.json`

```json
{
  "schema": 1,
  "name": "my-registry",
  "serial": 42,
  "updated": "2026-12-29T12:00:00Z",
  "addons": {
    "fog": {
      "title": "Volumetric fog",
      "description": "Fog lit by the sun and the lamps.",
      "license": "MIT",
      "authors": ["A. Developer"],
      "homepage": "https://example.org/fog",
      "versions": [
        {
          "version": "1.0.0",
          "engine": "^0.11",
          "dependencies": { "noise": "^1.0" },
          "vcpkg": ["fmt"],
          "archives": [
            { "url": "archives/orosmo-addon-fog-1.0.0.zip", "size": 12345, "sha256": "03f404…" }
          ]
        }
      ]
    }
  }
}
```

| Clé | Obligatoire | Valeur |
| --- | --- | --- |
| `schema` | oui | `1`. Un index plus récent que l'outil demande `orosmo self-update` |
| `name` | oui | nom que le registre se donne, mêmes règles que celui d'un module |
| `serial` | oui | entier à partir de 1, **augmenté à chaque publication** |
| `updated` | oui | date et heure UTC, `AAAA-MM-JJThh:mm:ssZ` |
| `moved_to` | non | nouvelle adresse du registre, `https://…` ([Changer de domaine](#changer-de-domaine)). Ignorée quand il y a un `trust.json`, qui l'annonce à sa place |
| `addons.<nom>` | oui | fiche (`title`, `description`, `license`, `authors`, `tags`, `homepage`, `thumbnail`, facultatifs ; `tags` : des mots pour la recherche) et `versions` (une au moins) |
| `version`, `engine` | oui | comme dans `module.json` |
| `archives` | oui | une pour toutes les plateformes, et/ou une par `platform` (`linux-x64`…), qui l'emporte |
| `url` | oui | `https://…`, ou un chemin dans le registre, sans `..` |
| `size`, `sha256` | oui | taille en octets (256 Mio au plus) et empreinte en minuscules |
| `dependencies`, `vcpkg` | non | comme dans `module.json` |
| `yanked` | non | `true` : version retirée |
| `author_key` | non | clé de l'auteur qui a signé l'archive, `ed25519:…` ; une archive signée par une autre, ou par personne, est refusée |

Une clé inconnue est une erreur. Toutes les erreurs sont données d'un coup, avec leur place.

## `trust.json` : publier sans le propriétaire

Pour qu'un site publie tout seul, son serveur doit signer l'index. Un pirate du serveur aurait alors cette clé. Il y en a donc **deux** :

- la **clé du registre**, que les utilisateurs connaissent (`--key`), reste hors du serveur et signe `trust.json` ;
- la **clé du serveur**, donnée par `trust.json`, signe `index.json` à chaque publication.

```json
{
  "schema": 1,
  "serial": 7,
  "updated": "2026-12-30T12:00:00Z",
  "index_key": "ed25519:9c01…",
  "verified": { "fog": { "1.0.0": ["03f404…"] } },
  "trusted_authors": { "ada": "ed25519:77ab…" }
}
```

| Clé | Obligatoire | Valeur |
| --- | --- | --- |
| `schema`, `serial`, `updated` | oui | comme dans l'index ; ce `serial` a son propre compte |
| `index_key` | non | clé qui signe `index.json` ; absente : la clé du registre |
| `moved_to` | non | nouvelle adresse du registre |
| `verified` | non | par addon et par version, les empreintes SHA-256 des archives vérifiées |
| `trusted_authors` | non | nom et clé des auteurs de confiance ; c'est la clé qui est comparée |

**Ce qu'un pirate du serveur peut faire** : publier un addon sans mention, retirer ou cacher une version. **Ce qu'il ne peut pas** : écrire `verified`,
faire installer un addon comme venant d'un auteur de confiance, envoyer les utilisateurs à une autre adresse, mettre à jour un addon signé par son auteur. Pour le chasser : une nouvelle clé du serveur
dans un `trust.json` plus récent ; la série de l'index repart alors, quel que soit le numéro qu'il avait donné.

Un registre qui a eu un `trust.json` doit toujours le servir : l'outil refuse son absence.

## Signature

Ed25519, sur les **octets exacts** d'`index.json`. Elle couvre les empreintes, donc les archives. Avec OpenSSL 3 :

```bash
openssl genpkey -algorithm ed25519 -out registry.pem      # clé privée : à garder secrète, jamais dans un dépôt
echo "ed25519:$(openssl pkey -in registry.pem -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n')"   # clé publique, à donner
openssl pkeyutl -sign -inkey registry.pem -rawin -in index.json | od -An -tx1 | tr -d ' \n' > index.json.sig
```

## Commandes

```bash
orosmo registry add mine https://example.org/registry --key ed25519:3a7f…   # lit et vérifie l'index avant d'ajouter
orosmo registry list
orosmo registry check mine --archives     # index, signature, et chaque archive (toutes sont téléchargées)
orosmo registry default mine              # préféré quand un nom existe dans plusieurs registres ; --none : aucun
orosmo registry remove mine
orosmo registry add official              # remet le registre officiel s'il a été retiré
```

- **Plusieurs registres** : autant que voulu, à côté de l'officiel, qui est connu d'office et dont le nom est réservé.
- **Registre illisible** : un nom que le préféré ou un registre muet pourrait aussi avoir n'est pas pris ailleurs en silence ; l'outil demande
  d'écrire `registre/nom`.

- `--no-signature` à la place de `--key` : registre non signé, signalé comme tel partout. `--no-check` : ajouter sans lire l'index.
- `list` et `check` ont `--json`. `check` sort avec le code 1 si un registre est refusé.
- La liste est dans `$OROSMO_HOME/registries.json`, avec le dernier numéro de série vu.

## Ce qui est refusé

| Cas | Pourquoi |
| --- | --- |
| signature absente, fausse, ou d'une autre clé | l'index a changé, ou n'est pas celui du registre ; il n'est même pas lu |
| `serial` plus petit que le dernier vu | un vieil index rejoué cacherait une version retirée |
| archive d'une autre taille ou d'une autre empreinte | elle n'est pas celle que le registre annonce ; la lecture s'arrête à la taille annoncée |
| `http://`, adresse avec un nom d'utilisateur ou un mot de passe | transport non protégé, secret écrit dans un fichier |

**La signature dit d'où vient un addon, pas qu'il est sûr.** Son code tourne dans le jeu avec tous ses droits. Limites : `docs/GAPS.md`, G1520 à G1522.

Code : `tools/engine-init-rs/src/index.rs` (format, vérifications), `registry.rs` (registres, changement de domaine), `resolve.rs` (choix des versions, `search`, `info`) et `author.rs` (clé d'un auteur). Tests :
`cargo test --manifest-path tools/Cargo.toml -p orosmo`.
