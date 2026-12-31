//! `orosmo addon …` : modules et addons (M11). `check` vérifie un module (MOD-01) ; les autres agissent sur ceux d'un projet
//! (MOD-03, `addon_set.rs`).

use std::path::{Path, PathBuf};

use semver::Version;
use serde_json::json;

use crate::addon_set::{self, Source, State};
use crate::author;
use crate::index;
use crate::manifest::{self, FILE_NAME, Level, Manifest, Problem};
use crate::registry;
use crate::resolve::{self, Choice, Request, Target};

const USAGE: &str = "usage: orosmo addon add <name[@version]|folder|zip|https address>... [--registry <name|address>] | search [words] | info <name> | update [name...] | list | remove <name> | sync [-C project] | check [dir] | pack [dir] [--no-signature] | key [new]";

pub fn cmd_addon(args: &[String], engine_version: &str, platform: &str) -> Result<i32, String> {
    let Some((command, rest)) = args.split_first() else { return Err(USAGE.to_string()) };
    if command == "check" {
        return cmd_check(rest, engine_version);
    }
    if command == "pack" {
        return cmd_pack(rest);
    }
    if command == "key" {
        return author::cmd_key(&crate::orosmo_home()?, rest);
    }
    let mut args = rest.to_vec();
    let force = crate::take_flag(&mut args, "--force");
    let json_mode = crate::take_flag(&mut args, "--json");
    let available = crate::take_flag(&mut args, "--available");
    let expected = crate::take_value(&mut args, "--sha256", "the fingerprint of the archive")?;
    let dir = crate::take_value(&mut args, "-C", "a project directory")?.unwrap_or_else(|| ".".to_string());
    let choice = Choice {
        registry: crate::take_value(&mut args, "--registry", "the name of a registry, or its https:// address")?,
        key: crate::take_value(&mut args, "--key", "a key like ed25519:<64 hexadecimal digits>")?,
        unsigned: crate::take_flag(&mut args, "--no-signature"),
    };
    let project = Path::new(&dir);
    crate::reject_unknown_options(&args, "addon")?;
    if ["search", "info"].contains(&command.as_str()) {
        if force || available || expected.is_some() {
            return Err(format!("this option does not apply to addon {command}"));
        }
        return look(command, &args, &choice, project, engine_version, platform, json_mode);
    }
    if !choice.is_empty() && command != "add" {
        return Err(format!("this option does not apply to addon {command}"));
    }
    if !["add", "update", "list", "remove", "sync"].contains(&command.as_str()) {
        return Err(format!("unknown addon command: {command}\n{USAGE}"));
    }
    if ((json_mode || available) && command != "list") || (force && !["add", "update", "remove"].contains(&command.as_str())) || (expected.is_some() && command != "add") {
        return Err(format!("this option does not apply to addon {command}"));
    }
    if !crate::is_orosmo_project(project) {
        return Err(format!("{} is not an Orosmo project (give it with -C)", project.display()));
    }
    match (command.as_str(), args.as_slice()) {
        ("add", sources) if !sources.is_empty() => {
            let engine = crate::project_engine_dir(project);
            let sources = gather(project, sources, &choice, engine.as_deref(), platform)?;
            check_sha256(&sources, expected.as_deref())?;
            if sources.iter().any(|s| !s.is_of_engine()) {
                eprintln!("An addon is code that runs with all the rights of your game: install only those you trust.");
            }
            addon_set::add(project, &sources, platform, force)?.iter().for_each(|l| println!("{l}"));
            // Makefile d'un projet créé avant les addons : rien ne serait compilé, sans un mot.
            if std::fs::read_to_string(project.join("Makefile")).is_ok_and(|m| !m.contains("ENGINE_ADDON_OBJS")) {
                eprintln!("warning: the Makefile of this project does not build addons yet: run `orosmo update`, or add $(ENGINE_ADDON_OBJS) to the objects it links");
            }
            crate::add_packages(project);
        }
        ("update", names) => {
            let engine = crate::project_engine_dir(project);
            let lines = addon_set::update(project, names, engine.as_deref(), platform, force, &crate::download_module, &|listed| from_registries(project, listed, engine.as_deref(), platform))?;
            lines.iter().for_each(|l| println!("{l}"));
            if lines.is_empty() {
                println!("no addon to update");
            }
            crate::add_packages(project);
        }
        ("list", []) if available => print!("{}", list_available(project, json_mode)?),
        ("list", []) => print!("{}", list(project, json_mode)?),
        ("remove", [name]) => {
            addon_set::remove(project, name, force)?;
            println!("{name}: removed");
        }
        ("sync", []) => {
            let changes = addon_set::sync(project)?;
            changes.iter().for_each(|l| println!("{l}"));
            println!("{}: {}", addon_set::LOCK_NAME, if changes.is_empty() { "up to date" } else { "updated" });
        }
        _ => return Err(USAGE.to_string()),
    }
    Ok(0)
}

