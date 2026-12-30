//! `orosmo registry …` : les registres d'addons connus de l'utilisateur (MOD-05). Un registre est un dossier ou une adresse `https://`
//! qui sert `index.json` et `index.json.sig` (`index.rs`). La liste est dans `$OROSMO_HOME/registries.json`, avec pour chaque registre la clé
//! publique qui signe son index et le dernier numéro de série vu.
//!
//! Aucun registre n'est livré avec l'outil tant que le registre officiel n'existe pas (M12 L7) : `registry list` est vide au départ.

use std::fs;
use std::path::Path;

use serde_json::{Map, Value, json};

use crate::index::{self, Index, PublicKey};
use crate::manifest;

const FILE: &str = "registries.json";
const SCHEMA: u64 = 1;
const USAGE: &str = "usage: orosmo registry add <name> <address> (--key ed25519:<hex> | --no-signature) [--default] [--no-check] | list [--json] | remove <name> | default <name> | default --none | check [name] [--archives] [--json]";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Registry {
    pub name: String,
    /// `https://…` sans identifiants, ou un dossier (chemin absolu).
    pub address: String,
    /// Clé qui signe l'index. Absente : registre déclaré sans signature, rien ne prouve que son index est celui de son auteur.
    pub key: Option<PublicKey>,
    /// Plus grand numéro de série vu : un index plus ancien est refusé.
    pub serial: u64,
}

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Config {
    pub registries: Vec<Registry>,
    /// Registre préféré quand un nom d'addon existe dans plusieurs. Sans lui, `registre/nom` est demandé.
    pub default: Option<String>,
}

// ── Fichier de configuration ──────────────────────────────────────────────────

pub fn load_config(home: &Path) -> Result<Config, String> {
    let path = home.join(FILE);
    let text = match fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Config::default()),
        Err(e) => return Err(format!("cannot read {}: {e}", path.display())),
    };
    parse_config(&text).map_err(|e| format!("{}: {e}", path.display()))
}

fn parse_config(text: &str) -> Result<Config, String> {
    let Value::Object(o) = serde_json::from_str::<Value>(text).map_err(|e| format!("not valid JSON: {e}"))? else {
        return Err("expected an object".to_string());
    };
    if let Some(key) = o.keys().find(|k| !["schema", "default", "registries"].contains(&k.as_str())) {
        return Err(format!("unknown key \"{key}\""));
    }
    match o.get("schema").and_then(Value::as_u64) {
        Some(SCHEMA) => {}
        Some(newer) if newer > SCHEMA => return Err("written by a newer orosmo: run `orosmo self-update`".to_string()),
        _ => return Err(format!("expected \"schema\": {SCHEMA}")),
    }
    let mut config = Config::default();
    for (i, item) in o.get("registries").and_then(Value::as_array).ok_or("expected a \"registries\" array")?.iter().enumerate() {
        let at = format!("registries[{i}]");
        let Value::Object(r) = item else { return Err(format!("{at}: expected an object")) };
        if let Some(key) = r.keys().find(|k| !["name", "address", "key", "serial"].contains(&k.as_str())) {
            return Err(format!("{at}: unknown key \"{key}\""));
        }
        let text = |key: &str| r.get(key).and_then(Value::as_str).map(str::to_string).ok_or_else(|| format!("{at}.{key}: expected a string"));
        let name = text("name")?;
        manifest::valid_name(&name).map_err(|e| format!("{at}.name: {e}"))?;
        if config.registries.iter().any(|x| x.name == name) {
            return Err(format!("{at}: \"{name}\" is listed twice"));
        }
        let key = match r.get("key") {
            Some(Value::Null) | None => None,
            Some(Value::String(k)) => Some(PublicKey::parse(k).map_err(|e| format!("{at}.key: {e}"))?),
            Some(_) => return Err(format!("{at}.key: expected a string or null")),
        };
        let serial = r.get("serial").and_then(Value::as_u64).ok_or_else(|| format!("{at}.serial: expected a whole number"))?;
        config.registries.push(Registry { name, address: text("address")?, key, serial });
    }
    config.default = match o.get("default") {
        Some(Value::Null) | None => None,
        Some(Value::String(d)) if config.registries.iter().any(|r| &r.name == d) => Some(d.clone()),
        Some(Value::String(d)) => return Err(format!("default: no registry named \"{d}\"")),
        Some(_) => return Err("default: expected a string or null".to_string()),
    };
    Ok(config)
}

