//! Index d'un registre d'addons (MOD-05) : lecture stricte, vérification de la signature de l'index et des empreintes des archives.
//! Format complet : `docs/ADDON_REGISTRY.md`.
//!
//! Comme `module.json`, une clé inconnue est une erreur et `parse` rend TOUS les problèmes trouvés, pas seulement le premier. L'index est
//! vérifié (signature) AVANT d'être lu : on n'analyse jamais un texte qui n'est pas celui que le registre a signé.

use std::collections::BTreeMap;
use std::fs;
use std::io::Read;
use std::path::Path;

use ring::signature::{self, UnparsedPublicKey};
use semver::{Version, VersionReq};
use serde_json::{Map, Value};

use crate::install::sha256_hex;
use crate::manifest::{self, PLATFORMS, Problem, Problems};

pub const INDEX_FILE: &str = "index.json";
pub const SIGNATURE_FILE: &str = "index.json.sig";
/// Liste de confiance (facultative) : ce que le propriétaire du registre a vérifié lui-même, et la clé qui signe l'index à sa place.
pub const TRUST_FILE: &str = "trust.json";
pub const TRUST_SIGNATURE_FILE: &str = "trust.json.sig";
/// Version du format. Augmentée seulement si un ancien outil lirait le nouveau format de travers.
pub const SCHEMA: u64 = 1;

const MAX_INDEX: u64 = 16 << 20;
const MAX_SIGNATURE: u64 = 1 << 10;
/// Même borne que le téléchargement d'un module (`download_module`, M11).
pub const MAX_ARCHIVE: u64 = 256 << 20;

const KEYS: [&str; 6] = ["schema", "name", "serial", "updated", "moved_to", "addons"];
const ADDON_KEYS: [&str; 8] = ["title", "description", "license", "homepage", "thumbnail", "authors", "tags", "versions"];
const TRUST_KEYS: [&str; 7] = ["schema", "serial", "updated", "index_key", "moved_to", "verified", "trusted_authors"];
const VERSION_KEYS: [&str; 7] = ["version", "engine", "archives", "dependencies", "vcpkg", "yanked", "author_key"];
const ARCHIVE_KEYS: [&str; 4] = ["platform", "url", "size", "sha256"];

// ── Clé publique et signature ─────────────────────────────────────────────────

/// Clé publique Ed25519 d'un registre, écrite `ed25519:` suivi de 64 chiffres hexadécimaux.
#[derive(Clone, PartialEq, Eq, Debug)]
pub struct PublicKey([u8; 32]);

impl PublicKey {
    pub fn parse(text: &str) -> Result<Self, String> {
        let hex = text.strip_prefix("ed25519:").ok_or_else(|| format!("\"{text}\": expected a key like ed25519:<64 hexadecimal digits>"))?;
        let bytes = hex_decode(hex).filter(|b| b.len() == 32).ok_or_else(|| format!("\"{text}\": expected 64 hexadecimal digits after \"ed25519:\""))?;
        Ok(Self(bytes.try_into().expect("32 octets")))
    }

    pub fn to_text(&self) -> String {
        format!("ed25519:{}", hex_encode(&self.0))
    }

    pub fn from_bytes(bytes: [u8; 32]) -> Self {
        Self(bytes)
    }
}

