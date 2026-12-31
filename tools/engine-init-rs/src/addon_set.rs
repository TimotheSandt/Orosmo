//! Addons d'un projet : `addons/<nom>/` (copie du module, gardée avec le jeu) et `orosmo.lock` (versions et empreintes). MOD-03.
//!
//! Les dossiers font foi : ce qui est dans `addons/` est compilé avec le jeu. Le verrou dit ce que l'outil y a mis, pour
//! reconnaître un addon modifié à la main avant de l'écraser.

use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};

use ring::signature::Ed25519KeyPair;
use semver::{Version, VersionReq};
use serde_json::{Value, json};

use crate::addon;
use crate::author;
use crate::home::normalize_version;
use crate::index::{PublicKey, VersionEntry};
use crate::install::{MODULE_LIMITS, extract_module_zip, sha256_hex};
use crate::manifest::{self, FILE_NAME, Level, Manifest};
use crate::project;

pub const ADDONS_DIR: &str = "addons";
pub const LOCK_NAME: &str = "orosmo.lock";
/// Lu par `make/engine.mk` : make ne sait pas lire du JSON.
const MAKE_NAME: &str = "addons.mk";
/// Compilé avec le jeu : dit au moteur quelles fonctions d'entrée appeler (`orosmo/app/module.hpp`).
const CPP_NAME: &str = "addons.cpp";
const LOCK_SCHEMA: u64 = 1;
/// Dossier du moteur (paquet ou dépôt) qui contient les modules livrés avec lui.
pub const ENGINE_MODULES: &str = "modules";
/// Provenance d'un module livré avec le moteur : `orosmo update` le remplace par celui du nouveau moteur.
const FROM_ENGINE: &str = "engine";

/// Modules d'un projet, par nom.
pub type Set = BTreeMap<String, Manifest>;

pub fn addons_dir(project: &Path) -> PathBuf {
    project.join(ADDONS_DIR)
}

/// Fichiers qui font partie du module : `module.json`, ce que le manifeste nomme, et à la racine sa licence et ses textes. Le
/// reste du dossier (essais, dépôt git, sorties de compilation) n'est ni installé ni empaqueté.
pub fn module_files(root: &Path, m: &Manifest) -> Result<Vec<String>, String> {
    let mut out = vec![FILE_NAME.to_string()];
    let mut todo: Vec<String> = m.include.iter().chain(&m.sources).chain(&m.shaders).chain(&m.resources).cloned().collect();
    let read = |dir: &Path| fs::read_dir(dir).map_err(|e| format!("cannot read {}: {e}", dir.display()));
    while let Some(dir) = todo.pop() {
        for entry in read(&root.join(&dir))? {
            let entry = entry.map_err(|e| format!("cannot read {}: {e}", root.join(&dir).display()))?;
            let rel = format!("{dir}/{}", entry.file_name().to_string_lossy());
            if entry.path().is_dir() { todo.push(rel) } else { out.push(rel) }
        }
    }
    out.extend(m.libs.iter().flat_map(|l| l.files.iter().cloned()));
    out.extend((!m.thumbnail.is_empty()).then(|| m.thumbnail.clone()));
    for entry in read(root)?.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        let upper = name.to_uppercase();
        if entry.path().is_file() && ["README", "LICENSE", "LICENCE", "COPYING", "NOTICE", "CHANGELOG"].iter().any(|p| upper.starts_with(p)) {
            out.push(name);
        }
    }
    out.sort();
    out.dedup(); // un même dossier peut être à la fois `include` et `sources`
    Ok(out)
}

/// Tous les fichiers du dossier `root` (chemins relatifs, avec `/`), triés : ce qu'un remplacement ou un retrait ferait perdre. Un
/// dépôt git compte pour une entrée ; les fichiers que les systèmes sèment dans les dossiers ne comptent pas.
fn inventory(root: &Path) -> Result<Vec<String>, String> {
    const NOISE: [&str; 3] = [".DS_Store", "Thumbs.db", "desktop.ini"];
    let mut out = Vec::new();
    let mut todo = vec![String::new()];
    while let Some(dir) = todo.pop() {
        let full = root.join(&dir);
        let failed = |e: std::io::Error| format!("cannot read {}: {e}", full.display());
        for entry in fs::read_dir(&full).map_err(failed)? {
            let entry = entry.map_err(failed)?;
            let name = entry.file_name().to_string_lossy().into_owned();
            let rel = if dir.is_empty() { name.clone() } else { format!("{dir}/{name}") };
            if entry.file_type().map_err(failed)?.is_dir() && name != ".git" {
                todo.push(rel);
            } else if !NOISE.contains(&name.as_str()) {
                out.push(rel);
            }
        }
    }
    out.sort();
    Ok(out)
}

/// Empreinte d'un dossier de module : noms et contenus de tous ses fichiers, donc aussi de ceux qu'on y a ajoutés. Les fins de ligne
/// d'un texte ne comptent pas, git les change d'une plateforme à l'autre.
pub fn fingerprint(root: &Path) -> Result<String, String> {
    let mut lines = String::new();
    for rel in inventory(root)? {
        let path = root.join(&rel);
        if rel == ".git" || rel.ends_with("/.git") || path.is_symlink() {
            lines += &format!("-  {rel}\n");
            continue;
        }
        let mut data = fs::read(&path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
        if !data.contains(&0) && data.contains(&b'\r') {
            let mut kept = Vec::with_capacity(data.len());
            for (i, b) in data.iter().enumerate() {
                if !(*b == b'\r' && data.get(i + 1) == Some(&b'\n')) {
                    kept.push(*b);
                }
            }
            data = kept;
        }
        lines += &format!("{}  {rel}\n", sha256_hex(&data));
    }
    Ok(sha256_hex(lines.as_bytes()))
}

/// Modules présents dans `addons/`. Un dossier sans `module.json` est ignoré ; un manifeste fautif, ou qui ne porte pas le nom de son
/// dossier, est une erreur.
pub fn installed(project: &Path) -> Result<Set, String> {
    let mut out = Set::new();
    let dir = addons_dir(project);
    // Un dossier illisible n'est pas un dossier absent : le verrou serait vidé.
    let failed = |e: std::io::Error| format!("cannot read {}: {e}", dir.display());
    let entries = match fs::read_dir(&dir) {
        Ok(entries) => entries,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(out),
        Err(e) => return Err(failed(e)),
    };
    for entry in entries {
        let entry = entry.map_err(failed)?;
        let folder = entry.file_name().to_string_lossy().into_owned();
        if folder.starts_with('.') || !entry.path().join(FILE_NAME).is_file() {
            continue;
        }
        let m = read_module(&entry.path())?;
        if m.name != folder {
            return Err(format!("{ADDONS_DIR}/{folder}: the module is named \"{}\": rename the folder", m.name));
        }
        out.insert(folder, m);
    }
    Ok(out)
}

/// Module valide du dossier `root`, fichiers compris ; ses erreurs réunies sinon.
fn read_module(root: &Path) -> Result<Manifest, String> {
    let (m, problems) = addon::check(root);
    let errors: Vec<String> =
        problems.iter().filter(|p| p.level == Level::Error).map(|p| format!("\n  {}: {}", p.place, p.message)).collect();
    match m {
        Some(m) if errors.is_empty() => Ok(m),
        _ => Err(format!("{} is not a valid module:{}", root.display(), errors.concat())),
    }
}

/// Ordre d'initialisation : chaque module après ceux dont il dépend, par ordre alphabétique sinon. `Err` : les modules qui
/// dépendent les uns des autres en rond.
pub fn order(set: &Set) -> Result<Vec<String>, Vec<String>> {
    let mut out: Vec<String> = Vec::new();
    while out.len() < set.len() {
        let ready = set.iter().find(|(name, m)| {
            !out.contains(name) && m.dependencies.iter().all(|(d, _)| !set.contains_key(d) || out.contains(d))
        });
        match ready {
            Some((name, _)) => out.push(name.clone()),
            None => return Err(set.keys().filter(|n| !out.contains(n)).cloned().collect()),
        }
    }
    Ok(out)
}

/// Ce qui empêche ces modules d'aller ensemble : dépendance absente ou trop ancienne, dépendances en rond, même nom apporté deux
/// fois.
pub fn conflicts(set: &Set) -> Vec<String> {
    let mut out = Vec::new();
    for (name, m) in set {
        for (dep, req) in &m.dependencies {
            match set.get(dep) {
                None => out.push(format!("{name} needs {dep} {req}: not installed")),
                Some(d) if !req.matches(&d.version) => out.push(format!("{name} needs {dep} {req}: {} is installed", d.version)),
                Some(_) => {}
            }
        }
    }
    if let Err(cycle) = order(set) {
        out.push(format!("these modules depend on each other: {}", cycle.join(", ")));
    }
    let list = |what: &str, names: fn(&Manifest) -> &Vec<String>| {
        let mut seen: BTreeMap<&String, &String> = BTreeMap::new();
        let mut found = Vec::new();
        for (module, m) in set {
            for n in names(m) {
                if let Some(other) = seen.insert(n, module) {
                    found.push(format!("{other} and {module} both provide the {what} \"{n}\""));
                }
            }
        }
        found
    };
    let mut entries: BTreeMap<&String, &String> = BTreeMap::new();
    for (module, m) in set.iter().filter(|(_, m)| !m.entry.is_empty()) {
        if let Some(other) = entries.insert(&m.entry, module) {
            out.push(format!("{other} and {module} have the same entry function {}", m.entry));
        }
    }
    out.extend(list("render feature", |m| &m.render_features));
    out.extend(list("component", |m| &m.components));
    out
}

/// Version du moteur du projet : celle du moteur que désigne `ENGINE_DIR`, sinon `config.mk`, sinon le moteur copié dans `orosmo/`.
pub fn project_engine(project: &Path) -> Option<Version> {
    let given = crate::doctor::engine_dir_override(project).and_then(|(dir, _)| fs::read_to_string(dir.join("VERSION")).ok());
    let config = || fs::read_to_string(project.join("config.mk")).ok().and_then(|c| project::read_orosmo_version(&c));
    let version = given.or_else(config).or_else(|| fs::read_to_string(project.join("orosmo").join("VERSION")).ok())?;
    Version::parse(&normalize_version(&version).ok()?).ok()
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Locked {
    pub version: String,
    /// D'où il vient : `engine`, `registry:official` ou `registry:<adresse>`, une adresse `https://`, ou `local:<nom du dossier ou de l'archive>` (jamais le chemin complet, le
    /// verrou est publié avec le jeu).
    pub source: String,
    pub sha256: String,
    /// Clé de l'auteur qui a signé l'archive (`author.rs`) : la suivante doit être signée par la même.
    pub author: Option<String>,
}

pub type Lock = BTreeMap<String, Locked>;

pub fn read_lock(project: &Path) -> Result<Lock, String> {
    let path = project.join(LOCK_NAME);
    let text = match fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Lock::new()),
        Err(e) => return Err(format!("cannot read {}: {e}", path.display())),
    };
    let bad = |why: &str| format!("{}: {why} (delete it and run `orosmo addon sync`)", path.display());
    let value: Value = serde_json::from_str(&text).map_err(|e| bad(&format!("invalid JSON: {e}")))?;
    match value["schema"].as_u64() {
        Some(LOCK_SCHEMA) => {}
        Some(n) if n > LOCK_SCHEMA => return Err(format!("{} needs a newer orosmo tool: run `orosmo self-update`", path.display())),
        _ => return Err(bad("unknown format")),
    }
    let entries = value["addons"].as_array().ok_or_else(|| bad("no \"addons\" list"))?;
    let mut out = Lock::new();
    for e in entries {
        let get = |k: &str| e[k].as_str().map(str::to_string).ok_or_else(|| bad(&format!("an addon has no \"{k}\"")));
        out.insert(get("name")?, Locked { version: get("version")?, source: get("source")?, sha256: get("sha256")?, author: e["author"].as_str().map(str::to_string) });
    }
    Ok(out)
}

