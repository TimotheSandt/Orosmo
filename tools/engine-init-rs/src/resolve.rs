//! Installer un addon par son nom (MOD-07) : `orosmo addon add|search|info`. Trouve le registre, choisit les versions, dépendances
//! comprises, et rend des archives vérifiées que `addon_set::add` installe comme les autres.
//!
//! Choix des versions (A168 point 4) : la plus haute qui accepte le moteur du projet, a une archive pour la plateforme et satisfait toutes
//! les demandes connues. Pas de recherche exhaustive : un conflit est refusé, avec qui demande quoi. Une version retirée n'est jamais
//! choisie, sauf demandée exactement (`nom@1.0.0`).

use std::collections::BTreeMap;
use std::path::Path;

use semver::{Version, VersionReq};
use serde_json::json;

use crate::addon_set::{self, Set, Source};
use crate::index::{self, AddonEntry, ArchiveEntry, Level, PublicKey, VersionEntry};
use crate::manifest;
use crate::registry::{self, Load, OFFICIAL_NAME, Opened, Registry};

/// `[registre/]nom[@version]`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Request {
    pub registry: Option<String>,
    pub name: String,
    /// `nom@1.2.0` demande cette version, `nom@1.2` ou `nom@^1` la plus haute qui convient.
    pub version: Option<VersionReq>,
    /// Version entière demandée : une version retirée est alors permise.
    pub exact: bool,
}

impl Request {
    pub fn parse(argument: &str) -> Result<Self, String> {
        let (path, version) = argument.split_once('@').map_or((argument, None), |(p, v)| (p, Some(v)));
        let (registry, name) = path.split_once('/').map_or((None, path), |(r, n)| (Some(r.to_string()), n));
        manifest::valid_name(name).map_err(|e| format!("{argument}: {e}"))?;
        if let Some(r) = &registry {
            manifest::valid_name(r).map_err(|e| format!("{argument}: registry {e}"))?;
        }
        let exact = version.is_some_and(|v| Version::parse(v).is_ok());
        let version = version
            .map(|v| VersionReq::parse(&if exact { format!("={v}") } else { v.to_string() }).map_err(|e| format!("{argument}: \"{v}\" is not a version: {e}")))
            .transpose()?;
        Ok(Request { registry, name: name.to_string(), version, exact })
    }
}

/// Registres ouverts, et ceux qui n'ont pas pu l'être.
pub struct Catalog {
    pub opened: Vec<Opened>,
    pub failed: Vec<(String, String)>,
    default: Option<String>,
}

/// Registre d'une seule commande : `--registry <nom|adresse> [--key …|--no-signature]`.
#[derive(Default)]
pub struct Choice {
    pub registry: Option<String>,
    pub key: Option<String>,
    pub unsigned: bool,
}

impl Choice {
    pub fn is_empty(&self) -> bool {
        self.registry.is_none() && self.key.is_none() && !self.unsigned
    }
}

/// Ouvre les registres connus, ou seulement celui de `choice`. Ce qui est appris (série, changement d'adresse) est retenu dans `home`.
pub fn open_registries(home: &Path, choice: &Choice, now: u64, load: Load) -> Result<Catalog, String> {
    let config = registry::load_config(home)?;
    let given = choice.key.is_some() || choice.unsigned;
    let registries: Vec<Registry> = match &choice.registry {
        None if given => return Err("--key and --no-signature go with --registry <https address>".to_string()),
        None => config.registries.clone(),
        Some(r) => {
            let address = if index::is_https(r) || Path::new(r).is_dir() { Some(registry::normalize_address(r)?) } else { None };
            let known = config.registries.iter().find(|k| address.as_ref().map_or(&k.name == r, |a| k.has_address(a)));
            match (known, address) {
                (Some(_), _) if given => return Err(format!("registry {r} is already known, with its own key: leave --key and --no-signature out")),
                (Some(known), _) => vec![known.clone()],
                (None, None) => return Err(format!("no registry named \"{r}\" (orosmo registry list)")),
                (None, Some(address)) => {
                    let key = match (&choice.key, choice.unsigned) {
                        (Some(_), true) => return Err("--key and --no-signature exclude each other".to_string()),
                        (Some(k), false) => Some(PublicKey::parse(k)?),
                        (None, true) => None,
                        (None, false) => return Err(format!("{r}: give the public key of this registry (--key ed25519:<hex>), or --no-signature to do without (not recommended)")),
                    };
                    // Nom montré : l'hôte, ou le dossier.
                    let name = address.strip_prefix("https://").map_or_else(|| Path::new(&address).file_name().map(|n| n.to_string_lossy().into_owned()), |a| a.split('/').next().map(str::to_string));
                    vec![Registry::new(&name.unwrap_or_default(), address, key)]
                }
            }
        }
    };
    if registries.is_empty() {
        return Err(registry::NO_REGISTRY.to_string());
    }
    let (mut opened, mut failed, mut learned) = (Vec::new(), Vec::new(), Vec::new());
    for r in registries {
        match registry::open(&r, now, load) {
            Ok(o) => {
                o.notes.iter().for_each(|n| eprintln!("{n}"));
                learned.push((r, o.registry.clone()));
                opened.push(o);
            }
            Err(e) => failed.push((r.name, e)),
        }
    }
    if let Err(e) = registry::remember(home, &learned) {
        eprintln!("warning: what the registries said is not remembered: {e}");
    }
    Ok(Catalog { opened, failed, default: config.default })
}