pub fn hex_encode(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

pub fn hex_decode(text: &str) -> Option<Vec<u8>> {
    if text.len() % 2 != 0 || !text.is_ascii() {
        return None;
    }
    (0..text.len()).step_by(2).map(|i| u8::from_str_radix(&text[i..i + 2], 16).ok()).collect()
}

/// `signature` : le contenu de `<file>.sig`, 128 chiffres hexadécimaux (un retour à la ligne final est permis).
pub fn verify_signature(file: &str, content: &[u8], signature: &[u8], key: &PublicKey) -> Result<(), String> {
    let text = std::str::from_utf8(signature).map_err(|_| format!("{file}.sig is not text"))?;
    let bytes = hex_decode(text.trim()).filter(|b| b.len() == 64).ok_or_else(|| format!("{file}.sig: expected 128 hexadecimal digits"))?;
    UnparsedPublicKey::new(&signature::ED25519, &key.0)
        .verify(content, &bytes)
        .map_err(|_| format!("the signature of {file} does not match the key of this registry: it was changed, or it is not this registry's"))
}

// ── Index ─────────────────────────────────────────────────────────────────────

#[derive(Debug, Clone)]
pub struct Index {
    pub name: String,
    /// Augmente à chaque publication : un index plus ancien que le dernier vu est refusé (rejeu d'un vieil index).
    pub serial: u64,
    pub updated: String,
    /// Le registre change d'adresse : la nouvelle, sous la même clé. Signée avec le reste, donc annoncée par son auteur seulement.
    pub moved_to: Option<String>,
    pub addons: BTreeMap<String, AddonEntry>,
}

#[derive(Debug, Clone)]
pub struct AddonEntry {
    pub title: String,
    pub description: String,
    pub license: String,
    pub homepage: String,
    pub thumbnail: String,
    pub authors: Vec<String>,
    /// Mots choisis par l'auteur pour qu'on le trouve.
    pub tags: Vec<String>,
    /// De la plus récente à la plus ancienne.
    pub versions: Vec<VersionEntry>,
}

#[derive(Debug, Clone)]
pub struct VersionEntry {
    pub version: Version,
    pub engine: VersionReq,
    pub archives: Vec<ArchiveEntry>,
    pub dependencies: Vec<(String, VersionReq)>,
    pub vcpkg: Vec<String>,
    /// Retirée : jamais choisie d'elle-même (MOD-06).
    pub yanked: bool,
    /// Clé de l'auteur qui a signé l'archive (`author.rs`), vérifiée quand elle est reçue.
    pub author_key: Option<PublicKey>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ArchiveEntry {
    /// Absente : l'archive sert toutes les plateformes (un addon en sources).
    pub platform: Option<String>,
    /// `https://…`, ou un chemin dans le registre (relatif à son adresse).
    pub url: String,
    pub size: u64,
    pub sha256: String,
}

impl VersionEntry {
    /// L'archive de cette plateforme, sinon celle qui sert toutes les plateformes.
    pub fn archive_for(&self, platform: &str) -> Option<&ArchiveEntry> {
        self.archives.iter().find(|a| a.platform.as_deref() == Some(platform)).or_else(|| self.archives.iter().find(|a| a.platform.is_none()))
    }
}

/// Une ligne par problème, `<fichier> : <endroit> : <message>`.
pub fn describe(file: &str, problems: &[Problem]) -> String {
    problems.iter().map(|p| format!("  {file}: {}: {}", p.place, p.message)).collect::<Vec<_>>().join("\n")
}

/// Lit un index. `Err` : tous les problèmes trouvés.
pub fn parse(source: &str) -> Result<Index, Vec<Problem>> {
    let mut p = Problems::default();
    let o = match serde_json::from_str::<Value>(source) {
        Ok(Value::Object(o)) => o,
        Ok(v) => {
            p.error(INDEX_FILE, format!("expected an object, found {}", manifest::kind(&v)));
            return Err(p.0);
        }
        Err(e) => {
            p.error(INDEX_FILE, format!("not valid JSON: {e}"));
            return Err(p.0);
        }
    };
    unknown_keys(&o, &KEYS, "", &mut p);
    match o.get("schema") {
        Some(Value::Number(n)) if n.as_u64() == Some(SCHEMA) => {}
        Some(Value::Number(n)) if n.as_u64().is_some_and(|v| v > SCHEMA) => {
            p.error("schema", format!("{n}: this index is newer than this tool understands (it reads format {SCHEMA}): run `orosmo self-update`"));
            return Err(p.0);
        }
        Some(v) => p.error("schema", format!("{v}: expected {SCHEMA}")),
        None => p.error("schema", "missing"),
    }
    let name = text(&o, "name", true, &mut p);
    if !name.is_empty() && let Err(e) = manifest::valid_name(&name) {
        p.error("name", e);
    }
    let serial = match o.get("serial") {
        Some(Value::Number(n)) if n.as_u64().is_some_and(|v| v >= 1) => n.as_u64().unwrap_or(0),
        Some(v) => {
            p.error("serial", format!("{v}: expected a whole number, 1 or more"));
            0
        }
        None => {
            p.error("serial", "missing");
            0
        }
    };
    let updated = text(&o, "updated", true, &mut p);
    if !updated.is_empty() && !is_timestamp(&updated) {
        p.error("updated", format!("\"{updated}\": expected a date and time like 2026-12-29T12:00:00Z"));
    }
    let moved_to = match o.get("moved_to") {
        None => None,
        Some(Value::String(to)) => base_address(to).map_err(|e| p.error("moved_to", e)).ok(),
        Some(v) => {
            p.error("moved_to", format!("expected an https:// address, found {}", manifest::kind(v)));
            None
        }
    };
    let mut addons = BTreeMap::new();
    match o.get("addons") {
        Some(Value::Object(list)) => {
            for (key, value) in list {
                let at = format!("addons.{key}");
                if let Err(e) = manifest::valid_name(key) {
                    p.error(&at, e);
                }
                if let Some(entry) = addon(value, &at, &mut p) {
                    addons.insert(key.clone(), entry);
                }
            }
        }
        Some(v) => p.error("addons", format!("expected an object, found {}", manifest::kind(v))),
        None => p.error("addons", "missing"),
    }
    if p.0.is_empty() { Ok(Index { name, serial, updated, moved_to, addons }) } else { Err(p.0) }
}

/// Liste de confiance, signée par la clé du registre, qui reste hors du serveur. Avec `index_key`, l'index est signé par cette autre clé,
/// celle du serveur : un pirate du serveur peut alors publier un addon, mais ni le dire vérifié, ni annoncer une autre adresse.
#[derive(Debug, Clone, Default)]
pub struct Trust {
    pub serial: u64,
    pub index_key: Option<PublicKey>,
    pub moved_to: Option<String>,
    /// Addon, version : empreintes des archives vérifiées.
    pub verified: BTreeMap<String, BTreeMap<String, Vec<String>>>,
    /// Nom et clé : c'est la clé qui compte, un pirate du serveur ne l'a pas.
    pub trusted_authors: Vec<(String, PublicKey)>,
}

/// Ce que le propriétaire du registre dit d'une archive.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Level {
    /// Cette version a été vérifiée.
    Verified,
    /// Son auteur est de confiance ; cette version n'a pas été vérifiée.
    TrustedAuthor,
    Unchecked,
}

impl Level {
    pub fn text(self) -> &'static str {
        match self {
            Level::Verified => "verified",
            Level::TrustedAuthor => "trusted author",
            Level::Unchecked => "not verified",
        }
    }
}

