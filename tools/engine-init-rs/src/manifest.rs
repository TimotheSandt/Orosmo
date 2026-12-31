//! `module.json` : manifeste d'un module ou d'un addon (MOD-01). Format complet : `docs/MODULES_AND_ADDONS.md`.
//!
//! `parse` lit le texte seul ; `check_files` compare le manifeste aux fichiers du dossier. Les deux rendent TOUS les problèmes
//! trouvés, pas seulement le premier. Une clé inconnue est une erreur : une faute de frappe ne passe pas en silence.

use std::collections::HashMap;
use std::fs;
use std::path::Path;

use semver::{Op, Version, VersionReq};
use serde_json::{Map, Value};

pub const FILE_NAME: &str = "module.json";
/// Version du format. Augmentée seulement si un ancien outil lirait le nouveau format de travers.
pub const SCHEMA: u64 = 1;

/// Plateformes des paquets du moteur (`platform()` de main.rs).
pub const PLATFORMS: [&str; 5] = ["linux-x64", "linux-arm64", "windows-x64", "macos-arm64", "macos-x64"];
pub const BUILDS: [&str; 2] = ["debug", "release"];

const KEYS: [&str; 19] = [
    "schema", "name", "version", "engine", "title", "description", "authors", "license", "homepage", "thumbnail", "entry",
    "include", "sources", "libs", "shaders", "resources", "dependencies", "vcpkg", "deviceFeatures",
];
/// Fonctions de la carte graphique qu'un module peut demander, sous leur nom dans `rhi::Capabilities`.
pub const RAY_QUERY: &str = "rayQuery";
const PROVIDES: &str = "provides";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Level {
    Error,
    Warning,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Problem {
    pub level: Level,
    /// Clé du manifeste (`engine`, `libs[0].files`) ou chemin du fichier en cause.
    pub place: String,
    pub message: String,
}

/// Archives précompilées d'une plateforme et d'un type de build.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Libs {
    pub platform: String,
    pub build: String,
    pub files: Vec<String>,
}

#[derive(Debug, Clone)]
pub struct Manifest {
    pub name: String,
    pub version: Version,
    pub engine: VersionReq,
    pub title: String,
    pub description: String,
    pub authors: Vec<String>,
    pub license: String,
    pub homepage: String,
    pub thumbnail: String,
    /// Fonction C++ appelée au démarrage (`espace::fonction`), vide si le module n'en a pas.
    pub entry: String,
    pub include: Vec<String>,
    pub sources: Vec<String>,
    pub libs: Vec<Libs>,
    pub shaders: Vec<String>,
    pub resources: Vec<String>,
    pub dependencies: Vec<(String, VersionReq)>,
    pub vcpkg: Vec<String>,
    /// Demandées à la création du périphérique, sans être exigées (`RAY_QUERY`).
    pub device_features: Vec<String>,
    /// Noms annoncés, pour voir un conflit entre deux addons avant de compiler.
    pub render_features: Vec<String>,
    pub components: Vec<String>,
}

#[derive(Default)]
pub(crate) struct Problems(pub(crate) Vec<Problem>);

impl Problems {
    pub(crate) fn error(&mut self, place: impl Into<String>, message: impl Into<String>) {
        self.0.push(Problem { level: Level::Error, place: place.into(), message: message.into() });
    }
    pub(crate) fn warning(&mut self, place: impl Into<String>, message: impl Into<String>) {
        self.0.push(Problem { level: Level::Warning, place: place.into(), message: message.into() });
    }
}

pub fn has_errors(problems: &[Problem]) -> bool {
    problems.iter().any(|p| p.level == Level::Error)
}

/// Nom d'un module : dossier d'installation, et mot d'une règle make. Minuscules, chiffres, `-` et `_`, d'abord une lettre.
pub fn valid_name(name: &str) -> Result<(), String> {
    // Noms de périphériques, refusés comme dossiers par Windows.
    const WINDOWS_DEVICES: [&str; 4] = ["con", "prn", "aux", "nul"];
    let ok = (2..=64).contains(&name.len())
        && name.starts_with(|c: char| c.is_ascii_lowercase())
        && name.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-' || c == '_');
    if !ok {
        return Err(format!("\"{name}\": 2 to 64 characters, lowercase letters, digits, '-' or '_', starting with a letter"));
    }
    let device = name.len() == 4 && (name.starts_with("com") || name.starts_with("lpt")) && name.ends_with(|c: char| c.is_ascii_digit());
    if WINDOWS_DEVICES.contains(&name) || device {
        return Err(format!("\"{name}\" is a device name on Windows, it cannot be a folder"));
    }
    if name == "orosmo" {
        return Err("\"orosmo\" is the engine".to_string());
    }
    Ok(())
}

