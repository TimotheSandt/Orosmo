//! Clé d'un auteur d'addons (MOD-07, A172) : `orosmo addon key`, et la signature que `orosmo addon pack` met dans l'archive.
//!
//! La signature (`signature.json`, à la racine de l'archive) couvre le nom, la version et le contenu de chaque fichier du module. Elle prouve
//! que deux versions viennent de la même personne, même si le registre est piraté : l'outil retient la clé dans `orosmo.lock` à la première
//! installation (`addon_set.rs`) et refuse ensuite une archive signée par une autre, ou par personne.

use std::fs;
use std::path::{Path, PathBuf};

use ring::rand::SystemRandom;
use ring::signature::{Ed25519KeyPair, KeyPair};
use serde_json::{Value, json};

use crate::addon_set::module_files;
use crate::index::{self, PublicKey, hex_decode, hex_encode};
use crate::install::sha256_hex;
use crate::manifest::Manifest;

pub const FILE: &str = "signature.json";
const KEY_FILE: &str = "author.key";
const USAGE: &str = "usage: orosmo addon key | key new";

pub fn key_path(home: &Path) -> PathBuf {
    home.join(KEY_FILE)
}

/// Clé de l'auteur sur cette machine. `None` : il n'en a pas créé.
pub fn load(home: &Path) -> Result<Option<Ed25519KeyPair>, String> {
    let path = key_path(home);
    let text = match fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(format!("cannot read {}: {e}", path.display())),
    };
    let secret = text.lines().find(|l| !l.starts_with('#')).and_then(|l| hex_decode(l.trim()));
    let pair = secret.and_then(|s| Ed25519KeyPair::from_pkcs8(&s).ok());
    pair.map(Some).ok_or_else(|| format!("{} is not an author key: put your copy of it back", path.display()))
}

pub fn public(pair: &Ed25519KeyPair) -> PublicKey {
    PublicKey::from_bytes(pair.public_key().as_ref().try_into().expect("32 octets"))
}

/// Jamais à la place d'une clé qui existe : la perdre, c'est ne plus pouvoir mettre ses addons à jour sans que les joueurs soient avertis.
fn create(home: &Path) -> Result<Ed25519KeyPair, String> {
    let path = key_path(home);
    let failed = |e: std::io::Error| format!("cannot create {}: {e}", path.display());
    let secret = Ed25519KeyPair::generate_pkcs8(&SystemRandom::new()).map_err(|_| "no random numbers from the system".to_string())?;
    fs::create_dir_all(home).map_err(failed)?;
    let mut options = fs::OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut options, 0o600);
    let text = format!("# Private key of an addon author (orosmo addon key). Keep it secret, and keep a copy.\n{}\n", hex_encode(secret.as_ref()));
    options.open(&path).and_then(|mut f| std::io::Write::write_all(&mut f, text.as_bytes())).map_err(failed)?;
    Ed25519KeyPair::from_pkcs8(secret.as_ref()).map_err(|e| e.to_string())
}

/// Texte signé : le module du dossier `root`, fichier par fichier.
fn signed_text(root: &Path, m: &Manifest) -> Result<String, String> {
    let mut out = format!("orosmo-addon-1\n{} {}\n", m.name, m.version);
    for rel in module_files(root, m)? {
        let data = fs::read(root.join(&rel)).map_err(|e| format!("cannot read {}: {e}", root.join(&rel).display()))?;
        out += &format!("{} {rel:?}\n", sha256_hex(&data));
    }
    Ok(out)
}

/// Contenu de `signature.json`.
pub fn sign(root: &Path, m: &Manifest, pair: &Ed25519KeyPair) -> Result<String, String> {
    let signature = hex_encode(pair.sign(signed_text(root, m)?.as_bytes()).as_ref());
    Ok(format!("{:#}\n", json!({"key": public(pair).to_text(), "signature": signature})))
}

/// Clé qui a signé le module de `root`. `None` : pas de signature. Fausse, c'est une erreur, jamais une absence.
pub fn verify(root: &Path, m: &Manifest) -> Result<Option<PublicKey>, String> {
    let path = root.join(FILE);
    if !path.exists() {
        return Ok(None);
    }
    let text = fs::read_to_string(&path).map_err(|e| format!("cannot be read: {e}"))?;
    let value: Value = serde_json::from_str(&text).map_err(|e| format!("not valid JSON: {e}"))?;
    let key = PublicKey::parse(value["key"].as_str().ok_or("no \"key\"")?)?;
    let signature = value["signature"].as_str().ok_or("no \"signature\"")?;
    index::verify_signature(FILE, signed_text(root, m)?.as_bytes(), signature.as_bytes(), &key)
        .map_err(|_| "does not match the files: the addon was changed after its author signed it".to_string())?;
    Ok(Some(key))
}

pub fn cmd_key(home: &Path, args: &[String]) -> Result<i32, String> {
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let path = key_path(home);
    match (args.as_slice(), load(home)?) {
        (["new"], Some(_)) => return Err(format!("{} exists already: nothing was changed", path.display())),
        (["new"], None) => {
            println!("{}", public(&create(home)?).to_text());
            println!("Private key: {}\nKeep a copy of this file, and never give it. `orosmo addon pack` now signs your addons.", path.display());
        }
        ([], Some(pair)) => println!("{}", public(&pair).to_text()),
        ([], None) => return Err("no author key here: `orosmo addon key new` creates one".to_string()),
        _ => return Err(USAGE.to_string()),
    }
    Ok(0)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::addon_set::tests::module;
    use crate::home::tests::temp_dir;

    #[test]
    fn a_key_is_created_once_and_signs_every_file() {
        let home = temp_dir("author-key");
        assert!(cmd_key(&home, &[]).is_err());
        assert_eq!(cmd_key(&home, &["new".to_string()]), Ok(0));
        assert!(cmd_key(&home, &["new".to_string()]).unwrap_err().contains("exists already"));
        #[cfg(unix)]
        assert_eq!(std::os::unix::fs::PermissionsExt::mode(&fs::metadata(key_path(&home)).unwrap().permissions()) & 0o777, 0o600);
        let pair = load(&home).unwrap().unwrap();

        let root = module(&home, "fog", "1.0.0", "");
        let m = crate::addon::check(&root).0.unwrap();
        assert_eq!(verify(&root, &m), Ok(None));
        fs::write(root.join(FILE), sign(&root, &m, &pair).unwrap()).unwrap();
        assert_eq!(verify(&root, &m), Ok(Some(public(&pair))));
        assert!(!crate::manifest::has_errors(&crate::addon::check(&root).1));
        // Un fichier changé, ajouté, ou un autre numéro de version : la signature ne vaut plus.
        fs::write(root.join("src/more.cpp"), "").unwrap();
        assert!(verify(&root, &m).unwrap_err().contains("changed after"));
        assert!(crate::addon::check(&root).1.iter().any(|p| p.place == FILE));
        fs::remove_file(root.join("src/more.cpp")).unwrap();
        let other = Manifest { version: semver::Version::new(9, 0, 0), ..m };
        assert!(verify(&root, &other).is_err());
        fs::write(key_path(&home), "# broken\nzz\n").unwrap();
        assert!(load(&home).err().unwrap().contains("not an author key"));
    }
}
