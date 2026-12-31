//! `orosmo registry …` : les registres d'addons connus de l'utilisateur (MOD-05). Un registre est un dossier ou une adresse `https://`
//! qui sert `index.json` et `index.json.sig` (`index.rs`). La liste est dans `$OROSMO_HOME/registries.json`, avec pour chaque registre la clé
//! publique qui signe son index et le dernier numéro de série vu.
//!
//! Le registre officiel est connu d'office (`OFFICIAL`) : `orosmo addon add <nom>` marche sans rien ajouter. Il se retire et se remet.
//!
//! Changement de domaine : l'index signé annonce la nouvelle adresse (`moved_to`). L'outil retient les deux et les lit toutes les deux à
//! chaque fois (`open`), puis oublie l'ancienne quand la nouvelle a fait ses preuves. La clé ne change pas : celui qui reprend un ancien
//! domaine ne peut donc envoyer personne ailleurs.

use std::fs;
use std::path::Path;
use std::time::{SystemTime, UNIX_EPOCH};

use serde_json::{Map, Value, json};

use crate::index::{self, Index, Loaded, PublicKey, Trust};
use crate::manifest;

const FILE: &str = "registries.json";
const SCHEMA: u64 = 1;
/// Nom du registre officiel, réservé.
pub const OFFICIAL_NAME: &str = "official";
/// Adresse et clé publique du registre officiel, données à la compilation par `OROSMO_REGISTRY` et `OROSMO_REGISTRY_KEY` (variables du
/// dépôt GitHub, lues par `build-engine.yml`) : changer de domaine ne demande aucun changement de code. Absentes ou vides : aucun registre
/// officiel (G1525). Une version de l'outil qui donne une autre adresse la fait essayer à côté de celle que l'utilisateur a déjà, comme un
/// déménagement annoncé.
/// Les tests n'en ont aucun, quelles que soient ces variables.
const OFFICIAL: Option<(&str, &str)> = if cfg!(test) { None } else { official(option_env!("OROSMO_REGISTRY"), option_env!("OROSMO_REGISTRY_KEY")) };

/// Une valeur fausse arrête la compilation : elle bloquerait chaque commande chez tous les utilisateurs.
const fn official(address: Option<&'static str>, key: Option<&'static str>) -> Option<(&'static str, &'static str)> {
    let (address, key) = match (address, key) {
        (Some(a), Some(k)) => (a, k),
        (Some(a), None) => (a, ""),
        (None, Some(k)) => ("", k),
        (None, None) => return None,
    };
    if address.is_empty() && key.is_empty() {
        return None;
    }
    let (a, k) = (address.as_bytes(), key.as_bytes());
    // Comme `index::base_address`, en plus strict : ni identifiants, ni paramètres, ni rien d'autre qu'une adresse simple.
    let mut plain = starts_with(a, b"https://") && a.len() > 8 && a[8].is_ascii_alphanumeric() && a[a.len() - 1] != b'/';
    let mut j = 8;
    while j < a.len() {
        plain = plain && (a[j].is_ascii_alphanumeric() || matches!(a[j], b'.' | b'-' | b'/' | b':' | b'_' | b'~'));
        j += 1;
    }
    assert!(plain, "OROSMO_REGISTRY: expected https://host/registry, without a final /");
    assert!(starts_with(k, b"ed25519:") && k.len() == 72, "OROSMO_REGISTRY_KEY: expected ed25519:<64 hexadecimal digits>");
    let mut i = 8;
    while i < k.len() {
        assert!(k[i].is_ascii_digit() || (k[i] >= b'a' && k[i] <= b'f'), "OROSMO_REGISTRY_KEY: expected ed25519:<64 hexadecimal digits>");
        i += 1;
    }
    Some((address, key))
}

const fn starts_with(text: &[u8], start: &[u8]) -> bool {
    let mut i = 0;
    while i < start.len() {
        if i >= text.len() || text[i] != start[i] {
            return false;
        }
        i += 1;
    }
    true
}

pub const NO_REGISTRY: &str = "no registry (orosmo registry add <name> <address> --key ed25519:<hex>)";

const DAY: u64 = 24 * 60 * 60;
/// La nouvelle adresse marche depuis ce temps, sans échec vu : l'ancienne est oubliée.
const TRUSTED_AFTER: u64 = 30 * DAY;
/// L'ancienne ne répond plus depuis ce temps, alors que la nouvelle marche : oubliée aussi. Pas dès le premier échec, qui peut être une panne.
const GONE_AFTER: u64 = 7 * DAY;