/// Chemin écrit dans le manifeste ou fichier du module : relatif, avec `/`, sans `..`, et sans caractère que make ou le shell
/// découperait (espace, `$`, `#`, `:`…).
pub(crate) fn valid_path(path: &str) -> Result<(), String> {
    if path.is_empty() {
        return Err("empty path".to_string());
    }
    if let Some(c) = path.chars().find(|c| !(c.is_ascii_alphanumeric() || "._-+/".contains(*c))) {
        return Err(format!("\"{path}\": character '{c}' not allowed (letters, digits, '.', '_', '-', '+', and '/' between folders)"));
    }
    if path.starts_with('/') || path.split('/').any(|p| p.is_empty() || p == "." || p == "..") {
        return Err(format!("\"{path}\": expected a path inside the module, like \"src\" or \"res/noise.png\""));
    }
    Ok(())
}

fn valid_identifier(s: &str) -> bool {
    s.starts_with(|c: char| c.is_ascii_alphabetic() || c == '_') && s.chars().all(|c| c.is_ascii_alphanumeric() || c == '_')
}

pub(crate) fn kind(v: &Value) -> &'static str {
    match v {
        Value::Null => "null",
        Value::Bool(_) => "a boolean",
        Value::Number(_) => "a number",
        Value::String(_) => "a string",
        Value::Array(_) => "an array",
        Value::Object(_) => "an object",
    }
}

/// Distance de Levenshtein : lettres à ajouter, retirer ou changer pour passer de `a` à `b` (`licence` et `license` : 1).
pub(crate) fn distance(a: &str, b: &str) -> usize {
    let mut row: Vec<usize> = (0..=b.chars().count()).collect();
    for (i, ca) in a.chars().enumerate() {
        let mut diagonal = row[0];
        row[0] = i + 1;
        for (j, cb) in b.chars().enumerate() {
            let replaced = diagonal + usize::from(ca != cb);
            diagonal = row[j + 1];
            row[j + 1] = replaced.min(row[j] + 1).min(row[j + 1] + 1);
        }
    }
    row[b.chars().count()]
}

fn text(o: &Map<String, Value>, key: &str, p: &mut Problems) -> String {
    match o.get(key) {
        None => String::new(),
        Some(Value::String(s)) if s.trim().is_empty() => {
            p.error(key, "empty");
            String::new()
        }
        Some(Value::String(s)) => s.clone(),
        Some(v) => {
            p.error(key, format!("expected a string, found {}", kind(v)));
            String::new()
        }
    }
}

fn required_text(o: &Map<String, Value>, key: &str, p: &mut Problems) -> String {
    if !o.contains_key(key) {
        p.error(key, "missing");
    }
    text(o, key, p)
}

/// Dossiers du module. Un dossier contenu dans un autre de la même liste ferait compiler ou copier ses fichiers deux fois.
fn folders(o: &Map<String, Value>, key: &str, p: &mut Problems) -> Vec<String> {
    let out = list(o, key, key, valid_path, p);
    for inner in &out {
        if let Some(outer) = out.iter().find(|d| inner.strip_prefix(d.as_str()).is_some_and(|r| r.starts_with('/'))) {
            p.error(key, format!("\"{inner}\" is already in \"{outer}\""));
        }
    }
    out
}

/// Liste de textes ; `check` valide chaque élément. Un doublon est une erreur.
fn list(o: &Map<String, Value>, key: &str, place: &str, check: fn(&str) -> Result<(), String>, p: &mut Problems) -> Vec<String> {
    let Some(value) = o.get(key) else { return Vec::new() };
    let Value::Array(items) = value else {
        p.error(place, format!("expected an array of strings, found {}", kind(value)));
        return Vec::new();
    };
    let mut out: Vec<String> = Vec::new();
    for (i, item) in items.iter().enumerate() {
        let at = format!("{place}[{i}]");
        match item {
            Value::String(s) if out.contains(s) => p.error(at, format!("\"{s}\" is listed twice")),
            Value::String(s) => match check(s) {
                Ok(()) => out.push(s.clone()),
                Err(e) => p.error(at, e),
            },
            v => p.error(at, format!("expected a string, found {}", kind(v))),
        }
    }
    out
}

fn not_empty(s: &str) -> Result<(), String> {
    if s.trim().is_empty() { Err("empty".to_string()) } else { Ok(()) }
}

fn archive_path(s: &str) -> Result<(), String> {
    valid_path(s)?;
    if s.ends_with(".a") { Ok(()) } else { Err(format!("\"{s}\": expected a static archive (.a)")) }
}

/// Paquet vcpkg, avec ses fonctions éventuelles : `fmt`, `imgui[docking-experimental]`.
pub(crate) fn vcpkg_port(s: &str) -> Result<(), String> {
    let word = |w: &str| !w.is_empty() && w.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '-');
    let (name, features) = match s.split_once('[') {
        None => (s, None),
        Some((n, f)) => (n, Some(f.strip_suffix(']').unwrap_or(""))),
    };
    if word(name) && features.is_none_or(|f| f.split(',').all(word)) {
        Ok(())
    } else {
        Err(format!("\"{s}\": expected a vcpkg package, like \"fmt\" or \"imgui[docking-experimental]\""))
    }
}