/// `addon search` et `addon info`, dans un projet ou non : sans projet, c'est le moteur de l'outil qui compte.
fn look(command: &str, args: &[String], choice: &Choice, project: &Path, engine_version: &str, platform: &str, json_mode: bool) -> Result<i32, String> {
    let request = match (command, args) {
        ("search", _) => None,
        (_, [name]) => Some(Request::parse(name)?),
        _ => return Err(USAGE.to_string()),
    };
    let engine = addon_set::project_engine(project).or_else(|| Version::parse(engine_version).ok());
    let target = Target { engine: engine.as_ref(), platform };
    let catalog = resolve::open_registries(&crate::orosmo_home()?, choice, registry::now(), &index::load)?;
    catalog.failed.iter().for_each(|(name, e)| eprintln!("warning: registry {name} could not be read: {e}"));
    print!("{}", match &request {
        Some(r) => resolve::info(&catalog, r, &target, json_mode)?,
        None => resolve::search(&catalog, args, &target, json_mode),
    });
    Ok(i32::from(catalog.opened.is_empty()))
}

/// Les modules demandés à `addon add`. Un dossier, une archive ou une adresse d'abord, puis un module du moteur (sans réseau), puis les
/// registres. `nom@version`, `registre/nom` et `--registry` vont droit aux registres.
fn gather(project: &Path, arguments: &[String], choice: &Choice, engine: Option<&Path>, platform: &str) -> Result<Vec<Source>, String> {
    let (mut sources, mut requests) = (Vec::new(), Vec::<Request>::new());
    for argument in arguments {
        let request = if argument.contains("://") || (choice.is_empty() && Path::new(argument).exists()) { None } else { Request::parse(argument).ok() };
        let Some(request) = request else {
            sources.push(Source::from_argument(argument, engine, &crate::download_module)?);
            continue;
        };
        let plain = request.registry.is_none() && request.version.is_none() && choice.is_empty();
        match engine.filter(|dir| plain && dir.join(addon_set::ENGINE_MODULES).join(&request.name).join(FILE_NAME).is_file()) {
            Some(dir) => sources.push(Source::engine_module(dir, &request.name)),
            None if requests.iter().any(|r| r.name == request.name) => return Err(format!("\"{}\" is given twice", request.name)),
            None => requests.push(request),
        }
    }
    if !requests.is_empty() {
        let home = crate::orosmo_home()?;
        let names = || requests.iter().map(|r| r.name.as_str()).collect::<Vec<_>>().join(", ");
        let catalog = resolve::open_registries(&home, choice, registry::now(), &index::load).map_err(|e| {
            let known: Vec<String> = engine.map(addon_set::engine_modules).unwrap_or_default().into_keys().collect();
            let modules = if known.is_empty() { String::new() } else { format!("; modules of the engine: {}", known.join(", ")) };
            format!("{}: no such folder, archive or module of the engine, and {e}{modules}", names())
        })?;
        let (found, lines) = resolve::install(project, &catalog, &requests, engine, platform)?;
        lines.iter().for_each(|l| println!("{l}"));
        sources.extend(found);
    }
    Ok(sources)
}

/// `addon update` : les addons (nom, provenance) venus d'un registre, repris au même.
fn from_registries(project: &Path, listed: &[(String, String)], engine: Option<&Path>, platform: &str) -> Result<(Vec<Source>, Vec<String>), String> {
    let home = crate::orosmo_home()?;
    // Ouverts d'abord : l'un d'eux peut annoncer l'adresse, encore inconnue ici, que le verrou d'un collègue nomme.
    let catalog = resolve::open_registries(&home, &Choice::default(), registry::now(), &index::load);
    let mut known: Vec<registry::Registry> = catalog.iter().flat_map(|c| &c.opened).map(|o| o.registry.clone()).collect();
    known.extend(registry::load_config(&home)?.registries);
    let mut requests = Vec::new();
    for (name, origin) in listed {
        let registry = resolve::registry_of(origin, &known).map_err(|e| format!("{name}: {e}"))?;
        requests.push(Request { registry: Some(registry), ..Request::parse(name)? });
    }
    resolve::install(project, &catalog?, &requests, engine, platform)
}