const USAGE: &str = "usage: orosmo registry add <name> <address> (--key ed25519:<hex> | --no-signature) [--default] [--no-check] | add official | list [--json] | remove <name> | default <name> | default --none | check [name] [--archives] [--json]";

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Registry {
    pub name: String,
    /// `https://…` sans identifiants, ou un dossier (chemin absolu).
    pub address: String,
    /// Clé qui signe l'index. Absente : registre déclaré sans signature, rien ne prouve que son index est celui de son auteur.
    pub key: Option<PublicKey>,
    /// Plus grand numéro de série vu : un index plus ancien est refusé.
    pub serial: u64,
    /// Le même, pour la liste de confiance. 0 : jamais vue ; une fois vue, elle ne peut plus manquer.
    pub trust_serial: u64,
    /// Clé du serveur donnée par la liste de confiance. `serial` compte pour elle : avec une nouvelle clé, il repart.
    pub index_key: Option<PublicKey>,
    /// Changement d'adresse en cours.
    pub moving: Option<Moving>,
    /// Adresses quittées : `orosmo.lock` d'un jeu peut encore en nommer une.
    pub former: Vec<String>,
    /// Registre officiel : adresse que l'outil donnait la dernière fois, pour voir qu'une nouvelle version en donne une autre.
    pub builtin: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Moving {
    pub address: String,
    /// Secondes depuis 1970. Première réponse valable de la nouvelle adresse depuis son dernier échec.
    pub working_since: Option<u64>,
    /// Premier échec de l'ancienne depuis sa dernière réponse valable.
    pub old_down_since: Option<u64>,
}

impl Registry {
    pub fn new(name: &str, address: String, key: Option<PublicKey>) -> Self {
        Registry { name: name.to_string(), address, key, serial: 0, trust_serial: 0, index_key: None, moving: None, former: Vec::new(), builtin: None }
    }

    /// Clé qui signe l'index : celle du serveur, sinon celle du registre.
    fn signer(&self) -> Option<&PublicKey> {
        self.index_key.as_ref().or(self.key.as_ref())
    }

    /// Retient ce que `seen` a vu de plus récent. Sous la même clé, aucune des deux séries ne recule ; avec une autre, celle de l'index
    /// suit la clé donnée par la liste de confiance la plus récente.
    fn keep_newest(&mut self, seen: &Registry) {
        if self.signer() == seen.signer() {
            self.serial = self.serial.max(seen.serial);
        } else if seen.trust_serial > self.trust_serial {
            self.serial = seen.serial;
        }
        if seen.trust_serial > self.trust_serial {
            self.trust_serial = seen.trust_serial;
            self.index_key = seen.index_key.clone();
        }
    }

    pub fn has_address(&self, address: &str) -> bool {
        self.address == address || self.moving.as_ref().is_some_and(|m| m.address == address) || self.former.iter().any(|f| f == address)
    }
}

#[derive(Debug, Default, Clone, PartialEq, Eq)]
pub struct Config {
    pub registries: Vec<Registry>,
    /// Registre préféré quand un nom d'addon existe dans plusieurs. Sans lui, `registre/nom` est demandé.
    pub default: Option<String>,
    /// L'utilisateur n'en veut aucun (`default --none`) ; sinon le registre officiel est préféré.
    pub no_default: bool,
    /// Registre officiel retiré par l'utilisateur.
    pub official_off: bool,
}

// ── Fichier de configuration ──────────────────────────────────────────────────

pub fn load_config(home: &Path) -> Result<Config, String> {
    let mut config = read_config(home)?;
    if let Some((address, key)) = OFFICIAL {
        with_official(&mut config, address, &PublicKey::parse(key)?);
    }
    Ok(config)
}

/// Ajoute le registre officiel de l'outil, ou suit la nouvelle adresse qu'il donne.
fn with_official(config: &mut Config, address: &str, key: &PublicKey) {
    if config.official_off {
        return;
    }
    match config.registries.iter_mut().find(|r| r.name == OFFICIAL_NAME) {
        None => config.registries.insert(0, Registry { builtin: Some(address.to_string()), ..Registry::new(OFFICIAL_NAME, address.to_string(), Some(key.clone())) }),
        // Inconnue aussi quand un essai a été annulé (nouvelle adresse pas encore en ligne) : elle est essayée de nouveau.
        Some(r) if r.builtin.as_deref() != Some(address) || !r.has_address(address) => {
            r.builtin = Some(address.to_string());
            r.key = Some(key.clone());
            // Déjà quittée : c'est l'outil qui est resté ancien.
            if r.address != address && !r.former.iter().any(|f| f == address) {
                r.moving = Some(Moving { address: address.to_string(), working_since: None, old_down_since: None });
            }
        }
        Some(_) => {}
    }
    if config.default.is_none() && !config.no_default {
        config.default = Some(OFFICIAL_NAME.to_string());
    }
}

fn read_config(home: &Path) -> Result<Config, String> {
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
    if let Some(key) = o.keys().find(|k| !["schema", "default", "official", "registries"].contains(&k.as_str())) {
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
        if let Some(key) = r.keys().find(|k| !["name", "address", "key", "serial", "trustSerial", "indexKey", "movingTo", "former", "builtin"].contains(&k.as_str())) {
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
        let trust_serial = r.get("trustSerial").and_then(Value::as_u64).unwrap_or(0);
        let index_key = r.get("indexKey").and_then(Value::as_str).map(PublicKey::parse).transpose().map_err(|e| format!("{at}.indexKey: {e}"))?;
        let moving = match r.get("movingTo") {
            None => None,
            Some(m) => Some(Moving {
                address: m["address"].as_str().ok_or_else(|| format!("{at}.movingTo.address: expected a string"))?.to_string(),
                working_since: m["workingSince"].as_u64(),
                old_down_since: m["oldDownSince"].as_u64(),
            }),
        };
        let former = r.get("former").and_then(Value::as_array).into_iter().flatten().filter_map(Value::as_str).map(str::to_string).collect();
        let builtin = r.get("builtin").and_then(Value::as_str).map(str::to_string);
        config.registries.push(Registry { name, address: text("address")?, key, serial, trust_serial, index_key, moving, former, builtin });
    }
    config.official_off = o.get("official") == Some(&Value::Bool(false));
    config.no_default = o.get("default") == Some(&Value::Bool(false));
    config.default = match o.get("default") {
        Some(Value::Null | Value::Bool(false)) | None => None,
        Some(Value::String(d)) if config.registries.iter().any(|r| &r.name == d) => Some(d.clone()),
        Some(Value::String(d)) => return Err(format!("default: no registry named \"{d}\"")),
        Some(_) => return Err("default: expected a string or null".to_string()),
    };
    Ok(config)
}

fn config_json(config: &Config) -> Value {
    let registry = |r: &Registry| {
        let mut o = json!({"name": r.name, "address": r.address, "key": r.key.as_ref().map(PublicKey::to_text), "serial": r.serial});
        if r.trust_serial > 0 {
            o["trustSerial"] = json!(r.trust_serial);
            o["indexKey"] = json!(r.index_key.as_ref().map(PublicKey::to_text));
        }
        if let Some(m) = &r.moving {
            o["movingTo"] = json!({"address": m.address, "workingSince": m.working_since, "oldDownSince": m.old_down_since});
        }
        if !r.former.is_empty() {
            o["former"] = json!(r.former);
        }
        if let Some(builtin) = &r.builtin {
            o["builtin"] = json!(builtin);
        }
        o
    };
    let default = if config.no_default { json!(false) } else { json!(config.default) };
    let mut o = json!({"schema": SCHEMA, "default": default, "registries": config.registries.iter().map(registry).collect::<Vec<_>>()});
    if config.official_off {
        o["official"] = json!(false);
    }
    o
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

/// Une adresse `https://` (`index::base_address`), ou un dossier existant (rendu absolu).
pub fn normalize_address(address: &str) -> Result<String, String> {
    if index::is_https(address) {
        return index::base_address(address);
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
    if args == [OFFICIAL_NAME] && key.is_none() && !unsigned {
        return restore_official(home);
    }
    let [name, address] = args.as_slice() else { return Err(USAGE.to_string()) };
    if name == OFFICIAL_NAME {
        return Err(format!("\"{OFFICIAL_NAME}\" is the registry of Orosmo itself: choose another name"));
    }
    manifest::valid_name(name).map_err(|e| format!("registry name {e}"))?;
    let key = match (key, unsigned) {
        (Some(k), false) => Some(PublicKey::parse(&k)?),
        (None, true) => None,
        (None, false) => return Err("a registry needs the public key that signs its index (--key ed25519:<hex>), or --no-signature to accept it without a signature (not recommended)".to_string()),
        (Some(_), true) => return Err("--key and --no-signature exclude each other".to_string()),
    };
    let address = normalize_address(address)?;
    let mut config = load_config(home)?;
    if let Some(same) = config.registries.iter().find(|r| &r.name == name || r.has_address(&address)) {
        return Err(format!("registry \"{}\" ({}) is already known: `orosmo registry remove {}` first", same.name, same.address, same.name));
    }
    let mut registry = Registry::new(name, address, key);
    let mut summary = String::new();
    if !no_check {
        let opened = open(&registry, now(), &index::load).map_err(|e| format!("{}: {e}\nthe registry was not added (--no-check adds it without looking)", registry.address))?;
        opened.notes.iter().for_each(|n| eprintln!("{n}"));
        summary = format!(" (serial {}, {} addons)", opened.index.serial, opened.index.addons.len());
        registry = opened.registry;
    }
    if registry.key.is_none() {
        eprintln!("warning: registry \"{name}\" has no signature: nothing proves its index is its author's; an addon is code that runs with all the rights of your game");
    }
    config.registries.push(registry);
    if make_default {
        config.default = Some(name.clone());
        config.no_default = false;
    }
    save_config(home, &config)?;
    Ok(format!("registry {name} added{summary}{}\n", if make_default { ", default" } else { "" }))
}

fn restore_official(home: &Path) -> Result<String, String> {
    if OFFICIAL.is_none() {
        return Err("this version of orosmo knows no official registry yet".to_string());
    }
    let mut config = read_config(home)?;
    config.official_off = false;
    save_config(home, &config)?;
    Ok("the official registry is used again\n".to_string())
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
    config.official_off |= name == OFFICIAL_NAME;
    save_config(home, &config)?;
    let back = if name == OFFICIAL_NAME { "; `orosmo registry add official` brings it back" } else { "" };
    Ok(format!("registry {name} removed (the addons already installed stay in their projects{back})\n"))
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
    config.no_default = none;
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
            .map(|r| json!({"name": r.name, "address": r.address, "signed": r.key.is_some(), "key": r.key.as_ref().map(PublicKey::to_text), "default": config.default.as_ref() == Some(&r.name), "serial": r.serial, "movingTo": r.moving.as_ref().map(|m| &m.address)}))
            .collect();
        return serde_json::to_string_pretty(&json!({"registries": list})).unwrap_or_default() + "\n";
    }
    if config.registries.is_empty() {
        return format!("{NO_REGISTRY}\n");
    }
    let width = config.registries.iter().map(|r| r.name.len()).max().unwrap_or(0);
    let mut out = String::new();
    for r in &config.registries {
        let mark = if config.default.as_ref() == Some(&r.name) { '*' } else { ' ' };
        let signature = r.key.as_ref().map_or_else(|| "NOT SIGNED".to_string(), PublicKey::to_text);
        out += &format!("{mark} {:width$}  {}  {signature}  serial {}\n", r.name, r.address, r.serial);
        if let Some(m) = &r.moving {
            out += &format!("  {:width$}  moving to {}: both addresses are used\n", "", m.address);
        }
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
/// De même pour la liste de confiance. Une nouvelle clé du serveur, donnée par une liste plus récente, fait repartir la série de l'index :
/// après un piratage, le propriétaire change la clé, et un index du pirate au numéro immense ne bloque personne.
fn check_serial(registry: &Registry, loaded: &Loaded) -> Result<(), String> {
    let index = &loaded.index;
    let trust = loaded.trust.as_ref().map_or(0, |t| t.serial);
    if trust < registry.trust_serial {
        return Err(if trust == 0 {
            format!("the registry no longer gives {}, seen before: refused (it says which key signs the index)", index::TRUST_FILE)
        } else {
            format!("{} has serial {trust}, older than the {} already seen from this registry: refused (an old list replayed)", index::TRUST_FILE, registry.trust_serial)
        });
    }
    if trust > registry.trust_serial && loaded.signer(registry) != registry.signer() {
        return Ok(());
    }
    if index.serial < registry.serial {
        return Err(format!(
            "the index has serial {}, older than the {} already seen from this registry: refused (an old index replayed, or a registry that went back)",
            index.serial, registry.serial
        ));
    }
    Ok(())
}

// ── Ouverture : une adresse, ou deux pendant un déménagement ──────────────────

/// Lit et vérifie l'index d'une adresse (`index::load`, ou celui d'un test).
pub type Load<'a> = &'a dyn Fn(&str, Option<&PublicKey>) -> Result<Loaded, String>;

pub struct Opened {
    /// Le registre tel qu'il est à retenir (`remember`).
    pub registry: Registry,
    pub index: Index,
    pub signed: bool,
    /// Ce que le propriétaire du registre a vérifié ; absent : il n'en dit rien.
    pub trust: Option<Trust>,
    /// Adresses qui viennent de répondre, celle de `index` d'abord.
    pub bases: Vec<String>,
    /// À montrer à l'utilisateur.
    pub notes: Vec<String>,
}

pub fn now() -> u64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs())
}

impl Loaded {
    /// Liste de confiance d'abord : elle peut changer la clé qui signe l'index, et faire repartir sa série.
    fn age(&self) -> (u64, u64) {
        (self.trust.as_ref().map_or(0, |t| t.serial), self.index.serial)
    }

    fn signer<'a>(&'a self, registry: &'a Registry) -> Option<&'a PublicKey> {
        self.trust.as_ref().and_then(|t| t.index_key.as_ref()).or(registry.key.as_ref())
    }

    fn open(self, mut registry: Registry, bases: Vec<String>, notes: Vec<String>) -> Opened {
        (registry.trust_serial, registry.serial) = self.age();
        registry.index_key = self.trust.as_ref().and_then(|t| t.index_key.clone());
        Opened { registry, index: self.index, signed: self.signed, trust: self.trust, bases, notes }
    }
}

/// Lit l'index du registre. Pendant un déménagement, les deux adresses sont lues à chaque fois et l'index le plus récent sert.
pub fn open(registry: &Registry, now: u64, load: Load) -> Result<Opened, String> {
    let mut r = registry.clone();
    let mut notes = Vec::new();
    let attempt = |address: &str| {
        let loaded = load(address, registry.key.as_ref())?;
        check_serial(registry, &loaded)?;
        Ok::<Loaded, String>(loaded)
    };
    let old = attempt(&r.address);
    if let Ok(Loaded { index: Index { moved_to: Some(to), .. }, .. }) = &old && *to != r.address {
        if r.key.is_none() {
            notes.push(format!("warning: registry {} announces a new address, {to}, but it has no signature: not followed. If you trust it, remove the registry and add it again there", r.name));
        } else if r.moving.as_ref().is_none_or(|m| m.address != *to) {
            notes.push(format!("registry {} is moving to {to}: both addresses are used until the new one has proved itself", r.name));
            r.moving = Some(Moving { address: to.clone(), working_since: None, old_down_since: None });
        }
    }
    let Some(moving) = r.moving.clone() else {
        let bases = vec![r.address.clone()];
        return Ok(old?.open(r, bases, notes));
    };
    let (old, new) = match (old, attempt(&moving.address)) {
        // Rien ne répond : sans doute le réseau d'ici. Les dates ne bougent pas.
        (Err(old), Err(new)) => return Err(format!("{old}\n  and its new address: {new}")),
        (old, new) => (old.ok(), new.ok()),
    };
    let announced = |l: &Option<Loaded>| l.as_ref().and_then(|l| l.index.moved_to.clone());
    match (&old, &new) {
        // L'ancienne adresse n'annonce plus rien et la nouvelle ne marche pas : le déménagement est annulé.
        (Some(_), None) if announced(&old).is_none_or(|to| to == r.address) => r.moving = None,
        (Some(_), None) => r.moving = Some(Moving { working_since: None, old_down_since: None, ..moving.clone() }),
        (_, Some(_)) => {
            let since = moving.working_since.unwrap_or(now);
            let down = if old.is_some() { None } else { Some(moving.old_down_since.unwrap_or(now)) };
            // Un second déménagement, annoncé par un index plus récent que celui de l'ancienne adresse : la nouvelle, qui marche, devient la
            // première. L'ancienne, en retard, serait refusée dès la prochaine fois.
            let behind = old.as_ref().is_none_or(|o| new.as_ref().is_some_and(|n| o.age() < n.age()));
            let next = announced(&new).filter(|to| behind && *to != moving.address && *to != r.address);
            let proven = now.saturating_sub(since) >= TRUSTED_AFTER || down.is_some_and(|d| now.saturating_sub(d) >= GONE_AFTER);
            if proven || next.is_some() {
                notes.push(format!("registry {} is now at {} ({} is forgotten)", r.name, moving.address, r.address));
                r.former.retain(|f| *f != moving.address);
                r.former.push(std::mem::replace(&mut r.address, moving.address.clone()));
                r.moving = None;
            } else {
                r.moving = Some(Moving { address: moving.address.clone(), working_since: Some(since), old_down_since: down });
            }
            if let Some(to) = next {
                r.moving = Some(Moving { address: to, working_since: None, old_down_since: None });
            }
        }
        (None, None) => {}
    }
    // Le plus récent des deux ; à égalité, la nouvelle adresse.
    let mut answers: Vec<(String, Loaded)> = new.map(|l| (moving.address, l)).into_iter().chain(old.map(|l| (registry.address.clone(), l))).collect();
    answers.sort_by_key(|(_, l)| std::cmp::Reverse(l.age()));
    let bases = answers.iter().map(|(a, _)| a.clone()).collect();
    // La liste de confiance la plus récente, et l'index le plus récent signé par la clé qu'elle donne : pas toujours la même réponse.
    let (_, mut best) = answers.remove(0);
    let newest = answers.into_iter().map(|(_, l)| l).filter(|l| l.signer(registry) == best.signer(registry)).max_by_key(|l| l.index.serial);
    if let Some(other) = newest.filter(|l| l.index.serial > best.index.serial) {
        best.index = Index { moved_to: best.index.moved_to, ..other.index };
    }
    Ok(best.open(r, bases, notes))
}

fn check_one(opened: &Opened, archives: bool) -> Result<Summary, String> {
    let index = &opened.index;
    let all: Vec<_> = index.addons.iter().flat_map(|(name, a)| a.versions.iter().map(move |v| (name, v))).collect();
    let mut checked = None;
    if archives {
        let mut problems = Vec::new();
        let mut count = 0;
        for (name, version) in &all {
            for archive in &version.archives {
                count += 1;
                if let Err(e) = index::fetch_archive(&opened.bases, archive) {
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
        signed: opened.signed,
        archives: checked,
    })
}

/// Retient les séries vues et les changements d'adresse. La liste est relue : les téléchargements ont pu durer, et une autre commande l'a
/// peut-être changée. Le fichier n'est réécrit que si quelque chose change.
pub fn remember(home: &Path, opened: &[(Registry, Registry)]) -> Result<(), String> {
    let mut config = load_config(home)?;
    let mut changed = false;
    for (before, after) in opened {
        let same = |r: &&mut Registry| r.name == before.name && r.address == before.address && r.key == before.key;
        if let Some(r) = config.registries.iter_mut().find(same) {
            // Une autre commande a suivi le déménagement entre-temps : elle a pu voir un échec, son avis reste.
            let known = if r.moving == before.moving { after } else { &*r };
            let mut new = Registry { serial: r.serial, trust_serial: r.trust_serial, index_key: r.index_key.clone(), ..known.clone() };
            new.keep_newest(after);
            changed |= *r != new;
            *r = new;
        }
    }
    if changed { save_config(home, &config) } else { Ok(()) }
}

fn check(home: &Path, mut args: Vec<String>, json_mode: bool) -> Result<(i32, String), String> {
    let archives = crate::take_flag(&mut args, "--archives");
    crate::reject_unknown_options(&args, "registry check")?;
    let config = load_config(home)?;
    let names: Vec<String> = match args.as_slice() {
        [] if config.registries.is_empty() => return Err(NO_REGISTRY.to_string()),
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
        // Retenu dès que l'index est vérifié : une archive fausse ne doit pas faire oublier la série.
        let result = open(&registry, now(), &index::load).and_then(|opened| {
            opened.notes.iter().for_each(|n| eprintln!("{n}"));
            serials.push((registry, opened.registry.clone()));
            check_one(&opened, archives)
        });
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
    if let Err(e) = remember(home, &serials) {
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
        let seen = |r: &Registry, serial: u64| (r.clone(), Registry { serial, ..r.clone() });
        remember(&home, &[seen(&checked, 12)]).unwrap();
        remember(&home, &[seen(&checked, 11)]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0].serial, 12, "elle ne recule pas");
        let other = Registry { address: "https://example.org/other".to_string(), ..checked };
        remember(&home, &[seen(&other, 99)]).unwrap();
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

    // ── Changement de domaine ─────────────────────────────────────────────────

    const OLD: &str = "https://old.example.org/registry";
    const NEW: &str = "https://new.example.org/registry";

    /// Index servi à une adresse : sa série, et la nouvelle adresse qu'il annonce.
    type Site<'a> = (&'a str, u64, Option<&'a str>);

    /// Ouvre `r` le jour `day`, avec ces adresses en ligne et aucune autre.
    fn visit(r: &Registry, day: u64, online: &[Site]) -> Result<Opened, String> {
        open(r, day * DAY, &|address, key| {
            let (_, serial, to) = online.iter().find(|(a, ..)| *a == address).ok_or_else(|| format!("{address} is silent"))?;
            let text = to.map_or(index_text(*serial), |to| index_text(*serial).replacen("\"addons\"", &format!("\"moved_to\": \"{to}\", \"addons\""), 1));
            Ok(Loaded { index: index::parse(&text).unwrap(), signed: key.is_some(), trust: None })
        })
    }

    fn at_old() -> Registry {
        Registry::new("site", OLD.to_string(), Some(public_key(&key_pair(1))))
    }

    #[test]
    fn a_registry_that_moves_is_read_at_both_addresses_then_only_at_the_new_one() {
        let both: &[Site] = &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))];
        let first = visit(&at_old(), 100, both).unwrap();
        assert!(first.notes[0].contains("is moving to"), "{:?}", first.notes);
        assert_eq!((first.registry.address.as_str(), first.bases.as_slice()), (OLD, [NEW.to_string(), OLD.to_string()].as_slice()));
        let later = visit(&first.registry, 129, both).unwrap();
        assert_eq!((later.registry.address.as_str(), later.notes.len()), (OLD, 0));
        let done = visit(&later.registry, 130, both).unwrap();
        assert_eq!((done.registry.address.as_str(), &done.registry.moving), (NEW, &None));
        assert!(done.registry.has_address(OLD), "un verrou peut encore la nommer");
        // L'ancien domaine peut disparaître, ou être repris : il n'est plus lu.
        let after = visit(&done.registry, 131, &[(NEW, 6, Some(NEW))]).unwrap();
        assert_eq!((after.registry.address.as_str(), after.registry.serial, after.bases.len()), (NEW, 6, 1));
    }

    #[test]
    fn the_old_address_is_forgotten_when_it_stays_silent_not_at_its_first_failure() {
        let r = visit(&at_old(), 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        let r = visit(&r, 101, &[(NEW, 5, Some(NEW))]).unwrap().registry;
        assert_eq!(r.address, OLD, "une panne d'un jour");
        let r = visit(&r, 102, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        assert_eq!(r.moving.as_ref().unwrap().old_down_since, None, "elle répond de nouveau");
        let r = visit(&r, 103, &[(NEW, 5, Some(NEW))]).unwrap().registry;
        assert_eq!(visit(&r, 109, &[(NEW, 5, Some(NEW))]).unwrap().registry.address, OLD);
        assert_eq!(visit(&r, 110, &[(NEW, 5, Some(NEW))]).unwrap().registry.address, NEW);
        // Rien ne répond : le réseau d'ici, sans doute. Rien n'est retenu.
        let e = visit(&r, 200, &[]).err().unwrap();
        assert!(e.contains(OLD) && e.contains(NEW), "{e}");
    }

    #[test]
    fn a_new_address_that_fails_starts_again_and_a_cancelled_move_is_dropped() {
        let r = visit(&at_old(), 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        let r = visit(&r, 120, &[(OLD, 5, Some(NEW))]).unwrap().registry;
        let r = visit(&r, 121, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        assert_eq!(visit(&r, 140, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry.address, OLD, "30 jours depuis le dernier échec");
        assert_eq!(visit(&r, 151, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry.address, NEW);
        let cancelled = visit(&r, 122, &[(OLD, 6, None)]).unwrap().registry;
        assert_eq!((cancelled.address.as_str(), cancelled.moving), (OLD, None));
    }

    #[test]
    fn the_most_recent_index_wins_and_an_old_one_is_no_answer() {
        let r = visit(&at_old(), 100, &[(OLD, 5, Some(NEW)), (NEW, 7, Some(NEW))]).unwrap();
        assert_eq!((r.index.serial, r.bases[0].as_str(), r.registry.serial), (7, NEW, 7));
        let r = visit(&r.registry, 101, &[(OLD, 5, Some(NEW)), (NEW, 7, Some(NEW))]).unwrap();
        assert_eq!(r.bases, [NEW], "l'ancienne adresse sert un index dépassé");
        let third = "https://third.example.org/r";
        let r = visit(&at_old(), 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        let r = visit(&r, 101, &[(NEW, 6, Some(third))]).unwrap().registry;
        assert_eq!((r.address.as_str(), r.moving.unwrap().address.as_str()), (NEW, third), "un second déménagement ne perd pas l'adresse qui marche");
        // De même si l'ancienne répond encore, avec un index en retard.
        let r = visit(&at_old(), 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        let r = visit(&r, 101, &[(OLD, 5, Some(NEW)), (NEW, 6, Some(third))]).unwrap().registry;
        assert_eq!((r.address.as_str(), r.moving.as_ref().unwrap().address.as_str()), (NEW, third));
        assert!(visit(&r, 102, &[(OLD, 5, Some(NEW)), (NEW, 6, Some(third))]).is_ok(), "la troisième n'est pas encore en ligne");
    }

    #[test]
    fn without_a_signature_a_new_address_is_told_but_not_followed() {
        let r = Registry { key: None, ..at_old() };
        let seen = visit(&r, 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap();
        assert!(seen.notes[0].contains("not followed"), "{:?}", seen.notes);
        assert_eq!((seen.registry.moving, seen.bases), (None, vec![OLD.to_string()]));
    }

    #[test]
    fn a_move_is_remembered_in_the_file() {
        let home = temp_dir("registry-move");
        save_config(&home, &Config { registries: vec![at_old()], ..Config::default() }).unwrap();
        let before = load_config(&home).unwrap().registries[0].clone();
        let after = visit(&before, 100, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        remember(&home, &[(before, after.clone())]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0], after);
        assert!(say(&home, "list").unwrap().1.contains(&format!("moving to {NEW}")));
        let done = visit(&after, 130, &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))]).unwrap().registry;
        remember(&home, &[(after, done.clone())]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0], done);
    }

    #[test]
    fn both_serials_only_go_up_under_the_same_key() {
        let (own, server, other) = (public_key(&key_pair(1)), public_key(&key_pair(9)), public_key(&key_pair(8)));
        let state = |trust_serial, serial, key: Option<&PublicKey>| Registry { trust_serial, serial, index_key: key.cloned(), ..at_old() };
        let kept = |mut r: Registry, seen: Registry| {
            r.keep_newest(&seen);
            (r.trust_serial, r.serial, r.index_key)
        };
        // Deux commandes à la fois, dans un ordre ou dans l'autre.
        assert_eq!(kept(state(1, 10, Some(&server)), state(2, 5, Some(&server))), (2, 10, Some(server.clone())));
        assert_eq!(kept(state(2, 5, Some(&server)), state(1, 10, Some(&server))), (2, 10, Some(server.clone())));
        // Une nouvelle clé : la série de l'ancienne ne compte plus.
        assert_eq!(kept(state(2, 9_000_000, Some(&server)), state(3, 2, Some(&other))), (3, 2, Some(other.clone())));
        assert_eq!(kept(state(3, 2, Some(&other)), state(2, 9_000_000, Some(&server))), (3, 2, Some(other)));

        let loaded = |trust: Option<(u64, Option<&PublicKey>)>, serial| Loaded {
            index: index::parse(&index_text(serial)).unwrap(),
            signed: true,
            trust: trust.map(|(serial, key)| Trust { serial, index_key: key.cloned(), ..Trust::default() }),
        };
        // La clé du registre, écrite ou non dans la liste de confiance, est la même : un vieil index reste refusé.
        assert!(check_serial(&state(0, 100, None), &loaded(Some((1, Some(&own))), 5)).is_err());
        assert!(check_serial(&state(0, 100, None), &loaded(Some((1, Some(&server))), 5)).is_ok());
        // Pendant un déménagement : la confiance d'une adresse, l'index de l'autre.
        let moving = Registry { moving: Some(Moving { address: NEW.to_string(), working_since: None, old_down_since: None }), ..state(1, 5, Some(&server)) };
        let seen = open(&moving, 0, &|address, _| Ok(if address == OLD { loaded(Some((2, Some(&server))), 5) } else { loaded(Some((1, Some(&server))), 10) })).unwrap();
        assert_eq!((seen.trust.unwrap().serial, seen.index.serial), (2, 10));
        assert_eq!((seen.registry.trust_serial, seen.registry.serial), (2, 10));
    }

    #[test]
    fn a_failure_seen_by_another_command_is_not_erased() {
        let home = temp_dir("registry-move-twice");
        let both: &[Site] = &[(OLD, 5, Some(NEW)), (NEW, 5, Some(NEW))];
        let start = visit(&at_old(), 100, both).unwrap().registry;
        save_config(&home, &Config { registries: vec![start.clone()], ..Config::default() }).unwrap();
        let failed = visit(&start, 129, &[(OLD, 5, Some(NEW))]).unwrap().registry;
        let slow = visit(&start, 130, &[(OLD, 6, Some(NEW)), (NEW, 6, Some(NEW))]).unwrap().registry;
        remember(&home, &[(start.clone(), failed.clone())]).unwrap();
        remember(&home, &[(start, slow)]).unwrap();
        assert_eq!(load_config(&home).unwrap().registries[0], Registry { serial: 6, ..failed });
    }

    #[test]
    fn the_official_registry_comes_from_the_build() {
        const KEY: &str = "ed25519:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        const ADDRESS: &str = "https://addons.example.org/registry";
        assert_eq!(official(Some(ADDRESS), Some(KEY)), Some((ADDRESS, KEY)));
        for none in [(None, None), (Some(""), Some("")), (Some(""), None)] {
            assert_eq!(official(none.0, none.1), None, "variables absentes ou vides");
        }
        for bad in [(Some(ADDRESS), None), (None, Some(KEY)), (Some("http://a.fr"), Some(KEY)), (Some("https://a.fr/"), Some(KEY)), (Some("https:///registry"), Some(KEY)), (Some("https://a.fr/r?x=1"), Some(KEY)), (Some("https://me@a.fr/r"), Some(KEY)), (Some("https://a.fr/a b"), Some(KEY)), (Some(ADDRESS), Some("ed25519:00")), (Some(ADDRESS), Some(&KEY[..71]))] {
            assert!(std::panic::catch_unwind(|| official(bad.0, bad.1)).is_err(), "{bad:?}");
        }
    }

    #[test]
    fn the_official_registry_is_known_preferred_and_follows_the_tool() {
        let key = public_key(&key_pair(1));
        let mut config = Config::default();
        with_official(&mut config, OLD, &key);
        assert_eq!((config.registries[0].name.as_str(), config.registries[0].address.as_str(), config.default.as_deref()), ("official", OLD, Some("official")));
        let same = config.clone();
        with_official(&mut config, OLD, &key);
        assert_eq!(config, same);
        // Une nouvelle version de l'outil donne une autre adresse : essayée à côté de celle qui marche.
        with_official(&mut config, NEW, &key);
        assert_eq!((config.registries[0].address.as_str(), config.registries[0].moving.as_ref().unwrap().address.as_str()), (OLD, NEW));
        // Déménagement fini : un outil resté ancien ne fait pas revenir en arrière.
        let mut moved = same.clone();
        moved.registries[0].address = NEW.to_string();
        moved.registries[0].former = vec![OLD.to_string()];
        with_official(&mut moved, OLD, &key);
        assert_eq!((moved.registries[0].address.as_str(), &moved.registries[0].moving), (NEW, &None));
        moved.registries[0].builtin = Some(NEW.to_string()); // un outil récent, puis l'ancien
        with_official(&mut moved, OLD, &key);
        assert_eq!((moved.registries[0].address.as_str(), &moved.registries[0].moving), (NEW, &None));
        // Retiré, ou sans préféré : le choix de l'utilisateur reste.
        let mut off = Config { official_off: true, ..Config::default() };
        with_official(&mut off, OLD, &key);
        assert!(off.registries.is_empty() && off.default.is_none());
        let mut none = Config { no_default: true, ..Config::default() };
        with_official(&mut none, OLD, &key);
        assert_eq!((none.registries.len(), none.default.clone()), (1, None));
        for config in [same, off, none] {
            assert_eq!(parse_config(&config_json(&config).to_string()).unwrap(), config);
        }
        let home = temp_dir("registry-official");
        assert!(say(&home, "add official https://example.org/r --no-signature --no-check").unwrap_err().contains("another name"));
    }
}