/// Contenu d'`orosmo.lock`. `None` : aucun addon, pas de fichier.
fn lock_text(lock: &Lock) -> Option<String> {
    let entry = |(n, l): (&String, &Locked)| {
        let mut e = json!({"name": n, "version": l.version, "source": l.source, "sha256": l.sha256});
        if let Some(author) = &l.author {
            e["author"] = json!(author);
        }
        e
    };
    let addons: Vec<Value> = lock.iter().map(entry).collect();
    (!lock.is_empty()).then(|| format!("{:#}\n", json!({"schema": LOCK_SCHEMA, "addons": addons})))
}

/// Contenu d'`addons/addons.mk` : ce que `engine.mk` compile, lie et copie, dans l'ordre d'initialisation. Les chemins, relatifs à
/// `addons/`, n'ont aucun caractère spécial pour make (`manifest::valid_path`).
fn make_text(set: &Set) -> Result<String, String> {
    let names = order(set).map_err(|cycle| format!("these modules depend on each other: {}", cycle.join(", ")))?;
    let mut out = String::from("# Written by `orosmo addon` from addons/*/module.json. Do not edit: `orosmo addon sync` rewrites it.\n");
    let mut line = |var: &str, values: Vec<String>| {
        if !values.is_empty() {
            out += &format!("{var} := {}\n", values.join(" "));
        }
    };
    let modules: Vec<&Manifest> = names.iter().map(|n| &set[n]).collect();
    let dirs = |list: fn(&Manifest) -> &Vec<String>| -> Vec<String> {
        modules.iter().flat_map(|m| list(m).iter().map(|d| format!("{}/{d}", m.name))).collect()
    };
    line("ADDONS", names.clone());
    line("ADDON_INCLUDE_DIRS", dirs(|m| &m.include));
    line("ADDON_SOURCE_DIRS", dirs(|m| &m.sources));
    let copies = |kind: &str, list: fn(&Manifest) -> &Vec<String>| -> Vec<String> {
        modules.iter().flat_map(|m| list(m).iter().map(move |d| format!("{0}:{kind}:{0}/{d}", m.name))).collect()
    };
    line("ADDON_COPIES", [copies("shader", |m| &m.shaders), copies("res", |m| &m.resources)].concat());
    for platform in manifest::PLATFORMS {
        for build in manifest::BUILDS {
            let files = modules.iter().flat_map(|m| {
                m.libs.iter().filter(|l| l.platform == platform && l.build == build).flat_map(|l| l.files.iter().map(|f| format!("{}/{f}", m.name)))
            });
            line(&format!("ADDON_LIBS_{platform}_{build}"), files.collect());
        }
    }
    Ok(out)
}

/// Contenu d'`addons/addons.cpp` : les fonctions d'entrée, dans l'ordre de démarrage. `None` : aucun module n'en a.
fn cpp_text(set: &Set) -> Result<Option<String>, String> {
    let names = order(set).map_err(|cycle| format!("these modules depend on each other: {}", cycle.join(", ")))?;
    let modules: Vec<&Manifest> = names.iter().map(|n| &set[n]).filter(|m| !m.entry.is_empty()).collect();
    if modules.is_empty() {
        return Ok(None);
    }
    let mut out = String::from("// Written by `orosmo addon` from addons/*/module.json. Do not edit: `orosmo addon sync` rewrites it.\n");
    out += "// The entry functions of the modules: orosmo::app::Application::create calls them (orosmo/app/module.hpp).\n";
    out += "#include <orosmo/app/module.hpp>\n\n";
    for m in &modules {
        // `manifest::parse` garantit un espace de noms et des identifiants valides.
        let (space, function) = m.entry.rsplit_once("::").unwrap_or(("", &m.entry));
        out += &format!("namespace {space}\n{{\n::orosmo::core::Result<> {function}(::orosmo::app::ModuleContext &);\n}}\n");
    }
    out += "\nnamespace\n{\n";
    let mut lines = String::new();
    for (i, m) in modules.iter().enumerate() {
        // Seules les dépendances qui ont elles-mêmes une fonction d'entrée ont quelque chose à démarrer avant.
        let needed: Vec<String> = m.dependencies.iter().filter(|(d, _)| modules.iter().any(|o| o.name == *d)).map(|(d, _)| format!("\"{d}\"")).collect();
        let needs = if needed.is_empty() {
            String::new()
        } else {
            out += &format!("constexpr const char *kNeeds{i}[] = {{{}}};\n", needed.join(", "));
            format!(", kNeeds{i}")
        };
        // Écrit seulement s'il est demandé : le fichier d'un jeu existant ne change pas.
        let ray_query = match (m.device_features.iter().any(|f| f == manifest::RAY_QUERY), needs.is_empty()) {
            (false, _) => "",
            (true, true) => ", {}, true",
            (true, false) => ", true",
        };
        lines += &format!("    {{\"{}\", &::{}{needs}{ray_query}}},\n", m.name, m.entry);
    }
    out += &format!("constexpr ::orosmo::app::ModuleEntry kModules[] = {{\n{lines}}};\n");
    out += "[[maybe_unused]] const bool kKnown = ::orosmo::app::detail::setProjectModules(kModules);\n} // namespace\n";
    Ok(Some(out))
}

/// Fichiers de compilation accordés aux modules, `addons/addons.mk` et `addons/addons.cpp`, avec leur contenu (`None` : pas de fichier).
fn make_files(project: &Path, set: &Set) -> Result<[(PathBuf, Option<String>); 2], String> {
    let make = if set.is_empty() { None } else { Some(make_text(set)?) };
    Ok([(addons_dir(project).join(MAKE_NAME), make), (addons_dir(project).join(CPP_NAME), cpp_text(set)?)])
}

/// Écrit ces fichiers, tous ou aucun, et seulement ceux qui changent (leur date fait partie de la compilation).
fn write_files(project: &Path, files: &[(PathBuf, Option<String>)]) -> Result<(), String> {
    all_or_nothing(Swap::new(addons_dir(project)), |swap| files.iter().try_for_each(|(path, text)| swap.write(path, text.as_deref())))
}

fn write_make(project: &Path, set: &Set) -> Result<(), String> {
    write_files(project, &make_files(project, set)?)
}

/// Avant une compilation : un `module.json` changé à la main est pris en compte, sans toucher au verrou.
pub fn refresh_make(project: &Path) -> Result<(), String> {
    if !addons_dir(project).is_dir() {
        return Ok(());
    }
    let set = installed(project)?;
    let problems = conflicts(&set);
    if let Some(cycle) = problems.iter().find(|p| p.contains("depend on each other")) {
        return Err(cycle.clone());
    }
    problems.iter().for_each(|p| eprintln!("warning: {p}"));
    write_make(project, &set)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    Ok,
    /// Ses fichiers ne sont plus ceux que l'outil a installés.
    Modified,
    /// Dans `addons/`, mais pas dans le verrou : ajouté à la main.
    Unlisted,
}

pub fn state(project: &Path, m: &Manifest, lock: &Lock) -> Result<State, String> {
    let Some(locked) = lock.get(&m.name) else { return Ok(State::Unlisted) };
    let now = fingerprint(&addons_dir(project).join(&m.name))?;
    Ok(if now == locked.sha256 { State::Ok } else { State::Modified })
}

#[derive(Debug, Clone, PartialEq, Eq)]
enum Content {
    /// Dossier, ou archive sur le disque.
    Path(PathBuf),
    /// Archive téléchargée.
    Archive(Vec<u8>),
}

/// Module demandé : un dossier, une archive, un module du moteur ou une adresse. `origin` va dans le verrou.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Source {
    content: Content,
    origin: String,
    /// Module attendu, pour une mise à jour : une adresse qui en donne un autre est refusée.
    expected: Option<String>,
    /// Version annoncée par l'index d'un registre : l'archive doit donner celle-là.
    version: Option<Version>,
    /// Clé de l'auteur annoncée par ce même index, et si le propriétaire du registre a vérifié cette version.
    author: Option<PublicKey>,
    verified: bool,
    /// Dépendances annoncées par l'index : celles que l'outil a choisi d'installer avec.
    needs: Vec<(String, VersionReq)>,
}

/// Adresse d'une archive : `https` seulement, et sans mot de passe, puisque le verrou qui la garde est publié avec le jeu.
fn check_url(url: &str) -> Result<(), String> {
    let Some(rest) = url.strip_prefix("https://") else { return Err(format!("{url}: only https:// addresses are accepted")) };
    let host = rest.split(['/', '?', '#']).next().unwrap_or("");
    if host.is_empty() {
        return Err(format!("{url}: no host in this address"));
    }
    if host.contains('@') {
        return Err("an address with a user name or a password is refused: it would be written in orosmo.lock".to_string());
    }
    Ok(())
}

/// Télécharge l'archive d'une adresse `https`.
pub type Download<'a> = &'a dyn Fn(&str) -> Result<Vec<u8>, String>;

impl Source {
    pub fn local(path: impl Into<PathBuf>) -> Self {
        let path = path.into();
        let name = path.canonicalize().ok().and_then(|p| p.file_name().map(|n| n.to_string_lossy().into_owned())).unwrap_or_default();
        Source { content: Content::Path(path), origin: format!("local:{name}"), expected: None, version: None, author: None, verified: false, needs: Vec::new() }
    }