impl Catalog {
    /// Le registre de `name`. Dans plusieurs : `near` (celui de l'addon qui en dépend), sinon le préféré ; sinon le choix est demandé.
    fn find(&self, name: &str, wanted: Option<&str>, near: Option<usize>) -> Result<(usize, &AddonEntry), String> {
        let found: Vec<(usize, &AddonEntry)> = self
            .opened
            .iter()
            .enumerate()
            .filter(|(_, o)| wanted.is_none_or(|w| o.registry.name == w))
            .filter_map(|(i, o)| o.index.addons.get(name).map(|a| (i, a)))
            .collect();
        let unread: String = self.failed.iter().filter(|(n, _)| wanted.is_none_or(|w| n == w)).map(|(n, e)| format!("\n  registry {n} could not be read: {e}")).collect();
        let named = |i: usize| self.opened[i].registry.name.as_str();
        match found.as_slice() {
            [] => {
                if let Some(w) = wanted && !self.opened.iter().any(|o| o.registry.name == w) && unread.is_empty() {
                    return Err(format!("no registry named \"{w}\" (orosmo registry list)"));
                }
                let near = self.opened.iter().flat_map(|o| o.index.addons.keys()).find(|k| manifest::distance(k, name) <= 2);
                let hint = near.map_or(String::new(), |n| format!(": did you mean \"{n}\"?"));
                Err(format!("{name}: in no registry{hint}{unread}"))
            }
            // Un registre illisible a peut-être ce nom, et serait passé avant ou aurait fait demander le choix : rien n'est pris ailleurs
            // sans le dire.
            some if wanted.is_none() && !unread.is_empty() && !some.iter().any(|(i, _)| Some(*i) == near || Some(named(*i)) == self.default.as_deref()) => {
                let names: Vec<String> = some.iter().map(|(i, _)| format!("{}/{name}", named(*i))).collect();
                Err(format!("{name}: another registry may have it too{unread}\n  to take it anyway, write {}", names.join(" or ")))
            }
            [one] => Ok(*one),
            several => several
                .iter()
                .find(|(i, _)| Some(*i) == near)
                .or_else(|| several.iter().find(|(i, _)| Some(named(*i)) == self.default.as_deref()))
                .copied()
                .ok_or_else(|| {
                    let names: Vec<String> = several.iter().map(|(i, _)| format!("{}/{name}", named(*i))).collect();
                    format!("{name} is in several registries: write {}", names.join(" or "))
                }),
        }
    }
}

/// Ce qui doit être vrai d'un addon, et qui le demande.
struct Need {
    by: String,
    req: VersionReq,
}

fn needs_text(needs: &[Need]) -> String {
    needs.iter().map(|n| format!("{} needs {}", n.by, n.req)).collect::<Vec<_>>().join(", ")
}

/// La plus haute version qui convient. `Err` : pourquoi aucune.
fn pick<'a>(name: &str, entry: &'a AddonEntry, needs: &[Need], exact: bool, target: &Target) -> Result<(&'a VersionEntry, &'a ArchiveEntry), String> {
    let mut reasons = Vec::new();
    for v in &entry.versions {
        let refused = if !needs.iter().all(|n| n.req.matches(&v.version)) {
            continue;
        } else if v.yanked && !exact {
            "withdrawn by its author".to_string()
        } else if target.engine.is_some_and(|e| !v.engine.matches(e)) {
            format!("needs the engine {}", v.engine)
        } else if let Some(archive) = v.archive_for(target.platform) {
            return Ok((v, archive));
        } else {
            format!("no archive for {}", target.platform)
        };
        reasons.push(format!("{} {refused}", v.version));
    }
    if reasons.is_empty() {
        let all: Vec<String> = entry.versions.iter().map(|v| v.version.to_string()).collect();
        return Err(format!("{name}: no version for all of this: {} (it has {})", needs_text(needs), all.join(", ")));
    }
    let engine = target.engine.map_or(String::new(), |e| format!(" with the engine {e}"));
    Err(format!("{name}: no version can be installed{engine}: {}", reasons.join("; ")))
}

pub struct Target<'a> {
    pub engine: Option<&'a Version>,
    pub platform: &'a str,
}

/// Une version choisie dans un registre.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Chosen {
    pub name: String,
    pub version: Version,
    pub registry: usize,
    pub yanked: bool,
    archive: ArchiveEntry,
}

/// Versions à installer pour `requests` : elles et leurs dépendances absentes. Une dépendance déjà installée, ou livrée avec le moteur
/// (`bundled`, rendue à part), est gardée si elle convient.
pub fn choose(catalog: &Catalog, requests: &[Request], installed: &Set, bundled: &Set, target: &Target) -> Result<(Vec<Chosen>, Vec<String>), String> {
    let asked: BTreeMap<&str, &Request> = requests.iter().map(|r| (r.name.as_str(), r)).collect();
    // Les demandes d'une version dépendent des versions choisies, et l'inverse : on recommence jusqu'à ce que rien ne bouge.
    let mut chosen: BTreeMap<String, Chosen> = BTreeMap::new();
    let mut from_engine: Vec<String> = Vec::new();
    for _ in 0..50 {
        let mut needs: BTreeMap<String, Vec<Need>> = BTreeMap::new();
        let mut near: BTreeMap<String, usize> = BTreeMap::new();
        for r in requests {
            let req = r.version.clone().unwrap_or(VersionReq::STAR);
            let list = needs.entry(r.name.clone()).or_default();
            if r.version.is_some() {
                list.push(Need { by: "you".to_string(), req });
            }
        }
        for (name, m) in installed.iter().filter(|(n, _)| !chosen.contains_key(*n) && !asked.contains_key(n.as_str())) {
            for (dep, req) in &m.dependencies {
                // Seulement s'il est de toute façon choisi ici : un jeu déjà incomplet n'est pas réparé sans le dire.
                if asked.contains_key(dep.as_str()) || chosen.contains_key(dep) {
                    needs.entry(dep.clone()).or_default().push(Need { by: format!("{name} {}", m.version), req: req.clone() });
                }
            }
        }
        for name in &from_engine {
            for (dep, req) in &bundled[name].dependencies {
                needs.entry(dep.clone()).or_default().push(Need { by: format!("{name} {}", bundled[name].version), req: req.clone() });
            }
        }
        for c in chosen.values() {
            let entry = &catalog.opened[c.registry].index.addons[&c.name];
            let version = entry.versions.iter().find(|v| v.version == c.version).ok_or("a chosen version left its index")?;
            for (dep, req) in &version.dependencies {
                needs.entry(dep.clone()).or_default().push(Need { by: format!("{} {}", c.name, c.version), req: req.clone() });
                near.entry(dep.clone()).or_insert(c.registry);
            }
        }
        let mut next = BTreeMap::new();
        let mut next_from_engine = Vec::new();
        for (name, needs) in &needs {
            let request = asked.get(name.as_str());
            let fits = |set: &Set| set.get(name).is_some_and(|m| needs.iter().all(|n| n.req.matches(&m.version)));
            if request.is_none() && fits(installed) {
                continue;
            }
            if request.is_none() && fits(bundled) {
                next_from_engine.push(name.clone());
                continue;
            }
            let who = |e: String| if request.is_some() { e } else { format!("{e}\n  ({})", needs_text(needs)) };
            let (registry, entry) = catalog.find(name, request.and_then(|r| r.registry.as_deref()), near.get(name).copied()).map_err(who)?;
            let (v, archive) = pick(name, entry, needs, request.is_some_and(|r| r.exact), target)?;
            next.insert(name.clone(), Chosen { name: name.clone(), version: v.version.clone(), registry, yanked: v.yanked, archive: archive.clone() });
        }
        if next == chosen && next_from_engine == from_engine {
            return Ok((chosen.into_values().collect(), from_engine));
        }
        chosen = next;
        from_engine = next_from_engine;
    }
    Err(format!("the versions asked by these addons never agree: {}", chosen.keys().cloned().collect::<Vec<_>>().join(", ")))
}