impl Trust {
    pub fn level(&self, name: &str, version: &VersionEntry, archive: &ArchiveEntry) -> Level {
        if self.verified.get(name).and_then(|v| v.get(&version.version.to_string())).is_some_and(|list| list.contains(&archive.sha256)) {
            Level::Verified
        } else if self.trusted_authors.iter().any(|(_, key)| version.author_key.as_ref() == Some(key)) {
            Level::TrustedAuthor
        } else {
            Level::Unchecked
        }
    }
}

/// Lit `trust.json`. Aussi strict que l'index, mais s'arrête à la première erreur : le fichier est écrit par un programme.
pub fn parse_trust(source: &str) -> Result<Trust, String> {
    let bad = |e: String| format!("{TRUST_FILE} is not valid: {e}");
    let Value::Object(o) = serde_json::from_str::<Value>(source).map_err(|e| bad(format!("not valid JSON: {e}")))? else {
        return Err(bad("expected an object".to_string()));
    };
    match o.get("schema").and_then(Value::as_u64) {
        Some(SCHEMA) => {}
        Some(v) if v > SCHEMA => return Err(format!("{TRUST_FILE} is newer than this tool understands: run `orosmo self-update`")),
        _ => return Err(bad(format!("schema: expected {SCHEMA}"))),
    }
    let mut p = Problems::default();
    unknown_keys(&o, &TRUST_KEYS, "", &mut p);
    let updated = text(&o, "updated", true, &mut p);
    if !updated.is_empty() && !is_timestamp(&updated) {
        p.error("updated", format!("\"{updated}\": expected a date and time like 2026-12-29T12:00:00Z"));
    }
    let serial = o.get("serial").and_then(Value::as_u64).filter(|s| *s >= 1);
    if serial.is_none() {
        p.error("serial", "expected a whole number, 1 or more");
    }
    let index_key = text(&o, "index_key", false, &mut p);
    let index_key = (!index_key.is_empty()).then(|| PublicKey::parse(&index_key).map_err(|e| p.error("index_key", e)).ok()).flatten();
    let moved_to = text(&o, "moved_to", false, &mut p);
    let moved_to = (!moved_to.is_empty()).then(|| base_address(&moved_to).map_err(|e| p.error("moved_to", e)).ok()).flatten();
    let mut trusted_authors = Vec::new();
    match o.get("trusted_authors") {
        None => {}
        Some(Value::Object(authors)) => {
            for (name, key) in authors {
                match PublicKey::parse(key.as_str().unwrap_or("")) {
                    Ok(key) => trusted_authors.push((name.clone(), key)),
                    Err(e) => p.error(format!("trusted_authors.{name}"), e),
                }
            }
        }
        Some(_) => p.error("trusted_authors", "expected an object"),
    }
    let mut verified: BTreeMap<String, BTreeMap<String, Vec<String>>> = BTreeMap::new();
    match o.get("verified") {
        None => {}
        Some(Value::Object(addons)) => {
            for (name, versions) in addons {
                let at = format!("verified.{name}");
                let Value::Object(versions) = versions else {
                    p.error(at, "expected an object");
                    continue;
                };
                let list = versions.keys().map(|v| (v.clone(), strings(versions, v, &format!("{at}.{v}"), &mut p))).collect();
                verified.insert(name.clone(), list);
            }
        }
        Some(_) => p.error("verified", "expected an object"),
    }
    match serial {
        Some(serial) if p.0.is_empty() => Ok(Trust { serial, index_key, moved_to, verified, trusted_authors }),
        _ => Err(format!("{TRUST_FILE} is not valid:\n{}", describe(TRUST_FILE, &p.0))),
    }
}

fn addon(value: &Value, at: &str, p: &mut Problems) -> Option<AddonEntry> {
    let Value::Object(o) = value else {
        p.error(at, format!("expected an object, found {}", manifest::kind(value)));
        return None;
    };
    unknown_keys(o, &ADDON_KEYS, at, p);
    let place = |key: &str| format!("{at}.{key}");
    let mut plain = |key: &str| {
        let mut q = Problems::default();
        let t = text(o, key, false, &mut q);
        p.0.extend(q.0.into_iter().map(|x| Problem { place: place(key), ..x }));
        t
    };
    let title = plain("title");
    let description = plain("description");
    let license = plain("license");
    let homepage = plain("homepage");
    let thumbnail = plain("thumbnail");
    for (key, value) in [("homepage", &homepage), ("thumbnail", &thumbnail)] {
        if !value.is_empty() && let Err(e) = address(value, false) {
            p.error(place(key), e);
        }
    }
    let authors = strings(o, "authors", &place("authors"), p);
    let tags = strings(o, "tags", &place("tags"), p);
    let mut versions: Vec<VersionEntry> = Vec::new();
    match o.get("versions") {
        Some(Value::Array(list)) if !list.is_empty() => {
            for (i, item) in list.iter().enumerate() {
                if let Some(v) = version(item, &format!("{at}.versions[{i}]"), p) {
                    if versions.iter().any(|w| w.version == v.version) {
                        p.error(format!("{at}.versions[{i}].version"), format!("{} is listed twice", v.version));
                    } else {
                        versions.push(v);
                    }
                }
            }
        }
        Some(Value::Array(_)) => p.error(place("versions"), "at least one version expected"),
        Some(v) => p.error(place("versions"), format!("expected an array, found {}", manifest::kind(v))),
        None => p.error(place("versions"), "missing"),
    }
    versions.sort_by(|a, b| b.version.cmp(&a.version));
    Some(AddonEntry { title, description, license, homepage, thumbnail, authors, tags, versions })
}