fn config_json(config: &Config) -> Value {
    json!({
        "schema": SCHEMA,
        "default": config.default,
        "registries": config.registries.iter().map(|r| json!({
            "name": r.name, "address": r.address, "key": r.key.as_ref().map(PublicKey::to_text), "serial": r.serial,
        })).collect::<Vec<_>>(),
    })
}

/// Écrit dans un fichier voisin puis renomme : une panne en route laisse l'ancienne liste intacte.
pub fn save_config(home: &Path, config: &Config) -> Result<(), String> {
    fs::create_dir_all(home).map_err(|e| format!("cannot create {}: {e}", home.display()))?;
    let text = serde_json::to_string_pretty(&config_json(config)).map_err(|e| e.to_string())? + "\n";
    let tmp = home.join(format!("{FILE}.tmp{}", std::process::id()));
    fs::write(&tmp, text).map_err(|e| format!("cannot write {}: {e}", tmp.display()))?;
    fs::rename(&tmp, home.join(FILE)).map_err(|e| {
        let _ = fs::remove_file(&tmp);
        format!("cannot replace {}: {e}", home.join(FILE).display())
    })
}

// ── Adresse ───────────────────────────────────────────────────────────────────

/// `https://hôte/chemin` sans identifiants ni paramètres, ou un dossier existant (rendu absolu).
fn normalize_address(address: &str) -> Result<String, String> {
    if index::is_https(address) {
        let host = address["https://".len()..].split('/').next().unwrap_or("");
        if host.is_empty() || host.contains('@') || address.contains(['?', '#']) || address.chars().any(|c| c.is_whitespace() || c.is_control()) {
            return Err(format!("\"{address}\": expected https://host/path, without a user name, a password, or parameters"));
        }
        return Ok(address.trim_end_matches('/').to_string());
    }
    if address.contains("://") {
        return Err(format!("\"{address}\": only https:// addresses are accepted, or a folder on this machine"));
    }
    let path = std::path::absolute(address).map_err(|e| format!("\"{address}\": {e}"))?;
    if !path.is_dir() {
        return Err(format!("\"{address}\": not a folder (give an https:// address, or a folder that holds {})", index::INDEX_FILE));
    }
    Ok(path.to_string_lossy().into_owned())
}

// ── Commandes ─────────────────────────────────────────────────────────────────

pub fn cmd_registry(args: &[String]) -> Result<i32, String> {
    let (code, output) = run(&crate::orosmo_home()?, args)?;
    print!("{output}");
    Ok(code)
}

/// Code de sortie et texte à afficher. Les avertissements vont sur la sortie d'erreur.
fn run(home: &Path, args: &[String]) -> Result<(i32, String), String> {
    let Some((command, rest)) = args.split_first() else { return Err(USAGE.to_string()) };
    let mut args = rest.to_vec();
    let json_mode = crate::take_flag(&mut args, "--json");
    if json_mode && !["list", "check"].contains(&command.as_str()) {
        return Err(format!("--json does not apply to registry {command}"));
    }
    match command.as_str() {
        "add" => add(home, args).map(|t| (0, t)),
        "list" => {
            crate::reject_unknown_options(&args, "registry list")?;
            expect_none(&args, "list")?;
            Ok((0, list(&load_config(home)?, json_mode)))
        }
        "remove" => remove(home, &args).map(|t| (0, t)),
        "default" => set_default(home, args).map(|t| (0, t)),
        "check" => check(home, args, json_mode),
        other => Err(format!("unknown registry command: {other}\n{USAGE}")),
    }
}

