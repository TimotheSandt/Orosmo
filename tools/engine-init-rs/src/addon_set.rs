//! Addons d'un projet : `addons/<nom>/` (copie du module, gardée avec le jeu) et `orosmo.lock` (versions et empreintes). MOD-03.
//!
//! Les dossiers font foi : ce qui est dans `addons/` est compilé avec le jeu. Le verrou dit ce que l'outil y a mis, pour
//! reconnaître un addon modifié à la main avant de l'écraser.

use std::collections::BTreeMap;
use std::fs;
use std::path::{Path, PathBuf};

use semver::Version;
use serde_json::{Value, json};

use crate::addon;
use crate::home::normalize_version;
use crate::install::{extract_module_zip, replace_dir, sha256_hex};
use crate::manifest::{self, FILE_NAME, Level, Manifest};
use crate::project;

pub const ADDONS_DIR: &str = "addons";
pub const LOCK_NAME: &str = "orosmo.lock";
/// Lu par `make/engine.mk` : make ne sait pas lire du JSON.
const MAKE_NAME: &str = "addons.mk";
/// Compilé avec le jeu : dit au moteur quelles fonctions d'entrée appeler (`orosmo/app/module.hpp`).
const CPP_NAME: &str = "addons.cpp";
const LOCK_SCHEMA: u64 = 1;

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