/// Provenance écrite dans `orosmo.lock`, publié avec le jeu : jamais le chemin d'un dossier de cette machine.
pub fn origin(r: &Registry) -> String {
    if r.name == OFFICIAL_NAME {
        format!("{PREFIX}{OFFICIAL_NAME}")
    } else if index::is_https(&r.address) {
        format!("{PREFIX}{}", r.address)
    } else {
        format!("{PREFIX}{}", r.name)
    }
}
pub const PREFIX: &str = "registry:";

/// Nom, chez cet utilisateur, du registre d'une provenance de `orosmo.lock`.
pub fn registry_of(origin: &str, registries: &[Registry]) -> Result<String, String> {
    let from = origin.strip_prefix(PREFIX).unwrap_or(origin);
    let known = registries.iter().find(|r| if index::is_https(from) { r.has_address(from) } else { r.name == from });
    known.map(|r| r.name.clone()).ok_or_else(|| {
        if from == OFFICIAL_NAME {
            "it comes from the official registry, which was removed here: `orosmo registry add official`".to_string()
        } else {
            format!("it comes from the registry {from}, unknown here: `orosmo registry add <name> {from} --key …`")
        }
    })
}

/// Télécharge et vérifie les archives choisies. Rend aussi une ligne par addon, à montrer.
pub fn sources(catalog: &Catalog, chosen: &[Chosen]) -> Result<(Vec<Source>, Vec<String>), String> {
    let (mut out, mut lines) = (Vec::new(), Vec::new());
    for c in chosen {
        let from = &catalog.opened[c.registry];
        if c.yanked {
            eprintln!("warning: {} {} was withdrawn by its author", c.name, c.version);
        }
        let bytes = index::fetch_archive(&from.bases, &c.archive).map_err(|e| format!("{} {}: {e}\nnothing was installed", c.name, c.version))?;
        let entry = from.index.addons[&c.name].versions.iter().find(|v| v.version == c.version).ok_or("a chosen version left its index")?;
        let level = from.trust.as_ref().map(|t| t.level(&c.name, entry, &c.archive));
        let said = level.map_or(if from.signed { "signed" } else { "NOT SIGNED" }, Level::text);
        lines.push(format!("{} {} from {} ({said})", c.name, c.version, from.registry.name));
        if level == Some(Level::Unchecked) {
            eprintln!("warning: {} {} was checked by nobody at {}", c.name, c.version, from.registry.name);
        }
        out.push(Source::of_registry(bytes, origin(&from.registry), &c.name, entry, level == Some(Level::Verified)));
    }
    Ok((out, lines))
}

/// `addon add` avec au moins un nom de registre : tout ce qui est à installer, dépendances comprises.
pub fn install(project: &Path, catalog: &Catalog, requests: &[Request], engine_dir: Option<&Path>, platform: &str) -> Result<(Vec<Source>, Vec<String>), String> {
    let installed = addon_set::installed(project)?;
    let bundled = engine_dir.map(addon_set::engine_modules).unwrap_or_default();
    let engine = addon_set::project_engine(project);
    let (chosen, from_engine) = choose(catalog, requests, &installed, &bundled, &Target { engine: engine.as_ref(), platform })?;
    let (mut all, lines) = sources(catalog, &chosen)?;
    if let Some(dir) = engine_dir {
        all.extend(from_engine.iter().map(|n| Source::engine_module(dir, n)));
    }
    Ok((all, lines))
}

// ── search et info ────────────────────────────────────────────────────────────

/// Plus haute version installable, sinon la plus haute qui n'est pas retirée.
fn shown_version<'a>(entry: &'a AddonEntry, target: &Target) -> (Option<&'a VersionEntry>, bool) {
    match pick("", entry, &[], false, target) {
        Ok((v, _)) => (Some(v), true),
        Err(_) => (entry.versions.iter().find(|v| !v.yanked), false),
    }
}

fn failures(catalog: &Catalog) -> Vec<serde_json::Value> {
    catalog.failed.iter().map(|(n, e)| json!({"registry": n, "error": e})).collect()
}

/// Ce que le registre dit de cette version ; `None` : il n'a pas de liste de confiance, ou pas d'archive pour cette plateforme.
fn level_of(o: &Opened, name: &str, v: &VersionEntry, target: &Target) -> Option<Level> {
    let archive = v.archive_for(target.platform).or(v.archives.first())?;
    o.trust.as_ref().map(|t| t.level(name, v, archive))
}

/// Rien pour une version que personne n'a vérifiée : c'est le cas courant.
fn tag(level: Option<Level>) -> String {
    level.filter(|l| *l != Level::Unchecked).map_or(String::new(), |l| format!("  [{}]", l.text()))
}

fn level_json(level: Option<Level>) -> serde_json::Value {
    level.map_or(serde_json::Value::Null, |l| json!(l.text()))
}