pub(crate) fn requirement(text: &str) -> Result<VersionReq, String> {
    VersionReq::parse(text).map_err(|e| format!("\"{text}\": {e} (expected a version requirement, like \"^0.11\" or \">=0.11, <0.13\")"))
}

/// Une seule version possible : `=x.y.z`.
fn is_exact(req: &VersionReq) -> bool {
    matches!(req.comparators.as_slice(), [c] if c.op == Op::Exact && c.minor.is_some() && c.patch.is_some())
}

fn libs(o: &Map<String, Value>, p: &mut Problems) -> Vec<Libs> {
    let Some(value) = o.get("libs") else { return Vec::new() };
    let Value::Array(items) = value else {
        p.error("libs", format!("expected an array of objects, found {}", kind(value)));
        return Vec::new();
    };
    let mut out: Vec<Libs> = Vec::new();
    for (i, item) in items.iter().enumerate() {
        let at = format!("libs[{i}]");
        let Value::Object(lib) = item else {
            p.error(at, format!("expected an object, found {}", kind(item)));
            continue;
        };
        for key in lib.keys().filter(|k| !["platform", "build", "files"].contains(&k.as_str())) {
            p.error(format!("{at}.{key}"), "unknown key (expected platform, build, files)");
        }
        let mut choice = |key: &str, allowed: &[&str]| match lib.get(key) {
            Some(Value::String(s)) if allowed.contains(&s.as_str()) => Some(s.clone()),
            Some(v) => {
                p.error(format!("{at}.{key}"), format!("{v}: expected one of {}", allowed.join(", ")));
                None
            }
            None => {
                p.error(format!("{at}.{key}"), "missing");
                None
            }
        };
        let platform = choice("platform", &PLATFORMS);
        let build = choice("build", &BUILDS);
        let files = list(lib, "files", &format!("{at}.files"), archive_path, p);
        if lib.get("files").is_none_or(|f| f.as_array().is_some_and(Vec::is_empty)) {
            p.error(format!("{at}.files"), "at least one archive expected");
        }
        if let (Some(platform), Some(build)) = (platform, build) {
            if out.iter().any(|l| l.platform == platform && l.build == build) {
                p.error(at, format!("{platform} {build} is described twice"));
            } else {
                out.push(Libs { platform, build, files });
            }
        }
    }
    out
}