fn expect_none(args: &[String], command: &str) -> Result<(), String> {
    if args.is_empty() { Ok(()) } else { Err(format!("registry {command} takes no argument\n{USAGE}")) }
}

fn add(home: &Path, mut args: Vec<String>) -> Result<String, String> {
    let key = crate::take_value(&mut args, "--key", "a key like ed25519:<64 hexadecimal digits>")?;
    let unsigned = crate::take_flag(&mut args, "--no-signature");
    let make_default = crate::take_flag(&mut args, "--default");
    let no_check = crate::take_flag(&mut args, "--no-check");
    crate::reject_unknown_options(&args, "registry add")?;
    let [name, address] = args.as_slice() else { return Err(USAGE.to_string()) };
    manifest::valid_name(name).map_err(|e| format!("registry name {e}"))?;
    let key = match (key, unsigned) {
        (Some(k), false) => Some(PublicKey::parse(&k)?),
        (None, true) => None,
        (None, false) => return Err("a registry needs the public key that signs its index (--key ed25519:<hex>), or --no-signature to accept it without a signature (not recommended)".to_string()),
        (Some(_), true) => return Err("--key and --no-signature exclude each other".to_string()),
    };
    let address = normalize_address(address)?;
    let mut config = load_config(home)?;
    if let Some(same) = config.registries.iter().find(|r| &r.name == name || r.address == address) {
        return Err(format!("registry \"{}\" ({}) is already known: `orosmo registry remove {}` first", same.name, same.address, same.name));
    }
    let mut serial = 0;
    let mut summary = String::new();
    if !no_check {
        let loaded = index::load(&address, key.as_ref()).map_err(|e| format!("{address}: {e}\nthe registry was not added (--no-check adds it without looking)"))?;
        serial = loaded.index.serial;
        summary = format!(" (serial {serial}, {} addons)", loaded.index.addons.len());
    }
    if key.is_none() {
        eprintln!("warning: registry \"{name}\" has no signature: nothing proves its index is its author's; an addon is code that runs with all the rights of your game");
    }
    config.registries.push(Registry { name: name.clone(), address, key, serial });
    if make_default {
        config.default = Some(name.clone());
    }
    save_config(home, &config)?;
    Ok(format!("registry {name} added{summary}{}\n", if make_default { ", default" } else { "" }))
}

fn remove(home: &Path, args: &[String]) -> Result<String, String> {
    crate::reject_unknown_options(args, "registry remove")?;
    let [name] = args else { return Err(USAGE.to_string()) };
    let mut config = load_config(home)?;
    let before = config.registries.len();
    config.registries.retain(|r| &r.name != name);
    if config.registries.len() == before {
        return Err(format!("no registry named \"{name}\" (orosmo registry list)"));
    }
    if config.default.as_ref() == Some(name) {
        config.default = None;
    }
    save_config(home, &config)?;
    Ok(format!("registry {name} removed (the addons already installed stay in their projects)\n"))
}

fn set_default(home: &Path, mut args: Vec<String>) -> Result<String, String> {
    let none = crate::take_flag(&mut args, "--none");
    crate::reject_unknown_options(&args, "registry default")?;
    let mut config = load_config(home)?;
    match (none, args.as_slice()) {
        (true, []) => config.default = None,
        (false, [name]) if config.registries.iter().any(|r| &r.name == name) => config.default = Some(name.clone()),
        (false, [name]) => return Err(format!("no registry named \"{name}\" (orosmo registry list)")),
        _ => return Err(USAGE.to_string()),
    }
    save_config(home, &config)?;
    Ok(match &config.default {
        Some(name) => format!("default registry: {name}\n"),
        None => "no default registry: a name found in several registries must be written registry/name\n".to_string(),
    })
}