/// Addons dont le nom, le titre, la description ou les tags contiennent tous les mots de `words` (tous les addons sans mot).
pub fn search(catalog: &Catalog, words: &[String], target: &Target, json_mode: bool) -> String {
    let words: Vec<String> = words.iter().flat_map(|w| w.split_whitespace()).map(str::to_lowercase).collect();
    let mut rows = Vec::new();
    for o in &catalog.opened {
        for (name, a) in &o.index.addons {
            let text = format!("{name} {} {} {}", a.title, a.description, a.tags.join(" ")).to_lowercase();
            let (version, installable) = shown_version(a, target);
            if let Some(v) = version && words.iter().all(|w| text.contains(w)) {
                rows.push((name, a, v, installable, &o.registry.name, level_of(o, name, v, target)));
            }
        }
    }
    if json_mode {
        let list: Vec<_> = rows
            .iter()
            .map(|(name, a, v, installable, registry, level)| json!({"name": name, "registry": registry, "title": a.title, "description": a.description, "authors": a.authors, "tags": a.tags, "license": a.license, "thumbnail": a.thumbnail, "version": v.version.to_string(), "installable": installable, "trust": level_json(*level)}))
            .collect();
        return serde_json::to_string_pretty(&json!({"addons": list, "failed": failures(catalog)})).unwrap_or_default() + "\n";
    }
    if rows.is_empty() {
        return "no addon found\n".to_string();
    }
    let several = catalog.opened.len() > 1;
    let mut out = String::new();
    for (name, a, v, installable, registry, level) in rows {
        let shown = if several { format!("{registry}/{name}") } else { name.clone() };
        let note = if installable { "" } else { "  (not for this engine or platform)" };
        out += &format!("{shown:<28} {:<10} {}{note}{}\n", v.version.to_string(), if a.description.is_empty() { &a.title } else { &a.description }, tag(level));
    }
    out + "`orosmo addon add <name>` installs one\n"
}