/// Empreinte des fichiers d'un module : noms et contenus. Les fins de ligne d'un texte ne comptent pas, git les change d'une
/// plateforme à l'autre.
pub fn fingerprint(root: &Path, m: &Manifest) -> Result<String, String> {
    let mut lines = String::new();
    for rel in module_files(root, m)? {
        let path = root.join(&rel);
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
    let Ok(entries) = fs::read_dir(addons_dir(project)) else { return Ok(out) };
    for entry in entries.flatten() {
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

/// Version du moteur du projet : `config.mk`, sinon le moteur copié dans `orosmo/`.
pub fn project_engine(project: &Path) -> Option<Version> {
    let config = fs::read_to_string(project.join("config.mk")).ok().and_then(|c| project::read_orosmo_version(&c));
    let version = config.or_else(|| fs::read_to_string(project.join("orosmo").join("VERSION")).ok())?;
    Version::parse(&normalize_version(&version).ok()?).ok()
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Locked {
    pub version: String,
    /// D'où il vient : `local:<nom du dossier ou de l'archive>` (jamais le chemin complet, le verrou est publié avec le jeu).
    pub source: String,
    pub sha256: String,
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
        out.insert(get("name")?, Locked { version: get("version")?, source: get("source")?, sha256: get("sha256")? });
    }
    Ok(out)
}

pub fn write_lock(project: &Path, lock: &Lock) -> Result<(), String> {
    let path = project.join(LOCK_NAME);
    let failed = |e: std::io::Error| format!("failed to write {}: {e}", path.display());
    if lock.is_empty() {
        return if path.exists() { fs::remove_file(&path).map_err(failed) } else { Ok(()) };
    }
    let addons: Vec<Value> =
        lock.iter().map(|(n, l)| json!({"name": n, "version": l.version, "source": l.source, "sha256": l.sha256})).collect();
    let text = serde_json::to_string_pretty(&json!({"schema": LOCK_SCHEMA, "addons": addons})).map_err(|e| e.to_string())?;
    fs::write(&path, text + "\n").map_err(failed)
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
        if needed.is_empty() {
            lines += &format!("    {{\"{}\", &::{}}},\n", m.name, m.entry);
        } else {
            out += &format!("constexpr const char *kNeeds{i}[] = {{{}}};\n", needed.join(", "));
            lines += &format!("    {{\"{}\", &::{}, kNeeds{i}}},\n", m.name, m.entry);
        }
    }
    out += &format!("constexpr ::orosmo::app::ModuleEntry kModules[] = {{\n{lines}}};\n");
    out += "[[maybe_unused]] const bool kKnown = ::orosmo::app::detail::setProjectModules(kModules);\n} // namespace\n";
    Ok(Some(out))
}

/// Accorde `addons/addons.mk` et `addons/addons.cpp` aux modules ; écrits seulement s'ils changent (leur date fait partie de la
/// compilation).
fn write_make(project: &Path, set: &Set) -> Result<(), String> {
    let make = if set.is_empty() { None } else { Some(make_text(set)?) };
    for (name, text) in [(MAKE_NAME, make), (CPP_NAME, cpp_text(set)?)] {
        let path = addons_dir(project).join(name);
        let old = fs::read_to_string(&path).ok().map(|t| t.replace("\r\n", "\n"));
        let done = match text {
            Some(text) if old.as_ref() != Some(&text) => fs::write(&path, text),
            None if path.exists() => fs::remove_file(&path),
            _ => Ok(()),
        };
        done.map_err(|e| format!("failed to write {}: {e}", path.display()))?;
    }
    Ok(())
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
    let now = fingerprint(&addons_dir(project).join(&m.name), m)?;
    Ok(if now == locked.sha256 { State::Ok } else { State::Modified })
}

/// Module prêt à installer : copié dans un dossier caché de `addons/`, vérifié.
struct Staged {
    manifest: Manifest,
    dir: PathBuf,
    source: String,
}

/// Dossier temporaire retiré quoi qu'il arrive.
struct Cleanup(PathBuf);
impl Drop for Cleanup {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

/// Copie le module de `source` (dossier, ou archive `.zip`) dans `tmp`, ses fichiers seulement.
fn stage(source: &Path, tmp: &Path, index: usize) -> Result<Staged, String> {
    let label = source.canonicalize().ok().and_then(|p| p.file_name().map(|n| n.to_string_lossy().into_owned())).unwrap_or_default();
    let root = if source.is_dir() {
        source.to_path_buf()
    } else if source.is_file() {
        let bytes = fs::read(source).map_err(|e| format!("cannot read {}: {e}", source.display()))?;
        let extracted = tmp.join(format!("zip-{index}"));
        extract_module_zip(&bytes, &extracted, FILE_NAME).map_err(|e| format!("{}: {e}", source.display()))?;
        extracted
    } else {
        return Err(format!("{}: no such folder or archive", source.display()));
    };
    let manifest = read_module(&root).map_err(|e| e.replace(&root.display().to_string(), &source.display().to_string()))?;
    let dir = tmp.join(format!("module-{index}"));
    for rel in module_files(&root, &manifest)? {
        let dest = dir.join(&rel);
        let failed = |e: std::io::Error| format!("failed to write {}: {e}", dest.display());
        fs::create_dir_all(dest.parent().unwrap_or(&dir)).map_err(failed)?;
        // Lu puis écrit : un addon pris dans un dossier en lecture seule reste modifiable dans le projet.
        let data = fs::read(root.join(&rel)).map_err(|e| format!("cannot read {}: {e}", root.join(&rel).display()))?;
        fs::write(&dest, data).map_err(failed)?;
    }
    Ok(Staged { manifest, dir, source: format!("local:{label}") })
}

/// Installe ou remplace les modules `sources`, tous ou aucun. Rend une ligne par module.
pub fn add(project: &Path, sources: &[PathBuf], platform: &str, force: bool) -> Result<Vec<String>, String> {
    let addons = addons_dir(project);
    let before = installed(project)?;
    let mut lock = read_lock(project)?;
    let created = !addons.exists();
    let tmp = addons.join(format!(".tmp-{}", std::process::id()));
    fs::create_dir_all(&tmp).map_err(|e| format!("failed to create {}: {e}", tmp.display()))?;
    // Ordre de destruction inverse : le dossier temporaire, puis `addons/` s'il est resté vide.
    struct RemoveIfEmpty(Option<PathBuf>);
    impl Drop for RemoveIfEmpty {
        fn drop(&mut self) {
            if let Some(p) = &self.0 {
                let _ = fs::remove_dir(p); // échoue, sans effet, dès qu'un addon y est
            }
        }
    }
    let _addons = RemoveIfEmpty(created.then(|| addons.clone()));
    let _tmp = Cleanup(tmp.clone());

    let mut staged: Vec<Staged> = Vec::new();
    for (i, source) in sources.iter().enumerate() {
        let s = stage(source, &tmp, i)?;
        if let Some(twice) = staged.iter().find(|o| o.manifest.name == s.manifest.name) {
            return Err(format!("\"{}\" is given twice", twice.manifest.name));
        }
        staged.push(s);
    }

    // Tout ce qui s'oppose à l'installation, d'un coup. `--force` en fait des avertissements.
    let mut refused: Vec<String> = Vec::new();
    let engine = project_engine(project);
    let mut after = before.clone();
    for s in &staged {
        let m = &s.manifest;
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
        if let Some(old) = before.get(&m.name) && state(project, old, &lock)? != State::Ok {
            refused.push(format!("{ADDONS_DIR}/{} was changed by hand: its changes would be lost", m.name));
        }
        after.insert(m.name.clone(), m.clone());
    }
    refused.extend(conflicts(&after));
    if !refused.is_empty() {
        if !force {
            return Err(format!("{}\nnothing was installed (--force installs anyway)", refused.join("\n  ")));
        }
        refused.iter().for_each(|r| eprintln!("warning: {r}"));
    }

    let mut done: Vec<String> = Vec::new();
    for s in staged {
        let (name, version) = (s.manifest.name.clone(), s.manifest.version.to_string());
        let sha256 = fingerprint(&s.dir, &s.manifest)?;
        let count = module_files(&s.dir, &s.manifest)?.len();
        // Disque plein, fichier ouvert sous Windows : ce qui est déjà en place y reste, et le verrou le dit.
        replace_dir(&s.dir, &addons.join(&name)).map_err(|e| {
            if done.is_empty() { e } else { format!("{e}\nalready installed, run the command again for the others:\n  {}", done.join("\n  ")) }
        })?;
        done.push(match before.get(&name) {
            Some(old) if old.version == s.manifest.version => format!("{name} {version}: installed again in {ADDONS_DIR}/{name} ({count} files)"),
            Some(old) => format!("{name} {} -> {version} in {ADDONS_DIR}/{name} ({count} files)", old.version),
            None => format!("{name} {version}: installed in {ADDONS_DIR}/{name} ({count} files)"),
        });
        lock.insert(name, Locked { version, source: s.source, sha256 });
        write_lock(project, &lock)?; // après chaque module : le verrou suit toujours les dossiers
    }
    write_make(project, &after)?;
    Ok(done)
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
    fs::remove_dir_all(&dir).map_err(|e| format!("failed to remove {}: {e}", dir.display()))?;
    lock.remove(name);
    write_lock(project, &lock)?;
    write_make(project, &installed(project)?)?;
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
        let sha256 = fingerprint(&addons_dir(project).join(name), m)?;
        let source = old.get(name).map_or_else(|| "local:".to_string() + name, |l| l.source.clone());
        let new = Locked { version: m.version.to_string(), source, sha256 };
        match old.get(name) {
            None => changes.push(format!("{name} {}: added", m.version)),
            Some(l) if *l != new => changes.push(format!("{name} {}: updated", m.version)),
            Some(_) => {}
        }
        lock.insert(name.clone(), new);
    }
    changes.extend(old.keys().filter(|n| !set.contains_key(*n)).map(|n| format!("{n}: removed")));
    write_lock(project, &lock)?;
    write_make(project, &set)?;
    Ok(changes)
}

#[cfg(test)]
mod tests {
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
    fn module(root: &Path, name: &str, version: &str, more: &str) -> PathBuf {
        let dir = root.join("modules").join(format!("{name}-{version}"));
        write(&dir, FILE_NAME, &format!(r#"{{"schema": 1, "name": "{name}", "version": "{version}", "engine": "^0.11", "description": "d", "license": "MIT", "sources": ["src"]{more}}}"#));
        write(&dir, &format!("src/{name}.cpp"), "// one\r\n// two\r\n");
        write(&dir, "LICENSE", "MIT");
        write(&dir, "tests/big.bin", "not part of the module");
        dir
    }

    fn game(root: &Path) -> PathBuf {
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
        let done = add(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap();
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
        let e = add(&project, std::slice::from_ref(&newer), PLATFORM, false).unwrap_err();
        assert!(e.contains("changed by hand") && e.contains("nothing was installed"), "{e}");
        assert!(remove(&project, "fog", false).unwrap_err().contains("changed by hand"));
        assert_eq!(fs::read_to_string(&source).unwrap(), "// mine\n");
        assert_eq!(add(&project, &[newer], PLATFORM, true).unwrap(), ["fog 1.0.0 -> 1.1.0 in addons/fog (3 files)"]);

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
        add(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap();
        let from_folder = read_lock(&project).unwrap()["fog"].sha256.clone();
        for prefix in ["", "fog-1.0.0/"] {
            add(&project, &[archive("fog.zip", prefix, None)], PLATFORM, false).unwrap();
            let lock = read_lock(&project).unwrap();
            assert_eq!((lock["fog"].sha256.as_str(), lock["fog"].source.as_str()), (from_folder.as_str(), "local:fog.zip"));
        }
        // Deux dossiers de tête, chemin qui sort, fichier qui n'est pas une archive : refusés, l'addon installé reste.
        for (name, prefix, extra) in [("a.zip", "x/", Some("y/z")), ("b.zip", "", Some("../evil")), ("c.zip", "", Some("/etc/evil"))] {
            assert!(add(&project, &[archive(name, prefix, extra)], PLATFORM, true).is_err(), "{name}");
        }
        write(&root, "d.zip", "text");
        assert!(add(&project, &[root.join("d.zip")], PLATFORM, false).unwrap_err().contains("not a zip archive"));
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
        let e = add(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap_err();
        assert!(e.contains("fog needs noise ^1.0: not installed"), "{e}");
        assert!(!project.join("addons").exists());
        // Les deux à la fois, dans n'importe quel ordre ; l'ordre d'initialisation suit les dépendances.
        add(&project, &[fog.clone(), noise1.clone()], PLATFORM, false).unwrap();
        assert_eq!(order(&installed(&project).unwrap()).unwrap(), ["noise", "fog"]);
        let e = add(&project, &[noise2], PLATFORM, false).unwrap_err();
        assert!(e.contains("fog needs noise ^1.0: 2.0.0 is installed"), "{e}");
        assert!(remove(&project, "noise", false).unwrap_err().contains("fog needs noise"));
        assert!(add(&project, &[noise1.clone(), noise1], PLATFORM, false).unwrap_err().contains("given twice"));

        let wind = module(&root, "wind", "1.0.0", r#", "provides": {"components": ["Wind"]}"#);
        assert!(add(&project, &[wind], PLATFORM, false).unwrap_err().contains("noise and wind both provide the component \"Wind\""));
        let a = module(&root, "aa", "1.0.0", r#", "dependencies": {"bb": "^1.0"}"#);
        let b = module(&root, "bb", "1.0.0", r#", "dependencies": {"aa": "^1.0"}"#);
        assert!(add(&project, &[a, b], PLATFORM, false).unwrap_err().contains("depend on each other: aa, bb"));

        // Moteur incompatible, archives d'une autre plateforme : refusés, sauf --force.
        write(&project, "config.mk", "OROSMO_VERSION := 0.12.0\n");
        let e = add(&project, std::slice::from_ref(&fog), PLATFORM, false).unwrap_err();
        assert!(e.contains("fog 1.0.0 needs the engine ^0.11: this project uses 0.12.0"), "{e}");
        add(&project, &[fog], PLATFORM, true).unwrap();
        write(&project, "config.mk", "OROSMO_VERSION := 0.11.0\n");
        let closed = root.join("modules/closed");
        write(&closed, "lib/libclosed.a", "!<arch>");
        write(&closed, FILE_NAME, r#"{"schema": 1, "name": "closed", "version": "1.0.0", "engine": "=0.11.0",
            "libs": [{"platform": "linux-x64", "build": "release", "files": ["lib/libclosed.a"]}]}"#);
        let e = add(&project, std::slice::from_ref(&closed), PLATFORM, false).unwrap_err();
        assert!(e.contains("closed has no debug archive for linux-x64") && !e.contains("no release"), "{e}");
        assert!(add(&project, &[closed], "windows-x64", false).unwrap_err().contains("no release archive for windows-x64"));
        assert_eq!(versions(&project), ["fog 1.0.0", "noise 1.2.0"]);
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
        add(&project, &[fog, noise], PLATFORM, false).unwrap();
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
        add(&project, &[closed], PLATFORM, false).unwrap();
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
        add(&project, std::slice::from_ref(&plain), PLATFORM, false).unwrap();
        assert!(!path.exists());
        let noise = module(&root, "noise", "1.0.0", r#", "entry": "noise::start""#);
        let fog = module(&root, "fog", "1.0.0", r#", "entry": "my::fog::start", "dependencies": {"noise": "^1.0", "plain": "^1.0"}"#);
        add(&project, &[fog, noise], PLATFORM, false).unwrap();
        let text = fs::read_to_string(&path).unwrap();
        assert!(text.contains("namespace my::fog\n{\n::orosmo::core::Result<> start(::orosmo::app::ModuleContext &);\n}\n"), "{text}");
        assert!(text.contains("constexpr const char *kNeeds1[] = {\"noise\"};\n"), "{text}"); // plain n'a rien à démarrer
        assert!(text.contains("{\n    {\"noise\", &::noise::start},\n    {\"fog\", &::my::fog::start, kNeeds1},\n};\n"), "{text}");
        let again = module(&root, "again", "1.0.0", r#", "entry": "noise::start""#);
        assert!(add(&project, &[again], PLATFORM, false).unwrap_err().contains("again and noise have the same entry function"));
        for name in ["fog", "noise"] {
            remove(&project, name, false).unwrap();
        }
        assert!(!path.exists() && project.join("addons/addons.mk").exists());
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
}