    fn of_engine(path: PathBuf) -> Self {
        Source { content: Content::Path(path), origin: FROM_ENGINE.to_string(), expected: None, version: None, author: None, verified: false, needs: Vec::new() }
    }

    fn url(url: &str, download: Download) -> Result<Self, String> {
        check_url(url)?;
        Ok(Source { content: Content::Archive(download(url)?), origin: url.to_string(), expected: None, version: None, author: None, verified: false, needs: Vec::new() })
    }

    /// Archive d'un registre (`resolve.rs`), déjà vérifiée avec l'index signé. `listed` : ce que l'index annonce ; `verified` : le
    /// propriétaire du registre a vérifié cette version lui-même.
    pub fn of_registry(bytes: Vec<u8>, origin: String, name: &str, listed: &VersionEntry, verified: bool) -> Self {
        let (version, author, needs) = (Some(listed.version.clone()), listed.author_key.clone(), listed.dependencies.clone());
        Source { content: Content::Archive(bytes), origin, expected: Some(name.to_string()), version, author, verified, needs }
    }

    /// Module `name` livré avec le moteur `engine`, s'il existe.
    pub fn engine_module(engine: &Path, name: &str) -> Self {
        Self::of_engine(engine.join(ENGINE_MODULES).join(name))
    }

    /// Empreinte de l'archive ; `None` pour un dossier.
    pub fn archive_sha256(&self) -> Result<Option<String>, String> {
        match &self.content {
            Content::Archive(bytes) => Ok(Some(sha256_hex(bytes))),
            Content::Path(p) if p.is_file() => fs::read(p).map(|b| Some(sha256_hex(&b))).map_err(|e| format!("cannot read {}: {e}", p.display())),
            Content::Path(_) => Ok(None),
        }
    }

    pub fn is_of_engine(&self) -> bool {
        self.origin == FROM_ENGINE
    }

    /// Archive prise à une adresse, que rien n'a vérifiée.
    pub fn is_download(&self) -> bool {
        matches!(self.content, Content::Archive(_)) && self.version.is_none()
    }

    /// `argument` d'`addon add` : une adresse, un chemin qui existe, sinon le nom d'un module livré avec le moteur du projet.
    pub fn from_argument(argument: &str, engine: Option<&Path>, download: Download) -> Result<Self, String> {
        if argument.contains("://") {
            return Self::url(argument, download);
        }
        if Path::new(argument).exists() || manifest::valid_name(argument).is_err() {
            return Ok(Self::local(argument));
        }
        let engine = engine.ok_or_else(|| format!("{argument}: no such folder or archive, and the engine of this project is not installed"))?;
        let path = engine.join(ENGINE_MODULES).join(argument);
        if path.join(FILE_NAME).is_file() {
            return Ok(Self::of_engine(path));
        }
        let names: Vec<String> = engine_modules(engine).into_keys().collect();
        let known = if names.is_empty() { "the engine of this project has no module".to_string() } else { format!("modules of the engine: {}", names.join(", ")) };
        Err(format!("{argument}: no such folder or archive ({known})"))
    }
}

/// Modules livrés avec le moteur `engine`. Un dossier fautif est ignoré : `make check` les vérifie dans le dépôt.
pub fn engine_modules(engine: &Path) -> Set {
    let entries = fs::read_dir(engine.join(ENGINE_MODULES)).into_iter().flatten().flatten();
    entries.filter_map(|e| read_module(&e.path()).ok()).map(|m| (m.name.clone(), m)).collect()
}

/// Module prêt à installer : copié dans un dossier caché de `addons/`, vérifié.
struct Staged {
    manifest: Manifest,
    dir: PathBuf,
    source: String,
    author: Option<PublicKey>,
}

/// Dossier temporaire retiré quoi qu'il arrive.
struct Cleanup(PathBuf);
impl Drop for Cleanup {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// Copie le module de `source` (dossier, ou archive `.zip`) dans `tmp`, ses fichiers seulement.
fn stage(from: &Source, tmp: &Path, index: usize) -> Result<Staged, String> {
    // Nom montré dans les messages : ce que l'utilisateur a donné, pas le dossier temporaire.
    let (shown, folder, bytes) = match &from.content {
        Content::Archive(bytes) => (from.origin.clone(), None, Some(bytes.clone())),
        Content::Path(p) if p.is_dir() => (p.display().to_string(), Some(p.clone()), None),
        Content::Path(p) if p.is_file() => {
            (p.display().to_string(), None, Some(fs::read(p).map_err(|e| format!("cannot read {}: {e}", p.display()))?))
        }
        Content::Path(p) => return Err(format!("{}: no such folder or archive", p.display())),
    };
    let root = folder.unwrap_or_else(|| tmp.join(format!("zip-{index}")));
    if let Some(bytes) = bytes {
        extract_module_zip(&bytes, &root, FILE_NAME, MODULE_LIMITS).map_err(|e| format!("{shown}: {e}"))?;
    }
    let manifest = read_module(&root).map_err(|e| e.replace(&root.display().to_string(), &shown))?;
    let dir = tmp.join(format!("module-{index}"));
    for rel in module_files(&root, &manifest)? {
        let dest = dir.join(&rel);
        let failed = |e: std::io::Error| format!("failed to write {}: {e}", dest.display());
        fs::create_dir_all(dest.parent().unwrap_or(&dir)).map_err(failed)?;
        // Lu puis écrit : un addon pris dans un dossier en lecture seule reste modifiable dans le projet.
        let data = fs::read(root.join(&rel)).map_err(|e| format!("cannot read {}: {e}", root.join(&rel).display()))?;
        fs::write(&dest, data).map_err(failed)?;
    }
    let author = author::verify(&root, &manifest).map_err(|e| format!("{shown}: {}: {e}", author::FILE))?;
    Ok(Staged { manifest, dir, source: from.origin.clone(), author })
}

/// Dossiers et fichiers échangés, avec ce qu'il faut pour revenir en arrière si la suite échoue : seulement par des renommages, qui
/// marchent aussi sur un disque plein.
struct Swap {
    /// Dossier caché de `addons/`, sur le même disque.
    tmp: PathBuf,
    /// Emplacement, et où l'ancien contenu est mis de côté.
    moved: Vec<(PathBuf, Option<PathBuf>)>,
}

impl Swap {
    fn new(tmp: PathBuf) -> Self {
        Swap { tmp, moved: Vec::new() }
    }

    /// Donne au fichier `dest` le contenu `text` (`None` : plus de fichier). Le nouveau est écrit à côté, l'ancien y est gardé.
    fn write(&mut self, dest: &Path, text: Option<&str>) -> Result<(), String> {
        if dest.is_dir() {
            return Err(format!("{} is a folder: a file is expected there", dest.display()));
        }
        let old = fs::read_to_string(dest).ok().map(|t| t.replace("\r\n", "\n"));
        if old.as_deref() == text && (text.is_some() || !dest.exists()) {
            return Ok(());
        }
        let beside = |what: &str| {
            let name = dest.file_name().unwrap_or_default().to_string_lossy();
            dest.with_file_name(format!(".{name}.{what}-{}", std::process::id()))
        };
        let (new, aside) = (beside("new"), beside("old"));
        let failed = |e: std::io::Error| {
            let _ = fs::remove_file(&new);
            format!("failed to write {}: {e}", dest.display())
        };
        if let Some(text) = text {
            fs::write(&new, text).map_err(failed)?;
        }
        let kept = dest.exists();
        if kept {
            fs::rename(dest, &aside).map_err(failed)?;
        }
        self.moved.push((dest.to_path_buf(), kept.then_some(aside)));
        if text.is_some() { fs::rename(&new, dest).map_err(failed) } else { Ok(()) }
    }

    /// Tout a réussi : les anciens fichiers partent (les anciens dossiers sont dans `tmp`, effacé par son propriétaire).
    fn done(self) {
        for old in self.moved.into_iter().filter_map(|(_, old)| old).filter(|o| o.is_file()) {
            let _ = fs::remove_file(old);
        }
    }

    /// Met `new` (rien pour un retrait) à la place de `dest`, dont l'ancien contenu est mis de côté.
    fn place(&mut self, new: Option<&Path>, dest: &Path) -> Result<(), String> {
        let failed = |e: std::io::Error| format!("failed to replace {}: {e}", dest.display());
        let old = if dest.exists() {
            let old = self.tmp.join(format!("old-{}", self.moved.len()));
            fs::rename(dest, &old).map_err(failed)?;
            Some(old)
        } else {
            None
        };
        self.moved.push((dest.to_path_buf(), old));
        new.map_or(Ok(()), |new| fs::rename(new, dest)).map_err(failed)
    }