/// Empreinte donnée par l'auteur du module (`--sha256`) comparée à celle de l'archive ; montrée pour un téléchargement, à noter pour la
/// prochaine fois.
fn check_sha256(sources: &[Source], expected: Option<&str>) -> Result<(), String> {
    if let Some(expected) = expected {
        let [source] = sources else { return Err("--sha256 goes with one archive".to_string()) };
        let actual = source.archive_sha256()?.ok_or("--sha256 goes with an archive, not a folder")?;
        if !actual.eq_ignore_ascii_case(expected.trim()) {
            return Err(format!("fingerprint mismatch: expected {expected}, got {actual} (corrupted or changed archive)\nnothing was installed"));
        }
        return Ok(());
    }
    for source in sources.iter().filter(|s| s.is_download()) {
        println!("sha256 {}", source.archive_sha256()?.unwrap_or_default());
    }
    Ok(())
}

fn cmd_pack(args: &[String]) -> Result<i32, String> {
    let mut args = args.to_vec();
    let out = crate::take_value(&mut args, "-o", "a folder")?.unwrap_or_else(|| ".".to_string());
    let unsigned = crate::take_flag(&mut args, "--no-signature");
    crate::reject_unknown_options(&args, "addon pack")?;
    if args.len() > 1 {
        return Err("usage: orosmo addon pack [dir] [-o folder] [--no-signature]".to_string());
    }
    let key = if unsigned { None } else { author::load(&crate::orosmo_home()?)? };
    let (path, sha256, files) = addon_set::pack(Path::new(args.first().map_or(".", String::as_str)), Path::new(&out), key.as_ref())?;
    println!("{} ({files} files)", path.display());
    println!("sha256 {sha256}");
    match &key {
        Some(key) => println!("signed by {}", author::public(key).to_text()),
        None => println!("not signed (`orosmo addon key new` creates your key: it proves that later versions come from you)"),
    }
    Ok(0)
}

/// Modules livrés avec le moteur du projet.
fn list_available(project: &Path, json_mode: bool) -> Result<String, String> {
    let engine: PathBuf = crate::project_engine_dir(project).ok_or("the engine of this project is not installed (`orosmo install`)")?;
    let modules = addon_set::engine_modules(&engine);
    let set = addon_set::installed(project)?;
    if json_mode {
        let list: Vec<_> = modules
            .values()
            .map(|m| json!({"name": m.name, "version": m.version.to_string(), "title": m.title, "description": m.description, "installed": set.contains_key(&m.name)}))
            .collect();
        return Ok(serde_json::to_string_pretty(&json!({"modules": list})).map_err(|e| e.to_string())? + "\n");
    }
    if modules.is_empty() {
        return Ok("this engine has no module\n".to_string());
    }
    let line = |m: &Manifest| format!("{} {:<22} {:<10} {}\n", if set.contains_key(&m.name) { '*' } else { ' ' }, m.name, m.version.to_string(), m.description);
    Ok(modules.values().map(line).collect::<String>() + "* : in this project. `orosmo addon add <name>` adds one\n")
}