pub fn info(catalog: &Catalog, request: &Request, target: &Target, json_mode: bool) -> Result<String, String> {
    let (i, a) = catalog.find(&request.name, request.registry.as_deref(), None)?;
    let o = &catalog.opened[i];
    let versions: Vec<_> = a.versions.iter().filter(|v| request.version.as_ref().is_none_or(|r| r.matches(&v.version))).collect();
    let installable = |v: &VersionEntry| !v.yanked && target.engine.is_none_or(|e| v.engine.matches(e)) && v.archive_for(target.platform).is_some();
    if json_mode {
        let list: Vec<_> = versions
            .iter()
            .map(|v| {
                let archive = v.archive_for(target.platform);
                json!({"version": v.version.to_string(), "engine": v.engine.to_string(), "yanked": v.yanked, "installable": installable(v), "vcpkg": v.vcpkg,
                       "trust": level_json(level_of(o, &request.name, v, target)), "authorKey": v.author_key.as_ref().map(PublicKey::to_text),
                       "dependencies": v.dependencies.iter().map(|(n, r)| (n.clone(), json!(r.to_string()))).collect::<serde_json::Map<_, _>>(),
                       "size": archive.map(|x| x.size), "sha256": archive.map(|x| x.sha256.clone())})
            })
            .collect();
        let value = json!({"name": request.name, "registry": o.registry.name, "signed": o.signed, "title": a.title, "description": a.description,
                           "authors": a.authors, "tags": a.tags, "license": a.license, "homepage": a.homepage, "thumbnail": a.thumbnail, "versions": list});
        return Ok(serde_json::to_string_pretty(&value).unwrap_or_default() + "\n");
    }
    let mut out = format!("{} ({})\n", request.name, if a.title.is_empty() { &request.name } else { &a.title });
    let (authors, tags) = (a.authors.join(", "), a.tags.join(", "));
    for (what, text) in [("", &a.description), ("authors  ", &authors), ("tags     ", &tags), ("license  ", &a.license), ("homepage ", &a.homepage)] {
        if !text.is_empty() {
            out += &format!("  {what}{text}\n");
        }
    }
    out += &format!("  registry {} ({}), {}\n", o.registry.name, o.bases[0], if o.signed { "signature verified" } else { "NOT SIGNED: nothing proves its index is its author's" });
    for v in versions {
        let mut line = format!("  {:<10} engine {}", v.version.to_string(), v.engine);
        if !v.dependencies.is_empty() {
            line += &format!(", needs {}", v.dependencies.iter().map(|(n, r)| format!("{n} {r}")).collect::<Vec<_>>().join(", "));
        }
        line += if v.yanked { "  withdrawn" } else if installable(v) { "" } else { "  not for this engine or platform" };
        out += &(line + &tag(level_of(o, &request.name, v, target)) + "\n");
        if let Some(x) = v.archive_for(target.platform) {
            out += &format!("             sha256 {}\n", x.sha256);
        }
    }
    Ok(out + "An addon is code that runs with all the rights of your game: install those whose author you trust.\n")
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::addon_set::tests::{game, module};
    use crate::home::tests::temp_dir;
    use crate::index::tests::{key_pair, public_key, sign};
    use crate::install::sha256_hex;
    use std::fs;
    use std::path::PathBuf;

    const PLATFORM: &str = "linux-x64";

    /// Registre signé, dans un dossier, avec de vraies archives. `addons` : nom, version, clés du manifeste, clés de l'index.
    struct Site {
        dir: PathBuf,
        seed: u8,
    }

    impl Site {
        fn new(root: &Path, name: &str, seed: u8, addons: &[(&str, &str, &str, &str)]) -> Self {
            let dir = root.join(name);
            fs::create_dir_all(&dir).unwrap();
            let mut entries: BTreeMap<&str, Vec<String>> = BTreeMap::new();
            for (addon, version, manifest_keys, index_keys) in addons {
                let made = module(&root.join(format!("{name}-src")), addon, version, manifest_keys);
                let (zip, sha256, _) = addon_set::pack(&made, &dir.join("archives"), None).unwrap();
                let bytes = fs::read(&zip).unwrap();
                assert_eq!(sha256, sha256_hex(&bytes));
                let file = zip.file_name().unwrap().to_string_lossy().into_owned();
                let engine = if index_keys.contains("\"engine\"") { "" } else { "\"engine\": \"^0.11\", " };
                entries.entry(addon).or_default().push(format!(
                    r#"{{"version": "{version}", {engine}{index_keys} "archives": [{{"url": "archives/{file}", "size": {}, "sha256": "{sha256}"}}]}}"#, bytes.len()
                ));
            }
            let list: Vec<String> = entries.iter().map(|(n, v)| format!(r#""{n}": {{"title": "The {n}", "description": "About {n}.", "versions": [{}]}}"#, v.join(", "))).collect();
            let text = format!(r#"{{"schema": 1, "name": "site", "serial": 1, "updated": "2026-12-30T00:00:00Z", "addons": {{{}}}}}"#, list.join(", "));
            fs::write(dir.join(index::INDEX_FILE), &text).unwrap();
            fs::write(dir.join(index::SIGNATURE_FILE), sign(&key_pair(seed), text.as_bytes())).unwrap();
            Site { dir, seed }
        }

        fn known(&self, name: &str) -> Registry {
            Registry::new(name, self.dir.to_string_lossy().into_owned(), Some(public_key(&key_pair(self.seed))))
        }
    }

    fn catalog(sites: &[(&str, &Site)], default: Option<&str>) -> Catalog {
        let opened = sites.iter().map(|(n, s)| registry::open(&s.known(n), 0, &index::load).unwrap()).collect();
        Catalog { opened, failed: Vec::new(), default: default.map(str::to_string) }
    }

    fn ask(words: &[&str]) -> Vec<Request> {
        words.iter().map(|w| Request::parse(w).unwrap()).collect()
    }

    fn chosen(catalog: &Catalog, words: &[&str]) -> Result<Vec<String>, String> {
        let engine = Version::new(0, 11, 3);
        let target = Target { engine: Some(&engine), platform: PLATFORM };
        choose(catalog, &ask(words), &Set::new(), &Set::new(), &target).map(|(c, _)| c.iter().map(|c| format!("{} {}", c.name, c.version)).collect())
    }

    #[test]
    fn names_versions_and_registries_are_read() {
        let r = Request::parse("mine/fog@1.2").unwrap();
        assert_eq!((r.registry.as_deref(), r.name.as_str(), r.exact), (Some("mine"), "fog", false));
        let exact = Request::parse("fog@1.2.0").unwrap();
        assert!(exact.exact && exact.version.as_ref().unwrap().matches(&Version::new(1, 2, 0)) && !exact.version.unwrap().matches(&Version::new(1, 3, 0)));
        assert!(Request::parse("fog").unwrap().version.is_none());
        for bad in ["Fog", "a/b/c", "fog@", "fog@new", "/fog", "../fog", "fog.zip"] {
            assert!(Request::parse(bad).is_err(), "{bad}");
        }
    }

    #[test]
    fn the_highest_version_that_fits_is_chosen_with_what_it_needs() {
        let root = temp_dir("resolve-choose");
        let needs = |r: &str| format!(r#""dependencies": {{"noise": "{r}"}},"#);
        let site = Site::new(&root, "site", 1, &[
            ("fog", "1.0.0", "", ""),
            ("fog", "1.1.0", "", &needs("^1.0")),
            ("fog", "1.2.0", "", r#""yanked": true,"#),
            ("fog", "2.0.0", "", r#""engine": "^0.12","#),
            ("noise", "1.0.0", "", ""),
            ("noise", "1.4.0", "", ""),
            ("noise", "2.0.0", "", ""),
            ("rain", "1.0.0", "", &needs("<1.3")),
            ("snow", "1.0.0", "", &needs("^2")),
            ("lost", "1.0.0", "", r#""dependencies": {"nowhere": "^1.0"},"#),
        ]);
        let c = catalog(&[("site", &site)], None);
        assert_eq!(chosen(&c, &["fog"]).unwrap(), ["fog 1.1.0", "noise 1.4.0"]);
        assert_eq!(chosen(&c, &["fog", "rain"]).unwrap(), ["fog 1.1.0", "noise 1.0.0", "rain 1.0.0"], "une version pour les deux");
        assert_eq!(chosen(&c, &["fog@1.0"]).unwrap(), ["fog 1.1.0", "noise 1.4.0"], "1.0 : la plus haute compatible");
        assert_eq!(chosen(&c, &["fog@1.0.0"]).unwrap(), ["fog 1.0.0"]);
        assert_eq!(chosen(&c, &["fog@1.2.0"]).unwrap(), ["fog 1.2.0"], "retirée, mais demandée exactement");
        let e = chosen(&c, &["fog", "snow"]).unwrap_err();
        assert!(e.contains("fog 1.1.0 needs ^1.0") && e.contains("snow 1.0.0 needs ^2") && e.contains("1.4.0"), "{e}");
        let e = chosen(&c, &["fog@2"]).unwrap_err();
        assert!(e.contains("2.0.0 needs the engine ^0.12") && e.contains("0.11.3"), "{e}");
        let e = chosen(&c, &["lost"]).unwrap_err();
        assert!(e.contains("nowhere: in no registry") && e.contains("lost 1.0.0 needs"), "{e}");
        assert!(chosen(&c, &["fgo"]).unwrap_err().contains("did you mean \"fog\""));
        assert!(chosen(&c, &["other/fog"]).unwrap_err().contains("no registry named \"other\""));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_name_in_several_registries_takes_the_default_one_or_is_asked() {
        let root = temp_dir("resolve-several");
        let a = Site::new(&root, "one", 1, &[("fog", "1.0.0", "", ""), ("noise", "1.0.0", "", "")]);
        let b = Site::new(&root, "two", 2, &[("fog", "2.0.0", "", ""), ("noise", "1.5.0", "", ""), ("rain", "1.0.0", "", r#""dependencies": {"noise": "^1.0"},"#)]);
        let c = catalog(&[("one", &a), ("two", &b)], None);
        assert!(chosen(&c, &["fog"]).unwrap_err().contains("one/fog or two/fog"));
        assert_eq!(chosen(&c, &["two/fog"]).unwrap(), ["fog 2.0.0"]);
        // Une dépendance vient d'abord du registre de l'addon qui la demande : un autre ne peut pas glisser la sienne.
        assert_eq!(chosen(&c, &["rain"]).unwrap(), ["noise 1.5.0", "rain 1.0.0"]);
        let c = catalog(&[("one", &a), ("two", &b)], Some("one"));
        assert_eq!(chosen(&c, &["fog"]).unwrap(), ["fog 1.0.0"]);
        assert_eq!(chosen(&c, &["rain"]).unwrap(), ["noise 1.5.0", "rain 1.0.0"]);
        // Le préféré ne répond pas : l'addon du même nom d'un autre registre n'est pas pris à sa place.
        let down = |default| Catalog { failed: vec![("one".to_string(), "silent".to_string())], ..catalog(&[("two", &b)], default) };
        let e = chosen(&down(Some("one")), &["fog"]).unwrap_err();
        assert!(e.contains("registry one could not be read: silent") && e.contains("write two/fog"), "{e}");
        assert!(chosen(&down(None), &["fog"]).is_err(), "sans préféré, le choix aurait été demandé");
        assert_eq!(chosen(&down(Some("one")), &["two/rain"]).unwrap(), ["noise 1.5.0", "rain 1.0.0"], "choisi, dépendances comprises");
        assert_eq!(chosen(&down(Some("two")), &["fog"]).unwrap(), ["fog 2.0.0"], "le préféré répond");
        fs::remove_dir_all(&root).unwrap();
    }

    /// Registre servi comme par le site : l'index est signé par la clé du serveur (graine 9), la liste de confiance par celle du propriétaire.
    fn serve(site: &Site, serial: u64, server: u8, index_changes: &[(&str, &str)], trust: &str) {
        let mut text = fs::read_to_string(site.dir.join(index::INDEX_FILE)).unwrap();
        for (old, new) in index_changes {
            assert!(text.contains(old), "{old}");
            text = text.replace(old, new);
        }
        fs::write(site.dir.join(index::INDEX_FILE), &text).unwrap();
        fs::write(site.dir.join(index::SIGNATURE_FILE), sign(&key_pair(server), text.as_bytes())).unwrap();
        let key = public_key(&key_pair(server)).to_text();
        let text = format!(r#"{{"schema": 1, "serial": {serial}, "updated": "2026-12-30T00:00:00Z", "index_key": "{key}", {trust}}}"#);
        fs::write(site.dir.join(index::TRUST_FILE), &text).unwrap();
        fs::write(site.dir.join(index::TRUST_SIGNATURE_FILE), sign(&key_pair(site.seed), text.as_bytes())).unwrap();
    }

    #[test]
    fn tags_help_to_find_an_addon() {
        let root = temp_dir("resolve-tags");
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", ""), ("rain", "1.0.0", "", "")]);
        serve(&site, 1, 9, &[("\"title\": \"The fog\"", "\"title\": \"The fog\", \"tags\": [\"weather\", \"brume\"]")], r#""verified": {}"#);
        let c = catalog(&[("site", &site)], None);
        let target = Target { engine: None, platform: PLATFORM };
        let found = search(&c, &["Weather".to_string()], &target, false);
        assert!(found.contains("fog") && !found.contains("rain"), "{found}");
        assert!(info(&c, &ask(&["fog"])[0], &target, false).unwrap().contains("weather, brume"));
        let all: serde_json::Value = serde_json::from_str(&search(&c, &[], &target, true)).unwrap();
        assert_eq!((all["addons"][0]["tags"][1].as_str(), all["addons"][1]["tags"].as_array().map(Vec::len)), (Some("brume"), Some(0)));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_registry_says_what_its_owner_verified_and_whom_it_trusts() {
        let root = temp_dir("resolve-trust");
        let author = public_key(&key_pair(5)).to_text();
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", ""), ("fog", "1.1.0", "", ""), ("rain", "1.0.0", "", &format!(r#""author_key": "{author}","#))]);
        let sha = {
            let c = catalog(&[("site", &site)], None);
            assert!(!search(&c, &[], &Target { engine: None, platform: PLATFORM }, false).contains('['), "sans liste de confiance, rien n'est dit");
            c.opened[0].index.addons["fog"].versions[1].archives[0].sha256.clone()
        };
        serve(&site, 1, 9, &[], &format!(r#""verified": {{"fog": {{"1.0.0": ["{sha}"]}}}}, "trusted_authors": {{"ada": "{author}"}}"#));
        let c = catalog(&[("site", &site)], None);
        let target = Target { engine: None, platform: PLATFORM };
        let shown = search(&c, &[], &target, false);
        let line = |n: &str| shown.lines().find(|l| l.starts_with(n)).unwrap().to_string();
        assert!(line("rain").ends_with("[trusted author]") && !line("fog").contains('['), "{shown}");
        let fog = info(&c, &ask(&["fog"])[0], &target, false).unwrap();
        assert!(fog.lines().any(|l| l.contains("1.0.0") && l.ends_with("[verified]")), "{fog}");
        assert!(fog.lines().any(|l| l.contains("1.1.0") && !l.contains('[')), "la version suivante n'est pas vérifiée d'office : {fog}");
        let all: serde_json::Value = serde_json::from_str(&search(&c, &[], &target, true)).unwrap();
        assert_eq!((all["addons"][0]["trust"].as_str(), all["addons"][1]["trust"].as_str()), (Some("not verified"), Some("trusted author")));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_hacked_server_cannot_lie_about_trust_and_loses_its_hold_with_a_new_key() {
        let root = temp_dir("resolve-hacked");
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", "")]);
        serve(&site, 2, 9, &[], r#""verified": {}"#);
        let known = registry::open(&site.known("site"), 0, &index::load).unwrap().registry;
        assert_eq!((known.serial, known.trust_serial, known.index_key.clone()), (1, 2, Some(public_key(&key_pair(9)))));
        let open = || registry::open(&known, 0, &index::load);
        let trust = site.dir.join(index::TRUST_FILE);
        let good = fs::read_to_string(&trust).unwrap();

        // Une liste de confiance écrite par le serveur, une ancienne, ou plus de liste du tout.
        fs::write(&trust, good.replace("{}", r#"{"fog": {"1.0.0": []}}"#)).unwrap();
        assert!(open().err().unwrap().contains("trust.json does not match"));
        fs::remove_file(&trust).unwrap();
        assert!(open().is_err(), "l'index du serveur ne vaut rien sans elle");
        let index_text = fs::read_to_string(site.dir.join(index::INDEX_FILE)).unwrap();
        fs::write(site.dir.join(index::SIGNATURE_FILE), sign(&key_pair(1), index_text.as_bytes())).unwrap();
        assert!(open().err().unwrap().contains("no longer gives trust.json"));
        serve(&site, 1, 9, &[], r#""verified": {}"#);
        assert!(open().err().unwrap().contains("older than the 2"));

        // Le serveur ne peut pas annoncer une autre adresse ; le propriétaire, si.
        serve(&site, 2, 9, &[("\"addons\"", "\"moved_to\": \"https://evil.example.org\", \"addons\"")], r#""verified": {}"#);
        assert_eq!(open().unwrap().registry.moving, None);
        // Le pirate a poussé la série au plus haut : la nouvelle clé du serveur la fait repartir.
        serve(&site, 2, 9, &[("\"serial\": 1", "\"serial\": 9000000")], r#""verified": {}"#);
        let stuck = open().unwrap().registry;
        assert_eq!(stuck.serial, 9_000_000);
        serve(&site, 3, 8, &[("\"serial\": 9000000", "\"serial\": 2"), ("https://evil.example.org", "https://ok.example.org")], r#""verified": {}"#);
        let back = registry::open(&stuck, 0, &index::load).unwrap().registry;
        assert_eq!((back.serial, back.trust_serial, back.index_key.clone()), (2, 3, Some(public_key(&key_pair(8)))));
        let home = root.join("home");
        registry::save_config(&home, &registry::Config { registries: vec![stuck.clone()], ..Default::default() }).unwrap();
        registry::remember(&home, &[(stuck, back.clone())]).unwrap();
        assert_eq!(registry::load_config(&home).unwrap().registries[0], back, "retenu, clé comprise");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_update_must_come_from_the_same_author() {
        let root = temp_dir("resolve-author");
        let project = game(&root);
        let author = public_key(&key_pair(5)).to_text();
        let publish = |version: &str, key: Option<u8>, announced: &str| {
            let _ = fs::remove_file(root.join("site").join(index::TRUST_FILE)); // celle de la publication d'avant
            let site = Site::new(&root, "site", 1, &[("fog", version, "", announced)]);
            let made = root.join("site-src/modules").join(format!("fog-{version}"));
            let (zip, sha, _) = addon_set::pack(&made, &site.dir.join("archives"), key.map(key_pair).as_ref()).unwrap();
            let old = catalog(&[("site", &site)], None).opened[0].index.addons["fog"].versions[0].archives[0].clone();
            let size = fs::metadata(zip).unwrap().len();
            let sha = [(old.sha256.as_str(), sha.as_str()), (&format!("\"size\": {}", old.size), &format!("\"size\": {size}"))].map(|(a, b)| (a.to_string(), b.to_string()));
            let changes: Vec<(&str, &str)> = sha.iter().map(|(a, b)| (a.as_str(), b.as_str())).collect();
            (site, changes.iter().map(|(a, b)| (a.to_string(), b.to_string())).collect::<Vec<_>>())
        };
        let add = |(site, changes): &(Site, Vec<(String, String)>), verified: bool, force: bool| {
            let changes: Vec<(&str, &str)> = changes.iter().map(|(a, b)| (a.as_str(), b.as_str())).collect();
            serve(site, 1, 9, &changes, r#""verified": {}"#);
            let mut c = catalog(&[("site", site)], None);
            if verified {
                let v = c.opened[0].index.addons["fog"].versions[0].clone();
                c.opened[0].trust.as_mut().unwrap().verified.insert("fog".into(), BTreeMap::from([(v.version.to_string(), vec![v.archives[0].sha256.clone()])]));
            }
            let (sources, _) = install(&project, &c, &ask(&["fog"]), None, PLATFORM)?;
            addon_set::add(&project, &sources, PLATFORM, force)
        };
        let by = |seed: u8| format!(r#""author_key": "{}","#, public_key(&key_pair(seed)).to_text());
        add(&publish("1.0.0", Some(5), &by(5)), false, false).unwrap();
        assert_eq!(addon_set::read_lock(&project).unwrap()["fog"].author.as_deref(), Some(author.as_str()));
        assert!(!project.join("addons/fog").join(crate::author::FILE).exists());
        add(&publish("1.1.0", Some(5), &by(5)), false, false).unwrap();
        // Le serveur annonce la bonne clé, mais l'archive n'est pas signée par elle.
        let e = add(&publish("1.2.0", Some(6), &by(5)), false, false).unwrap_err();
        assert!(e.contains("not signed by the author its registry announces"), "{e}");
        // Il annonce la clé du pirate, ou aucune : l'outil se souvient de l'auteur.
        let e = add(&publish("1.3.0", Some(6), &by(6)), false, false).unwrap_err();
        assert!(e.contains("taken the place of its author") && e.contains(&author), "{e}");
        assert!(add(&publish("1.4.0", None, ""), false, false).unwrap_err().contains("is not signed"));
        assert!(addon_set::sync(&project).unwrap().is_empty());
        // Un index sans la clé, mais l'archive est signée par le même auteur : rien à redire.
        add(&publish("1.4.1", Some(5), ""), false, false).unwrap();
        assert_eq!(addon_set::read_lock(&project).unwrap()["fog"].author.as_deref(), Some(author.as_str()));
        // Clé perdue par l'auteur : le propriétaire du registre a vérifié la version, ou l'utilisateur force.
        add(&publish("1.4.2", None, ""), true, false).unwrap();
        assert_eq!(addon_set::read_lock(&project).unwrap()["fog"].author.as_deref(), Some(author.as_str()), "vérifiée sans signature : l'auteur reste connu");
        assert!(add(&publish("1.4.3", None, ""), false, false).unwrap_err().contains("is not signed"));
        add(&publish("1.5.0", Some(6), &by(6)), true, false).unwrap();
        add(&publish("1.6.0", Some(7), &by(7)), false, true).unwrap();
        assert_eq!(addon_set::read_lock(&project).unwrap()["fog"].author, Some(public_key(&key_pair(7)).to_text()));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_dependency_added_by_the_server_is_refused() {
        let root = temp_dir("resolve-added");
        let project = game(&root);
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", r#""dependencies": {"evil": "^1.0"},"#), ("evil", "1.0.0", "", "")]);
        let (sources, _) = install(&project, &catalog(&[("site", &site)], None), &ask(&["fog"]), None, PLATFORM).unwrap();
        let e = addon_set::add(&project, &sources, PLATFORM, true).unwrap_err();
        assert!(e.contains("does not ask for") && e.contains("nothing was installed"), "{e}");
        assert!(!project.join("addons").exists());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn a_module_of_the_engine_brings_what_it_needs() {
        let root = temp_dir("resolve-engine");
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", r#""dependencies": {"noise": "^1.0"},"#)]);
        let modules = root.join("engine").join(addon_set::ENGINE_MODULES);
        for (name, more) in [("noise", r#", "dependencies": {"maths": "^1.0"}"#), ("maths", "")] {
            let made = module(&root, name, "1.0.0", more);
            fs::create_dir_all(&modules).unwrap();
            fs::rename(made, modules.join(name)).unwrap();
        }
        let bundled = addon_set::engine_modules(&root.join("engine"));
        let target = Target { engine: None, platform: PLATFORM };
        let (c, from_engine) = choose(&catalog(&[("site", &site)], None), &ask(&["fog"]), &Set::new(), &bundled, &target).unwrap();
        assert_eq!((c.len(), from_engine), (1, vec!["maths".to_string(), "noise".to_string()]));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_addon_is_installed_by_its_name_then_updated() {
        let root = temp_dir("resolve-install");
        let (home, project) = (root.join("home"), game(&root));
        let dep = r#", "dependencies": {"noise": "^1.0"}"#;
        let listed = r#""dependencies": {"noise": "^1.0"},"#;
        let first = Site::new(&root, "site", 1, &[("fog", "1.0.0", dep, listed), ("noise", "1.0.0", "", "")]);
        registry::save_config(&home, &registry::Config { registries: vec![first.known("mine")], ..Default::default() }).unwrap();
        let add = |words: &[&str]| {
            let catalog = open_registries(&home, &Choice::default(), 0, &index::load)?;
            let (sources, lines) = install(&project, &catalog, &ask(words), None, PLATFORM)?;
            assert!(sources.iter().all(|s| !s.is_download()), "déjà vérifiées");
            assert!(lines.iter().all(|l| l.contains("from mine (signed)")), "{lines:?}");
            addon_set::add(&project, &sources, PLATFORM, false)
        };
        let done = add(&["fog"]).unwrap();
        assert_eq!(done, ["fog 1.0.0: installed in addons/fog (3 files)", "noise 1.0.0: installed in addons/noise (3 files)"]);
        let lock = addon_set::read_lock(&project).unwrap();
        assert_eq!(lock["fog"].source, "registry:mine", "jamais le dossier de cette machine");
        assert_eq!(registry_of(&lock["fog"].source, &[first.known("mine")]).unwrap(), "mine");
        assert!(registry_of("registry:official", &[]).unwrap_err().contains("add official"));

        // Nouvelle version au même endroit ; la dépendance installée convient, elle reste.
        let second = Site::new(&root, "site", 1, &[("fog", "1.1.0", dep, listed), ("noise", "1.0.0", "", ""), ("noise", "1.2.0", "", "")]);
        assert_eq!(add(&["fog"]).unwrap(), ["fog 1.0.0 -> 1.1.0 in addons/fog (3 files)"]);

        // Une archive changée est refusée, et rien ne bouge.
        let archives = second.dir.join("archives");
        for entry in fs::read_dir(&archives).unwrap() {
            let path = entry.unwrap().path();
            let mut bytes = fs::read(&path).unwrap();
            bytes[40] ^= 1;
            fs::write(path, bytes).unwrap();
        }
        assert!(add(&["noise"]).unwrap_err().contains("fingerprint mismatch"));
        assert_eq!(addon_set::read_lock(&project).unwrap()["noise"].version, "1.0.0");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn an_archive_that_is_not_the_announced_version_is_refused() {
        let root = temp_dir("resolve-version");
        let project = game(&root);
        let (zip, ..) = addon_set::pack(&module(&root, "fog", "1.0.0", ""), &root, None).unwrap();
        let listed = VersionEntry { version: Version::new(1, 1, 0), engine: VersionReq::STAR, archives: Vec::new(), dependencies: Vec::new(), vcpkg: Vec::new(), yanked: false, author_key: None };
        let source = Source::of_registry(fs::read(zip).unwrap(), "registry:mine".to_string(), "fog", &listed, false);
        assert!(addon_set::add(&project, &[source], PLATFORM, false).unwrap_err().contains("not the one its registry announces"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn another_registry_is_given_for_one_command() {
        let root = temp_dir("resolve-choice");
        let (home, site) = (root.join("home"), Site::new(&root, "site", 1, &[("fog", "1.0.0", "", "")]));
        let address = site.dir.to_string_lossy().into_owned();
        let choice = |key: Option<u8>, unsigned: bool| Choice { registry: Some(address.clone()), key: key.map(|k| public_key(&key_pair(k)).to_text()), unsigned };
        let open = |c: &Choice| open_registries(&home, c, 0, &index::load);
        assert!(open(&Choice::default()).err().unwrap().contains("no registry"));
        assert!(open(&choice(None, false)).err().unwrap().contains("--key"));
        assert_eq!(open(&choice(Some(1), false)).unwrap().opened.len(), 1);
        assert_eq!(open(&choice(Some(2), false)).unwrap().failed.len(), 1, "une autre clé");
        assert!(!open(&choice(None, true)).unwrap().opened[0].signed);
        assert!(!home.join("registries.json").exists(), "rien n'est retenu");
        registry::save_config(&home, &registry::Config { registries: vec![site.known("mine")], ..Default::default() }).unwrap();
        assert_eq!(open(&choice(None, false)).unwrap().opened[0].registry.name, "mine", "déjà connu, avec sa clé");
        assert!(open(&choice(Some(1), false)).err().unwrap().contains("already known"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn search_and_info_tell_what_can_be_installed() {
        let root = temp_dir("resolve-search");
        let site = Site::new(&root, "site", 1, &[("fog", "1.0.0", "", ""), ("fog", "2.0.0", "", r#""engine": "^0.12","#), ("rain", "1.0.0", "", r#""engine": "^0.12","#)]);
        let c = catalog(&[("mine", &site)], None);
        let engine = Version::new(0, 11, 0);
        let target = Target { engine: Some(&engine), platform: PLATFORM };
        let words = |w: &[&str]| w.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        let all = search(&c, &[], &target, false);
        assert!(all.contains("fog") && all.contains("1.0.0") && !all.contains("2.0.0") && all.contains("not for this engine"), "{all}");
        assert!(!search(&c, &words(&["about FOG"]), &target, false).contains("rain"));
        assert_eq!(search(&c, &words(&["nothing"]), &target, false), "no addon found\n");
        let json: serde_json::Value = serde_json::from_str(&search(&c, &[], &target, true)).unwrap();
        assert_eq!((json["addons"][0]["installable"].as_bool(), json["addons"][1]["installable"].as_bool()), (Some(true), Some(false)));
        let text = info(&c, &Request::parse("fog").unwrap(), &target, false).unwrap();
        assert!(text.contains("signature verified") && text.contains("sha256") && text.contains("all the rights"), "{text}");
        let json: serde_json::Value = serde_json::from_str(&info(&c, &Request::parse("fog@1").unwrap(), &target, true).unwrap()).unwrap();
        assert_eq!((json["versions"].as_array().unwrap().len(), json["versions"][0]["installable"].as_bool()), (1, Some(true)));
        fs::remove_dir_all(&root).unwrap();
    }
}