fn list(config: &Config, json_mode: bool) -> String {
    if json_mode {
        let list: Vec<_> = config
            .registries
            .iter()
            .map(|r| json!({"name": r.name, "address": r.address, "signed": r.key.is_some(), "key": r.key.as_ref().map(PublicKey::to_text), "default": config.default.as_ref() == Some(&r.name), "serial": r.serial}))
            .collect();
        return serde_json::to_string_pretty(&json!({"registries": list})).unwrap_or_default() + "\n";
    }
    if config.registries.is_empty() {
        return "no registry (orosmo registry add <name> <address> --key ed25519:<hex>)\n".to_string();
    }
    let width = config.registries.iter().map(|r| r.name.len()).max().unwrap_or(0);
    let mut out = String::new();
    for r in &config.registries {
        let mark = if config.default.as_ref() == Some(&r.name) { '*' } else { ' ' };
        let signature = r.key.as_ref().map_or_else(|| "NOT SIGNED".to_string(), PublicKey::to_text);
        out += &format!("{mark} {:width$}  {}  {signature}  serial {}\n", r.name, r.address, r.serial);
    }
    out + "* : default registry\n"
}

// ── Vérification ──────────────────────────────────────────────────────────────

struct Summary {
    /// Nom que le registre se donne, à côté de celui choisi par l'utilisateur.
    index_name: String,
    serial: u64,
    updated: String,
    addons: usize,
    versions: usize,
    yanked: usize,
    signed: bool,
    archives: Option<usize>,
}

/// Le numéro de série ne recule jamais : un index plus ancien que le dernier vu est refusé, il pourrait être un vieil index rejoué.
fn check_serial(registry: &Registry, index: &Index) -> Result<(), String> {
    if index.serial < registry.serial {
        return Err(format!(
            "the index has serial {}, older than the {} already seen from this registry: refused (an old index replayed, or a registry that went back)",
            index.serial, registry.serial
        ));
    }
    Ok(())
}

/// `seen` reçoit la série dès que l'index est vérifié : une archive fausse ne doit pas la faire oublier.
fn check_one(registry: &Registry, archives: bool, seen: &mut Option<u64>) -> Result<Summary, String> {
    let loaded = index::load(&registry.address, registry.key.as_ref())?;
    check_serial(registry, &loaded.index)?;
    *seen = Some(loaded.index.serial);
    let index = loaded.index;
    let all: Vec<_> = index.addons.iter().flat_map(|(name, a)| a.versions.iter().map(move |v| (name, v))).collect();
    let mut checked = None;
    if archives {
        let mut problems = Vec::new();
        let mut count = 0;
        for (name, version) in &all {
            for archive in &version.archives {
                count += 1;
                if let Err(e) = index::fetch_archive(&registry.address, archive) {
                    problems.push(format!("  {name} {}: {e}", version.version));
                }
            }
        }
        if !problems.is_empty() {
            return Err(format!("{} of {count} archives are not what the index says:\n{}", problems.len(), problems.join("\n")));
        }
        checked = Some(count);
    }
    Ok(Summary {
        index_name: index.name.clone(),
        serial: index.serial,
        updated: index.updated.clone(),
        addons: index.addons.len(),
        versions: all.len(),
        yanked: all.iter().filter(|(_, v)| v.yanked).count(),
        signed: loaded.signed,
        archives: checked,
    })
}

/// Retient les séries vues. La liste est relue : les téléchargements ont pu durer, et une autre commande l'a peut-être changée. Le
/// fichier n'est réécrit que si une série avance.
fn remember_serials(home: &Path, serials: &[(Registry, u64)]) -> Result<(), String> {
    let mut config = load_config(home)?;
    let mut advanced = false;
    for (checked, serial) in serials {
        let same = |r: &&mut Registry| r.name == checked.name && r.address == checked.address && r.key == checked.key;
        if let Some(r) = config.registries.iter_mut().find(same).filter(|r| r.serial < *serial) {
            r.serial = *serial;
            advanced = true;
        }
    }
    if advanced { save_config(home, &config) } else { Ok(()) }
}