    /// Remet tout comme avant. `Err` : ce qui n'a pas pu revenir, et où le trouver.
    fn undo(self) -> Result<(), String> {
        let mut lost = Vec::new();
        for (i, (dest, old)) in self.moved.iter().enumerate().rev() {
            if dest.is_dir() {
                let _ = fs::rename(dest, self.tmp.join(format!("undone-{i}")));
            } else if old.is_none() {
                let _ = fs::remove_file(dest); // un ancien fichier, lui, prend la place du nouveau en une fois
            }
            if let Some(old) = old && let Err(e) = fs::rename(old, dest) {
                lost.push(format!("{} could not be put back ({e}): it is in {}", dest.display(), old.display()));
            }
        }
        if lost.is_empty() { Ok(()) } else { Err(lost.join("\n  ")) }
    }
}

/// Ce que `change` échange, en entier ou pas du tout. L'erreur dit si quelque chose n'a pas pu revenir, et où le trouver.
fn all_or_nothing(mut swap: Swap, change: impl FnOnce(&mut Swap) -> Result<(), String>) -> Result<(), String> {
    let Err(e) = change(&mut swap) else {
        swap.done();
        return Ok(());
    };
    match swap.undo() {
        Ok(()) => Err(format!("{e}\n{UNCHANGED}")),
        Err(lost) => Err(format!("{e}\n  {lost}")),
    }
}
const UNCHANGED: &str = "nothing was changed";

/// Change les dossiers de `addons/` avec `change`, puis le verrou et les fichiers de compilation : tout, ou rien. `tmp` est effacé, sauf
/// s'il garde un dossier qui n'a pas pu revenir à sa place.
fn commit(project: &Path, tmp: Cleanup, after: (&Set, &Lock), change: impl FnOnce(&mut Swap) -> Result<(), String>) -> Result<(), String> {
    let files = make_files(project, after.0)?;
    let done = all_or_nothing(Swap::new(tmp.0.clone()), |swap| {
        change(swap)?;
        swap.write(&project.join(LOCK_NAME), lock_text(after.1).as_deref())?;
        files.iter().try_for_each(|(path, text)| swap.write(path, text.as_deref()))
    });
    if done.as_ref().is_err_and(|e| !e.ends_with(UNCHANGED)) {
        std::mem::forget(tmp);
    }
    done
}

/// Dossier temporaire dans `addons/`, créé au besoin.
fn temporary(project: &Path) -> Result<Cleanup, String> {
    let tmp = addons_dir(project).join(format!(".tmp-{}", std::process::id()));
    fs::create_dir_all(&tmp).map_err(|e| format!("failed to create {}: {e}", tmp.display()))?;
    Ok(Cleanup(tmp))
}

/// Installe ou remplace les modules `sources`, tous ou aucun. Rend une ligne par module.
pub fn add(project: &Path, sources: &[Source], platform: &str, force: bool) -> Result<Vec<String>, String> {
    let before = installed(project)?;
    let lock = read_lock(project)?;
    let tmp = temporary(project)?;
    let done = add_staged(project, sources, platform, force, (&before, &lock), tmp);
    if done.is_err() {
        let _ = fs::remove_dir(addons_dir(project)); // créé pour rien : sans effet dès qu'un addon y est
    }
    done
}

fn add_staged(project: &Path, sources: &[Source], platform: &str, force: bool, before: (&Set, &Lock), tmp: Cleanup) -> Result<Vec<String>, String> {
    let addons = addons_dir(project);
    let (mut staged, mut broken): (Vec<Staged>, Vec<String>) = (Vec::new(), Vec::new());
    for (i, source) in sources.iter().enumerate() {
        match stage(source, &tmp.0, i) {
            Ok(s) if source.expected.as_ref().is_some_and(|n| *n != s.manifest.name) => {
                broken.push(format!("{} now gives the module \"{}\", not \"{}\"", s.source, s.manifest.name, source.expected.as_deref().unwrap_or("")));
            }
            Ok(s) if source.version.as_ref().is_some_and(|v| *v != s.manifest.version) => {
                broken.push(format!("{}: the archive holds the version {}, not the one its registry announces", s.manifest.name, s.manifest.version));
            }
            // Un index qui n'annonce pas de clé ne dit rien de l'auteur : la clé de l'archive est retenue comme les autres.
            Ok(s) if source.author.is_some() && s.author != source.author => {
                broken.push(format!("{} {}: the archive is not signed by the author its registry announces", s.manifest.name, s.manifest.version));
            }
            // Un serveur piraté pourrait ajouter la sienne à un addon honnête : seul le manifeste, signé par l'auteur, fait foi.
            Ok(s) if source.needs.iter().any(|n| !s.manifest.dependencies.contains(n)) => {
                broken.push(format!("{} {}: its registry announces dependencies that the addon does not ask for", s.manifest.name, s.manifest.version));
            }
            Ok(s) if staged.iter().any(|o| o.manifest.name == s.manifest.name) => broken.push(format!("\"{}\" is given twice", s.manifest.name)),
            Ok(s) => staged.push(s),
            Err(e) => broken.push(e),
        }
    }

    // Tout ce qui s'oppose à l'installation, d'un coup. `--force` en fait des avertissements, sauf un module fautif.
    let mut refused: Vec<String> = Vec::new();
    let engine = project_engine(project);
    let mut after = before.0.clone();
    for s in &staged {
        let m = &s.manifest;
        let known = before.1.get(&m.name).and_then(|l| l.author.as_ref());
        let verified = sources.iter().any(|x| x.verified && x.expected.as_ref() == Some(&m.name));
        if let Some(known) = known && s.author.as_ref().map(PublicKey::to_text).as_ref() != Some(known) && !verified {
            let now = s.author.as_ref().map_or("is not signed".to_string(), |k| format!("is signed by {}", k.to_text()));
            refused.push(format!("{}: the version installed is signed by {known}, {} {now}: someone may have taken the place of its author", m.name, m.version));
        }
        match &engine {
            Some(v) if !m.engine.matches(v) => refused.push(format!("{} {} needs the engine {}: this project uses {v}", m.name, m.version, m.engine)),
            Some(_) => {}
            None => eprintln!("warning: engine version of the project unknown: {} needs {}", m.name, m.engine),
        }
        if !m.libs.is_empty() {
            for build in manifest::BUILDS.iter().filter(|b| !m.libs.iter().any(|l| l.platform == platform && l.build == **b)) {
                refused.push(format!("{} has no {build} archive for {platform}", m.name));
            }
        }
        match before.0.get(&m.name) {
            Some(old) if state(project, old, before.1)? != State::Ok => {
                refused.push(format!("{ADDONS_DIR}/{} was changed by hand: its changes would be lost", m.name));
            }
            None if addons.join(&m.name).exists() => {
                refused.push(format!("{ADDONS_DIR}/{} exists without its {FILE_NAME}: its files would be lost", m.name));
            }
            _ => {}
        }
        after.insert(m.name.clone(), m.clone());
    }
    if !broken.is_empty() {
        broken.extend(refused);
        return Err(format!("{}\nnothing was installed", broken.join("\n  ")));
    }
    refused.extend(conflicts(&after));
    if !refused.is_empty() {
        if !force {
            return Err(format!("{}\nnothing was installed (--force installs anyway)", refused.join("\n  ")));
        }
        refused.iter().for_each(|r| eprintln!("warning: {r}"));
    }

    let mut lock = before.1.clone();
    let mut done: Vec<String> = Vec::new();
    let mut placed: Vec<&Staged> = Vec::new();
    for s in &staged {
        let (name, version) = (s.manifest.name.clone(), s.manifest.version.to_string());
        let count = module_files(&s.dir, &s.manifest)?.len();
        let sha256 = fingerprint(&s.dir)?;
        // Vérifiée sans être signée : cette version passe, mais la suivante devra toujours être signée par l'auteur connu.
        let verified = sources.iter().any(|x| x.verified && x.expected.as_ref() == Some(&name));
        let kept = before.1.get(&name).filter(|_| verified).and_then(|l| l.author.clone());
        let author = s.author.as_ref().map(PublicKey::to_text).or(kept);
        // Les mêmes fichiers : rien à écrire, donc rien à recompiler.
        let same = before.1.get(&name).is_some_and(|l| l.sha256 == sha256)
            && before.0.get(&name).is_some_and(|m| state(project, m, before.1) == Ok(State::Ok));
        if same {
            done.push(format!("{name} {version}: up to date"));
            lock.insert(name, Locked { version, source: s.source.clone(), sha256, author });
            continue;
        }
        placed.push(s);
        done.push(match before.0.get(&name) {
            Some(old) if old.version == s.manifest.version => format!("{name} {version}: installed again in {ADDONS_DIR}/{name} ({count} files)"),
            Some(old) => format!("{name} {} -> {version} in {ADDONS_DIR}/{name} ({count} files)", old.version),
            None => format!("{name} {version}: installed in {ADDONS_DIR}/{name} ({count} files)"),
        });
        lock.insert(name, Locked { version, source: s.source.clone(), sha256, author });
    }
    commit(project, tmp, (&after, &lock), |swap| placed.iter().try_for_each(|s| swap.place(Some(&s.dir), &addons.join(&s.manifest.name))))?;
    Ok(done)
}

/// Après un changement de moteur : les modules livrés avec lui passent à leur nouvelle version, et ce qui ne va plus est dit. Un addon
/// changé à la main est gardé.
pub fn after_engine_update(project: &Path, engine: &Path, platform: &str) -> Result<Vec<String>, String> {
    let mut out = Vec::new();
    let (lock, set) = (read_lock(project)?, installed(project)?);
    let mut paths: Vec<(String, PathBuf)> = Vec::new();
    for name in lock.iter().filter(|(_, l)| l.source == FROM_ENGINE).map(|(n, _)| n) {
        let path = engine.join(ENGINE_MODULES).join(name);
        if !path.join(FILE_NAME).is_file() {
            out.push(format!("warning: {name} is no longer a module of the engine: {ADDONS_DIR}/{name} is kept as it is"));
        } else if set.get(name).is_some_and(|m| state(project, m, &lock) != Ok(State::Ok)) {
            out.push(format!("warning: {name} was not updated: {ADDONS_DIR}/{name} was changed by hand"));
        } else {
            paths.push((name.clone(), path));
        }
    }
    // Ensemble : la nouvelle version de l'un peut demander celle de l'autre. Si l'ensemble ne va pas, chacun à son tour.
    let sources = |paths: &[(String, PathBuf)]| paths.iter().map(|(_, p)| Source::of_engine(p.clone())).collect::<Vec<_>>();
    let told = |done: Vec<String>| done.into_iter().filter(|l| !l.ends_with(": up to date"));
    let together = if paths.is_empty() { Ok(Vec::new()) } else { add(project, &sources(&paths), platform, false) };
    let alone = if together.is_err() { paths.chunks(1) } else { [].chunks(1) };
    out.extend(told(together.unwrap_or_default()));
    for one in alone {
        match add(project, &sources(one), platform, false) {
            Ok(done) => out.extend(told(done)),
            Err(e) => out.push(format!("warning: {} was not updated: {e}", one[0].0)),
        }
    }
    if let Some(version) = project_engine(project) {
        for m in installed(project)?.values().filter(|m| !m.engine.matches(&version)) {
            out.push(format!("warning: {} {} needs the engine {}: look for a newer version", m.name, m.version, m.engine));
        }
    }
    Ok(out)
}

/// Donne les archives des addons (nom, provenance) venus d'un registre, dépendances nouvelles comprises, et des lignes à montrer.
pub type FromRegistries<'a> = &'a dyn Fn(&[(String, String)]) -> Result<(Vec<Source>, Vec<String>), String>;

/// Reprend à leur provenance les addons `names` (tous, si vide) : le moteur du projet, leur registre ou leur adresse. Tous ou aucun.
pub fn update(project: &Path, names: &[String], engine: Option<&Path>, platform: &str, force: bool, download: Download, registries: FromRegistries) -> Result<Vec<String>, String> {
    let lock = read_lock(project)?;
    if let Some(unknown) = names.iter().find(|n| !lock.contains_key(*n)) {
        return Err(format!("no addon \"{unknown}\" in {LOCK_NAME}"));
    }
    let (mut sources, mut out, mut listed) = (Vec::new(), Vec::new(), Vec::new());
    for (name, locked) in lock.iter().filter(|(n, _)| names.is_empty() || names.contains(n)) {
        if locked.source == FROM_ENGINE {
            let engine = engine.ok_or("the engine of this project is not installed (`orosmo install`)")?;
            let path = engine.join(ENGINE_MODULES).join(name);
            if path.join(FILE_NAME).is_file() {
                sources.push(Source::of_engine(path));
            } else {
                out.push(format!("{name} {}: no longer a module of the engine, kept", locked.version));
            }
        } else if locked.source.starts_with(crate::resolve::PREFIX) {
            listed.push((name.clone(), locked.source.clone()));
        } else if locked.source.starts_with("https://") {
            sources.push(Source { expected: Some(name.clone()), ..Source::url(&locked.source, download)? });
        } else {
            out.push(format!("{name} {}: installed from a local file, `orosmo addon add` a newer one", locked.version));
        }
    }
    if !listed.is_empty() {
        let (found, lines) = registries(&listed)?;
        sources.extend(found);
        out.extend(lines);
    }
    if !sources.is_empty() {
        out.extend(add(project, &sources, platform, force)?);
    }
    Ok(out)
}

/// Paquets vcpkg que les addons demandent et que le `vcpkg.json` du jeu n'a pas encore, sans doublon : un paquet demandé par deux
/// addons a les fonctions des deux ; un paquet déjà listé n'est rendu que s'il lui manque des fonctions, avec celles-ci seulement.
pub fn missing_packages(project: &Path) -> Result<Vec<String>, String> {
    let path = project.join("vcpkg.json");
    let name = |d: &Value| d.as_str().or_else(|| d["name"].as_str()).map(str::to_string);
    let listed: Vec<(String, Vec<String>)> = match fs::read_to_string(&path) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => Vec::new(),
        Err(e) => return Err(format!("cannot read {}: {e}", path.display())),
        Ok(text) => {
            let value: Value = serde_json::from_str(&text).map_err(|e| format!("{}: {e}", path.display()))?;
            let features = |d: &Value| d["features"].as_array().into_iter().flatten().filter_map(name).collect();
            value["dependencies"].as_array().into_iter().flatten().filter_map(|d| Some((name(d)?, features(d)))).collect()
        }
    };
    let mut wanted: Vec<(String, Vec<String>)> = Vec::new();
    for port in installed(project)?.values().flat_map(|m| m.vcpkg.iter()) {
        let (name, features) = port.trim_end_matches(']').split_once('[').unwrap_or((port, ""));
        let at = wanted.iter().position(|(n, _)| n == name).unwrap_or_else(|| {
            wanted.push((name.to_string(), Vec::new()));
            wanted.len() - 1
        });
        for feature in features.split(',').filter(|f| !f.is_empty()) {
            if !wanted[at].1.iter().any(|f| f == feature) {
                wanted[at].1.push(feature.to_string());
            }
        }
    }
    let mut out = Vec::new();
    for (name, mut features) in wanted {
        let known: Vec<_> = listed.iter().filter(|(n, _)| *n == name).collect();
        features.retain(|f| !known.iter().any(|(_, has)| has.contains(f)));
        match (known.is_empty(), features.is_empty()) {
            (false, true) => {}
            (true, true) => out.push(name),
            _ => out.push(format!("{name}[{}]", features.join(","))),
        }
    }
    Ok(out)
}