/// Lit un manifeste. `Err` : au moins une erreur (les avertissements y sont aussi) ; `Ok` : le manifeste et ses avertissements.
pub fn parse(source: &str) -> Result<(Manifest, Vec<Problem>), Vec<Problem>> {
    let mut p = Problems::default();
    let o = match serde_json::from_str::<Value>(source) {
        Ok(Value::Object(o)) => o,
        Ok(v) => {
            p.error(FILE_NAME, format!("expected an object, found {}", kind(&v)));
            return Err(p.0);
        }
        Err(e) => {
            p.error(format!("{FILE_NAME}:{}:{}", e.line(), e.column()), format!("invalid JSON: {e}"));
            return Err(p.0);
        }
    };
    // Le format d'abord : un manifeste plus récent que l'outil a peut-être des clés inconnues ici, sans être fautif.
    match o.get("schema") {
        Some(v) if v.as_u64() == Some(SCHEMA) => {}
        Some(v) if v.as_u64().is_some_and(|n| n > SCHEMA) => {
            p.error("schema", format!("{v}: this module needs a newer orosmo tool (this one reads {SCHEMA}): run `orosmo self-update`"));
            return Err(p.0);
        }
        Some(v) => p.error("schema", format!("{v}: expected {SCHEMA}")),
        None => p.error("schema", format!("missing (expected {SCHEMA})")),
    }
    for key in o.keys().filter(|k| !KEYS.contains(&k.as_str()) && k.as_str() != PROVIDES) {
        let near = KEYS.iter().chain([&PROVIDES]).find(|k| distance(k, key) <= 2);
        p.error(key.clone(), match near {
            Some(k) => format!("unknown key: did you mean \"{k}\"?"),
            None => "unknown key (see docs/MODULES_AND_ADDONS.md)".to_string(),
        });
    }

    let name = required_text(&o, "name", &mut p);
    if !name.is_empty() && let Err(e) = valid_name(&name) {
        p.error("name", e);
    }
    let version_text = required_text(&o, "version", &mut p);
    let version = Version::parse(&version_text).unwrap_or_else(|e| {
        if !version_text.is_empty() {
            p.error("version", format!("\"{version_text}\": {e} (expected x.y.z)"));
        }
        Version::new(0, 0, 0)
    });
    let engine_text = required_text(&o, "engine", &mut p);
    let engine = requirement(&engine_text).unwrap_or_else(|e| {
        if !engine_text.is_empty() {
            p.error("engine", e);
        }
        VersionReq::STAR
    });

    // Fiche affichée par le registre (M12) : le module s'installe sans, mais le registre la demandera.
    for key in ["description", "license"] {
        if !o.contains_key(key) {
            p.warning(key, "missing: an addon registry will ask for it");
        }
    }
    let homepage = text(&o, "homepage", &mut p);
    if !homepage.is_empty() && !homepage.starts_with("https://") {
        p.error("homepage", format!("\"{homepage}\": expected an https:// address"));
    }
    let thumbnail = text(&o, "thumbnail", &mut p);
    if !thumbnail.is_empty() {
        match valid_path(&thumbnail) {
            Err(e) => p.error("thumbnail", e),
            Ok(()) if ![".png", ".jpg", ".webp"].iter().any(|e| thumbnail.ends_with(e)) => {
                p.error("thumbnail", format!("\"{thumbnail}\": expected a .png, .jpg or .webp picture"));
            }
            Ok(()) => {}
        }
    }

    let entry = text(&o, "entry", &mut p);
    if !entry.is_empty() && !(entry.contains("::") && entry.split("::").all(valid_identifier)) {
        p.error("entry", format!("\"{entry}\": expected a C++ function in a namespace, like \"fog::registerModule\""));
    }
    let include = folders(&o, "include", &mut p);
    let sources = folders(&o, "sources", &mut p);
    let libs = libs(&o, &mut p);
    let shaders = folders(&o, "shaders", &mut p);
    let resources = folders(&o, "resources", &mut p);
    let vcpkg = list(&o, "vcpkg", "vcpkg", vcpkg_port, &mut p);
    let authors = list(&o, "authors", "authors", not_empty, &mut p);

    // Une liste vide ne compte pas ; une valeur du mauvais type a déjà son erreur.
    let empty = |key: &str| o.get(key).is_none_or(|v| v.as_array().is_some_and(Vec::is_empty));
    let content = ["include", "sources", "libs", "shaders", "resources"];
    if content.iter().all(|k| empty(k)) {
        p.error(FILE_NAME, format!("nothing to install: expected at least one of {}", content.join(", ")));
    }
    if !entry.is_empty() && empty("sources") && empty("libs") {
        p.error("entry", format!("\"{entry}\" is defined nowhere: the module has neither sources nor libs"));
    }
    // Une archive C++ n'est utilisable qu'avec le moteur exact qui a servi à la construire (disposition des classes, code inline).
    if !empty("libs") && !engine_text.is_empty() && !is_exact(&engine) {
        p.error("engine", format!("\"{engine_text}\": a module with prebuilt archives (libs) needs one exact engine version, like \"=0.11.0\""));
    }

    let mut dependencies = Vec::new();
    match o.get("dependencies") {
        None => {}
        Some(Value::Object(deps)) => {
            for (dep, req) in deps {
                let at = format!("dependencies.{dep}");
                if let Err(e) = valid_name(dep) {
                    p.error(at, e);
                } else if *dep == name {
                    p.error(at, "a module cannot depend on itself");
                } else if let Value::String(req) = req {
                    match requirement(req) {
                        Ok(r) => dependencies.push((dep.clone(), r)),
                        Err(e) => p.error(at, e),
                    }
                } else {
                    p.error(at, format!("expected a version requirement, found {}", kind(req)));
                }
            }
        }
        Some(v) => p.error("dependencies", format!("expected an object {{\"name\": \"^1.0\"}}, found {}", kind(v))),
    }

    let known = |s: &str| if s == RAY_QUERY { Ok(()) } else { Err(format!("\"{s}\": unknown (expected \"{RAY_QUERY}\")")) };
    let device_features = list(&o, "deviceFeatures", "deviceFeatures", known, &mut p);
    if !device_features.is_empty() && !o.contains_key("entry") {
        p.error("deviceFeatures", "needs \"entry\": only a module started with the application asks for them");
    }

    let (mut render_features, mut components) = (Vec::new(), Vec::new());
    match o.get(PROVIDES) {
        None => {}
        Some(Value::Object(provides)) => {
            for key in provides.keys().filter(|k| !["renderFeatures", "components"].contains(&k.as_str())) {
                p.error(format!("{PROVIDES}.{key}"), "unknown key (expected renderFeatures, components)");
            }
            render_features = list(provides, "renderFeatures", "provides.renderFeatures", not_empty, &mut p);
            components = list(provides, "components", "provides.components", not_empty, &mut p);
        }
        Some(v) => p.error(PROVIDES, format!("expected an object, found {}", kind(v))),
    }

    let title = text(&o, "title", &mut p);
    let manifest = Manifest {
        title: if title.is_empty() { name.clone() } else { title },
        description: text(&o, "description", &mut p),
        license: text(&o, "license", &mut p),
        name, version, engine, authors, homepage, thumbnail, entry, include, sources, libs, shaders, resources, dependencies, vcpkg,
        device_features, render_features, components,
    };
    if has_errors(&p.0) { Err(p.0) } else { Ok((manifest, p.0)) }
}