fn check(home: &Path, mut args: Vec<String>, json_mode: bool) -> Result<(i32, String), String> {
    let archives = crate::take_flag(&mut args, "--archives");
    crate::reject_unknown_options(&args, "registry check")?;
    let config = load_config(home)?;
    let names: Vec<String> = match args.as_slice() {
        [] if config.registries.is_empty() => return Err("no registry (orosmo registry add <name> <address> --key ed25519:<hex>)".to_string()),
        [] => config.registries.iter().map(|r| r.name.clone()).collect(),
        [name] if config.registries.iter().any(|r| &r.name == name) => vec![name.clone()],
        [name] => return Err(format!("no registry named \"{name}\" (orosmo registry list)")),
        _ => return Err(USAGE.to_string()),
    };
    let mut failed = false;
    let mut serials = Vec::new();
    let mut out = String::new();
    let mut report = Vec::new();
    for name in names {
        let Some(position) = config.registries.iter().position(|r| r.name == name) else { continue };
        let registry = config.registries[position].clone();
        let mut seen = None;
        let result = check_one(&registry, archives, &mut seen);
        serials.extend(seen.map(|serial| (registry, serial)));
        match result {
            Ok(s) => {
                out += &format!(
                    "{name}: ok, index \"{}\", serial {}, updated {}, {} addons, {} versions ({} withdrawn), {}{}\n",
                    s.index_name, s.serial, s.updated, s.addons, s.versions, s.yanked,
                    if s.signed { "signature verified" } else { "NOT SIGNED: nothing proves the index is its author's" },
                    s.archives.map_or(String::new(), |n| format!(", {n} archives verified")),
                );
                report.push(json!({"name": name, "ok": true, "indexName": s.index_name, "serial": s.serial, "updated": s.updated, "addons": s.addons, "versions": s.versions, "yanked": s.yanked, "signed": s.signed, "archivesChecked": s.archives, "error": Value::Null}));
            }
            Err(e) => {
                failed = true;
                out += &format!("{name}: FAILED: {e}\n");
                report.push(json!({"name": name, "ok": false, "error": e}));
            }
        }
    }
    // Un dossier en lecture seule ne doit pas cacher le rapport : le numéro de série vu n'est pas retenu, et c'est dit.
    if let Err(e) = remember_serials(home, &serials) {
        eprintln!("warning: the serials seen are not remembered: {e}");
    }
    if json_mode {
        let o: Map<String, Value> = [("registries".to_string(), Value::Array(report))].into_iter().collect();
        out = serde_json::to_string_pretty(&Value::Object(o)).unwrap_or_default() + "\n";
    }
    Ok((i32::from(failed), out))
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use crate::home::tests::temp_dir;
    use crate::index::tests::{index_text, key_pair, public_key, sign};

    fn say(home: &Path, words: &str) -> Result<(i32, String), String> {
        run(home, &words.split_whitespace().map(str::to_string).collect::<Vec<_>>())
    }

    /// Dossier de registre : `index.json` signé, avec les archives que l'index annonce.
    struct Folder {
        dir: PathBuf,
        pair: ring::signature::Ed25519KeyPair,
    }

    impl Folder {
        fn new(name: &str, seed: u8, serial: u64) -> Self {
            let folder = Self { dir: temp_dir(name), pair: key_pair(seed) };
            folder.publish(serial);
            folder
        }

        fn publish(&self, serial: u64) {
            index::tests::write_archives(&self.dir);
            self.write(&index_text(serial));
        }

        fn write(&self, text: &str) {
            fs::write(self.dir.join(index::INDEX_FILE), text).unwrap();
            fs::write(self.dir.join(index::SIGNATURE_FILE), sign(&self.pair, text.as_bytes())).unwrap();
        }

        fn address(&self) -> String {
            self.dir.to_string_lossy().into_owned()
        }

        fn key(&self) -> String {
            public_key(&self.pair).to_text()
        }
    }

    #[test]
    fn a_registry_is_added_listed_made_default_and_removed() {
        let home = temp_dir("registry-home");
        assert!(say(&home, "list").unwrap().1.contains("no registry"));
        let folder = Folder::new("registry-a", 1, 5);
        let added = say(&home, &format!("add local {} --key {} --default", folder.address(), folder.key())).unwrap().1;
        assert!(added.contains("serial 5") && added.contains("2 addons") && added.contains("default"), "{added}");
        let config = load_config(&home).unwrap();
        assert_eq!(config.default.as_deref(), Some("local"));
        assert_eq!((config.registries[0].serial, config.registries[0].key.is_some()), (5, true));
        let listed = say(&home, "list").unwrap().1;
        assert!(listed.starts_with("* local ") && listed.contains(&folder.key()), "{listed}");
        let json: Value = serde_json::from_str(&say(&home, "list --json").unwrap().1).unwrap();
        assert_eq!(json["registries"][0]["default"], true);
        assert_eq!(json["registries"][0]["signed"], true);

        let second = Folder::new("registry-b", 2, 1);
        say(&home, &format!("add other {} --key {}", second.address(), second.key())).unwrap();
        assert!(say(&home, "default other").unwrap().1.contains("other"));
        assert!(say(&home, "default nowhere").is_err());
        assert!(say(&home, "default --none").unwrap().1.contains("no default"));
        say(&home, "default local").unwrap();
        assert!(say(&home, "remove local").unwrap().1.contains("removed"));
        assert_eq!(load_config(&home).unwrap().default, None, "retirer le registre par défaut retire le défaut");
        assert!(say(&home, "remove local").is_err());
        assert_eq!(load_config(&home).unwrap().registries.len(), 1);
    }

    #[test]
    fn adding_refuses_a_missing_key_a_wrong_key_a_bad_name_a_duplicate_and_a_bad_address() {
        let home = temp_dir("registry-refusals");
        let folder = Folder::new("registry-refuse", 1, 2);
        let (address, key) = (folder.address(), folder.key());
        assert!(say(&home, &format!("add local {address}")).unwrap_err().contains("public key"));
        assert!(say(&home, &format!("add local {address} --key {key} --no-signature")).unwrap_err().contains("exclude each other"));
        let wrong = public_key(&key_pair(9)).to_text();
        assert!(say(&home, &format!("add local {address} --key {wrong}")).unwrap_err().contains("not added"), "une mauvaise clé ne donne pas un registre");
        assert!(say(&home, &format!("add Local {address} --key {key}")).is_err());
        assert!(say(&home, &format!("add orosmo {address} --key {key}")).is_err(), "« orosmo » est réservé");
        assert!(say(&home, &format!("add local {address} --key nonsense")).is_err());
        assert!(say(&home, &format!("add local http://example.org/r --key {key}")).unwrap_err().contains("https"));
        assert!(say(&home, &format!("add local https://user:pw@example.org/r --key {key}")).is_err());
        assert!(say(&home, &format!("add local https://example.org/r?x=1 --key {key}")).is_err());
        assert!(say(&home, &format!("add local {}/missing --key {key}", address)).unwrap_err().contains("not a folder"));
        assert_eq!(load_config(&home).unwrap(), Config::default(), "aucun essai raté ne laisse de trace");
        say(&home, &format!("add local {address} --key {key}")).unwrap();
        assert!(say(&home, &format!("add again {address} --key {key}")).unwrap_err().contains("already known"));
        assert!(say(&home, &format!("add local {}/x --key {key} --no-check", address)).is_err());
    }

    #[test]
    fn an_unsigned_registry_is_possible_but_always_called_unsigned() {
        let home = temp_dir("registry-unsigned");
        let folder = Folder::new("registry-unsigned-dir", 1, 3);
        fs::remove_file(folder.dir.join(index::SIGNATURE_FILE)).unwrap();
        say(&home, &format!("add open {} --no-signature", folder.address())).unwrap();
        assert!(say(&home, "list").unwrap().1.contains("NOT SIGNED"));
        let report = say(&home, "check").unwrap().1;
        assert!(report.contains("NOT SIGNED") && !report.contains("signature verified"), "{report}");
    }

    #[test]
    fn check_reports_even_when_the_serial_cannot_be_written() {
        let home = temp_dir("registry-readonly");
        let folder = Folder::new("registry-readonly-index", 5, 7);
        assert_eq!(say(&home, &format!("add local {} --key {}", folder.address(), folder.key())).unwrap().0, 0);
        folder.publish(8);
        // Un dossier à la place du fichier temporaire : l'écriture échoue, même pour root.
        let blocker = home.join(format!("{FILE}.tmp{}", std::process::id()));
        fs::create_dir(&blocker).unwrap();
        let blocked = say(&home, "check").unwrap();
        assert!(blocked.0 == 0 && blocked.1.contains("serial 8"), "{}", blocked.1);
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 7);
        fs::remove_dir(&blocker).unwrap();
        assert_eq!(say(&home, "check").unwrap().0, 0);
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 8);
    }

    #[test]
    fn a_wrong_archive_does_not_hide_the_serial_seen() {
        let home = temp_dir("registry-serial");
        let folder = Folder::new("registry-serial-index", 6, 10);
        say(&home, &format!("add local {} --key {}", folder.address(), folder.key())).unwrap();
        folder.publish(11);
        for entry in fs::read_dir(folder.dir.join("archives")).unwrap() {
            fs::write(entry.unwrap().path(), b"changed").unwrap();
        }
        assert_eq!(say(&home, "check --archives").unwrap().0, 1);
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 11);
        folder.publish(10);
        assert_eq!(say(&home, "check").unwrap().0, 1, "l'ancien index est refusé");
    }

    #[test]
    fn a_serial_is_kept_only_for_the_registry_that_was_checked() {
        let home = temp_dir("registry-race");
        let folder = Folder::new("registry-race-index", 7, 5);
        say(&home, &format!("add local {} --key {}", folder.address(), folder.key())).unwrap();
        let checked = load_config(&home).unwrap().registries[0].clone();
        // Pendant le contrôle : une autre commande voit la série 12.
        remember_serials(&home, &[(checked.clone(), 12)]).unwrap();
        remember_serials(&home, &[(checked.clone(), 11)]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 12, "elle ne recule pas");
        let other = Registry { address: "https://example.org/other".to_string(), ..checked };
        remember_serials(&home, &[(other, 99)]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 12);
    }

    #[test]
    fn check_refuses_a_changed_index_a_wrong_signature_and_a_serial_that_goes_back() {
        let home = temp_dir("registry-check");
        let folder = Folder::new("registry-check-dir", 1, 10);
        say(&home, &format!("add local {} --key {}", folder.address(), folder.key())).unwrap();
        let ok = say(&home, "check --archives").unwrap();
        assert_eq!(ok.0, 0, "{}", ok.1);
        assert!(ok.1.contains("signature verified") && ok.1.contains("4 archives verified") && ok.1.contains("(1 withdrawn)"), "{}", ok.1);

        // Un index plus récent : accepté, le numéro de série avance.
        folder.publish(11);
        assert_eq!(say(&home, "check").unwrap().0, 0);
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 11);

        // Le même index rejoué après un plus récent : refusé, même avec une signature valide.
        folder.publish(9);
        let replay = say(&home, "check").unwrap();
        assert_eq!(replay.0, 1);
        assert!(replay.1.contains("older than the 11") && replay.1.contains("refused"), "{}", replay.1);
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 11, "le numéro de série vu ne recule pas");

        // Un octet changé dans l'index, signature inchangée : refusé avant toute lecture.
        folder.publish(12);
        let text = fs::read_to_string(folder.dir.join(index::INDEX_FILE)).unwrap();
        let altered_text = text.replacen("Grain of a film.", "Grain of a film!", 1);
        assert_ne!(altered_text, text, "l'altération doit changer l'index");
        fs::write(folder.dir.join(index::INDEX_FILE), altered_text).unwrap();
        let altered = say(&home, "check").unwrap();
        assert!(altered.0 == 1 && altered.1.contains("does not match the key"), "{}", altered.1);
        let json: Value = serde_json::from_str(&say(&home, "check --json").unwrap().1).unwrap();
        assert_eq!(json["registries"][0]["ok"], false);

        // Index signé par une autre clé : refusé.
        let stranger = Folder { dir: folder.dir.clone(), pair: key_pair(3) };
        stranger.publish(13);
        assert!(say(&home, "check").unwrap().1.contains("FAILED"));
        assert!(say(&home, "check nowhere").is_err());
    }

    #[test]
    fn check_archives_finds_an_archive_that_is_not_what_the_index_says() {
        let home = temp_dir("registry-archives");
        let folder = Folder::new("registry-archives-dir", 1, 1);
        say(&home, &format!("add local {} --key {}", folder.address(), folder.key())).unwrap();
        assert_eq!(say(&home, "check --archives").unwrap().0, 0, "les archives de l'index de test sont les bonnes");

        // Un octet de plus dans une archive : l'index est valide, l'archive n'est plus la sienne.
        fs::write(folder.dir.join("archives/noise-1.0.0.zip"), b"noise 2").unwrap();
        let changed = say(&home, "check --archives").unwrap();
        assert_eq!(changed.0, 1);
        assert!(changed.1.contains("noise 1.0.0") && changed.1.contains("fingerprint mismatch"), "{}", changed.1);
        assert!(changed.1.contains("1 of 4 archives"), "{}", changed.1);

        // Une archive absente, une autre trop longue : toutes sont signalées d'un coup.
        fs::remove_file(folder.dir.join("archives/film-grain-0.9.0.zip")).unwrap();
        fs::write(folder.dir.join("archives/film-grain-1.0.0.zip"), b"film grain one, and more").unwrap();
        let worse = say(&home, "check --archives").unwrap().1;
        // Trop longue : la lecture s'arrête à la taille annoncée, le reste n'est jamais lu.
        assert!(worse.contains("3 of 4 archives") && worse.contains("cannot read") && worse.contains("more than 14 bytes, refused"), "{worse}");
        assert_eq!(say(&home, "check").unwrap().0, 0, "sans --archives, seul l'index est lu");
    }

    #[test]
    fn the_configuration_file_is_strict_and_written_atomically() {
        let home = temp_dir("registry-config");
        let key = public_key(&key_pair(1)).to_text();
        let ok = format!(r#"{{"schema": 1, "default": "aa", "registries": [{{"name": "aa", "address": "/r", "key": "{key}", "serial": 3}}]}}"#);
        assert!(parse_config(&ok).is_ok());
        for (bad, why) in [
            (ok.replace("\"schema\": 1", "\"schema\": 2"), "self-update"),
            (ok.replace("\"serial\": 3", "\"serial\": 3, \"extra\": 1"), "unknown key"),
            (ok.replace("\"default\": \"aa\"", "\"default\": \"bb\""), "no registry named"),
            (ok.replace("\"name\": \"aa\"", "\"name\": \"AA\""), "name"),
            (ok.replace(&key, "ed25519:zz"), "key"),
            ("[]".to_string(), "expected an object"),
        ] {
            assert!(parse_config(&bad).unwrap_err().contains(why), "{why}: {bad}");
        }
        let config = parse_config(&ok).unwrap();
        save_config(&home, &config).unwrap();
        assert_eq!(load_config(&home).unwrap(), config);
        assert!(fs::read_dir(&home).unwrap().all(|e| !e.unwrap().file_name().to_string_lossy().contains(".tmp")), "pas de fichier temporaire oublié");
        fs::write(home.join(FILE), "{").unwrap();
        assert!(load_config(&home).unwrap_err().contains("registries.json"));
    }

    #[test]
    fn usage_errors_are_clear() {
        let home = temp_dir("registry-usage");
        assert!(say(&home, "").is_err());
        assert!(say(&home, "frobnicate").unwrap_err().contains("unknown registry command"));
        assert!(say(&home, "remove").is_err());
        assert!(say(&home, "list extra").is_err());
        assert!(say(&home, "add a b --json").unwrap_err().contains("does not apply"));
        assert!(say(&home, "check").unwrap_err().contains("no registry"));
    }
}