/// Écrit l'archive du module `root` dans `out` : `orosmo-addon-<nom>-<version>.zip`, ses fichiers sous un dossier de tête. Mêmes
/// fichiers, mêmes octets : l'empreinte publiée avec l'archive se vérifie. Rend son chemin, son empreinte et le nombre de fichiers.
/// Avec `key`, l'archive porte la signature de son auteur.
pub fn pack(root: &Path, out: &Path, key: Option<&Ed25519KeyPair>) -> Result<(PathBuf, String, usize), String> {
    let m = read_module(root)?;
    // Sans sources, l'archive ne vaut que pour les plateformes de ses `.a` : une seule, son nom le dit.
    let mut platforms: Vec<&str> = m.libs.iter().map(|l| l.platform.as_str()).collect();
    platforms.dedup();
    let suffix = match platforms.as_slice() {
        [one] if m.sources.is_empty() => format!("-{one}"),
        _ => String::new(),
    };
    let head = format!("{}-{}", m.name, m.version);
    let files = module_files(root, &m)?;
    let mut zip = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
    let options = zip::write::SimpleFileOptions::default().unix_permissions(0o644);
    for rel in &files {
        let data = fs::read(root.join(rel)).map_err(|e| format!("cannot read {}: {e}", root.join(rel).display()))?;
        zip.start_file(format!("{head}/{rel}"), options).map_err(|e| format!("{rel}: {e}"))?;
        std::io::Write::write_all(&mut zip, &data).map_err(|e| format!("{rel}: {e}"))?;
    }
    if let Some(key) = key {
        zip.start_file(format!("{head}/{}", author::FILE), options).map_err(|e| e.to_string())?;
        std::io::Write::write_all(&mut zip, author::sign(root, &m, key)?.as_bytes()).map_err(|e| e.to_string())?;
    }
    let bytes = zip.finish().map_err(|e| format!("cannot finish the archive: {e}"))?.into_inner();
    let path = out.join(format!("orosmo-addon-{head}{suffix}.zip"));
    fs::create_dir_all(out).and_then(|()| fs::write(&path, &bytes)).map_err(|e| format!("failed to write {}: {e}", path.display()))?;
    Ok((path, sha256_hex(&bytes), files.len()))
}

/// Retire l'addon `name`. Refusé sans `force` s'il a été modifié ou si un autre en dépend.
pub fn remove(project: &Path, name: &str, force: bool) -> Result<(), String> {
    manifest::valid_name(name)?;
    let dir = addons_dir(project).join(name);
    if !dir.is_dir() {
        return Err(format!("no addon \"{name}\" in {}", addons_dir(project).display()));
    }
    let mut lock = read_lock(project)?;
    if !force {
        let before = installed(project)?;
        let mut refused: Vec<String> = before
            .values()
            .filter_map(|m| m.dependencies.iter().find(|(d, _)| d == name).map(|(_, req)| format!("{} needs {name} {req}", m.name)))
            .collect();
        match before.get(name) {
            Some(m) if state(project, m, &lock)? == State::Ok => {}
            _ => refused.push(format!("{ADDONS_DIR}/{name} was changed by hand: its changes would be lost")),
        }
        if !refused.is_empty() {
            return Err(format!("{}\nnothing was removed (--force removes anyway)", refused.join("\n  ")));
        }
    }
    // `--force` retire aussi un module illisible, qui empêche de lire les autres : la liste est relue après.
    let tmp = temporary(project)?;
    lock.remove(name);
    let before = installed(project).unwrap_or_default();
    let mut after = before.clone();
    after.remove(name);
    commit(project, tmp, (&after, &lock), |swap| swap.place(None, &dir))?;
    if before.is_empty() {
        write_make(project, &installed(project)?)?;
    }
    let _ = fs::remove_dir(addons_dir(project)); // seulement s'il est vide
    Ok(())
}