fn version(value: &Value, at: &str, p: &mut Problems) -> Option<VersionEntry> {
    let Value::Object(o) = value else {
        p.error(at, format!("expected an object, found {}", manifest::kind(value)));
        return None;
    };
    unknown_keys(o, &VERSION_KEYS, at, p);
    let place = |key: &str| format!("{at}.{key}");
    let number = match o.get("version") {
        Some(Value::String(s)) => Version::parse(s).map_err(|e| p.error(place("version"), format!("\"{s}\": {e} (expected x.y.z)"))).ok(),
        Some(v) => {
            p.error(place("version"), format!("expected a string, found {}", manifest::kind(v)));
            None
        }
        None => {
            p.error(place("version"), "missing");
            None
        }
    };
    let engine = match o.get("engine") {
        Some(Value::String(s)) => manifest::requirement(s).map_err(|e| p.error(place("engine"), e)).ok(),
        Some(v) => {
            p.error(place("engine"), format!("expected a string, found {}", manifest::kind(v)));
            None
        }
        None => {
            p.error(place("engine"), "missing");
            None
        }
    };
    let mut archives: Vec<ArchiveEntry> = Vec::new();
    match o.get("archives") {
        Some(Value::Array(list)) if !list.is_empty() => {
            for (i, item) in list.iter().enumerate() {
                if let Some(a) = archive(item, &format!("{at}.archives[{i}]"), p) {
                    if archives.iter().any(|b| b.platform == a.platform) {
                        p.error(format!("{at}.archives[{i}]"), format!("{} is described twice", a.platform.as_deref().unwrap_or("the archive for all platforms")));
                    } else {
                        archives.push(a);
                    }
                }
            }
        }
        Some(Value::Array(_)) => p.error(place("archives"), "at least one archive expected"),
        Some(v) => p.error(place("archives"), format!("expected an array, found {}", manifest::kind(v))),
        None => p.error(place("archives"), "missing"),
    }
    let mut dependencies = Vec::new();
    match o.get("dependencies") {
        None => {}
        Some(Value::Object(list)) => {
            for (name, req) in list {
                let here = format!("{at}.dependencies.{name}");
                if let Err(e) = manifest::valid_name(name) {
                    p.error(&here, e);
                }
                match req {
                    Value::String(s) => match manifest::requirement(s) {
                        Ok(r) => dependencies.push((name.clone(), r)),
                        Err(e) => p.error(here, e),
                    },
                    v => p.error(here, format!("expected a string, found {}", manifest::kind(v))),
                }
            }
        }
        Some(v) => p.error(place("dependencies"), format!("expected an object, found {}", manifest::kind(v))),
    }
    let mut vcpkg = strings(o, "vcpkg", &place("vcpkg"), p);
    for (i, port) in vcpkg.iter().enumerate() {
        if let Err(e) = manifest::vcpkg_port(port) {
            p.error(format!("{at}.vcpkg[{i}]"), e);
        }
    }
    vcpkg.sort();
    let yanked = match o.get("yanked") {
        None => false,
        Some(Value::Bool(b)) => *b,
        Some(v) => {
            p.error(place("yanked"), format!("expected true or false, found {}", manifest::kind(v)));
            false
        }
    };
    let author_key = match o.get("author_key") {
        None => None,
        Some(Value::String(k)) => PublicKey::parse(k).map_err(|e| p.error(place("author_key"), e)).ok(),
        Some(v) => {
            p.error(place("author_key"), format!("expected a string, found {}", manifest::kind(v)));
            None
        }
    };
    Some(VersionEntry { version: number?, engine: engine?, archives, dependencies, vcpkg, yanked, author_key })
}

fn archive(value: &Value, at: &str, p: &mut Problems) -> Option<ArchiveEntry> {
    let Value::Object(o) = value else {
        p.error(at, format!("expected an object, found {}", manifest::kind(value)));
        return None;
    };
    unknown_keys(o, &ARCHIVE_KEYS, at, p);
    let place = |key: &str| format!("{at}.{key}");
    let platform = match o.get("platform") {
        None => None,
        Some(Value::String(s)) if PLATFORMS.contains(&s.as_str()) => Some(s.clone()),
        Some(v) => {
            p.error(place("platform"), format!("{v}: expected one of {}", PLATFORMS.join(", ")));
            None
        }
    };
    let url = match o.get("url") {
        Some(Value::String(s)) => {
            if let Err(e) = address(s, true) {
                p.error(place("url"), e);
            }
            s.clone()
        }
        Some(v) => {
            p.error(place("url"), format!("expected a string, found {}", manifest::kind(v)));
            String::new()
        }
        None => {
            p.error(place("url"), "missing");
            String::new()
        }
    };
    let size = match o.get("size") {
        Some(Value::Number(n)) if n.as_u64().is_some_and(|s| (1..=MAX_ARCHIVE).contains(&s)) => n.as_u64().unwrap_or(0),
        Some(v) => {
            p.error(place("size"), format!("{v}: expected a whole number of bytes, from 1 to {} (256 MiB)", MAX_ARCHIVE));
            0
        }
        None => {
            p.error(place("size"), "missing");
            0
        }
    };
    let sha256 = match o.get("sha256") {
        Some(Value::String(s)) if s.len() == 64 && s.chars().all(|c| c.is_ascii_digit() || ('a'..='f').contains(&c)) => s.clone(),
        Some(v) => {
            p.error(place("sha256"), format!("{v}: expected 64 hexadecimal digits, in lowercase"));
            String::new()
        }
        None => {
            p.error(place("sha256"), "missing");
            String::new()
        }
    };
    Some(ArchiveEntry { platform, url, size, sha256 })
}

