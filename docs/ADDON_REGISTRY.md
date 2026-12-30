# Registre d'addons

Un **registre** sert une liste signée d'addons : leurs versions, les moteurs qu'elles acceptent, et l'empreinte de chaque archive. Jalon M12, `docs/05` ;
choix proposés : `docs/QUESTIONS.md`, A168. Format d'un addon : `docs/MODULES_AND_ADDONS.md`.

**État** : l'outil connaît des registres, lit leur index et le vérifie (L1). Chercher et installer par nom viennent avec L2, publier avec L3. Il n'existe pas
encore de registre officiel (L7).

## Ce que contient un registre

Un dossier, ou une adresse `https://`, avec :

```
index.json          la liste des addons
index.json.sig      sa signature : 128 chiffres hexadécimaux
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
| `addons.<nom>` | oui | fiche (`title`, `description`, `license`, `authors`, `homepage`, `thumbnail`, facultatifs) et `versions` (une au moins) |
| `version`, `engine` | oui | comme dans `module.json` |
| `archives` | oui | une pour toutes les plateformes, et/ou une par `platform` (`linux-x64`…), qui l'emporte |
| `url` | oui | `https://…`, ou un chemin dans le registre, sans `..` |
| `size`, `sha256` | oui | taille en octets (256 Mio au plus) et empreinte en minuscules |
| `dependencies`, `vcpkg` | non | comme dans `module.json` |
| `yanked` | non | `true` : version retirée |

Une clé inconnue est une erreur. Toutes les erreurs sont données d'un coup, avec leur place.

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
```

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

Code : `tools/engine-init-rs/src/index.rs` (format, vérifications) et `registry.rs` (registres, commandes). Tests :
`cargo test --manifest-path tools/Cargo.toml -p orosmo`.