fn list(project: &Path, json_mode: bool) -> Result<String, String> {
    let set = addon_set::installed(project)?;
    let lock = addon_set::read_lock(project)?;
    let engine = addon_set::project_engine(project);
    let mut rows = Vec::new();
    for m in set.values() {
        let state = match addon_set::state(project, m, &lock)? {
            State::Ok => "ok",
            State::Modified => "modified",
            State::Unlisted => "unlisted",
        };
        rows.push((m, state, engine.as_ref().map(|v| m.engine.matches(v))));
    }
    let missing: Vec<&String> = lock.keys().filter(|n| !set.contains_key(*n)).collect();
    if json_mode {
        let addons: Vec<_> = rows
            .iter()
            .map(|(m, state, compatible)| {
                json!({"name": m.name, "version": m.version.to_string(), "title": m.title, "state": state,
                       "engine": m.engine.to_string(), "engineCompatible": compatible, "source": lock.get(&m.name).map(|l| l.source.clone())})
            })
            .collect();
        let value = json!({"addons": addons, "missing": missing, "conflicts": addon_set::conflicts(&set)});
        return Ok(serde_json::to_string_pretty(&value).map_err(|e| e.to_string())? + "\n");
    }
    let mut out = String::new();
    for (m, state, compatible) in &rows {
        let note = match *state {
            "modified" => "  changed by hand (`orosmo addon sync` accepts it)",
            "unlisted" => "  not in orosmo.lock (`orosmo addon sync` adds it)",
            _ => "",
        };
        let engine = if *compatible == Some(false) { format!("  needs the engine {}", m.engine) } else { String::new() };
        out += &format!("{:<24} {:<10}{note}{engine}\n", m.name, m.version.to_string());
    }
    out.extend(missing.iter().map(|n| format!("{n:<24} missing from addons/ (`orosmo addon sync` forgets it)\n")));
    out.extend(addon_set::conflicts(&set).iter().map(|c| format!("error: {c}\n")));
    Ok(if out.is_empty() { "no addon in this project\n".to_string() } else { out })
}

/// Lit et vérifie le module du dossier `root` : le manifeste, puis ses fichiers si le manifeste se lit.
pub fn check(root: &Path) -> (Option<Manifest>, Vec<Problem>) {
    let path = root.join(FILE_NAME);
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) => {
            let message = format!("cannot read {}: {e}", path.display());
            return (None, vec![Problem { level: Level::Error, place: FILE_NAME.to_string(), message }]);
        }
    };
    match manifest::parse(&text) {
        Err(problems) => (None, problems),
        Ok((m, mut problems)) => {
            problems.extend(manifest::check_files(root, &m));
            if !manifest::has_errors(&problems) && let Err(message) = author::verify(root, &m) {
                problems.push(Problem { level: Level::Error, place: author::FILE.to_string(), message });
            }
            (Some(m), problems)
        }
    }
}

fn plural(n: usize, word: &str) -> String {
    format!("{n} {word}{}", if n == 1 { "" } else { "s" })
}

fn cmd_check(args: &[String], engine_version: &str) -> Result<i32, String> {
    let mut args = args.to_vec();
    let json_mode = crate::take_flag(&mut args, "--json");
    crate::reject_unknown_options(&args, "addon check")?;
    if args.len() > 1 {
        return Err(USAGE.to_string());
    }
    let root = Path::new(args.first().map_or(".", String::as_str));
    let (found, problems) = check(root);
    let ok = !manifest::has_errors(&problems);
    let compatible = found.as_ref().zip(Version::parse(engine_version).ok()).map(|(m, v)| m.engine.matches(&v));
    if json_mode {
        let signer = found.as_ref().filter(|_| ok).and_then(|m| author::verify(root, m).ok().flatten());
        println!("{}", report(ok, found.as_ref(), compatible, &problems, signer.as_ref()));
        return Ok(i32::from(!ok));
    }
    for p in &problems {
        eprintln!("{}: {}: {}", if p.level == Level::Error { "error" } else { "warning" }, p.place, p.message);
    }
    let errors = problems.iter().filter(|p| p.level == Level::Error).count();
    let warnings = problems.len() - errors;
    if let (true, Some(m)) = (ok, &found) {
        println!("{} {}: OK ({})", m.name, m.version, plural(warnings, "warning"));
        println!("  engine {}: {} with {engine_version}", m.engine, if compatible == Some(true) { "compatible" } else { "not compatible" });
    } else {
        eprintln!("{}: {}, {}", root.join(FILE_NAME).display(), plural(errors, "error"), plural(warnings, "warning"));
    }
    Ok(i32::from(!ok))
}