/// Adresse d'une page ou d'une archive : `https://` sans identifiants ; une archive peut aussi être un chemin dans le registre.
fn address(text: &str, relative_allowed: bool) -> Result<(), String> {
    if let Some(rest) = text.strip_prefix("https://") {
        let host = rest.split('/').next().unwrap_or("");
        if host.is_empty() || host.contains('@') || text.chars().any(|c| c.is_whitespace() || c.is_control()) {
            return Err(format!("\"{text}\": expected https://host/path, without a user name or a password"));
        }
        return Ok(());
    }
    if text.contains("://") || !relative_allowed {
        return Err(format!("\"{text}\": only https:// addresses are accepted{}", if relative_allowed { " (or a path inside the registry)" } else { "" }));
    }
    manifest::valid_path(text)
}

fn text(o: &Map<String, Value>, key: &str, required: bool, p: &mut Problems) -> String {
    match o.get(key) {
        None if required => {
            p.error(key, "missing");
            String::new()
        }
        None => String::new(),
        Some(Value::String(s)) if s.trim().is_empty() => {
            p.error(key, "empty");
            String::new()
        }
        Some(Value::String(s)) => s.clone(),
        Some(v) => {
            p.error(key, format!("expected a string, found {}", manifest::kind(v)));
            String::new()
        }
    }
}

fn strings(o: &Map<String, Value>, key: &str, place: &str, p: &mut Problems) -> Vec<String> {
    match o.get(key) {
        None => Vec::new(),
        Some(Value::Array(items)) => items
            .iter()
            .enumerate()
            .filter_map(|(i, item)| match item {
                Value::String(s) if !s.trim().is_empty() => Some(s.clone()),
                v => {
                    p.error(format!("{place}[{i}]"), format!("expected a text, found {}", manifest::kind(v)));
                    None
                }
            })
            .collect(),
        Some(v) => {
            p.error(place, format!("expected an array of strings, found {}", manifest::kind(v)));
            Vec::new()
        }
    }
}

fn unknown_keys(o: &Map<String, Value>, allowed: &[&str], at: &str, p: &mut Problems) {
    for key in o.keys().filter(|k| !allowed.contains(&k.as_str())) {
        let place = if at.is_empty() { key.clone() } else { format!("{at}.{key}") };
        match allowed.iter().min_by_key(|a| manifest::distance(key, a)).filter(|a| manifest::distance(key, a) <= 2) {
            Some(near) => p.error(place, format!("unknown key (did you mean \"{near}\"?)")),
            None => p.error(place, format!("unknown key (expected {})", allowed.join(", "))),
        }
    }
}

/// `2026-12-29T12:00:00Z`.
fn is_timestamp(s: &str) -> bool {
    let b = s.as_bytes();
    if b.len() != 20 || b[4] != b'-' || b[7] != b'-' || b[10] != b'T' || b[13] != b':' || b[16] != b':' || b[19] != b'Z' {
        return false;
    }
    let field = |from: usize, to: usize| s.get(from..to).filter(|t| t.bytes().all(|c| c.is_ascii_digit())).and_then(|t| t.parse::<u32>().ok());
    let (Some(year), Some(month), Some(day)) = (field(0, 4), field(5, 7), field(8, 10)) else { return false };
    let days = match month {
        2 if year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) => 29,
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        1..=12 => 31,
        _ => return false,
    };
    (1..=days).contains(&day) && matches!((field(11, 13), field(14, 16), field(17, 19)), (Some(0..=23), Some(0..=59), Some(0..=59)))
}

// ── Archives ──────────────────────────────────────────────────────────────────

/// L'archive reçue est celle que l'index annonce : même taille, même empreinte SHA-256.
pub fn verify_archive(bytes: &[u8], entry: &ArchiveEntry) -> Result<(), String> {
    if bytes.len() as u64 != entry.size {
        return Err(format!("{}: {} bytes received, the index says {}", entry.url, bytes.len(), entry.size));
    }
    let actual = sha256_hex(bytes);
    if actual != entry.sha256 {
        return Err(format!("{}: fingerprint mismatch: the index says {}, the archive is {actual} (corrupted or changed archive)", entry.url, entry.sha256));
    }
    Ok(())
}

// ── Lecture d'un registre ─────────────────────────────────────────────────────

/// `https://hôte/chemin` sans identifiants ni paramètres, rendu sans `/` final.
pub fn base_address(address: &str) -> Result<String, String> {
    let host = address.strip_prefix("https://").unwrap_or("").split('/').next().unwrap_or("");
    if host.is_empty() || host.contains('@') || address.contains(['?', '#']) || address.chars().any(|c| c.is_whitespace() || c.is_control()) {
        return Err(format!("\"{address}\": expected https://host/path, without a user name, a password, or parameters"));
    }
    Ok(address.trim_end_matches('/').to_string())
}

pub fn is_https(address: &str) -> bool {
    address.starts_with("https://")
}

fn read_limited(mut reader: impl Read, max: u64, what: &str) -> Result<Vec<u8>, String> {
    let mut bytes = Vec::new();
    reader.by_ref().take(max + 1).read_to_end(&mut bytes).map_err(|e| format!("failed to read {what}: {e}"))?;
    if bytes.len() as u64 > max {
        return Err(format!("{what}: more than {} bytes, refused", max));
    }
    Ok(bytes)
}