/// Fichiers sous `dir` (chemins relatifs à `root`, avec `/`), triés. Un lien symbolique est une erreur : copié ailleurs, il
/// viserait autre chose, ou un fichier hors du module.
fn files_under(root: &Path, dir: &str, p: &mut Problems) -> Vec<String> {
    let mut out = Vec::new();
    let mut todo = vec![dir.to_string()];
    while let Some(d) = todo.pop() {
        let entries = match fs::read_dir(root.join(&d)) {
            Ok(e) => e,
            Err(e) => {
                p.error(d, format!("unreadable folder: {e}"));
                continue;
            }
        };
        for entry in entries.flatten() {
            let name = entry.file_name().to_string_lossy().into_owned();
            let rel = format!("{d}/{name}");
            match entry.file_type() {
                Ok(t) if t.is_symlink() => p.error(rel, "symbolic link: a module must contain the file itself"),
                Ok(t) if t.is_dir() => todo.push(rel),
                Ok(_) => out.push(rel),
                Err(e) => p.error(rel, format!("unreadable: {e}")),
            }
        }
    }
    out.sort();
    out
}

/// Le composant `rel` de `root` existe et n'est atteint par aucun lien symbolique.
fn exists_inside(root: &Path, rel: &str) -> Result<fs::Metadata, String> {
    let mut path = root.to_path_buf();
    let mut found = Err("not found in the module".to_string());
    for part in rel.split('/') {
        path.push(part);
        match fs::symlink_metadata(&path) {
            Ok(m) if m.file_type().is_symlink() => return Err("symbolic link: a module must contain the file itself".to_string()),
            Ok(m) => found = Ok(m),
            Err(_) => return Err("not found in the module".to_string()),
        }
    }
    found
}