fn report(ok: bool, m: Option<&Manifest>, compatible: Option<bool>, problems: &[Problem], signer: Option<&index::PublicKey>) -> String {
    let problems: Vec<_> = problems
        .iter()
        .map(|p| json!({"level": if p.level == Level::Error { "error" } else { "warning" }, "place": p.place, "message": p.message}))
        .collect();
    // Le manifeste relu en entier : un éditeur ou le registre (M12) n'a pas à refaire la lecture.
    let module = m.map(|m| {
        let requirements = |list: &[(String, semver::VersionReq)]| -> serde_json::Map<String, serde_json::Value> {
            list.iter().map(|(name, req)| (name.clone(), json!(req.to_string()))).collect()
        };
        json!({
            "name": m.name, "version": m.version.to_string(), "engine": m.engine.to_string(),
            "title": m.title, "description": m.description, "authors": m.authors, "license": m.license,
            "homepage": m.homepage, "thumbnail": m.thumbnail, "entry": m.entry,
            "include": m.include, "sources": m.sources, "shaders": m.shaders, "resources": m.resources,
            "libs": m.libs.iter().map(|l| json!({"platform": l.platform, "build": l.build, "files": l.files})).collect::<Vec<_>>(),
            "dependencies": requirements(&m.dependencies), "vcpkg": m.vcpkg, "deviceFeatures": m.device_features,
            "provides": {"renderFeatures": m.render_features, "components": m.components},
        })
    });
    let value = json!({"ok": ok, "module": module, "engineCompatible": compatible, "problems": problems, "authorKey": signer.map(index::PublicKey::to_text)});
    serde_json::to_string_pretty(&value).unwrap_or_default()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::home::tests::temp_dir;
    use std::fs;

    #[test]
    fn check_reads_the_manifest_then_the_files() {
        let root = temp_dir("addon-check");
        let args = |a: &[&str]| -> Vec<String> { a.iter().map(|s| s.to_string()).chain([root.display().to_string()]).collect() };
        // Sans module.json : une erreur qui nomme le fichier, code 1.
        let (none, problems) = check(&root);
        assert!(none.is_none() && problems.len() == 1 && problems[0].place == FILE_NAME, "{problems:?}");
        assert_eq!(cmd_addon(&args(&["check"]), "0.11.2", "linux-x64"), Ok(1));

        let text = r#"{"schema": 1, "name": "fog", "version": "1.2.0", "engine": "^0.11", "description": "Fog", "license": "MIT",
                       "sources": ["src"], "dependencies": {"noise": "^1.0"}}"#;
        fs::write(root.join(FILE_NAME), text).unwrap();
        assert_eq!(cmd_addon(&args(&["check"]), "0.11.2", "linux-x64"), Ok(1)); // src/ absent
        fs::create_dir_all(root.join("src")).unwrap();
        fs::write(root.join("src/fog.cpp"), "").unwrap();
        assert_eq!(cmd_addon(&args(&["check", "--json"]), "0.11.2", "linux-x64"), Ok(0));
        // Un moteur incompatible se lit dans le rapport, sans rendre le module fautif.
        assert_eq!(cmd_addon(&args(&["check"]), "0.12.0", "linux-x64"), Ok(0));

        let (m, problems) = check(&root);
        let json: serde_json::Value = serde_json::from_str(&report(true, m.as_ref(), Some(true), &problems, None)).unwrap();
        assert_eq!(json["module"]["name"], "fog");
        assert_eq!(json["module"]["dependencies"]["noise"], "^1.0");
        assert_eq!(json["problems"].as_array().unwrap().len(), 0);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn the_fingerprint_of_an_archive_is_checked() {
        let root = temp_dir("addon-sha");
        fs::write(root.join("a.zip"), "abc").unwrap();
        let archive = [Source::local(root.join("a.zip"))];
        let sha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"; // SHA-256 de « abc »
        assert_eq!(check_sha256(&archive, Some(sha)), Ok(()));
        assert_eq!(check_sha256(&archive, Some(&sha.to_uppercase())), Ok(()));
        assert!(check_sha256(&archive, Some("00")).unwrap_err().contains("nothing was installed"));
        assert!(check_sha256(&[Source::local(&root)], Some(sha)).unwrap_err().contains("not a folder"));
        assert!(check_sha256(&[archive[0].clone(), archive[0].clone()], Some(sha)).is_err());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn unknown_commands_and_options_are_refused() {
        let args = |a: &[&str]| -> Vec<String> { a.iter().map(|s| s.to_string()).collect() };
        assert!(cmd_addon(&args(&[]), "0.11.0", "linux-x64").is_err());
        assert!(cmd_addon(&args(&["chek"]), "0.11.0", "linux-x64").unwrap_err().contains("chek"));
        assert!(cmd_addon(&args(&["check", "--strict"]), "0.11.0", "linux-x64").is_err());
        assert!(cmd_addon(&args(&["check", "a", "b"]), "0.11.0", "linux-x64").is_err());
    }
}