/// Un fichier du registre : `relative` sous son adresse (`https://…` ou un dossier).
pub fn fetch(address: &str, relative: &str, max: u64) -> Result<Vec<u8>, String> {
    if is_https(address) {
        fetch_url(&format!("{}/{relative}", address.trim_end_matches('/')), max)
    } else {
        let path = Path::new(address).join(relative);
        let file = fs::File::open(&path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
        read_limited(file, max, &path.display().to_string())
    }
}

fn fetch_url(url: &str, max: u64) -> Result<Vec<u8>, String> {
    let response = get(url).map_err(|e| format!("download of {url} failed: {e}"))?;
    read_limited(response.into_reader(), max, url)
}

/// Comme `fetch`, mais un fichier que le registre n'a pas n'est pas une erreur. Une panne en est une : l'absence doit être sûre.
fn fetch_optional(address: &str, relative: &str, max: u64) -> Result<Option<Vec<u8>>, String> {
    if !is_https(address) {
        return if Path::new(address).join(relative).exists() { fetch(address, relative, max).map(Some) } else { Ok(None) };
    }
    let url = format!("{}/{relative}", address.trim_end_matches('/'));
    match get(&url) {
        Ok(response) => read_limited(response.into_reader(), max, &url).map(Some),
        // 403 : ce que répond un stockage de fichiers (S3) pour un fichier absent, quand il ne laisse pas lister.
        Err(e) if matches!(*e, ureq::Error::Status(403 | 404, _)) => Ok(None),
        Err(e) => Err(format!("download of {url} failed: {e}")),
    }
}

fn get(url: &str) -> Result<ureq::Response, Box<ureq::Error>> {
    crate::http_agent().get(url).set("User-Agent", &format!("{}/{}", crate::ENGINE_NAME, crate::ENGINE_VERSION)).call().map_err(Box::new)
}

/// L'archive d'une version, avec les vérifications de `verify_archive`. Un `url` absolu est lu tel quel ; un chemin, sous la première
/// adresse de `bases` qui le donne (un registre qui change de domaine en a deux).
pub fn fetch_archive(bases: &[String], entry: &ArchiveEntry) -> Result<Vec<u8>, String> {
    let checked = |bytes: Vec<u8>| verify_archive(&bytes, entry).map(|()| bytes);
    if is_https(&entry.url) {
        return checked(fetch_url(&entry.url, entry.size)?);
    }
    let mut errors = Vec::new();
    for base in bases {
        match fetch(base, &entry.url, entry.size).and_then(checked) {
            Ok(bytes) => return Ok(bytes),
            Err(e) => errors.push(e),
        }
    }
    Err(errors.join("; "))
}

pub struct Loaded {
    pub index: Index,
    pub signed: bool,
    pub trust: Option<Trust>,
}

/// Lit l'index d'un registre. Avec une clé, la signature est vérifiée avant tout. Sans clé (registre déclaré sans signature), rien ne prouve
/// que l'index est celui de son auteur : `signed` est faux et l'appelant le dit. Une liste de confiance est lue d'abord : elle dit quelle clé
/// signe l'index, et elle seule peut annoncer un changement d'adresse.
pub fn load(address: &str, key: Option<&PublicKey>) -> Result<Loaded, String> {
    let raw = fetch(address, INDEX_FILE, MAX_INDEX)?;
    let mut trust = None;
    if let Some(key) = key {
        if let Some(raw) = fetch_optional(address, TRUST_FILE, MAX_INDEX)? {
            verify_signature(TRUST_FILE, &raw, &fetch(address, TRUST_SIGNATURE_FILE, MAX_SIGNATURE)?, key)?;
            trust = Some(parse_trust(&String::from_utf8(raw).map_err(|_| format!("{TRUST_FILE} is not UTF-8 text"))?)?);
        }
        let signature = fetch(address, SIGNATURE_FILE, MAX_SIGNATURE)?;
        verify_signature(INDEX_FILE, &raw, &signature, trust.as_ref().and_then(|t| t.index_key.as_ref()).unwrap_or(key))?;
    }
    let source = String::from_utf8(raw).map_err(|_| format!("{INDEX_FILE} is not UTF-8 text"))?;
    let mut index = parse(&source).map_err(|problems| format!("{INDEX_FILE} is not valid:\n{}", describe(INDEX_FILE, &problems)))?;
    if let Some(t) = &trust {
        index.moved_to = t.moved_to.clone();
    }
    Ok(Loaded { index, signed: key.is_some(), trust })
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use ring::signature::{Ed25519KeyPair, KeyPair};

    /// Paire de clés de test, tirée d'une graine fixe : aucun hasard dans les tests.
    pub fn key_pair(seed: u8) -> Ed25519KeyPair {
        Ed25519KeyPair::from_seed_unchecked(&[seed; 32]).expect("graine de 32 octets")
    }

    pub fn public_key(pair: &Ed25519KeyPair) -> PublicKey {
        PublicKey::from_bytes(pair.public_key().as_ref().try_into().expect("32 octets"))
    }

    pub fn sign(pair: &Ed25519KeyPair, index: &[u8]) -> String {
        hex_encode(pair.sign(index).as_ref())
    }

    /// Contenus des archives de l'index de test (tailles toutes différentes) : de vraies archives, avec leurs vraies empreintes.
    pub const GRAIN_1_0: &[u8] = b"film grain one";
    pub const GRAIN_1_2: &[u8] = b"film grain 1.2.0 release";
    pub const GRAIN_0_9: &[u8] = b"old";
    pub const NOISE: &[u8] = b"noise 1";
    pub const FILES: [(&str, &[u8]); 4] = [
        ("film-grain-1.0.0.zip", GRAIN_1_0),
        ("film-grain-1.2.0.zip", GRAIN_1_2),
        ("film-grain-0.9.0.zip", GRAIN_0_9),
        ("noise-1.0.0.zip", NOISE),
    ];

    /// Écrit les archives de l'index de test sous `dir/archives/`.
    pub fn write_archives(dir: &Path) {
        fs::create_dir_all(dir.join("archives")).unwrap();
        for (file, bytes) in FILES {
            fs::write(dir.join("archives").join(file), bytes).unwrap();
        }
    }

    /// Un index valide : une archive pour toutes les plateformes, une par plateforme (version retirée), des dépendances, un paquet vcpkg.
    pub fn index_text(serial: u64) -> String {
        let entry = |file: &str, bytes: &[u8], platform: &str| {
            format!(r#"{{{platform}"url": "archives/{file}", "size": {}, "sha256": "{}"}}"#, bytes.len(), sha256_hex(bytes))
        };
        format!(
            r#"{{
  "schema": 1, "name": "test-registry", "serial": {serial}, "updated": "2026-12-29T12:00:00Z",
  "addons": {{
    "film-grain": {{
      "title": "Film grain", "description": "Grain of a film.", "license": "MIT", "authors": ["A. Developer"], "tags": ["cinema"],
      "homepage": "https://example.org/film-grain",
      "versions": [
        {{"version": "1.0.0", "engine": "^0.11", "archives": [{}]}},
        {{"version": "1.2.0", "engine": "^0.11", "vcpkg": ["fmt"], "dependencies": {{"noise": "^1.0"}}, "archives": [{}]}},
        {{"version": "0.9.0", "engine": "^0.10", "yanked": true, "archives": [{}]}}
      ]
    }},
    "noise": {{"versions": [{{"version": "1.0.0", "engine": ">=0.11, <0.13", "archives": [{}]}}]}}
  }}
}}"#,
            entry("film-grain-1.0.0.zip", GRAIN_1_0, ""),
            entry("film-grain-1.2.0.zip", GRAIN_1_2, ""),
            entry("film-grain-0.9.0.zip", GRAIN_0_9, r#""platform": "linux-x64", "#),
            entry("noise-1.0.0.zip", NOISE, ""),
        )
    }

    fn places(problems: &[Problem]) -> Vec<String> {
        problems.iter().map(|p| p.place.clone()).collect()
    }

    #[test]
    fn a_valid_index_is_read_and_versions_come_newest_first() {
        let index = parse(&index_text(7)).expect("valide");
        assert_eq!((index.name.as_str(), index.serial, index.updated.as_str()), ("test-registry", 7, "2026-12-29T12:00:00Z"));
        let grain = &index.addons["film-grain"];
        assert_eq!(grain.versions.iter().map(|v| v.version.to_string()).collect::<Vec<_>>(), ["1.2.0", "1.0.0", "0.9.0"]);
        assert!(grain.versions[2].yanked && !grain.versions[0].yanked);
        assert_eq!(grain.versions[0].dependencies.len(), 1);
        assert_eq!(grain.versions[0].vcpkg, ["fmt"]);
        let archive = grain.versions[2].archive_for("linux-x64").expect("linux");
        assert_eq!(archive.platform.as_deref(), Some("linux-x64"));
        assert!(grain.versions[2].archive_for("windows-x64").is_none(), "une archive d'une autre plateforme ne sert pas");
        assert!(grain.versions[0].archive_for("macos-arm64").is_some(), "l'archive de toutes les plateformes sert");
    }

    #[test]
    fn every_problem_is_reported_at_once_with_its_place() {
        let text = index_text(1)
            .replace(r#""serial": 1"#, r#""serial": 0"#)
            .replace(r#""updated": "2026-12-29T12:00:00Z""#, r#""updated": "yesterday""#)
            .replace("archives/film-grain-1.0.0.zip", "../outside.zip")
            .replace(r#""size": 24"#, r#""size": 0"#)
            .replace(r#""license": "MIT""#, r#""licence": "MIT""#);
        let problems = parse(&text).expect_err("invalide");
        let found = places(&problems);
        for place in ["serial", "updated", "addons.film-grain.versions[0].archives[0].url", "addons.film-grain.versions[1].archives[0].size", "addons.film-grain.licence"] {
            assert!(found.iter().any(|p| p == place), "{place} manque dans {found:?}");
        }
        let typo = problems.iter().find(|p| p.place.ends_with("licence")).expect("clé inconnue");
        assert!(typo.message.contains("did you mean \"license\""), "{}", typo.message);
    }

    #[test]
    fn addresses_fingerprints_and_duplicates_are_checked() {
        let sha = sha256_hex(GRAIN_1_0);
        // (texte à remplacer, remplaçant, endroit attendu du problème) : les endroits suivent l'ordre du FICHIER, pas celui du tri.
        let cases: Vec<(String, String, &str)> = vec![
            (r#""url": "archives/film-grain-1.0.0.zip""#.into(), r#""url": "http://example.org/a.zip""#.into(), "addons.film-grain.versions[0].archives[0].url"),
            (r#""url": "archives/film-grain-1.2.0.zip""#.into(), r#""url": "https://user:secret@example.org/a.zip""#.into(), "addons.film-grain.versions[1].archives[0].url"),
            (r#""homepage": "https://example.org/film-grain""#.into(), r#""homepage": "ftp://example.org""#.into(), "addons.film-grain.homepage"),
            (r#""version": "1.0.0", "engine": "^0.11""#.into(), r#""version": "1.2.0", "engine": "^0.11""#.into(), "addons.film-grain.versions[1].version"),
            (format!("\"sha256\": \"{sha}"), format!("\"sha256\": \"{}", sha.to_uppercase()), "sha256"),
            (r#""engine": "^0.11", "vcpkg""#.into(), r#""engine": "soon", "vcpkg""#.into(), "engine"),
            (r#""platform": "linux-x64""#.into(), r#""platform": "amiga""#.into(), "platform"),
            ("\"film-grain\": {".into(), "\"Film Grain\": {".into(), "addons.Film Grain"),
            (r#""url": "archives/noise-1.0.0.zip""#.into(), r#""url": "archives/../noise.zip""#.into(), "addons.noise.versions[0].archives[0].url"),
        ];
        for (old, new, place) in cases {
            let text = index_text(1).replacen(&old, &new, 1);
            assert_ne!(text, index_text(1), "le remplacement de {old} n'a rien changé");
            let problems = parse(&text).expect_err(place);
            assert!(places(&problems).iter().any(|p| p.contains(place)), "{place} manque dans {:?} pour {new}", places(&problems));
        }
    }

    #[test]
    fn a_new_address_is_https_and_carries_nothing_secret() {
        let with = |to: &str| parse(&index_text(1).replacen("\"addons\"", &format!("\"moved_to\": {to}, \"addons\""), 1));
        assert_eq!(with("\"https://new.example.org/r/\"").unwrap().moved_to.as_deref(), Some("https://new.example.org/r"));
        for bad in ["\"http://new.example.org\"", "\"/a/folder\"", "\"https://me:pw@example.org\"", "\"https://\"", "3"] {
            assert_eq!(places(&with(bad).unwrap_err()), ["moved_to"], "{bad}");
        }
    }

    #[test]
    fn a_newer_schema_and_bad_json_are_refused_with_a_clear_message() {
        let newer = index_text(1).replacen("\"schema\": 1", "\"schema\": 2", 1);
        let problems = parse(&newer).expect_err("plus récent");
        assert!(problems[0].message.contains("self-update"), "{}", problems[0].message);
        assert!(parse("{").expect_err("json")[0].message.contains("not valid JSON"));
        assert!(parse("[]").expect_err("tableau")[0].message.contains("expected an object"));
        assert!(parse(r#"{"schema": 1, "name": "x"}"#).is_err());
    }

    #[test]
    fn a_key_and_a_signature_round_trip_and_bad_ones_are_refused() {
        let pair = key_pair(1);
        let key = public_key(&pair);
        assert_eq!(PublicKey::parse(&key.to_text()).expect("clé"), key);
        for bad in ["2026-02-29T12:00:00Z", "2026-04-31T12:00:00Z", "1900-02-29T12:00:00Z", "", "ed25519:", "ed25519:zz", &format!("rsa:{}", "00".repeat(32)), &format!("ed25519:{}", "00".repeat(31)), &"00".repeat(32)] {
            assert!(PublicKey::parse(bad).is_err(), "{bad:?} devrait être refusée");
        }
        let index = index_text(3);
        let signature = sign(&pair, index.as_bytes());
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), signature.as_bytes(), &key).is_ok());
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), format!("{signature}\n").as_bytes(), &key).is_ok(), "retour à la ligne final");
        // Un seul octet changé, une autre clé, une signature tronquée ou qui n'est pas de l'hexadécimal : tout est refusé.
        let altered = index.replacen("\"serial\": 3", "\"serial\": 4", 1);
        assert!(verify_signature(INDEX_FILE, altered.as_bytes(), signature.as_bytes(), &key).unwrap_err().contains("does not match"));
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), signature.as_bytes(), &public_key(&key_pair(2))).is_err());
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), &signature.as_bytes()[..100], &key).unwrap_err().contains("128 hexadecimal"));
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), "not hexadecimal".as_bytes(), &key).is_err());
        assert!(verify_signature(INDEX_FILE, index.as_bytes(), &[0xff, 0xfe], &key).is_err());
    }

    #[test]
    fn an_archive_is_accepted_only_with_its_size_and_fingerprint() {
        let bytes = b"zip contents";
        let entry = ArchiveEntry { platform: None, url: "a.zip".into(), size: bytes.len() as u64, sha256: sha256_hex(bytes) };
        assert!(verify_archive(bytes, &entry).is_ok());
        let mut changed = bytes.to_vec();
        changed[0] ^= 1;
        assert!(verify_archive(&changed, &entry).unwrap_err().contains("fingerprint mismatch"));
        assert!(verify_archive(&bytes[1..], &entry).unwrap_err().contains("bytes received"));
        let other = ArchiveEntry { sha256: "0".repeat(64), ..entry };
        assert!(verify_archive(bytes, &other).is_err());
    }

    #[test]
    fn timestamps_are_strict() {
        for good in ["2024-02-29T12:00:00Z", "2000-02-29T12:00:00Z", "2026-12-29T12:00:00Z", "1999-01-01T00:00:00Z"] {
            assert!(is_timestamp(good), "{good}");
        }
        for bad in ["2026-02-29T12:00:00Z", "2026-04-31T12:00:00Z", "1900-02-29T12:00:00Z", "", "2026-12-29", "2026-12-29 12:00:00Z", "2026-13-29T12:00:00Z", "2026-12-29T24:00:00Z", "2026-12-29T12:00:00+01:00", "2026-1x-29T12:00:00Z"] {
            assert!(!is_timestamp(bad), "{bad}");
        }
    }
}