/// Compare le manifeste aux fichiers de `root` (dossier qui contient `module.json`).
pub fn check_files(root: &Path, m: &Manifest) -> Vec<Problem> {
    let mut p = Problems::default();
    let mut files: Vec<String> = Vec::new();
    for (key, dirs) in [("include", &m.include), ("sources", &m.sources), ("shaders", &m.shaders), ("resources", &m.resources)] {
        for dir in dirs {
            match exists_inside(root, dir) {
                Err(e) => p.error(key, format!("\"{dir}\": {e}")),
                Ok(meta) if !meta.is_dir() => p.error(key, format!("\"{dir}\" is a file, expected a folder")),
                Ok(_) => {
                    let found = files_under(root, dir, &mut p);
                    let is = |f: &String, ext: &[&str]| ext.iter().any(|e| f.ends_with(e));
                    if found.is_empty() {
                        p.error(key, format!("\"{dir}\" is empty"));
                    } else if key == "sources" && !found.iter().any(|f| is(f, &[".cpp", ".c"])) {
                        p.error(key, format!("\"{dir}\" has no .cpp nor .c file"));
                    }
                    // Tous les modules partagent les mêmes chemins d'inclusion : `fog/fog.hpp` ne se confond avec rien.
                    if key == "include" {
                        for f in found.iter().filter(|f| !f[dir.len() + 1..].contains('/')) {
                            p.warning(f.clone(), format!("header at the top of the include folder: move it to {dir}/{}/ to avoid name clashes", m.name));
                        }
                    }
                    files.extend(found);
                }
            }
        }
    }
    let single = m.libs.iter().enumerate().flat_map(|(i, l)| l.files.iter().map(move |f| (format!("libs[{i}].files"), f)));
    for (key, file) in single.chain((!m.thumbnail.is_empty()).then(|| ("thumbnail".to_string(), &m.thumbnail))) {
        match exists_inside(root, file) {
            Err(e) => p.error(key, format!("\"{file}\": {e}")),
            Ok(meta) if !meta.is_file() => p.error(key, format!("\"{file}\" is not a file")),
            Ok(_) => files.push(file.clone()),
        }
    }
    files.sort();
    files.dedup();
    // Linux distingue `Fog.hpp` et `fog.hpp`, Windows et macOS non : l'un des deux y disparaîtrait à l'extraction.
    let mut seen: HashMap<String, &String> = HashMap::new();
    for f in &files {
        if let Err(e) = valid_path(f) {
            p.error(f.clone(), e);
        }
        if let Some(other) = seen.insert(f.to_lowercase(), f) {
            p.error(f.clone(), format!("same name as {other} on Windows and macOS (only the case differs)"));
        }
    }
    p.0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::home::tests::temp_dir;

    const MINIMAL: &str = r#""schema": 1, "name": "fog", "version": "1.2.0", "engine": "^0.11", "description": "d", "license": "MIT""#;

    /// Manifeste minimal complété par `more` (clés en plus).
    fn with(more: &str) -> Result<(Manifest, Vec<Problem>), Vec<Problem>> {
        parse(&format!("{{{MINIMAL}, {more}}}"))
    }

    /// Place des erreurs d'un manifeste refusé, triées.
    fn error_places(r: Result<(Manifest, Vec<Problem>), Vec<Problem>>) -> Vec<String> {
        let mut places: Vec<String> = r.expect_err("accepted").into_iter().filter(|p| p.level == Level::Error).map(|p| p.place).collect();
        places.sort();
        places
    }

    #[test]
    fn reads_every_field() {
        let text = r#"{
            "schema": 1, "name": "volumetric-fog", "version": "1.2.0-beta.1", "engine": ">=0.11, <0.13",
            "title": "Volumetric fog", "description": "Fog lit by the sun.", "authors": ["A. Dev"], "license": "MIT",
            "homepage": "https://example.org/fog", "thumbnail": "thumbnail.png", "entry": "fog::registerModule",
            "include": ["include"], "sources": ["src"], "shaders": ["shaders"], "resources": ["res"],
            "dependencies": {"noise": "^1.0"}, "vcpkg": ["fmt", "imgui[docking-experimental]"],
            "provides": {"renderFeatures": ["fog.volume"], "components": ["fog::Volume"]}
        }"#;
        let (m, problems) = parse(text).unwrap();
        assert_eq!(problems, []);
        assert_eq!((m.name.as_str(), m.version.to_string().as_str(), m.title.as_str()), ("volumetric-fog", "1.2.0-beta.1", "Volumetric fog"));
        assert!(m.engine.matches(&Version::new(0, 12, 4)) && !m.engine.matches(&Version::new(0, 13, 0)));
        assert_eq!(m.entry, "fog::registerModule");
        assert_eq!((m.include.len(), m.sources.len(), m.shaders.len(), m.resources.len()), (1, 1, 1, 1));
        assert_eq!(m.dependencies.len(), 1);
        assert!(m.dependencies[0].0 == "noise" && m.dependencies[0].1.matches(&Version::new(1, 4, 0)));
        assert_eq!(m.vcpkg, ["fmt", "imgui[docking-experimental]"]);
        assert_eq!((m.render_features, m.components), (vec!["fog.volume".to_string()], vec!["fog::Volume".to_string()]));
    }

    /// Les exemples de `docs/MODULES_AND_ADDONS.md` et de la page du site restent valides.
    #[test]
    fn the_examples_of_the_documentation_are_valid() {
        let doc = include_str!("../../../docs/MODULES_AND_ADDONS.md").replace("\r\n", "\n");
        let blocks: Vec<&str> = doc.split("```json\n").skip(1).map(|b| b.split("```").next().unwrap()).collect();
        assert_eq!(blocks.len(), 2);
        let (m, problems) = parse(blocks[0]).unwrap();
        assert_eq!((m.name.as_str(), problems.len()), ("fog", 0));
        let libs = blocks[1].trim_start().strip_prefix("\"engine\": \"=0.11.0\",").unwrap();
        let (m, _) = parse(&format!("{{{}, {libs}}}", MINIMAL.replace("^0.11", "=0.11.0"))).unwrap();
        assert_eq!(m.libs.len(), 2);

        let page = include_str!("../../../site/src/content/docs/reference/manifeste-module.md").replace("\r\n", "\n");
        let example = page.split("```json\n").nth(1).unwrap().split("```").next().unwrap();
        assert_eq!(parse(example).unwrap().1, []);
    }

    #[test]
    fn every_problem_is_reported_at_once() {
        let text = r#"{"schema": 1, "name": "Fog", "version": "1.2", "engine": "latest", "sources": "src", "sourcs": [], "homepage": "http://x"}"#;
        assert_eq!(error_places(parse(text)), ["engine", "homepage", "name", "sources", "sourcs", "version"]);
        assert_eq!(error_places(parse("{}")), ["engine", "module.json", "name", "schema", "version"]);
        // Faute de frappe : la bonne clé est proposée ; clé sans rapport : renvoi au document.
        let message = |key: &str| with(&format!(r#""sources": ["src"], "{key}": "MIT""#)).unwrap_err()[0].message.clone();
        assert_eq!(message("licence"), "unknown key: did you mean \"license\"?");
        assert!(message("price").contains("docs/MODULES_AND_ADDONS.md"));
        assert_eq!((distance("fog", "fog"), distance("", "fog"), distance("sourcs", "sources"), distance("abc", "xyz")), (0, 3, 1, 3));
        // Fiche incomplète : avertissements seulement.
        let (m, problems) = parse(r#"{"schema": 1, "name": "fog", "version": "1.0.0", "engine": "^0.11", "include": ["include"]}"#).unwrap();
        assert_eq!(m.title, "fog");
        assert_eq!(problems.iter().map(|p| (p.level, p.place.as_str())).collect::<Vec<_>>(), [(Level::Warning, "description"), (Level::Warning, "license")]);
    }

    #[test]
    fn invalid_json_gives_the_line() {
        let problems = parse("{\n  \"schema\": 1,\n  oops\n}").unwrap_err();
        assert_eq!(problems.len(), 1);
        assert!(problems[0].place.starts_with("module.json:3:"), "{problems:?}");
        assert_eq!(error_places(parse("[1]")), ["module.json"]);
    }

    #[test]
    fn a_newer_format_asks_for_a_newer_tool_and_nothing_else() {
        let problems = parse(r#"{"schema": 2, "name": 3, "futureKey": true}"#).unwrap_err();
        assert_eq!(problems.len(), 1);
        assert!(problems[0].message.contains("orosmo self-update"), "{problems:?}");
        assert_eq!(error_places(parse(&format!("{{{}, \"sources\": [\"src\"]}}", MINIMAL.replace("\"schema\": 1", "\"schema\": \"1\"")))), ["schema"]);
    }

    #[test]
    fn names_are_folders_everywhere() {
        for ok in ["fog", "volumetric-fog", "noise_3d", "a1"] {
            assert_eq!(valid_name(ok), Ok(()), "{ok}");
        }
        for bad in ["", "f", "Fog", "3d", "-fog", "fog.v2", "fog/x", "..", "fo g", "brouillardé", "con", "com1", "orosmo", &"a".repeat(65)] {
            assert!(valid_name(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn paths_stay_inside_the_module() {
        for ok in ["src", "res/noise.png", "lib/linux-x64/libfog.a", "a+b/_c-d.e"] {
            assert_eq!(valid_path(ok), Ok(()), "{ok}");
        }
        for bad in ["", "/etc", "../x", "src/../..", "src/./x", "src//x", "src/", ".", "C:/x", "a\\b", "my src", "$(HOME)", "a#b", "a;b", "é"] {
            assert!(valid_path(bad).is_err(), "{bad}");
        }
        assert_eq!(error_places(with(r#""sources": ["src", "src"], "shaders": ["../shaders", 3]"#)), ["shaders[0]", "shaders[1]", "sources[1]"]);
        // Un dossier dans un autre de la même liste : fichiers compilés deux fois.
        assert_eq!(error_places(with(r#""sources": ["src", "src/extra"]"#)), ["sources"]);
        assert!(with(r#""sources": ["src", "src2"], "include": ["src"]"#).is_ok());
    }

    #[test]
    fn entry_is_a_function_the_module_defines() {
        assert!(with(r#""sources": ["src"], "entry": "fog::detail::start""#).is_ok());
        for bad in ["start", "fog::", "::start", "fog::start()", "fog:start", "fog::3d", "fog::a b"] {
            assert_eq!(error_places(with(&format!(r#""sources": ["src"], "entry": "{bad}""#))), ["entry"], "{bad}");
        }
        assert_eq!(error_places(with(r#""include": ["include"], "entry": "fog::start""#)), ["entry"]);
        // Des listes vides ne définissent ni n'installent rien.
        assert_eq!(error_places(with(r#""include": ["include"], "sources": [], "entry": "fog::start""#)), ["entry"]);
        assert_eq!(error_places(with(r#""sources": [], "libs": [], "resources": []"#)), ["module.json"]);
    }

    #[test]
    fn prebuilt_archives_need_the_exact_engine() {
        let libs = r#""libs": [{"platform": "linux-x64", "build": "release", "files": ["lib/libfog.a"]}]"#;
        assert_eq!(error_places(with(libs)), ["engine"]);
        let exact = |more: &str| parse(&format!("{{{}, {more}}}", MINIMAL.replace("^0.11", "=0.11.0")));
        let (m, _) = exact(libs).unwrap();
        assert_eq!(m.libs, [Libs { platform: "linux-x64".into(), build: "release".into(), files: vec!["lib/libfog.a".into()] }]);
        assert_eq!(error_places(parse(&format!("{{{}, {libs}}}", MINIMAL.replace("^0.11", "=0.11")))), ["engine"]);

        let twice = r#""libs": [{"platform": "linux-x64", "build": "debug", "files": ["a.a"]}, {"platform": "linux-x64", "build": "debug", "files": ["b.a"]}]"#;
        assert_eq!(error_places(exact(twice)), ["libs[1]"]);
        let bad = r#""libs": [{"platform": "amiga", "files": ["fog.so"], "os": 1}, {"platform": "linux-x64", "build": "debug", "files": []}, 4]"#;
        assert_eq!(error_places(exact(bad)), ["libs[0].build", "libs[0].files[0]", "libs[0].os", "libs[0].platform", "libs[1].files", "libs[2]"]);
    }

    #[test]
    fn dependencies_and_provides() {
        let deps = r#""sources": ["src"], "dependencies": {"noise": "1", "fog": "^1.0", "Bad": "^1.0", "wind": 2, "rain": "new"}"#;
        assert_eq!(error_places(with(deps)), ["dependencies.Bad", "dependencies.fog", "dependencies.rain", "dependencies.wind"]);
        assert_eq!(error_places(with(r#""sources": ["src"], "dependencies": ["noise"]"#)), ["dependencies"]);
        assert_eq!(error_places(with(r#""sources": ["src"], "vcpkg": ["fmt", "Fmt", "imgui[", "imgui[]"]"#)), ["vcpkg[1]", "vcpkg[2]", "vcpkg[3]"]);
        assert_eq!(error_places(with(r#""sources": ["src"], "provides": {"features": [], "components": [""]}"#)), ["provides.components[0]", "provides.features"]);
    }

    #[test]
    fn device_features() {
        let (m, _) = with(r#""sources": ["src"], "entry": "fog::start", "deviceFeatures": ["rayQuery"]"#).unwrap();
        assert_eq!(m.device_features, [RAY_QUERY]);
        assert!(with(r#""sources": ["src"]"#).unwrap().0.device_features.is_empty());
        assert_eq!(error_places(with(r#""sources": ["src"], "entry": "fog::start", "deviceFeatures": ["rayquery", 1]"#)), ["deviceFeatures[0]", "deviceFeatures[1]"]);
        assert_eq!(error_places(with(r#""sources": ["src"], "deviceFeatures": ["rayQuery"]"#)), ["deviceFeatures"]);
    }

    #[test]
    fn files_match_the_manifest() {
        let root = temp_dir("manifest-files");
        let write = |f: &str| {
            fs::create_dir_all(root.join(f).parent().unwrap()).unwrap();
            fs::write(root.join(f), "x").unwrap();
        };
        let (m, _) = with(r#""include": ["include"], "sources": ["src"], "shaders": ["shaders"], "resources": ["res"], "thumbnail": "t.png""#).unwrap();
        let places = |m: &Manifest| check_files(&root, m).into_iter().map(|p| (p.level, p.place)).collect::<Vec<_>>();
        let error = |s: &str| (Level::Error, s.to_string());
        assert_eq!(places(&m), [error("include"), error("sources"), error("shaders"), error("resources"), error("thumbnail")]);

        for f in ["include/fog/fog.hpp", "src/fog.cpp", "shaders/fog.comp", "res/noise.png", "t.png"] {
            write(f);
        }
        assert_eq!(places(&m), []);
        // Un en-tête à la racine d'include/ peut masquer celui d'un autre module.
        write("include/util.hpp");
        assert_eq!(places(&m), [(Level::Warning, "include/util.hpp".to_string())]);
        fs::remove_file(root.join("include/util.hpp")).unwrap();
        // Nom que make découperait.
        write("src/my fog.cpp");
        assert_eq!(places(&m), [error("src/my fog.cpp")]);
        fs::remove_file(root.join("src/my fog.cpp")).unwrap();
        // Dossier de sources sans source, dossier vide.
        fs::rename(root.join("src/fog.cpp"), root.join("src/fog.txt")).unwrap();
        fs::remove_file(root.join("res/noise.png")).unwrap();
        assert_eq!(places(&m), [error("sources"), error("resources")]);
        fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(target_os = "linux")]
    #[test]
    fn names_that_differ_only_by_case_and_symlinks_are_refused() {
        let root = temp_dir("manifest-case");
        fs::create_dir_all(root.join("src")).unwrap();
        for f in ["src/Fog.cpp", "src/fog.cpp"] {
            fs::write(root.join(f), "x").unwrap();
        }
        let (m, _) = with(r#""sources": ["src"]"#).unwrap();
        // Dossier temporaire sur un disque insensible à la casse : un seul fichier, rien à voir.
        if fs::read_dir(root.join("src")).unwrap().count() == 2 {
            let problems = check_files(&root, &m);
            assert!(problems.len() == 1 && problems[0].place == "src/fog.cpp", "{problems:?}");
        }
        fs::remove_file(root.join("src/fog.cpp")).unwrap();
        std::os::unix::fs::symlink("/etc/hostname", root.join("src/link.cpp")).unwrap();
        let problems = check_files(&root, &m);
        assert!(problems.len() == 1 && problems[0].place == "src/link.cpp", "{problems:?}");
        fs::remove_dir_all(&root).unwrap();
        // Le dossier nommé par le manifeste est lui-même un lien.
        fs::create_dir_all(&root).unwrap();
        std::os::unix::fs::symlink("/etc", root.join("src")).unwrap();
        assert!(check_files(&root, &m).iter().any(|p| p.place == "sources" && p.message.contains("symbolic link")));
        fs::remove_dir_all(&root).unwrap();
    }
}