/// Accorde le verrou aux dossiers : addons ajoutés, modifiés ou effacés à la main. Rend ce qui a changé.
pub fn sync(project: &Path) -> Result<Vec<String>, String> {
    let set = installed(project)?;
    let problems = conflicts(&set);
    if !problems.is_empty() {
        return Err(problems.join("\n  "));
    }
    let old = read_lock(project)?;
    let mut lock = Lock::new();
    let mut changes = Vec::new();
    for (name, m) in &set {
        let sha256 = fingerprint(&addons_dir(project).join(name))?;
        let source = old.get(name).map_or_else(|| "local:".to_string() + name, |l| l.source.clone());
        let new = Locked { version: m.version.to_string(), source, sha256, author: old.get(name).and_then(|l| l.author.clone()) };
        match old.get(name) {
            None => changes.push(format!("{name} {}: added", m.version)),
            Some(l) if *l != new => changes.push(format!("{name} {}: updated", m.version)),
            Some(_) => {}
        }
        lock.insert(name.clone(), new);
    }
    changes.extend(old.keys().filter(|n| !set.contains_key(*n)).map(|n| format!("{n}: removed")));
    let [make, cpp] = make_files(project, &set)?;
    write_files(project, &[(project.join(LOCK_NAME), lock_text(&lock)), make, cpp])?;
    Ok(changes)
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use crate::home::tests::temp_dir;
    use std::io::Write;

    const PLATFORM: &str = "linux-x64";

    fn write(root: &Path, rel: &str, text: &str) {
        let p = root.join(rel);
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, text).unwrap();
    }

    /// Module `name` de `root/modules/<name>-<version>`, avec un fichier qui n'en fait pas partie. `more` : clés du manifeste.
    pub fn module(root: &Path, name: &str, version: &str, more: &str) -> PathBuf {
        let dir = root.join("modules").join(format!("{name}-{version}"));
        write(&dir, FILE_NAME, &format!(r#"{{"schema": 1, "name": "{name}", "version": "{version}", "engine": "^0.11", "description": "d", "license": "MIT", "sources": ["src"]{more}}}"#));
        write(&dir, &format!("src/{name}.cpp"), "// one\r\n// two\r\n");
        write(&dir, "LICENSE", "MIT");
        write(&dir, "tests/big.bin", "not part of the module");
        dir
    }

    fn add_local(project: &Path, sources: &[PathBuf], platform: &str, force: bool) -> Result<Vec<String>, String> {
        add(project, &sources.iter().map(Source::local).collect::<Vec<_>>(), platform, force)
    }

    fn no_network(url: &str) -> Result<Vec<u8>, String> {
        Err(format!("{url}: no network in this test"))
    }

    fn no_registry(listed: &[(String, String)]) -> Result<(Vec<Source>, Vec<String>), String> {
        Err(format!("{listed:?}: no registry in this test"))
    }

    pub fn game(root: &Path) -> PathBuf {
        let p = root.join("game");
        write(&p, "config.mk", "OROSMO_VERSION := 0.11.3\n");
        p
    }

    fn versions(project: &Path) -> Vec<String> {
        installed(project).unwrap().values().map(|m| format!("{} {}", m.name, m.version)).collect()
    }

    #[test]
    fn install_replace_and_remove() {
        let root = temp_dir("addons-life");
        let (project, fog) = (game(&root), module(&root, "fog", "1.0.0", ""));
        let done = add_local(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap();
        assert_eq!(done, ["fog 1.0.0: installed in addons/fog (3 files)"]);
        assert!(project.join("addons/fog/LICENSE").is_file() && !project.join("addons/fog/tests").exists());
        let lock = read_lock(&project).unwrap();
        assert_eq!((lock["fog"].version.as_str(), lock["fog"].source.as_str()), ("1.0.0", "local:fog-1.0.0"));
        // Le verrou part avec le jeu : aucun chemin de la machine.
        assert!(!fs::read_to_string(project.join(LOCK_NAME)).unwrap().contains(&root.display().to_string()));

        // git change les fins de ligne : ce n'est pas une modification ; une vraie en est une.
        let source = project.join("addons/fog/src/fog.cpp");
        let of = |project: &Path| state(project, &installed(project).unwrap()["fog"], &read_lock(project).unwrap()).unwrap();
        fs::write(&source, "// one\n// two\n").unwrap();
        assert_eq!(of(&project), State::Ok);
        fs::write(&source, "// mine\n").unwrap();
        assert_eq!(of(&project), State::Modified);
        let newer = module(&root, "fog", "1.1.0", "");
        let e = add_local(&project, std::slice::from_ref(&newer), PLATFORM, false).unwrap_err();
        assert!(e.contains("changed by hand") && e.contains("nothing was installed"), "{e}");
        assert!(remove(&project, "fog", false).unwrap_err().contains("changed by hand"));
        assert_eq!(fs::read_to_string(&source).unwrap(), "// mine\n");
        assert_eq!(add_local(&project, &[newer], PLATFORM, true).unwrap(), ["fog 1.0.0 -> 1.1.0 in addons/fog (3 files)"]);

        remove(&project, "fog", false).unwrap();
        assert!(!project.join("addons").exists() && !project.join(LOCK_NAME).exists());
        assert!(remove(&project, "fog", false).is_err() && remove(&project, "../game", true).is_err());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_module_comes_from_an_archive_too() {
        let root = temp_dir("addons-zip");
        let project = game(&root);
        let fog = module(&root, "fog", "1.0.0", "");
        let archive = |name: &str, prefix: &str, extra: Option<&str>| {
            let path = root.join(name);
            let mut w = zip::ZipWriter::new(fs::File::create(&path).unwrap());
            for rel in ["module.json", "src/fog.cpp", "LICENSE"] {
                w.start_file(format!("{prefix}{rel}"), zip::write::SimpleFileOptions::default()).unwrap();
                w.write_all(&fs::read(fog.join(rel)).unwrap()).unwrap();
            }
            if let Some(extra) = extra {
                w.start_file(extra, zip::write::SimpleFileOptions::default()).unwrap();
            }
            w.finish().unwrap();
            path
        };
        add_local(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap();
        let from_folder = read_lock(&project).unwrap()["fog"].sha256.clone();
        for prefix in ["", "fog-1.0.0/"] {
            add_local(&project, &[archive("fog.zip", prefix, None)], PLATFORM, false).unwrap();
            let lock = read_lock(&project).unwrap();
            assert_eq!((lock["fog"].sha256.as_str(), lock["fog"].source.as_str()), (from_folder.as_str(), "local:fog.zip"));
        }
        // Deux dossiers de tête, chemin qui sort, fichier qui n'est pas une archive : refusés, l'addon installé reste.
        for (name, prefix, extra) in [("a.zip", "x/", Some("y/z")), ("b.zip", "", Some("../evil")), ("c.zip", "", Some("/etc/evil"))] {
            assert!(add_local(&project, &[archive(name, prefix, extra)], PLATFORM, true).is_err(), "{name}");
        }
        write(&root, "d.zip", "text");
        assert!(add_local(&project, &[root.join("d.zip")], PLATFORM, false).unwrap_err().contains("not a zip archive"));
        assert_eq!(versions(&project), ["fog 1.0.0"]);
        assert_eq!(fs::read_dir(project.join("addons")).unwrap().count(), 2); // fog/ et addons.mk : aucun dossier temporaire
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn dependencies_conflicts_and_versions() {
        let root = temp_dir("addons-deps");
        let project = game(&root);
        let noise1 = module(&root, "noise", "1.2.0", r#", "provides": {"components": ["Wind"]}"#);
        let noise2 = module(&root, "noise", "2.0.0", "");
        let fog = module(&root, "fog", "1.0.0", r#", "dependencies": {"noise": "^1.0"}"#);
        let e = add_local(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap_err();
        assert!(e.contains("fog needs noise ^1.0: not installed"), "{e}");
        assert!(!project.join("addons").exists());
        // Les deux à la fois, dans n'importe quel ordre ; l'ordre d'initialisation suit les dépendances.
        add_local(&project, &[fog.clone(), noise1.clone()], PLATFORM, false).unwrap();
        assert_eq!(order(&installed(&project).unwrap()).unwrap(), ["noise", "fog"]);
        let e = add_local(&project, &[noise2], PLATFORM, false).unwrap_err();
        assert!(e.contains("fog needs noise ^1.0: 2.0.0 is installed"), "{e}");
        assert!(remove(&project, "noise", false).unwrap_err().contains("fog needs noise"));
        assert!(add_local(&project, &[noise1.clone(), noise1], PLATFORM, false).unwrap_err().contains("given twice"));

        let wind = module(&root, "wind", "1.0.0", r#", "provides": {"components": ["Wind"]}"#);
        assert!(add_local(&project, &[wind], PLATFORM, false).unwrap_err().contains("noise and wind both provide the component \"Wind\""));
        let a = module(&root, "aa", "1.0.0", r#", "dependencies": {"bb": "^1.0"}"#);
        let b = module(&root, "bb", "1.0.0", r#", "dependencies": {"aa": "^1.0"}"#);
        assert!(add_local(&project, &[a, b], PLATFORM, false).unwrap_err().contains("depend on each other: aa, bb"));

        // Moteur incompatible, archives d'une autre plateforme : refusés, sauf --force.
        write(&project, "config.mk", "OROSMO_VERSION := 0.12.0\n");
        let e = add_local(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap_err();
        assert!(e.contains("fog 1.0.0 needs the engine ^0.11: this project uses 0.12.0"), "{e}");
        add_local(&project, &[fog], PLATFORM, true).unwrap();
        write(&project, "config.mk", "OROSMO_VERSION := 0.11.0\n");
        let closed = root.join("modules/closed");
        write(&closed, "lib/libclosed.a", "!<arch>");
        write(&closed, FILE_NAME, r#"{"schema": 1, "name": "closed", "version": "1.0.0", "engine": "=0.11.0",
            "libs": [{"platform": "linux-x64", "build": "release", "files": ["lib/libclosed.a"]}]}"#);
        let e = add_local(&project, std::slice::from_ref(&closed), PLATFORM, false).unwrap_err();
        assert!(e.contains("closed has no debug archive for linux-x64") && !e.contains("no release"), "{e}");
        assert!(add_local(&project, &[closed], "windows-x64", false).unwrap_err().contains("no release archive for windows-x64"));
        assert_eq!(versions(&project), ["fog 1.0.0", "noise 1.2.0"]);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn nothing_of_the_user_is_lost_and_a_failure_changes_nothing() {
        let root = temp_dir("addons-safe");
        let project = game(&root);
        let (fog1, fog2) = (module(&root, "fog", "1.0.0", ""), module(&root, "fog", "2.0.0", ""));
        add_local(&project, std::slice::from_ref(&fog1), PLATFORM, false).unwrap();
        // Un fichier ajouté, un dépôt git : des changements, comme un fichier modifié. Pas le bruit d'un système.
        let of = |project: &Path| state(project, &installed(project).unwrap()["fog"], &read_lock(project).unwrap()).unwrap();
        write(&project, "addons/fog/.DS_Store", "x");
        assert_eq!(of(&project), State::Ok);
        for added in ["addons/fog/notes.txt", "addons/fog/.git/HEAD"] {
            write(&project, added, "x");
            assert_eq!(of(&project), State::Modified, "{added}");
            assert!(remove(&project, "fog", false).unwrap_err().contains("changed by hand"));
            assert!(add_local(&project, std::slice::from_ref(&fog2), PLATFORM, false).unwrap_err().contains("changed by hand"));
            sync(&project).unwrap();
            assert_eq!(of(&project), State::Ok, "{added}");
        }
        // Manifeste effacé : le reste du dossier n'est pas écrasé pour autant.
        fs::remove_file(project.join("addons/fog/module.json")).unwrap();
        let e = add_local(&project, std::slice::from_ref(&fog2), PLATFORM, false).unwrap_err();
        assert!(e.contains("exists without its module.json"), "{e}");
        assert!(project.join("addons/fog/notes.txt").is_file());
        add_local(&project, std::slice::from_ref(&fog2), PLATFORM, true).unwrap();

        // Plusieurs modules fautifs : tous nommés, même avec --force.
        let (bad1, bad2) = (module(&root, "bad1", "1.0.0", ""), module(&root, "bad2", "1.0.0", ""));
        for bad in [&bad1, &bad2] {
            fs::remove_dir_all(bad.join("src")).unwrap();
        }
        let e = add_local(&project, &[bad1, bad2], PLATFORM, true).unwrap_err();
        assert!(e.contains("bad1-1.0.0 is not") && e.contains("bad2-1.0.0 is not") && e.contains("nothing was installed"), "{e}");

        // Une panne à la fin (ici : un dossier à la place du verrou) remet les dossiers comme avant.
        let files = |project: &Path| inventory(&project.join("addons")).unwrap();
        let (old_files, old_version) = (files(&project), versions(&project));
        fs::remove_file(project.join(LOCK_NAME)).unwrap();
        let wind = module(&root, "wind", "1.0.0", "");
        let before = installed(&project).unwrap();
        let tmp = temporary(&project).unwrap();
        fs::create_dir_all(project.join(LOCK_NAME).join("full")).unwrap();
        let staged = stage(&Source::local(&wind), &tmp.0, 0).unwrap();
        let lock = Lock::from([("wind".to_string(), Locked { version: "1.0.0".into(), source: "local:wind".into(), sha256: String::new(), author: None })]);
        let fog = project.join("addons/fog");
        let e = commit(&project, tmp, (&before, &lock), |swap| {
            swap.place(Some(&staged.dir), &project.join("addons/wind"))?;
            swap.place(None, &fog)
        });
        assert!(e.unwrap_err().contains("nothing was changed"));
        assert_eq!((files(&project), versions(&project)), (old_files, old_version));
        fs::remove_dir_all(&root).unwrap();
    }

    /// Une panne au dernier fichier (revue de #225) : le verrou et les fichiers de compilation reviennent par renommage, sans rien écrire
    /// (un disque plein ne l'empêche pas) : leur date est celle d'avant.
    #[test]
    fn a_failure_brings_back_the_lock_and_the_build_files_too() {
        let root = temp_dir("addons-rollback");
        let project = game(&root);
        add_local(&project, &[module(&root, "fog", "1.0.0", "")], PLATFORM, false).unwrap();
        let kept = [LOCK_NAME, "addons/addons.mk", "addons/fog/src/fog.cpp"];
        let past = std::time::SystemTime::UNIX_EPOCH + std::time::Duration::from_secs(1_700_000_000);
        for file in kept {
            fs::File::options().write(true).open(project.join(file)).unwrap().set_modified(past).unwrap();
        }
        let now = || kept.map(|f| (fs::read(project.join(f)).unwrap(), fs::metadata(project.join(f)).unwrap().modified().unwrap()));
        let before = now();
        fs::create_dir_all(project.join("addons/addons.cpp")).unwrap(); // écrit en dernier
        let e = add_local(&project, &[module(&root, "fog", "1.1.0", ""), module(&root, "rain", "1.0.0", "")], PLATFORM, false).unwrap_err();
        assert!(e.contains("addons.cpp is a folder") && e.ends_with("nothing was changed"), "{e}");
        assert_eq!(now(), before);
        assert_eq!(versions(&project), ["fog 1.0.0"]);
        let hidden = |dir: &Path| fs::read_dir(dir).unwrap().filter(|f| f.as_ref().unwrap().file_name().to_string_lossy().starts_with('.')).count();
        assert_eq!((hidden(&project), hidden(&project.join("addons"))), (0, 0));

        fs::remove_dir(project.join("addons/addons.cpp")).unwrap();
        add_local(&project, &[module(&root, "wind", "1.0.0", "")], PLATFORM, false).unwrap();
        assert_eq!((hidden(&project), hidden(&project.join("addons"))), (0, 0));
        assert_eq!(read_lock(&project).unwrap().len(), 2);
        fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn an_unreadable_folder_is_not_an_empty_one() {
        use std::os::unix::fs::PermissionsExt;
        let root = temp_dir("addons-rights");
        let project = game(&root);
        add_local(&project, &[module(&root, "fog", "1.0.0", "")], PLATFORM, false).unwrap();
        let rights = |mode| fs::set_permissions(project.join("addons"), fs::Permissions::from_mode(mode)).unwrap();
        rights(0o000);
        // L'administrateur lit tout : rien à voir alors.
        if fs::read_dir(project.join("addons")).is_err() {
            assert!(sync(&project).unwrap_err().contains("cannot read"));
            assert_eq!(read_lock(&project).unwrap().len(), 1);
        }
        rights(0o755);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn make_gets_the_addons_in_dependency_order() {
        let root = temp_dir("addons-make");
        let project = game(&root);
        let mk = || fs::read_to_string(project.join("addons/addons.mk")).unwrap();
        let noise = module(&root, "noise", "1.0.0", "");
        let fog = module(&root, "fog", "1.0.0", r#", "include": ["include"], "shaders": ["shaders"], "resources": ["res"], "dependencies": {"noise": "^1.0"}"#);
        for f in ["include/fog/fog.hpp", "shaders/fog.comp", "res/a.png"] {
            write(&fog, f, "x");
        }
        add_local(&project, &[fog, noise], PLATFORM, false).unwrap();
        let expected = "ADDONS := noise fog\nADDON_INCLUDE_DIRS := fog/include\nADDON_SOURCE_DIRS := noise/src fog/src\n\
                        ADDON_COPIES := fog:shader:fog/shaders fog:res:fog/res\n";
        assert_eq!(mk().split_once('\n').unwrap().1, expected);
        // Manifeste changé à la main : pris à la compilation suivante, sans toucher au verrou.
        let lock = read_lock(&project).unwrap();
        let path = project.join("addons/noise/module.json");
        write(&project, "addons/noise/extra/more.cpp", "x");
        fs::write(&path, fs::read_to_string(&path).unwrap().replace(r#"["src"]"#, r#"["src", "extra"]"#)).unwrap();
        refresh_make(&project).unwrap();
        assert!(mk().contains("ADDON_SOURCE_DIRS := noise/src noise/extra fog/src\n"));
        assert_eq!(read_lock(&project).unwrap(), lock);

        write(&project, "config.mk", "OROSMO_VERSION := 0.11.0\n");
        let closed = root.join("modules/closed");
        write(&closed, "lib/a.a", "!<arch>");
        write(&closed, FILE_NAME, r#"{"schema": 1, "name": "closed", "version": "1.0.0", "engine": "=0.11.0", "libs": [
            {"platform": "linux-x64", "build": "release", "files": ["lib/a.a"]}, {"platform": "linux-x64", "build": "debug", "files": ["lib/a.a"]}]}"#);
        add_local(&project, &[closed], PLATFORM, false).unwrap();
        assert!(mk().contains("ADDON_LIBS_linux-x64_debug := closed/lib/a.a\nADDON_LIBS_linux-x64_release := closed/lib/a.a\n"));
        for name in ["closed", "fog"] {
            remove(&project, name, false).unwrap();
        }
        assert!(mk().contains("ADDONS := noise\n"));
        remove(&project, "noise", true).unwrap(); // modifié plus haut
        assert!(!project.join("addons").exists());
        assert_eq!(refresh_make(&project), Ok(()));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn entry_functions_are_listed_in_dependency_order() {
        let root = temp_dir("addons-entry");
        let project = game(&root);
        let path = project.join("addons/addons.cpp");
        let plain = module(&root, "plain", "1.0.0", "");
        add_local(&project, std::slice::from_ref(&plain), PLATFORM, false).unwrap();
        assert!(!path.exists());
        let noise = module(&root, "noise", "1.0.0", r#", "entry": "noise::start""#);
        let fog = module(&root, "fog", "1.0.0", r#", "entry": "my::fog::start", "dependencies": {"noise": "^1.0", "plain": "^1.0"}"#);
        add_local(&project, &[fog, noise], PLATFORM, false).unwrap();
        let text = fs::read_to_string(&path).unwrap();
        assert!(text.contains("namespace my::fog\n{\n::orosmo::core::Result<> start(::orosmo::app::ModuleContext &);\n}\n"), "{text}");
        assert!(text.contains("constexpr const char *kNeeds1[] = {\"noise\"};\n"), "{text}"); // plain n'a rien à démarrer
        assert!(text.contains("{\n    {\"noise\", &::noise::start},\n    {\"fog\", &::my::fog::start, kNeeds1},\n};\n"), "{text}");
        let again = module(&root, "again", "1.0.0", r#", "entry": "noise::start""#);
        assert!(add_local(&project, &[again], PLATFORM, false).unwrap_err().contains("again and noise have the same entry function"));
        for name in ["fog", "noise"] {
            remove(&project, name, false).unwrap();
        }
        assert!(!path.exists() && project.join("addons/addons.mk").exists());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn device_features_are_given_to_the_program() {
        let root = temp_dir("addons-device");
        let project = game(&root);
        let rays = module(&root, "rays", "1.0.0", r#", "entry": "rays::start", "deviceFeatures": ["rayQuery"]"#);
        let glass = module(&root, "glass", "1.0.0", r#", "entry": "glass::start", "deviceFeatures": ["rayQuery"], "dependencies": {"rays": "^1.0"}"#);
        add_local(&project, &[rays, glass], PLATFORM, false).unwrap();
        let text = fs::read_to_string(project.join("addons/addons.cpp")).unwrap();
        assert!(text.contains("{\n    {\"rays\", &::rays::start, {}, true},\n    {\"glass\", &::glass::start, kNeeds1, true},\n};\n"), "{text}");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn sync_follows_changes_made_by_hand() {
        let root = temp_dir("addons-sync");
        let project = game(&root);
        assert_eq!(sync(&project), Ok(vec![]));
        assert!(!project.join(LOCK_NAME).exists());
        // Un addon écrit directement dans le projet.
        fs::create_dir_all(project.join("addons")).unwrap();
        fs::rename(module(&root, "fog", "1.0.0", ""), project.join("addons/fog")).unwrap();
        assert_eq!(state(&project, &installed(&project).unwrap()["fog"], &Lock::new()), Ok(State::Unlisted));
        assert_eq!(sync(&project).unwrap(), ["fog 1.0.0: added"]);
        assert_eq!(sync(&project).unwrap(), Vec::<String>::new());
        write(&project, "addons/fog/src/more.cpp", "x");
        assert_eq!(sync(&project).unwrap(), ["fog 1.0.0: updated"]);
        fs::rename(project.join("addons/fog"), project.join("addons/mist")).unwrap();
        assert!(sync(&project).unwrap_err().contains("rename the folder"));
        fs::remove_dir_all(project.join("addons/mist")).unwrap();
        assert_eq!(sync(&project).unwrap(), ["fog: removed"]);
        // Verrou illisible ou d'un outil plus récent.
        write(&project, LOCK_NAME, "{");
        assert!(read_lock(&project).unwrap_err().contains("invalid JSON"));
        write(&project, LOCK_NAME, r#"{"schema": 9}"#);
        assert!(read_lock(&project).unwrap_err().contains("self-update"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn modules_of_the_engine_are_added_by_name_and_follow_it() {
        let root = temp_dir("addons-engine");
        let project = game(&root);
        let engine = |version: &str, grain: Option<&str>| {
            let dir = root.join(format!("engine-{version}"));
            fs::create_dir_all(dir.join("modules/broken")).unwrap();
            if let Some(v) = grain {
                fs::rename(module(&root, "grain", v, ""), dir.join("modules/grain")).unwrap();
            }
            dir
        };
        let old = engine("0.11.3", Some("1.0.0"));
        assert_eq!(engine_modules(&old).into_keys().collect::<Vec<_>>(), ["grain"]);
        let source = Source::from_argument("grain", Some(&old), &no_network).unwrap();
        add(&project, &[source], PLATFORM, false).unwrap();
        assert_eq!(read_lock(&project).unwrap()["grain"].source, "engine");
        // Un chemin qui existe passe avant ; un nom inconnu montre ceux du moteur.
        let folder = module(&root, "fog", "1.0.0", "");
        assert_eq!(Source::from_argument(&folder.display().to_string(), None, &no_network), Ok(Source::local(folder)));
        assert!(Source::from_argument("grian", Some(&old), &no_network).unwrap_err().contains("modules of the engine: grain"));
        assert!(Source::from_argument("grain", None, &no_network).unwrap_err().contains("is not installed"));

        let new = engine("0.11.4", Some("1.1.0"));
        assert_eq!(after_engine_update(&project, &new, PLATFORM).unwrap(), ["grain 1.0.0 -> 1.1.0 in addons/grain (3 files)"]);
        // Deux modules dont la nouvelle version de l'un demande celle de l'autre : ensemble (revue de #225).
        let pair = |version: &str, major: u32| {
            let dir = root.join(format!("pair-{version}"));
            let needs = format!(r#", "dependencies": {{"zz": "^{major}"}}"#);
            fs::create_dir_all(dir.join("modules")).unwrap();
            fs::rename(module(&root, "aa", version, &needs), dir.join("modules/aa")).unwrap();
            fs::rename(module(&root, "zz", version, ""), dir.join("modules/zz")).unwrap();
            dir
        };
        let other = root.join("other");
        write(&other, "config.mk", "OROSMO_VERSION := 0.11.3\n");
        let first = pair("1.0.0", 1);
        let both: Vec<Source> = ["aa", "zz"].iter().map(|n| Source::from_argument(n, Some(&first), &no_network).unwrap()).collect();
        add(&other, &both, PLATFORM, false).unwrap();
        assert_eq!(after_engine_update(&other, &pair("2.0.0", 2), PLATFORM).unwrap().len(), 2);
        assert_eq!(versions(&other), ["aa 2.0.0", "zz 2.0.0"]);
        assert_eq!(after_engine_update(&other, &pair("2.0.1", 3), PLATFORM).unwrap(), [
            "warning: aa was not updated: aa needs zz ^3: 2.0.0 is installed\nnothing was installed (--force installs anyway)",
            "zz 2.0.0 -> 2.0.1 in addons/zz (3 files)"]);

        // Changé à la main : gardé, et dit. Moteur devenu incompatible, module disparu : dits aussi.
        write(&project, "addons/grain/src/grain.cpp", "// mine");
        let kept = after_engine_update(&project, &new, PLATFORM).unwrap();
        assert!(kept.len() == 1 && kept[0].contains("was not updated") && kept[0].contains("changed by hand"), "{kept:?}");
        write(&project, "config.mk", "OROSMO_VERSION := 0.12.0\n");
        let told = after_engine_update(&project, &engine("0.12.0", None), PLATFORM).unwrap();
        assert!(told.len() == 2 && told[0].contains("no longer a module of the engine") && told[1].contains("grain 1.1.0 needs the engine ^0.11"), "{told:?}");
        assert_eq!(fs::read_to_string(project.join("addons/grain/src/grain.cpp")).unwrap(), "// mine");
        fs::remove_dir_all(&root).unwrap();
    }

    /// Les modules du dépôt sont valides, sans avertissement, et acceptent la version du moteur avec laquelle ils partent.
    #[test]
    fn the_modules_of_the_repository_are_ready_to_ship() {
        let modules = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../modules");
        let version = Version::parse(env!("ENGINE_VERSION")).unwrap();
        let mut found = 0;
        for entry in fs::read_dir(&modules).unwrap() {
            let dir = entry.unwrap().path();
            let (m, problems) = addon::check(&dir);
            assert_eq!(problems, [], "{}", dir.display());
            let m = m.unwrap();
            assert!(m.engine.matches(&version), "{}: engine {} does not accept {version}: test it, then widen the range", m.name, m.engine);
            assert!(dir.ends_with(&m.name) && dir.join("README.md").is_file(), "{}", dir.display());
            found += 1;
        }
        assert!(found > 0);
    }

    #[test]
    fn a_packed_module_installs_and_is_the_same_every_time() {
        let root = temp_dir("addons-pack");
        let project = game(&root);
        let fog = module(&root, "fog", "1.0.0", "");
        let (path, sha256, files) = pack(&fog, &root.join("dist"), None).unwrap();
        assert_eq!((path.file_name().unwrap().to_str(), files), (Some("orosmo-addon-fog-1.0.0.zip"), 3));
        assert_eq!(pack(&fog, &root.join("again"), None).unwrap().1, sha256);
        assert_eq!(sha256_hex(&fs::read(&path).unwrap()), sha256);
        add_local(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap();
        let from_folder = read_lock(&project).unwrap()["fog"].sha256.clone();
        add_local(&project, &[path], PLATFORM, false).unwrap();
        assert_eq!(read_lock(&project).unwrap()["fog"].sha256, from_folder);
        assert!(!project.join("addons/fog/tests").exists());

        let closed = root.join("closed");
        write(&closed, "lib/a.a", "!<arch>");
        write(&closed, FILE_NAME, r#"{"schema": 1, "name": "closed", "version": "2.0.0", "engine": "=0.11.0", "libs": [
            {"platform": "linux-x64", "build": "release", "files": ["lib/a.a"]}, {"platform": "linux-x64", "build": "debug", "files": ["lib/a.a"]}]}"#);
        assert!(pack(&closed, &root, None).unwrap().0.ends_with("orosmo-addon-closed-2.0.0-linux-x64.zip"));
        assert!(pack(&root, &root, None).unwrap_err().contains("not a valid module"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_address_is_downloaded_locked_and_updated() {
        let root = temp_dir("addons-url");
        let project = game(&root);
        let url = "https://example.org/fog/latest.zip";
        let archive = |version: &str| fs::read(pack(&module(&root, "fog", version, ""), &root.join("dist"), None).unwrap().0).unwrap();
        let (first, second) = (archive("1.0.0"), archive("1.1.0"));
        let serve = |bytes: &Vec<u8>| {
            let bytes = bytes.clone();
            move |asked: &str| if asked == url { Ok(bytes.clone()) } else { Err(format!("unexpected {asked}")) }
        };
        let source = Source::from_argument(url, None, &serve(&first)).unwrap();
        assert!(source.is_download() && source.archive_sha256().unwrap() == Some(sha256_hex(&first)));
        assert_eq!(add(&project, &[source], PLATFORM, false).unwrap(), ["fog 1.0.0: installed in addons/fog (3 files)"]);
        assert_eq!(read_lock(&project).unwrap()["fog"].source, url);

        // Rien de neuf : rien d'écrit, donc rien à recompiler.
        let date = |f: &str| fs::metadata(project.join(f)).unwrap().modified().unwrap();
        let before = date("addons/fog/src/fog.cpp");
        assert_eq!(update(&project, &[], None, PLATFORM, false, &serve(&first), &no_registry).unwrap(), ["fog 1.0.0: up to date"]);
        assert_eq!(date("addons/fog/src/fog.cpp"), before);
        assert_eq!(update(&project, &[], None, PLATFORM, false, &serve(&second), &no_registry).unwrap(), ["fog 1.0.0 -> 1.1.0 in addons/fog (3 files)"]);
        // Réseau coupé, archive abîmée : l'addon reste.
        assert!(update(&project, &[], None, PLATFORM, false, &no_network, &no_registry).unwrap_err().contains("no network"));
        assert!(update(&project, &["fog".to_string()], None, PLATFORM, false, &serve(&first[..40].to_vec()), &no_registry).unwrap_err().contains(url));
        assert_eq!(versions(&project), ["fog 1.1.0"]);
        assert!(update(&project, &["rain".to_string()], None, PLATFORM, false, &no_network, &no_registry).unwrap_err().contains("no addon \"rain\""));
        // L'adresse donne maintenant un autre module : rien n'est installé à sa place (revue de #225).
        let rain = fs::read(pack(&module(&root, "rain", "2.0.0", ""), &root.join("dist"), None).unwrap().0).unwrap();
        let e = update(&project, &["fog".to_string()], None, PLATFORM, true, &serve(&rain), &no_registry).unwrap_err();
        assert!(e.contains(url) && e.contains("now gives the module \"rain\", not \"fog\""), "{e}");
        assert_eq!(versions(&project), ["fog 1.1.0"]);

        add_local(&project, &[module(&root, "wind", "1.0.0", "")], PLATFORM, false).unwrap();
        let told = update(&project, &["wind".to_string()], None, PLATFORM, false, &no_network, &no_registry).unwrap();
        assert!(told.len() == 1 && told[0].contains("installed from a local file"), "{told:?}");
        for bad in ["http://example.org/a.zip", "ftp://example.org/a.zip", "https://", "https:///a.zip", "https://me:secret@example.org/a.zip"] {
            let e = Source::from_argument(bad, None, &|_| panic!("downloaded")).unwrap_err();
            assert!(!e.contains("secret"), "{e}");
        }
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn packages_of_the_addons_are_asked_once() {
        let root = temp_dir("addons-vcpkg");
        let project = game(&root);
        assert_eq!(missing_packages(&project), Ok(vec![]));
        let fog = module(&root, "fog", "1.0.0", r#", "vcpkg": ["fmt", "imgui[docking-experimental]"]"#);
        let rain = module(&root, "rain", "1.0.0", r#", "vcpkg": ["fmt", "zstd"]"#);
        add_local(&project, &[fog, rain], PLATFORM, false).unwrap();
        assert_eq!(missing_packages(&project).unwrap(), ["fmt", "imgui[docking-experimental]", "zstd"]);
        write(&project, "vcpkg.json", r#"{"dependencies": ["fmt", {"name": "imgui", "features": ["docking-experimental"]}]}"#);
        assert_eq!(missing_packages(&project).unwrap(), ["zstd"]);
        // Paquet déjà listé sans les fonctions demandées (revue de #224) : elles seules sont rendues ; deux addons, leur réunion.
        write(&project, "vcpkg.json", r#"{"dependencies": ["fmt", "imgui", "zstd"]}"#);
        assert_eq!(missing_packages(&project).unwrap(), ["imgui[docking-experimental]"]);
        let snow = module(&root, "snow", "1.0.0", r#", "vcpkg": ["imgui[docking-experimental,freetype]"]"#);
        add_local(&project, &[snow], PLATFORM, false).unwrap();
        assert_eq!(missing_packages(&project).unwrap(), ["imgui[docking-experimental,freetype]"]);
        write(&project, "vcpkg.json", r#"{"dependencies": ["fmt", {"name": "imgui", "features": [{"name": "freetype"}]}, "zstd"]}"#);
        assert_eq!(missing_packages(&project).unwrap(), ["imgui[docking-experimental]"]);
        write(&project, "vcpkg.json", "{");
        assert!(missing_packages(&project).unwrap_err().contains("vcpkg.json"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_archive_that_would_fill_the_disk_is_refused() {
        use crate::install::Limits;
        let root = temp_dir("addons-bomb");
        let mut w = zip::ZipWriter::new(std::io::Cursor::new(Vec::new()));
        for name in ["module.json", "zeros.bin"] {
            w.start_file(name, zip::write::SimpleFileOptions::default()).unwrap();
            w.write_all(&vec![0u8; 100_000]).unwrap();
        }
        let bytes = w.finish().unwrap().into_inner();
        assert!(bytes.len() < 2_000); // 200 000 octets une fois extraite
        let extract = |name: &str, files, size| extract_module_zip(&bytes, &root.join(name), FILE_NAME, Limits { files, bytes: size });
        assert_eq!(extract("ok", 2, 200_000), Ok(2));
        assert!(extract("size", 2, 199_999).unwrap_err().contains("too big"));
        assert!(extract("files", 1, 200_000).unwrap_err().contains("too big"));
        fs::remove_dir_all(&root).unwrap();
    }
}
