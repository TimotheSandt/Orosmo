mod addon;
mod addon_set;
mod author;
mod bake;
mod doctor;
mod home;
mod index;
mod install;
mod makerun;
mod manifest;
mod project;
mod registry;
mod resolve;
mod template;

use std::fs;
use std::io::{self, Cursor, Read};
use std::path::{Component, Path, PathBuf};
use zip::ZipArchive;

use home::{engine_path, is_newer, list_versions, normalize_version, orosmo_home, path_for_make};
use install::{Checksum, install_tree_atomic, verify_checksum, zip_version};
use makerun::Output;
use template::Template;

thread_local! {
    static LOCAL_PACKAGE: std::cell::RefCell<Option<PathBuf>> = const { std::cell::RefCell::new(None) };
}

// ── Embedded templates (set by build.rs) ─────────────────────────────────────
// The engine package itself is never embedded: `orosmo install` downloads it (or `--package <zip>` offline).

const TPL_SRC_ZIP:   &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/templates/src.zip"));
const TPL_SIMPLE_ZIP: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/templates/simple.zip"));
const TPL_MINIMAL_ZIP: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/templates/minimal.zip"));
const TPL_MAKEFILE:  &str  = include_str!(concat!(env!("OUT_DIR"), "/templates/Makefile"));
const TPL_CONFIG_MK: &str  = include_str!(concat!(env!("OUT_DIR"), "/templates/config.mk"));
const TPL_GITIGNORE: &str  = include_str!(concat!(env!("OUT_DIR"), "/templates/gitignore"));

// Written once, gitignored — not hash-tracked.
const TPL_CONFIG_LOCAL_MK: &str = "\
# Machine-specific overrides — gitignored, do NOT commit.\n\
# Uncomment and set values relevant to your setup.\n\
\n\
# ENGINE_DIR  := /path/to/engine   # default: orosmo/ if present, else `orosmo path $(OROSMO_VERSION)`\n\
# _ENGINE_MK  := $(ENGINE_DIR)/make/engine.mk\n\
";

const HASH_TAG: &str = "# @engine-template-hash:";
const SUMS_ASSET: &str = "SHA256SUMS";

/// `OROSMO_DOWNLOAD_BASE` : dossier local (ou URL https) qui contient les fichiers d'une release (`orosmo-pkg-<plateforme>.zip`,
/// `SHA256SUMS`) ; remplace l'API du dépôt. Sert aux tests de bout en bout et aux miroirs ; install.sh lit la même variable.
fn download_base() -> Option<String> {
    std::env::var("OROSMO_DOWNLOAD_BASE").ok().map(|b| b.trim_end_matches('/').to_string()).filter(|b| !b.is_empty())
}

/// Fichier `name` de `base` ; `Ok(None)` seulement s'il est absent (fichier inexistant, HTTP 404). Toute autre erreur remonte.
/// Une URL `http://` est refusée : le paquet et `SHA256SUMS` viendraient du même canal non authentifié.
fn fetch_from_base(base: &str, name: &str) -> Result<Option<Vec<u8>>, String> {
    let lower = base.to_ascii_lowercase();
    if lower.starts_with("http://") {
        return Err(format!("refusing {base}: OROSMO_DOWNLOAD_BASE must be an https:// URL or a local directory"));
    }
    if lower.starts_with("https://") {
        return download_optional(&format!("{base}/{name}"), name);
    }
    let dir = base.strip_prefix("file://").unwrap_or(base);
    let path = Path::new(dir).join(name);
    match fs::read(&path) {
        Ok(b) => Ok(Some(b)),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(format!("failed to read {}: {e}", path.display())),
    }
}

/// Paquet du moteur pris dans `OROSMO_DOWNLOAD_BASE`, vérifié contre son `SHA256SUMS` s'il y en a un.
fn package_from_base(base: &str) -> Result<Vec<u8>, String> {
    let pkg_name = engine_pkg_name();
    println!("  Downloading {pkg_name} from {base} (OROSMO_DOWNLOAD_BASE)...");
    let bytes = fetch_from_base(base, &pkg_name)?.ok_or_else(|| format!("{pkg_name} not found in {base}"))?;
    // Absent : ancienne release, avertissement. Présent mais illisible : erreur (jamais d'installation sans vérification).
    let sums = fetch_from_base(base, SUMS_ASSET)?.map(|b| String::from_utf8_lossy(&b).into_owned());
    match verify_checksum(&bytes, &pkg_name, sums.as_deref())? {
        Checksum::Verified => println!("  [ok] SHA-256 verified"),
        Checksum::NoSumsFile => eprintln!("  Warning: no {SUMS_ASSET} in {base}; {pkg_name} is not verified"),
    }
    Ok(bytes)
}

// ── Engine identity (baked in from mk/config.mk via build.rs) ─────────

const ENGINE_NAME:        &str = env!("ENGINE_NAME");
const ENGINE_VERSION:     &str = env!("ENGINE_VERSION");
const ENGINE_PUBLISHER:   &str = env!("ENGINE_PUBLISHER");
const ENGINE_DESCRIPTION: &str = env!("ENGINE_DESCRIPTION");
const ENGINE_HOMEPAGE:    &str = env!("ENGINE_HOMEPAGE");

// ── Release host (baked in from git remote + Makefile) ───────────────────────

const REPO_HOST:   &str = env!("REPO_HOST");    // e.g. "github.com" or "gitlab.com"
const GITHUB_REPO: &str = env!("GITHUB_REPO");  // owner/repo slug

fn platform() -> &'static str {
    if cfg!(target_os = "windows") {
        "windows-x64"
    } else if cfg!(target_os = "macos") && cfg!(target_arch = "aarch64") {
        "macos-arm64"
    } else if cfg!(target_os = "macos") {
        "macos-x64"
    } else if cfg!(target_arch = "aarch64") {
        "linux-arm64"
    } else {
        "linux-x64"
    }
}

fn tool_asset_name() -> String {
    if cfg!(windows) {
        format!("orosmo-{}.exe", platform())
    } else {
        format!("orosmo-{}", platform())
    }
}

fn engine_pkg_name() -> String {
    format!("orosmo-pkg-{}.zip", platform())
}

// ── Entry point ───────────────────────────────────────────────────────────────

fn main() {
    let code = match run() {
        Ok(code) => code,
        Err(e) => {
            eprintln!("error: {e}");
            1
        }
    };
    std::process::exit(code);
}

// `--package <zip>` : paquet local (téléchargé à la main, ou construit par `make engine-tool`) au lieu de la release.
fn take_package_option(args: &mut Vec<String>) -> Result<Option<PathBuf>, String> {
    // Rien après `--` (arguments du programme de `orosmo run`) n'est une option de l'outil.
    let end = args.iter().position(|a| a == "--").unwrap_or(args.len());
    if let Some(i) = args[..end].iter().position(|a| a == "--package") {
        if i + 1 >= end {
            return Err("--package expects the path of an orosmo-pkg-<platform>.zip".to_string());
        }
        let path = PathBuf::from(args.remove(i + 1));
        args.remove(i);
        if !path.is_file() {
            return Err(format!("package not found: {}", path.display()));
        }
        return Ok(Some(path));
    }
    Ok(None)
}

fn ok(r: Result<(), String>) -> Result<i32, String> {
    r.map(|()| 0)
}

fn run() -> Result<i32, String> {
    let mut args: Vec<String> = std::env::args().skip(1).collect();
    let package = take_package_option(&mut args)?;
    LOCAL_PACKAGE.with(|p| *p.borrow_mut() = package);
    let cmd = args.first().map(String::as_str).unwrap_or("");
    let rest = if args.is_empty() { &[][..] } else { &args[1..] };

    match cmd {
        "install"       => ok(cmd_install(rest)),
        "list"          => ok(cmd_list()),
        "remove"        => ok(cmd_remove(rest)),
        "path"          => ok(cmd_path(rest)),
        "init"          => ok(cmd_init(rest)),
        "template"      => ok(template::cmd_template(rest)),
        "update"        => ok(cmd_update(rest)),
        "migrate"       => cmd_migrate(rest),
        "build"         => cmd_build(rest),
        "build-assets"  => cmd_build_assets(rest),
        "run"           => cmd_run(rest),
        "bake"          => bake::cmd_bake(rest, &|dir| program_path(dir, false)),
        "addon"         => addon::cmd_addon(rest, ENGINE_VERSION, platform()),
        "registry"      => registry::cmd_registry(rest),
        "clean"         => cmd_clean(rest),
        "self-update"   => ok(cmd_self_update(rest)),
        "doctor"        => ok(doctor::cmd_doctor(rest, ENGINE_VERSION, platform())),
        "-V" | "--version" | "version" => { println!("{ENGINE_NAME} {ENGINE_VERSION}"); Ok(0) }
        "-h" | "--help" | "help" | "" => { print_usage(); Ok(0) }
        other => {
            print_usage();
            Err(format!("unknown command: {other}"))
        }
    }
}

/// Retire `flag` de `args` ; vrai s'il y était.
fn take_flag(args: &mut Vec<String>, flag: &str) -> bool {
    let before = args.len();
    args.retain(|a| a != flag);
    args.len() != before
}

fn reject_unknown_options(args: &[String], cmd: &str) -> Result<(), String> {
    match args.iter().find(|a| a.starts_with('-')) {
        Some(o) => Err(format!("unknown option for {cmd}: {o}")),
        None => Ok(()),
    }
}

// ── orosmo install / list / remove / path ─────────────────────────────────────

fn cmd_install(args: &[String]) -> Result<(), String> {
    let mut args = args.to_vec();
    let force = take_flag(&mut args, "--force");
    reject_unknown_options(&args, "install")?;
    if args.len() > 1 {
        return Err("usage: orosmo install [version|latest] [--force]".to_string());
    }
    let requested = args.first().map(String::as_str).filter(|v| *v != "latest");
    let home = orosmo_home()?;
    let (version, path) = install_version(&home, requested, force)?;
    println!("Engine {version} installed in {}", path.display());
    Ok(())
}

fn cmd_list() -> Result<(), String> {
    let home = orosmo_home()?;
    let versions = list_versions(&home);
    if versions.is_empty() {
        println!("No engine installed in {} (run `orosmo install latest`).", home::engines_dir(&home).display());
        return Ok(());
    }
    let current = fs::read_to_string("config.mk").ok().and_then(|c| project::read_orosmo_version(&c));
    for v in versions {
        let mark = if current.as_deref() == Some(v.as_str()) { "  (this project)" } else { "" };
        println!("{v}{mark}");
    }
    Ok(())
}

fn cmd_remove(args: &[String]) -> Result<(), String> {
    let [v] = args else { return Err("usage: orosmo remove <version>".to_string()) };
    let p = home::remove_version(&orosmo_home()?, v)?;
    println!("Removed {}", p.display());
    Ok(())
}

/// Utilisé par le Makefile (`$(shell orosmo path $(OROSMO_VERSION))`) : seulement le chemin sur stdout ; code 1 si absent.
fn cmd_path(args: &[String]) -> Result<(), String> {
    let [v] = args else { return Err("usage: orosmo path <version>".to_string()) };
    let home = orosmo_home()?;
    match engine_path(&home, v) {
        Some(p) => {
            println!("{}", path_for_make(&p));
            Ok(())
        }
        None => Err(format!("engine {v} is not installed; run `orosmo install {v}`")),
    }
}

/// Installe `requested` (None : la dernière release) dans `$OROSMO_HOME/engines/<v>` ; renvoie la version et le dossier.
/// Déjà installée (sans `force`) : rien n'est téléchargé.
fn install_version(home: &Path, requested: Option<&str>, force: bool) -> Result<(String, PathBuf), String> {
    let requested = requested.map(normalize_version).transpose()?;
    let engines = home::engines_dir(home);

    if let Some(pkg) = LOCAL_PACKAGE.with(|p| p.borrow().clone()) {
        let bytes = fs::read(&pkg).map_err(|e| format!("failed to read {}: {e}", pkg.display()))?;
        let declared = zip_version(&bytes).map(|v| normalize_version(&v)).transpose()?;
        if let (Some(r), Some(d)) = (&requested, &declared)
            && r != d
        {
            return Err(format!("{} holds engine {d}, not {r}", pkg.display()));
        }
        let version = match requested.clone().or(declared) {
            Some(v) => v,
            None => {
                eprintln!("  Warning: {} has no VERSION file; assuming {ENGINE_VERSION}", pkg.display());
                ENGINE_VERSION.to_string()
            }
        };
        if !force && let Some(p) = engine_path(home, &version) {
            println!("  Engine {version} already installed (--force replaces it with {}).", pkg.display());
            return Ok((version, p));
        }
        println!("  Using local package {} (engine {version}, no checksum)...", pkg.display());
        return install_bytes(&engines, &version, &bytes, force);
    }

    if let Some(v) = &requested
        && !force
        && let Some(p) = engine_path(home, v)
    {
        println!("  Engine {v} already installed.");
        return Ok((v.clone(), p));
    }

    if let Some(base) = download_base() {
        let bytes = package_from_base(&base)?;
        let version = normalize_version(&zip_version(&bytes)
            .ok_or_else(|| format!("{} in {base} has no VERSION file", engine_pkg_name()))?)?;
        if let Some(v) = &requested
            && *v != version
        {
            return Err(format!("{base} holds engine {version}, not {v}"));
        }
        if !force && let Some(p) = engine_path(home, &version) {
            println!("  Engine {version} already installed.");
            return Ok((version, p));
        }
        return install_bytes(&engines, &version, &bytes, force);
    }

    let release = match &requested {
        None => Release::fetch_latest(),
        Some(v) => Release::fetch_tag(v),
    }?;
    let version = normalize_version(&release.tag)?;
    if !force && let Some(p) = engine_path(home, &version) {
        println!("  Engine {version} already installed.");
        return Ok((version, p));
    }
    let pkg_name = engine_pkg_name();
    let url = release.find_asset(&pkg_name)
        .ok_or_else(|| format!("release {} has no asset '{pkg_name}'", release.tag))?;
    println!("  Downloading {pkg_name} ({})...", release.tag);
    let bytes = download_bytes(url, &pkg_name)?;
    check_download(&release, &bytes, &pkg_name)?;
    install_bytes(&engines, &version, &bytes, force)
}

/// Vérifie `bytes` contre le `SHA256SUMS` de la release ; une release sans ce fichier n'échoue pas (avertissement).
fn check_download(release: &Release, bytes: &[u8], name: &str) -> Result<(), String> {
    let sums = match release.find_asset(SUMS_ASSET) {
        Some(url) => Some(String::from_utf8_lossy(&download_bytes(url, SUMS_ASSET)?).into_owned()),
        None => None,
    };
    match verify_checksum(bytes, name, sums.as_deref())? {
        Checksum::Verified => println!("  [ok] SHA-256 verified"),
        Checksum::NoSumsFile => eprintln!("  Warning: release {} publishes no {SUMS_ASSET}; {name} is not verified", release.tag),
    }
    Ok(())
}

fn install_bytes(engines: &Path, version: &str, bytes: &[u8], force: bool) -> Result<(String, PathBuf), String> {
    let dest = engines.join(version);
    let count = install_tree_atomic(bytes, &dest, force)?;
    println!("  [ok] engines/{version} ({count} files)");
    Ok((version.to_string(), dest))
}

/// Dernière version (installée au besoin). Hors ligne : la plus récente déjà installée, avec un avertissement. Un paquet
/// donné par `--package` qui échoue est une erreur : le repli ne vaut que pour le choix implicite de la dernière release.
fn latest_engine(home: &Path) -> Result<(String, PathBuf), String> {
    match install_version(home, None, false) {
        Ok(r) => Ok(r),
        Err(e) if LOCAL_PACKAGE.with(|p| p.borrow().is_some()) => Err(e),
        Err(e) => {
            let newest = list_versions(home).pop().ok_or(e.clone())?;
            eprintln!("  Warning: {e}; using the newest installed engine {newest}");
            let p = engine_path(home, &newest).ok_or(e)?;
            Ok((newest, p))
        }
    }
}

// ── orosmo init [project-name] [-C dir] [--vendor] [--template name] [--simple] ───────────

fn cmd_init(args: &[String]) -> Result<(), String> {
    let mut args = args.to_vec();
    let vendor = take_flag(&mut args, "--vendor");
    let simple = take_flag(&mut args, "--simple");
    let template = take_value(&mut args, "--template", "a template name (see `orosmo template list`)")?;
    let dir_arg = take_value(&mut args, "-C", "a project directory")?;
    reject_unknown_options(&args, "init")?;
    if simple && template.as_deref().is_some_and(|t| t != template::SIMPLE) {
        return Err("--simple is --template simple: give only one of them".to_string());
    }
    let template = if simple { Some(template::SIMPLE.to_string()) } else { template };
    // Exigé seulement pour un moteur partagé : `init --vendor --package` marche sans OROSMO_HOME ni HOME.
    let home = if vendor { orosmo_home().ok() } else { Some(orosmo_home()?) };
    init_project(home.as_deref(), args.first().map(String::as_str), dir_arg.as_deref(), vendor, template.as_deref())
}

fn embedded_template(name: &str) -> &'static [u8] {
    match name {
        "minimal" => TPL_MINIMAL_ZIP,
        template::SIMPLE => TPL_SIMPLE_ZIP,
        _ => TPL_SRC_ZIP,
    }
}

/// Corps d'`init` (`home` : dossier des moteurs et des modèles ; peut manquer avec `--vendor`). `template` : modèle de départ, celui
/// par défaut sans nom. `init <nom> [-C dossier]` crée
/// `dossier/<nom>` (comme si la commande était lancée dans `dossier`, sens de `git -C` et `make -C`) ; sans nom, le dossier
/// donné par `-C` est initialisé et donne son nom au projet (sans `-C` : le dossier courant, comportement inchangé). Le
/// dossier de `-C` est créé s'il manque, avec ses parents.
fn init_project(home: Option<&Path>, given: Option<&str>, dir_arg: Option<&str>, vendor: bool, template: Option<&str>) -> Result<(), String> {
    // Avant tout le reste : un modèle inconnu ne crée rien et ne télécharge rien.
    let (template_name, template) = template::resolve(home, template, embedded_template)?;
    let (name, dir, in_place) = match given {
        Some(n) => {
            validate_name(n)?;
            let d = match dir_arg {
                Some(c) => Path::new(c).join(n),
                None => PathBuf::from(n),
            };
            if d.exists() {
                return Err(format!("directory '{}' already exists", d.display()));
            }
            (n.to_string(), d, false)
        }
        None => {
            let d = dir_arg.map(PathBuf::from).unwrap_or_else(|| PathBuf::from("."));
            if d.exists() && !d.is_dir() {
                return Err(format!("cannot use '{}': not a directory", d.display()));
            }
            if let Some(c) = dir_arg {
                let n = init_name_from_dir(Path::new(c))?;
                validate_name(&n)?;
                (n, d, true)
            } else {
                let cwd = std::env::current_dir()
                    .map_err(|e| format!("failed to get current directory: {e}"))?;
                let n = cwd
                    .file_name()
                    .and_then(|n| n.to_str())
                    .unwrap_or("project")
                    .to_string();
                validate_name(&n)?;
                (n, d, true)
            }
        }
    };

    // Le dossier donné par `-C` (parent du projet, ou projet lui-même sans nom) est créé avant tout le reste : une cible
    // inutilisable (fichier à sa place, droits) est signalée avant de préparer le moteur.
    // Sans nom : le dossier de `-C` peut exister (initialisation sur place) ; jamais retiré en cas d'échec.
    let dir_pre_existed = dir.exists();
    let mut created_root: Option<PathBuf> = None;
    if let Some(c) = dir_arg {
        let p = Path::new(c);
        if p.exists() && !p.is_dir() {
            return Err(format!("cannot use '{}': not a directory", p.display()));
        }
        created_root = first_missing_ancestor(p);
        fs::create_dir_all(p).map_err(|e| format!("cannot create directory '{}': {e}", p.display()))?;
    }

    println!("Initializing project '{name}'...");

    // Le moteur d'abord : un échec ne laisse pas de projet à moitié créé.
    let (version, label, engine) = if vendor {
        let release = fetch_release_or_warn();
        fs::create_dir_all(&dir).map_err(|e| format!("failed to create project directory: {e}"))?;
        // Échec d'acquisition : le premier dossier créé par cet appel est retiré — le dossier du projet, ou le premier
        // parent absent créé par `-C` avec lui (jamais un dossier qui existait déjà, `init` sur place).
        let cleanup = created_root.or_else(|| (!dir_pre_existed).then(|| dir.clone()));
        let extracted = extract_engine(&dir, release.as_ref()).and_then(|v| match template {
            Template::Demo => template::check_demo(&dir.join("orosmo")).map(|()| v),
            _ => Ok(v),
        });
        let v = remove_dir_on_error(cleanup.as_deref(), extracted)?;
        (v.clone(), format!("{v}, vendored in orosmo/"), dir.join("orosmo"))
    } else {
        let home = home.map_or_else(orosmo_home, |h| Ok(h.to_path_buf()))?;
        // Un projet enregistré garde le moteur avec lequel il se construit ; `orosmo update` le fait avancer.
        let pinned = match &template {
            Template::User(t) => template::engine_version(t),
            _ => None,
        };
        let (v, p) = match pinned {
            Some(v) => install_version(&home, Some(&v), false)?,
            None => latest_engine(&home)?,
        };
        if template == Template::Demo {
            template::check_demo(&p)?; // avant de créer le dossier du projet
        }
        fs::create_dir_all(&dir).map_err(|e| format!("failed to create project directory: {e}"))?;
        (v.clone(), format!("{v}, {}", p.display()), p)
    };

    match &template {
        Template::User(source) => template::create_from_user(source, &dir, &name, &version)?,
        Template::Demo => template::create_demo(&engine, &dir)?,
        Template::Embedded(zip) => create_sources(&dir, &name, zip)?,
    }
    if !matches!(template, Template::User(_)) {
        write_tracked_file(&dir.join("Makefile"),     &render(TPL_MAKEFILE,  &name), TPL_MAKEFILE)?;
        write_tracked_file(&dir.join(".gitignore"),   &render(TPL_GITIGNORE, &name), TPL_GITIGNORE)?;
        let config = project::set_orosmo_version(&render_version(TPL_CONFIG_MK, &name, &version), &version);
        write_once_file(&dir.join("config.mk"),       &config)?;
    }
    write_once_file(&dir.join("config.local.mk"), TPL_CONFIG_LOCAL_MK)?;

    println!();
    println!("Project '{name}' ready (template {template_name}, engine {label}).");
    if !in_place {
        let cd = match dir_arg {
            Some(c) => Path::new(c).join(&name).display().to_string(),
            None => name.clone(),
        };
        println!("  cd {}", cd_hint(&cd));
    } else if let Some(c) = dir_arg.filter(|c| *c != ".") {
        println!("  cd {}", cd_hint(c));
    }
    println!("  orosmo build      # or: make debug");
    println!("  orosmo run");
    Ok(())
}

/// Nom du projet pour `init -C dossier` sans nom : dernier composant du dossier (validé comme un nom donné par l'appelant).
/// Le composant est pris dans le chemin donné, avant `std::path::absolute` : sous Windows, `absolute` résout les composants
/// `..`, et un chemin fini par `..` donnerait alors le nom du parent au lieu d'être refusé. Refus clair quand le dossier
/// n'en donne pas (`/`, `..`) : passer un nom (`orosmo init <nom> -C dossier`).
fn init_name_from_dir(dir: &Path) -> Result<String, String> {
    let cannot = || format!(
        "cannot derive a project name from directory '{}': pass one (`orosmo init <name> -C {}`)",
        dir.display(),
        dir.display()
    );
    match dir.components().last() {
        // Dernier composant ordinaire du chemin donné : c'est lui (`a/b/` et `./a` compris).
        Some(Component::Normal(_)) => {
            dir.file_name().and_then(|n| n.to_str()).map(str::to_string).ok_or_else(cannot)
        }
        // `.` (ou `./`) : le dossier courant, comme `init` sans `-C` ; `absolute` donne son nom.
        Some(Component::CurDir) => {
            let abs = std::path::absolute(dir)
                .map_err(|e| format!("invalid directory '{}': {e}", dir.display()))?;
            abs.file_name().and_then(|n| n.to_str()).map(str::to_string).ok_or_else(cannot)
        }
        // Racine, `..`, chemin vide : pas de nom déductible.
        _ => Err(cannot()),
    }
}

/// Premier ancêtre absent de `p` (lui-même compris) : le dossier le plus haut que `create_dir_all(p)` créerait (`None` :
/// `p` existe, rien ne sera créé au-dessus de lui). Le composant vide d'un chemin relatif arrête la remontée.
fn first_missing_ancestor(p: &Path) -> Option<PathBuf> {
    p.ancestors()
        .take_while(|a| !a.exists() && !a.as_os_str().is_empty())
        .last()
        .map(Path::to_path_buf)
}

/// `r` en erreur et `dir` : `dir` (créé par l'appelant, éventuellement avec ses parents via `-C`) est supprimé.
fn remove_dir_on_error<T>(dir: Option<&Path>, r: Result<T, String>) -> Result<T, String> {
    if r.is_err() && let Some(d) = dir {
        let _ = fs::remove_dir_all(d);
    }
    r
}

/// Chemin cité pour le shell dans une indication `cd` : tel quel s'il ne contient aucun caractère ambigu (espace, `$`,
/// apostrophe…), sinon entre apostrophes (apostrophe doublée à la mode POSIX) sous Unix, entre guillemets sous Windows
/// (cmd et PowerShell ; un `"` ne peut pas figurer dans un nom de dossier Windows).
fn cd_hint(path: &str) -> String {
    let safe = path.chars().all(|c| c.is_alphanumeric() || matches!(c, '/' | '\\' | '_' | '-' | '.' | '~'));
    if safe {
        return path.to_string();
    }
    if cfg!(windows) {
        format!("\"{path}\"")
    } else {
        format!("'{}'", path.replace('\'', "'\\''"))
    }
}

/// Retire `flag` et sa valeur de `args` ; `Err` si le drapeau est présent sans valeur.
fn take_value(args: &mut Vec<String>, flag: &str, expects: &str) -> Result<Option<String>, String> {
    let Some(i) = args.iter().position(|a| a == flag) else { return Ok(None) };
    let v = args.get(i + 1).filter(|v| !v.is_empty())
        .ok_or_else(|| format!("{flag} expects {expects}"))?
        .clone();
    args.remove(i + 1);
    args.remove(i);
    Ok(Some(v))
}

fn render_version(template: &str, name: &str, version: &str) -> String {
    render(template, name).replace("{{OROSMO_VERSION}}", version)
}

fn project_name(project_dir: &Path) -> String {
    let from_config = fs::read_to_string(project_dir.join("config.mk")).ok()
        .and_then(|c| project::read_var(&c, "PROJECT_NAME"))
        .filter(|n| !n.contains("{{") && !n.contains("$("));
    from_config.unwrap_or_else(|| {
        std::path::absolute(project_dir).ok()
            .and_then(|p| p.file_name().and_then(|n| n.to_str()).map(str::to_string))
            .unwrap_or_else(|| "project".to_string())
    })
}

/// Écrit `OROSMO_VERSION := version` dans config.mk (ajoute aussi les nouveaux champs du gabarit). Renvoie l'ancienne valeur.
fn write_project_version(project_dir: &Path, version: &str) -> Result<Option<String>, String> {
    let path = project_dir.join("config.mk");
    let old = fs::read_to_string(&path).ok().and_then(|c| project::read_orosmo_version(&c));
    let template = project::set_orosmo_version(&TPL_CONFIG_MK.replace("{{OROSMO_VERSION}}", version), version);
    merge_config_mk(&path, &template, project_dir)?;
    let content = fs::read_to_string(&path).map_err(|e| format!("failed to read {}: {e}", path.display()))?;
    let updated = project::set_orosmo_version(&content, version);
    if updated != content {
        fs::write(&path, updated).map_err(|e| format!("failed to write {}: {e}", path.display()))?;
        println!("  [updated] {} (OROSMO_VERSION := {version})", path.display());
    }
    Ok(old)
}

fn update_template_files(project_dir: &Path) -> Result<(), String> {
    update_tracked_file(&project_dir.join("Makefile"),   TPL_MAKEFILE,  project_dir)?;
    update_tracked_file(&project_dir.join(".gitignore"), TPL_GITIGNORE, project_dir)?;
    write_once_file(&project_dir.join("config.local.mk"), TPL_CONFIG_LOCAL_MK)
}

// ── orosmo update [path] ──────────────────────────────────────────────────────

/// Projet Orosmo : moteur vendorisé (`orosmo/` avec `make/engine.mk` ou `VERSION`), `OROSMO_VERSION` dans `config.mk`, ou
/// `Makefile` écrit par `orosmo init` (ligne d'empreinte du gabarit). Un simple `config.mk` ne suffit pas.
/// Dossier du moteur d'un projet, dans l'ordre de son Makefile : `ENGINE_DIR` (`config.local.mk`, `config.mk`, environnement), celui
/// copié dans `orosmo/`, sinon le moteur installé que nomme `config.mk`.
fn project_engine_dir(project_dir: &Path) -> Option<PathBuf> {
    if let Some((dir, _)) = doctor::engine_dir_override(project_dir) {
        return dir.join("make").join("engine.mk").is_file().then_some(dir);
    }
    let vendored = project_dir.join("orosmo");
    if vendored.join("make").join("engine.mk").is_file() {
        return Some(vendored);
    }
    let version = project::read_orosmo_version(&fs::read_to_string(project_dir.join("config.mk")).ok()?)?;
    engine_path(&orosmo_home().ok()?, &version)
}

fn is_orosmo_project(dir: &Path) -> bool {
    let vendored = dir.join("orosmo");
    if vendored.join("make").join("engine.mk").is_file() || vendored.join("VERSION").is_file() {
        return true;
    }
    if fs::read_to_string(dir.join("config.mk")).ok().and_then(|c| project::read_orosmo_version(&c)).is_some() {
        return true;
    }
    fs::read_to_string(dir.join("Makefile")).is_ok_and(|m| m.lines().next().is_some_and(|l| l.starts_with(HASH_TAG)))
}

fn cmd_update(args: &[String]) -> Result<(), String> {
    reject_unknown_options(args, "update")?;
    let project_dir = args.first()
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("."));
    let vendored = project_dir.join("orosmo").is_dir();
    if !is_orosmo_project(&project_dir) {
        return Err(format!(
            "'{}' does not look like an Orosmo project (no orosmo/, no OROSMO_VERSION in config.mk, no Makefile from `orosmo init`)",
            project_dir.display()
        ));
    }

    if vendored {
        // Ancien projet (ou `init --vendor`) : le moteur copié dans orosmo/ est remplacé, comme avant.
        let release = fetch_release_or_warn();
        if let Some(r) = &release {
            println!("  Latest: {}", r.tag);
        }
        let version = extract_engine(&project_dir, release.as_ref())?;
        update_template_files(&project_dir)?;
        write_project_version(&project_dir, &version)?;
        update_tool_binary(&project_dir, release.as_ref())?;
        addon_set::after_engine_update(&project_dir, &project_dir.join("orosmo"), platform())?.iter().for_each(|l| println!("  {l}"));
        println!("Done. This project vendors the engine in orosmo/; `orosmo migrate` switches it to the shared engines in OROSMO_HOME.");
        return Ok(());
    }

    let home = orosmo_home()?;
    let (version, path) = latest_engine(&home)?;
    update_template_files(&project_dir)?;
    let old = write_project_version(&project_dir, &version)?;
    addon_set::after_engine_update(&project_dir, &path, platform())?.iter().for_each(|l| println!("  {l}"));
    match old {
        Some(o) if o != version => println!("Done: engine {o} -> {version} ({})", path.display()),
        _ => println!("Done: engine {version} ({})", path.display()),
    }
    Ok(())
}

// ── orosmo migrate [path] ─────────────────────────────────────────────────────

fn cmd_migrate(args: &[String]) -> Result<i32, String> {
    reject_unknown_options(args, "migrate")?;
    let project_dir = args.first().map(PathBuf::from).unwrap_or_else(|| PathBuf::from("."));
    let vendored = project_dir.join("orosmo");
    let old_dir = project_dir.join("orosmo.old");
    if !vendored.is_dir() {
        return Err(format!("'{}' has no orosmo/ directory: nothing to migrate", project_dir.display()));
    }
    if old_dir.exists() {
        return Err(format!("{} already exists: remove it (or restore it as orosmo/) first", old_dir.display()));
    }

    // Même version que le moteur copié si possible (fichier VERSION du paquet), sinon la dernière.
    let home = orosmo_home()?;
    let vendored_version = fs::read_to_string(vendored.join("VERSION")).ok()
        .and_then(|v| normalize_version(&v).ok());
    let (version, path) = match &vendored_version {
        Some(v) => install_version(&home, Some(v), false).or_else(|e| {
            eprintln!("  Warning: cannot install engine {v} ({e}); using the latest release instead");
            latest_engine(&home)
        })?,
        None => latest_engine(&home)?,
    };
    // Fichiers réécrits par la migration : restaurés (avec orosmo/) si elle échoue, quel que soit l'endroit de l'échec.
    let backup = ProjectBackup::take(&project_dir, &MIGRATED_FILES)?;
    let rollback = |why: &str| -> String {
        let mut problems = backup.restore();
        if old_dir.is_dir() && !vendored.exists() && let Err(e) = fs::rename(&old_dir, &vendored) {
            problems.push(format!("orosmo.old/ -> orosmo/: {e}"));
        }
        if problems.is_empty() {
            format!("{why}; migration rolled back (orosmo/, {} restored)", MIGRATED_FILES.join(", "))
        } else {
            format!("{why}; rollback incomplete: {}", problems.join("; "))
        }
    };
    if let Err(e) = update_template_files(&project_dir)
        .and_then(|()| write_project_version(&project_dir, &version).map(drop))
        .and_then(|()| disable_vendored_engine_dir(&project_dir))
    {
        return Err(rollback(&e));
    }
    if let Err(e) = fs::rename(&vendored, &old_dir) {
        return Err(rollback(&format!("failed to rename orosmo/ to orosmo.old/: {e}")));
    }
    println!("  [moved] orosmo/ -> orosmo.old/ (kept until the project builds with engine {version})");

    // Le build de validation utilise le moteur sélectionné, même si config.local.mk (ou l'environnement) fixe ENGINE_DIR.
    let local_engine = fs::read_to_string(project_dir.join("config.local.mk")).ok().and_then(|c| project::read_var(&c, "ENGINE_DIR"))
        .filter(|d| !points_to_vendored(d, &project_dir));
    let mut goals = build_goals(false);
    goals.extend(engine_override(&path));
    println!("Building with {}...", path.display());
    match makerun::run_make(&project_dir, &goals, Output::Human) {
        Ok(0) => {
            fs::remove_dir_all(&old_dir).map_err(|e| format!("build ok, but failed to remove {}: {e}", old_dir.display()))?;
            println!("Migrated: the project now uses engine {version} from {}; orosmo.old/ removed.", path.display());
            if let Some(d) = local_engine {
                eprintln!("  Note: config.local.mk sets ENGINE_DIR := {d}; plain `make` keeps using it (remove it to use engine {version}).");
            }
            Ok(0)
        }
        Ok(code) => {
            eprintln!("{}", rollback(&format!("build failed with engine {version} (make exit code {code})")));
            Ok(code)
        }
        Err(e) => Err(rollback(&e)),
    }
}

/// `value` (valeur d'ENGINE_DIR) désigne le moteur vendorisé `<projet>/orosmo` ?
fn points_to_vendored(value: &str, project_dir: &Path) -> bool {
    let v = value.trim().trim_end_matches(['/', '\\']);
    let v = v.strip_prefix("./").or_else(|| v.strip_prefix(".\\")).unwrap_or(v);
    if v == "orosmo" {
        return true;
    }
    let p = Path::new(v);
    p.is_absolute()
        && matches!((fs::canonicalize(p), fs::canonicalize(project_dir.join("orosmo"))), (Ok(a), Ok(b)) if a == b)
}

/// Avant la migration : une affectation persistante `ENGINE_DIR := orosmo` (config.mk, config.local.mk ; l'ancien gabarit la
/// proposait) ferait chercher le dossier supprimé au build suivant. Elle est mise en commentaire (restaurée si la migration
/// échoue). Une valeur qui désigne un autre moteur est gardée (note après la migration).
fn disable_vendored_engine_dir(project_dir: &Path) -> Result<(), String> {
    for name in ["config.mk", "config.local.mk"] {
        let path = project_dir.join(name);
        let Ok(content) = fs::read_to_string(&path) else { continue };
        let mut changed = false;
        let lines: Vec<String> = content.lines().map(|line| {
            let t = line.trim_start();
            let vendored = !t.starts_with('#')
                && ["ENGINE_DIR", "_ENGINE_MK"].iter().any(|var| {
                    project::eval_var(None, &[("", line)], var).is_some_and(|(v, _)| {
                        if *var == "ENGINE_DIR" {
                            points_to_vendored(&v, project_dir)
                        } else {
                            // `_ENGINE_MK` : son dossier moteur (`<dir>/make/engine.mk`), relatif ou absolu.
                            let v = v.trim().replace('\\', "/");
                            v.strip_suffix("/make/engine.mk").is_some_and(|d| points_to_vendored(d, project_dir))
                        }
                    })
                });
            if vendored {
                changed = true;
                format!("# {line}   # disabled by `orosmo migrate`: the engine now comes from OROSMO_HOME")
            } else {
                line.to_string()
            }
        }).collect();
        if changed {
            let mut out = lines.join("\n");
            out.push('\n');
            fs::write(&path, out).map_err(|e| format!("failed to write {}: {e}", path.display()))?;
            println!("  [updated] {} (ENGINE_DIR pointing to orosmo/ disabled)", path.display());
        }
    }
    Ok(())
}

/// Fichiers du projet que `migrate` réécrit (`config.local.mk` : créé s'il manque).
const MIGRATED_FILES: [&str; 4] = ["Makefile", ".gitignore", "config.mk", "config.local.mk"];

/// Arguments de make qui imposent le moteur `path` (priorité sur config.local.mk et l'environnement).
fn engine_override(path: &Path) -> [String; 2] {
    let dir = path_for_make(path);
    [format!("ENGINE_DIR={dir}"), format!("_ENGINE_MK={dir}/make/engine.mk")]
}

/// Contenu de quelques fichiers du projet avant une opération ; `restore` remet chacun dans cet état (absent : supprimé).
struct ProjectBackup {
    files: Vec<(PathBuf, Option<Vec<u8>>)>,
}

impl ProjectBackup {
    fn take(dir: &Path, names: &[&str]) -> Result<Self, String> {
        let mut files = Vec::new();
        for n in names {
            let p = dir.join(n);
            let content = match fs::read(&p) {
                Ok(b) => Some(b),
                Err(e) if e.kind() == io::ErrorKind::NotFound => None,
                Err(e) => return Err(format!("failed to read {}: {e}", p.display())),
            };
            files.push((p, content));
        }
        Ok(Self { files })
    }

    /// Renvoie les erreurs (vide : tout est restauré).
    fn restore(&self) -> Vec<String> {
        let mut problems = Vec::new();
        for (p, content) in &self.files {
            let r = match content {
                Some(b) => fs::write(p, b),
                None if p.exists() => fs::remove_file(p),
                None => Ok(()),
            };
            if let Err(e) = r {
                problems.push(format!("{}: {e}", p.display()));
            }
        }
        problems
    }
}

// ── orosmo build / run / clean ────────────────────────────────────────────────

struct BuildOptions {
    release: bool,
    /// `--name <nom>` (build, run) : nom du jeu quand config.mk garde `{{PROJECT_NAME}}` (A158 point 3, A161).
    name: Option<String>,
    /// `build --game` : seulement la bibliothèque de jeu rechargeable (`make game`, GAME-06).
    game: bool,
    json: bool,
    dir: PathBuf,
    program_args: Vec<String>,
}

fn parse_build_options(args: &[String], cmd: &str, allow_json: bool) -> Result<BuildOptions, String> {
    let mut o = BuildOptions { release: false, name: None, game: false, json: false, dir: PathBuf::from("."), program_args: Vec::new() };
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--release" => o.release = true,
            "--debug" => o.release = false,
            "--json" if allow_json => o.json = true,
            "--game" if cmd == "build" => o.game = true,
            "--name" if cmd == "build" || cmd == "run" => {
                o.name = Some(it.next().ok_or("--name expects the game's name")?.clone());
            }
            "-C" => o.dir = PathBuf::from(it.next().ok_or("-C expects a project directory")?),
            "--" => {
                o.program_args = it.by_ref().cloned().collect();
            }
            other => return Err(format!("unknown argument for {cmd}: {other}")),
        }
    }
    if o.game && o.release {
        return Err("build --game rebuilds the reloadable library of a development build: not with --release".to_string());
    }
    if !o.dir.join("Makefile").is_file() {
        return Err(format!("no Makefile in '{}': not an Orosmo project directory", o.dir.display()));
    }
    Ok(o)
}

fn build_goals(release: bool) -> Vec<String> {
    make_goals(if release { "release" } else { "debug" })
}

fn make_goals(goal: &str) -> Vec<String> {
    let jobs = std::thread::available_parallelism().map(|n| n.get()).unwrap_or(1);
    vec![format!("-j{jobs}"), goal.to_string()]
}

fn cmd_build(args: &[String]) -> Result<i32, String> {
    let o = parse_build_options(args, "build", true)?;
    if !o.program_args.is_empty() {
        return Err("build takes no program arguments (see `orosmo run -- …`)".to_string());
    }
    ensure_project_name(&o.dir, o.name.as_deref())?;
    addon_set::refresh_make(&o.dir)?;
    let goals = if o.game { make_goals("game") } else { build_goals(o.release) };
    makerun::run_make(&o.dir, &goals, if o.json { Output::Json } else { Output::Human })
}

/// `orosmo build-assets [-C dir]` (API-21) : compile le dossier d'assets du projet (`assets/`) en fichiers `.asset` sous
/// `bin/release/assets/` (`make assets` : toujours en release, jamais en debug ; le développement lit les JSON tels quels).
fn cmd_build_assets(args: &[String]) -> Result<i32, String> {
    let o = parse_build_options(args, "build-assets", false)?;
    if !o.program_args.is_empty() || o.release || o.game {
        return Err("build-assets takes only -C <dir> (assets are always compiled for release)".to_string());
    }
    makerun::run_make(&o.dir, &make_goals("assets"), Output::Human)
}

fn cmd_run(args: &[String]) -> Result<i32, String> {
    let o = parse_build_options(args, "run", false)?;
    ensure_project_name(&o.dir, o.name.as_deref())?;
    addon_set::refresh_make(&o.dir)?;
    let code = makerun::run_make(&o.dir, &build_goals(o.release), Output::Human)?;
    if code != 0 {
        return Ok(code);
    }
    let rel = program_relative(&o.dir, o.release);
    let bin = std::path::absolute(o.dir.join(&rel)).map_err(|e| format!("invalid path {}: {e}", rel.display()))?;
    if !bin.is_file() {
        return Err(format!("built program not found: {}", bin.display()));
    }
    println!("Running {}", rel.display());
    let status = std::process::Command::new(&bin)
        .args(&o.program_args)
        .current_dir(&o.dir)
        .status()
        .map_err(|e| format!("failed to start {}: {e}", bin.display()))?;
    Ok(status.code().unwrap_or(1))
}

// ── Nom du jeu resté au modèle (A158 point 3, A161) ───────────────────────────
// Un projet dont config.mk garde `PROJECT_NAME ?= {{PROJECT_NAME}}` (copié à la main depuis apps/demo, ou depuis le modèle
// d'`orosmo init`) construirait bin/release/{{PROJECT_NAME}}. `orosmo build` et `orosmo run` demandent alors le nom du jeu
// (invite sur le terminal, ou `--name <nom>`) et remplacent les variables du modèle dans les fichiers du projet, comme
// `orosmo init` (même fonction `render`).

/// Variables de modèle remplacées par `render` (`{{OROSMO_VERSION}}` ne dépend pas du nom : `orosmo update` la pose).
const NAME_PLACEHOLDERS: [&str; 3] = ["{{PROJECT_NAME}}", "{{PROJECT_NAME_LOWER}}", "{{GUARD}}"];

/// `PROJECT_NAME` tel que make le verrait (environnement, puis config.mk, puis config.local.mk) contient encore une variable du
/// modèle. Sans config.mk : false (rien à nommer).
fn name_still_template(dir: &Path, env_name: Option<String>) -> bool {
    let Ok(config) = fs::read_to_string(dir.join("config.mk")) else { return false };
    let local = fs::read_to_string(dir.join("config.local.mk")).unwrap_or_default();
    let initial = env_name.filter(|v| !v.is_empty()).map(|v| (v, "environment"));
    project::eval_var(initial, &[("config.mk", &config), ("config.local.mk", &local)], "PROJECT_NAME")
        .is_some_and(|(v, _)| v.contains("{{"))
}

/// Fichiers du projet où `orosmo init` remplace les variables : config.mk, config.local.mk et les fichiers texte de src/
/// (mêmes extensions que le modèle, `is_text_file`). Ni bin/, ni obj/, ni Generated/, ni le moteur.
fn named_template_files(dir: &Path) -> Vec<PathBuf> {
    fn walk(d: &Path, out: &mut Vec<PathBuf>) {
        let Ok(entries) = fs::read_dir(d) else { return };
        let mut entries: Vec<_> = entries.flatten().map(|e| e.path()).collect();
        entries.sort();
        for p in entries {
            if p.is_dir() {
                walk(&p, out);
            } else if p.file_name().and_then(|n| n.to_str()).is_some_and(is_text_file) {
                out.push(p);
            }
        }
    }
    let mut files: Vec<PathBuf> = ["config.mk", "config.local.mk"].iter().map(|n| dir.join(n)).filter(|p| p.is_file()).collect();
    walk(&dir.join("src"), &mut files);
    files
}

/// Remplace les variables du modèle par `name` dans les fichiers de `named_template_files` qui en contiennent ; renvoie les
/// fichiers réécrits.
fn apply_project_name(dir: &Path, name: &str) -> Result<Vec<PathBuf>, String> {
    let mut changed = Vec::new();
    for path in named_template_files(dir) {
        let Ok(content) = fs::read_to_string(&path) else { continue }; // fichier non UTF-8 : pas un fichier du modèle
        if !NAME_PLACEHOLDERS.iter().any(|p| content.contains(p)) {
            continue;
        }
        fs::write(&path, render(&content, name)).map_err(|e| format!("failed to write {}: {e}", path.display()))?;
        changed.push(path);
    }
    Ok(changed)
}

/// Nom proposé à l'invite : le nom du dossier du projet (comme `orosmo init` sans argument).
fn default_game_name(dir: &Path) -> String {
    std::path::absolute(dir).ok()
        .and_then(|p| p.file_name().and_then(|n| n.to_str()).map(str::to_string))
        .filter(|n| validate_name(n).is_ok())
        .unwrap_or_else(|| "game".to_string())
}

/// Nom du jeu : `--name`, sinon l'invite (`ask`, seulement si l'entrée est un terminal ; réponse vide : `suggested`), sinon une
/// erreur qui donne l'option à passer.
fn choose_game_name(given: Option<&str>, interactive: bool, suggested: &str,
                    ask: impl FnOnce(&str) -> Option<String>) -> Result<String, String> {
    let name = match given {
        Some(n) => n.trim().to_string(),
        None if interactive => {
            let answer = ask(suggested).ok_or("no answer: pass the game's name with --name <name>")?;
            let answer = answer.trim();
            if answer.is_empty() { suggested.to_string() } else { answer.to_string() }
        }
        None => {
            return Err("config.mk still holds the template's name (PROJECT_NAME ?= {{PROJECT_NAME}}) and the input is not a \
                        terminal: pass the game's name, for example `orosmo build --name MyGame`, or set PROJECT_NAME in \
                        config.mk".to_string());
        }
    };
    validate_name(&name)?;
    if name.contains("{{") || name.contains("$(") {
        return Err(format!("invalid project name: '{name}'"));
    }
    Ok(name)
}

fn ask_game_name(suggested: &str) -> Option<String> {
    use std::io::Write;
    eprint!("config.mk still holds the template's name ({{{{PROJECT_NAME}}}}). Game name [{suggested}]: ");
    io::stderr().flush().ok();
    let mut line = String::new();
    match io::stdin().read_line(&mut line) {
        Ok(0) | Err(_) => None,
        Ok(_) => Some(line),
    }
}

/// Avant `make` (build, run) : si le nom du jeu est resté au modèle, le demander et l'écrire dans les fichiers du projet.
fn ensure_project_name(dir: &Path, given: Option<&str>) -> Result<(), String> {
    use std::io::IsTerminal;
    if !name_still_template(dir, std::env::var("PROJECT_NAME").ok()) {
        if let Some(n) = given {
            println!("note: the project already has a name ({}): --name {n} ignored (edit PROJECT_NAME in config.mk to rename)",
                     project_name(dir));
        }
        return Ok(());
    }
    // La démo du dépôt du moteur garde le config.mk du modèle d'`orosmo init` : son nom vient du Makefile racine.
    if dir.join("..").join("..").join("mk").join("engine.mk").is_file() && dir.join("..").join("..").join("tools").join("engine-init-rs").is_dir() {
        return Err("this is the engine repository's demo: its config.mk is the template of `orosmo init`; build it from the \
                    repository root (make all-debug, make all-release)".to_string());
    }
    let name = choose_game_name(given, io::stdin().is_terminal(), &default_game_name(dir), ask_game_name)?;
    let changed = apply_project_name(dir, &name)?;
    println!("Project named '{name}' ({} file(s) updated):", changed.len());
    for p in &changed {
        println!("  [named] {}", p.display());
    }
    Ok(())
}

/// Mêmes chemins que le Makefile du gabarit : bin/debug/main, bin/release/$(PROJECT_NAME).
fn program_relative(dir: &Path, release: bool) -> PathBuf {
    let exe = if cfg!(windows) { ".exe" } else { "" };
    if release {
        PathBuf::from("bin").join("release").join(format!("{}{exe}", project_name(dir)))
    } else {
        PathBuf::from("bin").join("debug").join(format!("main{exe}"))
    }
}

fn program_path(dir: &Path, release: bool) -> PathBuf {
    let full = dir.join(program_relative(dir, release));
    std::path::absolute(&full).unwrap_or(full)
}

fn cmd_clean(args: &[String]) -> Result<i32, String> {
    let o = parse_build_options(args, "clean", false)?;
    makerun::run_make(&o.dir, &["clean".to_string()], Output::Human)
}

// ── orosmo self-update ────────────────────────────────────────────────────────

fn cmd_self_update(args: &[String]) -> Result<(), String> {
    let mut args = args.to_vec();
    let force = take_flag(&mut args, "--force");
    reject_unknown_options(&args, "self-update")?;
    let release = Release::fetch_latest()?;
    if !force && !is_newer(&release.tag, ENGINE_VERSION) {
        println!("orosmo {ENGINE_VERSION} is up to date (latest release: {}).", release.tag);
        return Ok(());
    }
    let exe = std::env::current_exe().map_err(|e| format!("cannot locate the running tool: {e}"))?;
    let asset = tool_asset_name();
    let url = release.find_asset(&asset)
        .ok_or_else(|| format!("release {} has no asset '{asset}'", release.tag))?;
    println!("  Downloading {asset} ({})...", release.tag);
    let bytes = download_bytes(url, &asset)?;
    check_download(&release, &bytes, &asset)?;
    replace_binary(&exe, &bytes)?;
    println!("orosmo updated {ENGINE_VERSION} -> {} ({})", release.tag, exe.display());
    Ok(())
}

/// Remplace un exécutable : nouveau fichier écrit à côté puis renommé (sous Windows, l'ancien, peut-être en cours
/// d'exécution, est d'abord renommé en `.old`).
fn replace_binary(dest: &Path, bytes: &[u8]) -> Result<(), String> {
    let new = dest.with_extension("new");
    // Un `.new` déjà présent (peut-être un lien venu d'un dépôt cloné) est retiré : le lien lui-même, jamais sa cible. Puis le
    // fichier est créé neuf (`create_new` refuse tout ce qui existe, lien compris).
    if fs::symlink_metadata(&new).is_ok() {
        fs::remove_file(&new).map_err(|e| format!("failed to remove {}: {e}", new.display()))?;
    }
    let mut f = fs::OpenOptions::new().write(true).create_new(true).open(&new)
        .map_err(|e| format!("failed to create {}: {e}", new.display()))?;
    io::Write::write_all(&mut f, bytes).map_err(|e| format!("failed to write {}: {e}", new.display()))?;
    drop(f);
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = fs::set_permissions(&new, fs::Permissions::from_mode(0o755));
    }
    #[cfg(windows)]
    {
        let backup = dest.with_extension("old");
        let _ = fs::remove_file(&backup);
        if dest.exists() {
            fs::rename(dest, &backup).map_err(|e| format!("failed to move aside {}: {e}", dest.display()))?;
        }
    }
    if let Err(e) = fs::rename(&new, dest) {
        #[cfg(windows)]
        let _ = fs::rename(dest.with_extension("old"), dest);
        let _ = fs::remove_file(&new);
        return Err(format!("failed to replace {}: {e}", dest.display()));
    }
    Ok(())
}

// ── GitHub release ────────────────────────────────────────────────────────────

fn fetch_release_or_warn() -> Option<Release> {
    if LOCAL_PACKAGE.with(|p| p.borrow().is_some()) || download_base().is_some() {
        return None; // paquet local ou OROSMO_DOWNLOAD_BASE : pas d'API du dépôt
    }
    println!("Fetching latest engine release from {REPO_HOST}...");
    match Release::fetch_latest() {
        Ok(r) => Some(r),
        Err(e) => {
            eprintln!("  Warning: cannot reach {REPO_HOST} ({e})");
            None
        }
    }
}

struct Release {
    tag:    String,
    assets: Vec<(String, String)>, // (name, browser_download_url)
}

/// Client HTTP : HTTPS seulement, redirections comprises (un miroir ou une redirection vers http:// est refusé).
fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new().https_only(true).build()
}

fn api_get(url: &str) -> Result<serde_json::Value, String> {
    let resp = http_agent().get(url)
        .set("User-Agent", &format!("{ENGINE_NAME}/{ENGINE_VERSION}"))
        .set("Accept",     "application/vnd.github+json")
        .call()
        .map_err(|e| format!("{REPO_HOST} API error: {e}"))?;
    resp.into_json().map_err(|e| format!("failed to parse release JSON: {e}"))
}

impl Release {
    fn fetch_latest() -> Result<Self, String> {
        if REPO_HOST == "github.com" {
            Self::from_github(&api_get(&format!("https://api.github.com/repos/{GITHUB_REPO}/releases/latest"))?)
        } else if REPO_HOST.contains("gitlab") {
            // GitLab returns an array sorted newest-first.
            let body = api_get(&Self::gitlab_base())?;
            Self::from_gitlab(body.as_array().and_then(|a| a.first()).ok_or("no releases found on GitLab")?)
        } else {
            Err(Self::unsupported())
        }
    }

    /// Release d'une version donnée (tag `v<x.y.z>`, ou `<x.y.z>` pour un dépôt qui ne préfixe pas ses tags).
    fn fetch_tag(version: &str) -> Result<Self, String> {
        let mut last = String::new();
        for tag in [format!("v{version}"), version.to_string()] {
            let r = if REPO_HOST == "github.com" {
                api_get(&format!("https://api.github.com/repos/{GITHUB_REPO}/releases/tags/{tag}")).and_then(|b| Self::from_github(&b))
            } else if REPO_HOST.contains("gitlab") {
                api_get(&format!("{}/{tag}", Self::gitlab_base())).and_then(|b| Self::from_gitlab(&b))
            } else {
                return Err(Self::unsupported());
            };
            match r {
                Ok(rel) => return Ok(rel),
                Err(e) => last = e,
            }
        }
        Err(format!("no release for engine {version} ({last})"))
    }

    fn unsupported() -> String {
        format!("unsupported git host '{REPO_HOST}' — only github.com and gitlab.* are supported")
    }

    fn gitlab_base() -> String {
        // We URL-encode the owner/repo slug as the project id.
        format!("https://{REPO_HOST}/api/v4/projects/{}/releases", GITHUB_REPO.replace('/', "%2F"))
    }

    fn from_github(body: &serde_json::Value) -> Result<Self, String> {
        let tag = body["tag_name"].as_str().ok_or("missing tag_name in GitHub response")?.to_string();
        let assets = body["assets"].as_array()
            .map(|arr| arr.iter().filter_map(|a| {
                Some((a["name"].as_str()?.to_string(),
                      a["browser_download_url"].as_str()?.to_string()))
            }).collect())
            .unwrap_or_default();
        Ok(Self { tag, assets })
    }

    fn from_gitlab(release: &serde_json::Value) -> Result<Self, String> {
        let tag = release["tag_name"].as_str().ok_or("missing tag_name in GitLab response")?.to_string();
        // GitLab generic-package / release assets live under assets.links
        let assets = release["assets"]["links"].as_array()
            .map(|arr| arr.iter().filter_map(|a| {
                Some((a["name"].as_str()?.to_string(),
                      a["url"].as_str()?.to_string()))
            }).collect())
            .unwrap_or_default();
        Ok(Self { tag, assets })
    }

    fn find_asset(&self, name: &str) -> Option<&str> {
        self.assets.iter()
            .find(|(n, _)| n == name)
            .map(|(_, url)| url.as_str())
    }
}

fn download_bytes(url: &str, label: &str) -> Result<Vec<u8>, String> {
    download_optional(url, label)?.ok_or_else(|| format!("download of {label} failed: not found (HTTP 404)"))
}

/// Archive d'un module : l'adresse vient de n'importe qui, sa taille est bornée.
fn download_module(url: &str) -> Result<Vec<u8>, String> {
    const MAX: u64 = 256 << 20;
    println!("  Downloading {url}...");
    let answer = http_agent().get(url).set("User-Agent", &format!("{ENGINE_NAME}/{ENGINE_VERSION}")).call();
    let mut bytes = Vec::new();
    answer.map_err(|e| format!("download failed: {e}"))?.into_reader().take(MAX + 1).read_to_end(&mut bytes).map_err(|e| format!("failed to read {url}: {e}"))?;
    if bytes.len() as u64 > MAX {
        return Err(format!("{url}: more than {} MiB, refused", MAX >> 20));
    }
    Ok(bytes)
}

/// Ajoute au jeu les paquets vcpkg que ses addons demandent (`make add-dep` : vcpkg.json, installation, options de liaison). Un échec
/// (vcpkg absent, pas de réseau) laisse les addons en place et dit quoi faire.
fn add_packages(project: &Path) {
    let packages = match addon_set::missing_packages(project) {
        Ok(p) if p.is_empty() => return,
        Ok(p) => p.join(" "),
        Err(e) => return eprintln!("warning: {e}"),
    };
    println!("vcpkg packages needed by the addons: {packages}");
    let done = makerun::run_make(project, &["add-dep".to_string(), format!("DEP={packages}")], Output::Human);
    if done != Ok(0) {
        eprintln!("warning: they are not installed: the game will not build before `make add-dep DEP=\"{packages}\"` succeeds");
    }
}

/// `Ok(None)` pour une réponse 404 seulement.
fn download_optional(url: &str, label: &str) -> Result<Option<Vec<u8>>, String> {
    let resp = match http_agent().get(url).set("User-Agent", &format!("{ENGINE_NAME}/{ENGINE_VERSION}")).call() {
        Ok(r) => r,
        Err(ureq::Error::Status(404, _)) => return Ok(None),
        Err(e) => return Err(format!("download of {label} failed: {e}")),
    };
    let mut bytes = Vec::new();
    resp.into_reader()
        .read_to_end(&mut bytes)
        .map_err(|e| format!("failed to read {label}: {e}"))?;
    Ok(Some(bytes))
}

// ── Vendored engine (`init --vendor`, old projects) ───────────────────────────

/// Extrait le moteur dans `<projet>/orosmo/` (ancien comportement). Renvoie sa version.
fn extract_engine(project_dir: &Path, release: Option<&Release>) -> Result<String, String> {
    if let Some(path) = LOCAL_PACKAGE.with(|p| p.borrow().clone()) {
        println!("  Using local package {}...", path.display());
        let bytes = fs::read(&path).map_err(|e| format!("failed to read {}: {e}", path.display()))?;
        return extract_vendored(project_dir, &bytes, None);
    }
    if let Some(base) = download_base() {
        let bytes = package_from_base(&base)?;
        return extract_vendored(project_dir, &bytes, None);
    }
    let pkg_name = engine_pkg_name();
    let Some(r) = release else {
        return Err(format!(
            "no engine package available: {REPO_HOST} unreachable.\n\
             Download {pkg_name} from {REPO_HOST}/{GITHUB_REPO}/releases and pass it with --package <zip>."
        ));
    };
    let url = r.find_asset(&pkg_name).ok_or_else(|| format!("release {} has no asset '{pkg_name}'", r.tag))?;
    println!("  Downloading {} ({})...", pkg_name, r.tag);
    let bytes = download_bytes(url, &pkg_name)?;
    check_download(r, &bytes, &pkg_name)?;
    extract_vendored(project_dir, &bytes, Some(&r.tag))
}

fn extract_vendored(project_dir: &Path, bytes: &[u8], tag: Option<&str>) -> Result<String, String> {
    // Extraction par-dessus (pas de remplacement atomique) : les fichiers propres à un ancien projet dans orosmo/ restent.
    let dest = project_dir.join("orosmo");
    for f in install::REQUIRED_PACKAGE_FILES {
        if !install::zip_has_file(bytes, f) {
            return Err(format!("not an Orosmo engine package: {f} is missing (orosmo/ left unchanged)"));
        }
    }
    let count = install::extract_zip_into(bytes, &dest)?;
    println!("  [ok] orosmo/ ({count} files)");
    let version = tag.map(str::to_string).or_else(|| zip_version(bytes)).unwrap_or_else(|| ENGINE_VERSION.to_string());
    normalize_version(&version)
}

// ── Tool binary in an old project ─────────────────────────────────────────────
// If orosmo[.exe] exists in the project dir and a newer release is available,
// replaces it with the binary from the release.

fn update_tool_binary(project_dir: &Path, release: Option<&Release>) -> Result<(), String> {
    let ext = if cfg!(windows) { ".exe" } else { "" };
    let dest = project_dir.join(format!("orosmo{ext}"));
    if !dest.is_file() {
        return Ok(());
    }
    let Some(release) = release else {
        println!("  [skip] orosmo{ext} (release host unreachable, binary not updated)");
        return Ok(());
    };
    if !is_newer(&release.tag, ENGINE_VERSION) {
        println!("  [skip] orosmo{ext} (already up to date — v{ENGINE_VERSION})");
        return Ok(());
    }
    let asset_name = tool_asset_name();
    let url = release.find_asset(&asset_name)
        .ok_or_else(|| format!("release {} has no asset '{asset_name}'", release.tag))?;
    println!("  Downloading {} ({})...", asset_name, release.tag);
    let bytes = download_bytes(url, &asset_name)?;
    check_download(release, &bytes, &asset_name)?;
    replace_binary(&dest, &bytes)?;
    println!("  [ok] orosmo{ext} (updated {} → {})", ENGINE_VERSION, release.tag);
    Ok(())
}

// ── Source files ──────────────────────────────────────────────────────────────

fn create_sources(project_dir: &Path, name: &str, template: &[u8]) -> Result<(), String> {
    let cursor = Cursor::new(template);
    let mut archive = ZipArchive::new(cursor)
        .map_err(|e| format!("failed to read embedded src template: {e}"))?;

    let mut count = 0;
    for i in 0..archive.len() {
        let mut entry = archive.by_index(i)
            .map_err(|e| format!("failed to read src entry {i}: {e}"))?;
        if entry.is_dir() { continue; }

        let rel  = entry.name().to_string();
        let dest = project_dir.join("src").join(&rel);
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("failed to create {}: {e}", parent.display()))?;
        }

        let mut data = Vec::new();
        io::copy(&mut entry, &mut data)
            .map_err(|e| format!("failed to read src/{rel}: {e}"))?;

        let content = if is_text_file(&rel) {
            render(&String::from_utf8_lossy(&data), name).into_bytes()
        } else {
            data
        };
        fs::write(&dest, &content)
            .map_err(|e| format!("failed to write {}: {e}", dest.display()))?;
        count += 1;
    }

    println!("  [ok] src/ ({count} files)");
    Ok(())
}

fn is_text_file(name: &str) -> bool {
    matches!(
        Path::new(name).extension().and_then(|e| e.to_str()).unwrap_or(""),
        "cpp" | "h" | "hpp" | "c" | "inl" | "glsl" | "vert" | "frag" | "cui" | "txt" | "md"
    )
}

// ── config.mk merge ───────────────────────────────────────────────────────────

fn merge_config_mk(path: &Path, template: &str, project_dir: &Path) -> Result<(), String> {
    let project_name = project_dir
        .file_name().and_then(|n| n.to_str()).unwrap_or("project");
    let rendered = render(template, project_name);

    if !path.exists() {
        fs::write(path, &rendered)
            .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
        println!("  [created] {}", path.display());
        return Ok(());
    }

    let existing = fs::read_to_string(path)
        .map_err(|e| format!("failed to read {}: {e}", path.display()))?;

    let defined: Vec<String> = existing.lines()
        .filter(|l| !l.starts_with(HASH_TAG))
        .filter_map(|line| {
            let t = line.trim();
            if t.starts_with('#') || t.is_empty() { return None; }
            let pos = t.find("?=").or_else(|| t.find(":="))?;
            Some(t[..pos].trim().to_owned())
        })
        .collect();

    let new_lines: Vec<String> = rendered.lines()
        .filter_map(|line| {
            let t = line.trim();
            if t.starts_with('#') || t.is_empty() { return None; }
            let pos = t.find("?=").or_else(|| t.find(":="))?;
            let var = t[..pos].trim();
            if defined.contains(&var.to_owned()) { return None; }
            Some(line.to_owned())
        })
        .collect();

    if new_lines.is_empty() {
        println!("  [skip] {} (no new fields)", path.display());
        return Ok(());
    }

    let added: Vec<&str> = new_lines.iter()
        .filter_map(|line| {
            let pos = line.find("?=").or_else(|| line.find(":="))?;
            Some(line[..pos].trim())
        })
        .collect();

    let mut content = existing;
    if !content.ends_with('\n') { content.push('\n'); }
    content.push_str("\n# Added by orosmo update\n");
    for line in &new_lines {
        content.push_str(line);
        content.push('\n');
    }
    fs::write(path, &content)
        .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
    println!("  [updated] {} (added: {})", path.display(), added.join(", "));
    Ok(())
}

// ── Template file helpers ─────────────────────────────────────────────────────

fn template_hash(content: &str) -> String {
    let mut h = 0xcbf29ce484222325u64;
    for b in content.as_bytes() {
        h ^= u64::from(*b);
        h = h.wrapping_mul(0x100000001b3);
    }
    format!("{h:016x}")
}

fn write_tracked_file(path: &Path, content: &str, template: &str) -> Result<(), String> {
    let tagged = format!("{HASH_TAG} {}\n{content}", template_hash(template));
    fs::write(path, &tagged)
        .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
    println!("  [ok] {}", path.display());
    Ok(())
}

fn write_once_file(path: &Path, content: &str) -> Result<(), String> {
    if path.exists() {
        println!("  [skip] {} (already exists)", path.display());
        return Ok(());
    }
    fs::write(path, content)
        .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
    println!("  [ok] {}", path.display());
    Ok(())
}

fn update_tracked_file(path: &Path, new_template: &str, project_dir: &Path) -> Result<(), String> {
    let new_hash = template_hash(new_template);
    let project_name = project_dir
        .file_name().and_then(|n| n.to_str()).unwrap_or("project");
    let new_content = render(new_template, project_name);
    let new_tagged  = format!("{HASH_TAG} {new_hash}\n{new_content}");

    if !path.exists() {
        fs::write(path, &new_tagged)
            .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
        println!("  [created] {}", path.display());
        return Ok(());
    }

    let existing = fs::read_to_string(path)
        .map_err(|e| format!("failed to read {}: {e}", path.display()))?;

    let stored_hash = existing
        .lines().next()
        .and_then(|l| l.strip_prefix(&format!("{HASH_TAG} ")))
        .map(str::trim)
        .unwrap_or("");

    if stored_hash == new_hash {
        println!("  [skip] {} (template unchanged)", path.display());
        return Ok(());
    }

    let body = existing.lines().skip(1).collect::<Vec<_>>().join("\n") + "\n";
    if body.trim() == new_content.trim() {
        fs::write(path, &new_tagged)
            .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
        println!("  [updated] {}", path.display());
    } else {
        println!("  [!] {} has local modifications. Update anyway? [y/N]", path.display());
        let mut input = String::new();
        io::stdin().read_line(&mut input).ok();
        if input.trim().eq_ignore_ascii_case("y") {
            fs::write(path, &new_tagged)
                .map_err(|e| format!("failed to write {}: {e}", path.display()))?;
            println!("  [updated] {}", path.display());
        } else {
            println!("  [kept] {}", path.display());
        }
    }

    Ok(())
}

// ── Render / utilities ────────────────────────────────────────────────────────

fn render(template: &str, project_name: &str) -> String {
    let guard = project_name.to_uppercase().replace(['-', ' '], "_");
    let lower = project_name.to_lowercase().replace(' ', "-");
    template
        .replace("{{PROJECT_NAME}}", project_name)
        .replace("{{PROJECT_NAME_LOWER}}", &lower)
        .replace("{{GUARD}}", &guard)
}

fn validate_name(name: &str) -> Result<(), String> {
    if name.is_empty() {
        return Err("project name cannot be empty".to_string());
    }
    if name.chars().any(|c| matches!(c, '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|')) {
        return Err(format!("invalid character in project name: '{name}'"));
    }
    Ok(())
}

fn print_usage() {
    eprintln!("{ENGINE_NAME} v{ENGINE_VERSION}");
    if !ENGINE_PUBLISHER.is_empty() { eprintln!("  by {ENGINE_PUBLISHER}"); }
    if !ENGINE_DESCRIPTION.is_empty() { eprintln!("  {ENGINE_DESCRIPTION}"); }
    if !ENGINE_HOMEPAGE.is_empty() { eprintln!("  {ENGINE_HOMEPAGE}"); }
    eprintln!();
    eprintln!("Engines:");
    eprintln!("  orosmo install [version|latest] [--force]  download, verify (SHA256SUMS) and install an engine");
    eprintln!("  orosmo list                       installed engine versions");
    eprintln!("  orosmo remove <version>           delete an installed engine");
    eprintln!("  orosmo path <version>             print the engine directory (exit code 1 if not installed)");
    eprintln!();
    eprintln!("Projects:");
    eprintln!("  orosmo init [name] [-C dir] [--vendor] [--template t] [--simple]");
    eprintln!("                                             create a project (-C dir: as if run from dir; no name: init dir)");
    eprintln!("                                             --template: minimal, starter (default), simple, demo, or one of yours;");
    eprintln!("                                             --simple: --template simple");
    eprintln!("  orosmo template list              starting templates; * marks the one of `orosmo init` without --template");
    eprintln!("  orosmo template add <name> [dir] [--force]   save a project as a template (sources and settings, not the build)");
    eprintln!("  orosmo template remove <name> | set-default <name>");
    eprintln!("  orosmo update [path]              move the project to the latest engine, refresh Makefile and .gitignore");
    eprintln!("  orosmo migrate [path]             old project with orosmo/ -> shared engine (orosmo/ removed after a successful build)");
    eprintln!("  orosmo build [--release] [--json] [--name name] [-C dir]   build with make (debug by default); a config.mk still");
    eprintln!("                                    holding {{{{PROJECT_NAME}}}} gets the game's name first (asked on a terminal, or --name)");
    eprintln!("  orosmo build --game [--json] [-C dir]        rebuild only the game library (reloaded by the running program)");
    eprintln!("  orosmo build-assets [-C dir]      compile assets/ (*.object.json, *.group.json) into bin/release/assets/*.asset (release only)");
    eprintln!("  orosmo run [--release] [--name name] [-C dir] [-- args...] build, then run the program with args");
    eprintln!("  orosmo bake [scene...] [--quality low|medium|high] [--api vulkan|opengl] [--lightmapper cpu|gpu|auto] [-C dir]");
    eprintln!("                                    build (debug), then bake the lighting of each scene that declares a file");
    eprintln!("                                    (Scene::bakedLighting), one run of the game each; exit code 1 if one fails;");
    eprintln!("                                    --lightmapper: lightmaps on the CPU (default) or the GPU (falls back to the CPU)");
    eprintln!("  orosmo clean [-C dir]             make clean");
    eprintln!();
    eprintln!("Addons:");
    eprintln!("  orosmo addon search [words] [--registry r] [--json]   addons of the registries");
    eprintln!("  orosmo addon info <[registry/]name[@version]> [--json]   its versions, licence and authors");
    eprintln!("  orosmo addon add <[registry/]name[@version]>... [-C dir] [--force] [--registry <name|https address> [--key k]]");
    eprintln!("                                    install addons into addons/ of the project, with what they need (all or none):");
    eprintln!("                                    a module that comes with the engine, else from a registry");
    eprintln!("  orosmo addon add <folder|zip|https address>... [--sha256 hex]   the same, from elsewhere; --sha256 checks the archive");
    eprintln!("  orosmo addon update [name...] [-C dir] [--force]   take the addons again from the engine, their registry or address");
    eprintln!("  orosmo addon list [--available] [-C dir] [--json]   addons of the project, or the modules of its engine");
    eprintln!("  orosmo addon remove <name> [-C dir] [--force]");
    eprintln!("  orosmo addon sync [-C dir]        match orosmo.lock with addons/ after a change by hand");
    eprintln!("  orosmo addon pack [dir] [-o folder]   write orosmo-addon-<name>-<version>.zip, to share a module");
    eprintln!("  orosmo addon check [dir] [--json] check the module.json of a module and its files (docs/MODULES_AND_ADDONS.md)");
    eprintln!("  orosmo registry add <name> <address> (--key ed25519:<hex> | --no-signature) [--default] [--no-check]   know an addon registry");
    eprintln!("  orosmo registry list [--json] | remove <name> | default <name|--none>   registries of this machine");
    eprintln!("  orosmo registry check [name] [--archives] [--json]   read an index, verify its signature (and, with --archives, every archive)");
    eprintln!();
    eprintln!("Tool:");
    eprintln!("  orosmo self-update [--force]      replace this tool with the one of the latest release");
    eprintln!("  orosmo doctor [--json] [--fix] [path]  check compiler, system packages and engine; --fix proposes the install command");
    eprintln!("  --package <orosmo-pkg.zip>        (install, init, update) use this local package instead of downloading");
    eprintln!("  OROSMO_DOWNLOAD_BASE=<dir|url>    take the release files (package, SHA256SUMS) from there instead of {REPO_HOST}");
    eprintln!();
    eprintln!("Engines live in $OROSMO_HOME/engines/<version> (default: ~/.orosmo, %LOCALAPPDATA%\\Orosmo on Windows).");
    eprintln!("A project names its engine in config.mk (OROSMO_VERSION := x.y.z); its Makefile finds it with `orosmo path`.");
    eprintln!("Releases come from {REPO_HOST}/{GITHUB_REPO}.");
    eprintln!();
    eprintln!("`init` creates: src/ (starter C++ project), Makefile and .gitignore (updated by `orosmo update`),");
    eprintln!("config.mk (yours to edit), config.local.mk (machine-specific, gitignored).");
    eprintln!("`init --vendor` copies the engine into orosmo/ instead (old behaviour; `update` then replaces orosmo/).");
    eprintln!();
    eprintln!("build --json prints one JSON object per line: {{\"event\":\"begin|end|diagnostic|done\", ...}}; the exit code is make's.");
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_engine_of_a_project_is_the_one_its_makefile_uses() {
        let root = std::env::temp_dir().join(format!("orosmo_project_engine_{}", std::process::id()));
        let (project, engine) = (root.join("game"), root.join("engine"));
        fs::create_dir_all(&project).unwrap();
        fs::create_dir_all(engine.join("make")).unwrap();
        fs::write(engine.join("make/engine.mk"), "").unwrap();
        fs::write(engine.join("VERSION"), "0.12.3\n").unwrap();
        fs::write(project.join("config.mk"), "OROSMO_VERSION := 0.1.0\n").unwrap();
        let version = || addon_set::project_engine(&project).unwrap().to_string();
        assert_eq!((project_engine_dir(&project), version()), (None, "0.1.0".to_string())); // pas installé
        fs::write(project.join("config.local.mk"), format!("ENGINE_DIR := {}\n", engine.display())).unwrap();
        assert_eq!((project_engine_dir(&project), version()), (Some(engine.clone()), "0.12.3".to_string()));
        fs::write(project.join("config.local.mk"), "ENGINE_DIR := ../nowhere\n").unwrap();
        assert_eq!(project_engine_dir(&project), None);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn build_game_option() {
        let dir = std::env::temp_dir().join(format!("orosmo_build_game_{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("Makefile"), "all:\n").unwrap();
        let args = |a: &[&str]| -> Vec<String> {
            a.iter().map(|s| s.to_string()).chain(["-C".to_string(), dir.display().to_string()]).collect()
        };
        assert!(parse_build_options(&args(&["--game"]), "build", true).unwrap().game);
        assert!(!parse_build_options(&args(&[]), "build", true).unwrap().game);
        assert!(parse_build_options(&args(&["--game", "--release"]), "build", true).is_err());
        assert!(parse_build_options(&args(&["--game"]), "run", false).is_err()); // build seulement
        assert_eq!(make_goals("game").last().map(String::as_str), Some("game"));
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn build_asks_the_game_name_when_config_mk_keeps_the_template() {
        // A158 point 3 : config.mk copié du modèle (apps/demo/config.mk) ; build et run acceptent --name.
        let root = home::tests::temp_dir("name");
        let dir = root.join("Mon Jeu");
        fs::create_dir_all(dir.join("src").join("ui")).unwrap();
        fs::write(dir.join("Makefile"), "all:\n").unwrap();
        let config = "PROJECT_NAME        ?= {{PROJECT_NAME}}\nPACKAGE            ?= {{PROJECT_NAME_LOWER}}\nOROSMO_VERSION := {{OROSMO_VERSION}}\n";
        fs::write(dir.join("config.mk"), config).unwrap();
        fs::write(dir.join("src").join("main.cpp"), "// {{PROJECT_NAME}}\n#define G {{GUARD}}\n").unwrap();
        fs::write(dir.join("src").join("ui").join("hud.cui"), "title \"{{PROJECT_NAME}}\"\n").unwrap();
        fs::write(dir.join("src").join("logo.png"), b"{{PROJECT_NAME}}").unwrap(); // pas un fichier texte du modèle
        let args = |a: &[&str]| -> Vec<String> {
            a.iter().map(|s| s.to_string()).chain(["-C".to_string(), dir.display().to_string()]).collect()
        };
        assert_eq!(parse_build_options(&args(&["--name", "Jeu"]), "build", true).unwrap().name.as_deref(), Some("Jeu"));
        assert_eq!(parse_build_options(&args(&["--name", "Jeu"]), "run", false).unwrap().name.as_deref(), Some("Jeu"));
        assert!(parse_build_options(&["--name".to_string()], "build", true).is_err());
        assert!(parse_build_options(&args(&["--name", "Jeu"]), "clean", false).is_err());

        assert!(name_still_template(&dir, None));
        assert!(!name_still_template(&dir, Some("FromEnv".to_string()))); // l'environnement compte pour `?=`, comme make
        fs::write(dir.join("config.local.mk"), "PROJECT_NAME := Local\n").unwrap();
        assert!(!name_still_template(&dir, None)); // nom posé ailleurs (cas de la démo du dépôt avec config.local.mk)
        fs::remove_file(dir.join("config.local.mk")).unwrap();

        // Hors terminal, sans --name : erreur qui donne l'option ; au terminal, réponse vide : le nom du dossier.
        let err = choose_game_name(None, false, "Mon Jeu", |_| panic!("no prompt outside a terminal")).unwrap_err();
        assert!(err.contains("--name"), "{err}");
        assert_eq!(choose_game_name(None, true, "Mon Jeu", |_| Some("\n".to_string())).unwrap(), "Mon Jeu");
        assert_eq!(choose_game_name(None, true, "x", |s| { assert_eq!(s, "x"); Some(" Robot\n".to_string()) }).unwrap(), "Robot");
        assert!(choose_game_name(None, true, "x", |_| None).is_err()); // fin de l'entrée
        assert!(choose_game_name(Some("a/b"), false, "x", |_| None).is_err());
        assert!(choose_game_name(Some("{{PROJECT_NAME}}"), false, "x", |_| None).is_err());
        assert_eq!(default_game_name(&dir), "Mon Jeu");

        let changed = apply_project_name(&dir, "Mon Jeu").unwrap();
        assert_eq!(changed.len(), 3, "{changed:?}");
        let cfg = fs::read_to_string(dir.join("config.mk")).unwrap();
        assert!(cfg.contains("PROJECT_NAME        ?= Mon Jeu\n") && cfg.contains("PACKAGE            ?= mon-jeu\n"), "{cfg}");
        assert!(cfg.contains("{{OROSMO_VERSION}}"), "the engine version is not the name: left to orosmo update");
        assert_eq!(fs::read_to_string(dir.join("src").join("main.cpp")).unwrap(), "// Mon Jeu\n#define G MON_JEU\n");
        assert_eq!(fs::read_to_string(dir.join("src").join("ui").join("hud.cui")).unwrap(), "title \"Mon Jeu\"\n");
        assert_eq!(fs::read(dir.join("src").join("logo.png")).unwrap(), b"{{PROJECT_NAME}}");
        assert!(!name_still_template(&dir, None));
        assert_eq!(project_name(&dir), "Mon Jeu");
        assert!(apply_project_name(&dir, "Autre").unwrap().is_empty(), "nothing left to replace");
        ensure_project_name(&dir, Some("Autre")).unwrap(); // déjà nommé : --name ignoré, rien d'écrit
        assert_eq!(project_name(&dir), "Mon Jeu");

        // Démo du dépôt du moteur (apps/demo, config.mk du modèle) : jamais réécrite, construite depuis la racine.
        let repo = root.join("repo");
        let demo = repo.join("apps").join("demo");
        fs::create_dir_all(&demo).unwrap();
        fs::create_dir_all(repo.join("mk")).unwrap();
        fs::create_dir_all(repo.join("tools").join("engine-init-rs")).unwrap();
        fs::write(repo.join("mk").join("engine.mk"), "").unwrap();
        fs::write(demo.join("config.mk"), config).unwrap();
        let err = ensure_project_name(&demo, Some("Demo")).unwrap_err();
        assert!(err.contains("repository root"), "{err}");
        assert_eq!(fs::read_to_string(demo.join("config.mk")).unwrap(), config);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn build_assets_takes_only_a_project_directory() {
        // API-21 : toujours en release ; --release, --game et les arguments du programme n'ont pas de sens ici.
        let dir = std::env::temp_dir().join(format!("orosmo_assets_args_{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("Makefile"), "assets:\n\t@true\n").unwrap();
        let with = |a: &[&str]| -> Vec<String> {
            ["-C".to_string(), dir.display().to_string()].into_iter().chain(a.iter().map(|s| s.to_string())).collect()
        };
        assert!(cmd_build_assets(&with(&["--release"])).is_err());
        assert!(cmd_build_assets(&with(&["--", "x"])).is_err());
        assert!(cmd_build_assets(&with(&["--game"])).is_err());
        assert!(cmd_build_assets(&["-C".to_string(), "/nonexistent-orosmo-dir".to_string()]).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn config_template_gets_the_engine_version() {
        assert!(TPL_CONFIG_MK.contains("{{OROSMO_VERSION}}"));
        let out = render_version(TPL_CONFIG_MK, "mygame", "1.2.3");
        assert!(!out.contains("{{"), "placeholder left in config.mk:\n{out}");
        assert_eq!(project::read_orosmo_version(&out).as_deref(), Some("1.2.3"));
    }

    #[test]
    fn release_files_from_a_local_directory() {
        let dir = std::env::temp_dir().join(format!("orosmo_base_test_{}", std::process::id()));
        fs::create_dir_all(dir.join("SHA256SUMS")).unwrap(); // présent mais illisible comme fichier
        fs::write(dir.join("a.txt"), b"x").unwrap();
        let base = dir.to_str().unwrap();
        assert_eq!(fetch_from_base(base, "a.txt").unwrap().as_deref(), Some(&b"x"[..]));
        assert_eq!(fetch_from_base(&format!("file://{}", dir.display()), "a.txt").unwrap().as_deref(), Some(&b"x"[..]));
        // Absent : None (repli des anciennes releases) ; illisible : erreur, pas une absence.
        assert_eq!(fetch_from_base(base, "missing"), Ok(None));
        assert!(fetch_from_base(base, "SHA256SUMS").is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn plain_http_is_refused() {
        // Refusé avant toute connexion : ni réseau ni serveur nécessaires.
        let e = fetch_from_base("http://127.0.0.1:9/mirror", "SHA256SUMS").unwrap_err();
        assert!(e.contains("https://"), "{e}");
        assert!(fetch_from_base("HTTP://127.0.0.1:9", "x").is_err());
        // Le client lui-même refuse http:// (et donc une redirection vers http://).
        let e = download_bytes("http://127.0.0.1:9/x", "x").unwrap_err();
        assert!(e.contains("https"), "{e}");
    }

    fn package(version: Option<&str>) -> Vec<u8> {
        use std::io::Write;
        let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
        let opt = zip::write::SimpleFileOptions::default();
        if let Some(v) = version {
            w.start_file("pkg/VERSION", opt).unwrap();
            w.write_all(v.as_bytes()).unwrap();
        }
        w.start_file("pkg/make/engine.mk", opt).unwrap();
        w.write_all(b"# mk\n").unwrap();
        w.finish().unwrap().into_inner()
    }

    #[test]
    fn local_package_must_match_the_requested_version() {
        let home = home::tests::temp_dir("pkgver");
        let zip = home.join("pkg.zip");
        fs::write(&zip, package(Some("0.7.0"))).unwrap();
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(zip.clone()));
        let e = install_version(&home, Some("0.6.2"), true).unwrap_err();
        assert!(e.contains("0.7.0") && e.contains("0.6.2"), "{e}");
        assert!(engine_path(&home, "0.6.2").is_none());
        // Même version : installé ; sans VERSION : la version demandée.
        assert_eq!(install_version(&home, Some("v0.7.0"), false).unwrap().0, "0.7.0");
        fs::write(&zip, package(None)).unwrap();
        assert_eq!(install_version(&home, Some("0.6.2"), false).unwrap().0, "0.6.2");
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = None);
        let _ = fs::remove_dir_all(&home);
    }

    #[test]
    fn explicit_package_failure_is_not_replaced_by_a_cached_engine() {
        let home = home::tests::temp_dir("pkgfail");
        fs::create_dir_all(home::engines_dir(&home).join("0.1.0")).unwrap();
        let bad = home.join("bad.zip");
        fs::write(&bad, b"not a zip").unwrap();
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(bad));
        assert!(latest_engine(&home).is_err());
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = None);
        let _ = fs::remove_dir_all(&home);
    }

    #[test]
    fn vendored_extraction_refuses_an_incomplete_package_and_cleans_up() {
        let root = home::tests::temp_dir("vendor");
        let game = root.join("game");
        fs::create_dir_all(&game).unwrap();
        assert!(extract_vendored(&game, &package(Some("0.6.2")), None).is_ok());
        let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
        w.start_file("pkg/VERSION", zip::write::SimpleFileOptions::default()).unwrap();
        let partial = w.finish().unwrap().into_inner();
        assert!(extract_vendored(&root.join("game2"), &partial, None).is_err());
        assert!(!root.join("game2").exists());

        assert!(remove_dir_on_error::<()>(Some(&root.join("game3")), Err("x".into())).is_err());
        assert!(!root.join("game3").exists());
        assert!(remove_dir_on_error::<()>(None, Err("x".into())).is_err());
        assert!(game.exists(), "an existing directory (init in place) is never removed");
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn init_starts_from_the_chosen_template() {
        // MOD-09 : modèle inconnu refusé avant tout, modèles de l'outil, projet enregistré avec le moteur qu'il nomme.
        let root = home::tests::temp_dir("init-template");
        let home = root.join("home");
        let zip = root.join("pkg.zip");
        fs::write(&zip, package(Some("0.7.0"))).unwrap();
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(zip));
        let base = root.display().to_string();
        let init = |name: &str, template: Option<&str>| init_project(Some(&home), Some(name), Some(&base), false, template);

        assert!(init("Bad", Some("nope")).unwrap_err().contains("unknown template"));
        assert!(!root.join("Bad").exists() && !home.join("engines").exists());
        init("One", Some("minimal")).unwrap();
        let main = fs::read_to_string(root.join("One/src/main.cpp")).unwrap();
        assert!(main.contains("oro::Game game(\"One\"") && !root.join("One/src/game").exists(), "{main}");
        init("Two", Some("simple")).unwrap();
        assert!(root.join("Two/src/game/scenes.cpp").is_file());
        init("Three", None).unwrap();
        assert!(root.join("Three/src/game/game.cpp").is_file());
        // Le paquet d'essai n'a pas d'exemple complet : refusé sans laisser de dossier.
        assert!(init("Four", Some("demo")).unwrap_err().contains("no complete example"));
        assert!(!root.join("Four").exists());
        assert!(init_project(Some(&home), Some("Five"), Some(&base), true, Some("demo")).unwrap_err().contains("no complete example"));
        assert!(!root.join("Five").exists());
        let both = ["--simple", "--template", "minimal"].map(String::from);
        assert!(cmd_init(&both).unwrap_err().contains("only one"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn init_uses_the_directory_given_by_c() {
        // A161 point 4 : `-C dossier` (même écriture que `build -C`) ; le dossier est créé s'il manque, avec ses parents.
        let root = home::tests::temp_dir("initc");
        let home = root.join("home");
        let zip = root.join("pkg.zip");
        fs::write(&zip, package(Some("0.7.0"))).unwrap();
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(zip));

        // Avec un nom : le projet est `dossier/<nom>`, parents compris ; config.mk porte le nom et la version du moteur.
        let base = root.join("jeux").join("profond");
        let base_arg = base.display().to_string();
        init_project(Some(&home), Some("MonJeu"), Some(&base_arg), false, None).unwrap();
        let proj = base.join("MonJeu");
        let cfg = fs::read_to_string(proj.join("config.mk")).unwrap();
        assert!(cfg.contains("PROJECT_NAME        ?= MonJeu"), "{cfg}");
        assert!(cfg.contains("OROSMO_VERSION := 0.7.0"), "{cfg}");
        assert!(proj.join("Makefile").is_file() && proj.join("src").is_dir());
        assert!(fs::read_to_string(proj.join("Makefile")).unwrap().starts_with(HASH_TAG));
        // Une deuxième fois : refus clair, le projet existant n'est pas touché.
        let e = init_project(Some(&home), Some("MonJeu"), Some(&base_arg), false, None).unwrap_err();
        assert!(e.contains("already exists"), "{e}");
        assert!(proj.join("config.mk").is_file());

        // Sans nom : le dossier de `-C` (ici déjà existant) est initialisé sur place, il donne son nom au projet.
        let target = root.join("jeux").join("Astro");
        fs::create_dir_all(&target).unwrap();
        init_project(Some(&home), None, Some(&target.display().to_string()), false, None).unwrap();
        let cfg = fs::read_to_string(target.join("config.mk")).unwrap();
        assert!(cfg.contains("PROJECT_NAME        ?= Astro"), "{cfg}");

        // Sans nom et dossier de `-C` absent : créé, puis initialisé.
        let fresh = root.join("jeux").join("Neuf");
        init_project(Some(&home), None, Some(&fresh.display().to_string()), false, None).unwrap();
        assert!(fresh.join("config.mk").is_file());

        // Le chemin de `-C` est un fichier : refus clair, rien de créé.
        fs::write(root.join("fichier"), b"x").unwrap();
        let e = init_project(Some(&home), Some("X"), Some(&root.join("fichier").display().to_string()), false, None).unwrap_err();
        assert!(e.contains("not a directory"), "{e}");
        assert!(!root.join("fichier").join("X").exists());

        // Nom indéducible (`/`, `..`) : refus qui donne l'option.
        let e = init_project(Some(&home), None, Some("/"), false, None).unwrap_err();
        assert!(e.contains("cannot derive a project name"), "{e}");
        let e = init_name_from_dir(Path::new("..")).unwrap_err();
        assert!(e.contains("cannot derive a project name"), "{e}");

        // Nom déduit de `-C` non valable (`"` interdit, comme pour un nom donné) : refus avant toute création.
        let bad = root.join("a\"b");
        fs::create_dir_all(&bad).unwrap();
        let e = init_project(Some(&home), None, Some(&bad.display().to_string()), false, None).unwrap_err();
        assert!(e.contains("invalid character in project name"), "{e}");
        assert!(fs::read_to_string(bad.join("config.mk")).is_err());

        // `init --vendor` sans dossier des moteurs résolu (pas d'OROSMO_HOME ni HOME) : le paquet local suffit.
        let vendored = root.join("Vendored");
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(root.join("pkg.zip")));
        init_project(None, Some("V"), Some(&vendored.display().to_string()), true, None).unwrap();
        assert!(vendored.join("V").join("orosmo").is_dir() && vendored.join("V").join("config.mk").is_file());

        // Échec vendor avec `-C` créant des parents : le premier parent absent est retiré avec le projet.
        let bad_pkg = root.join("bad.zip");
        fs::write(&bad_pkg, b"not a zip").unwrap();
        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = Some(bad_pkg));
        let deep = root.join("crees").join("Echec");
        assert!(init_project(None, None, Some(&deep.display().to_string()), true, None).is_err());
        assert!(!root.join("crees").exists(), "parents created by -C are removed on failure");
        // Un dossier de `-C` qui existait n'est pas touché (seul le projet créé dedans est retiré).
        let existing = root.join("existant");
        fs::create_dir_all(&existing).unwrap();
        assert!(init_project(Some(&home), Some("X"), Some(&existing.display().to_string()), true, None).is_err());
        assert!(existing.exists());

        LOCAL_PACKAGE.with(|p| *p.borrow_mut() = None);
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn first_missing_ancestor_finds_the_topmost_directory_that_c_create() {
        let root = home::tests::temp_dir("missing");
        let deep = root.join("a").join("b");
        assert_eq!(first_missing_ancestor(&deep).as_deref(), Some(root.join("a").as_path()));
        assert_eq!(first_missing_ancestor(&root), None, "an existing directory creates nothing");
        // Chemin relatif : la remontée s'arrête au composant vide (le dossier courant existe).
        let rel = home::tests::temp_dir("missing").file_name().unwrap().to_string_lossy().into_owned();
        assert_eq!(first_missing_ancestor(Path::new(&rel)).as_deref(), Some(Path::new(rel.as_str())));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn cd_hint_quotes_paths_with_shell_specials() {
        assert_eq!(cd_hint("MonJeu"), "MonJeu");
        assert_eq!(cd_hint("a~b-c_d.e"), "a~b-c_d.e");
        assert_eq!(cd_hint("Mes jeux/Jeu"), "'Mes jeux/Jeu'");
        assert_eq!(cd_hint("a$b"), "'a$b'");
        assert_eq!(cd_hint("it's"), "'it'\\''s'");
    }

    #[test]
    fn update_needs_an_orosmo_project() {
        let root = home::tests::temp_dir("marker");
        let other = root.join("other");
        fs::create_dir_all(&other).unwrap();
        fs::write(other.join("config.mk"), "CXXFLAGS := -O2\n").unwrap();
        assert!(!is_orosmo_project(&other));
        fs::write(other.join("Makefile"), "all:\n").unwrap();
        assert!(!is_orosmo_project(&other));

        let p1 = root.join("p1");
        fs::create_dir_all(&p1).unwrap();
        fs::write(p1.join("config.mk"), "OROSMO_VERSION := 0.6.2\n").unwrap();
        assert!(is_orosmo_project(&p1));
        let p2 = root.join("p2");
        fs::create_dir_all(&p2).unwrap();
        fs::write(p2.join("Makefile"), format!("{HASH_TAG} 0123\nall:\n")).unwrap();
        assert!(is_orosmo_project(&p2));
        let p3 = root.join("p3");
        fs::create_dir_all(p3.join("orosmo").join("make")).unwrap();
        fs::write(p3.join("orosmo").join("make").join("engine.mk"), "").unwrap();
        assert!(is_orosmo_project(&p3));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn migrate_backup_restores_files_and_forces_the_engine() {
        let dir = home::tests::temp_dir("backup");
        fs::write(dir.join("Makefile"), b"old makefile").unwrap();
        fs::write(dir.join("config.mk"), b"PROJECT_NAME ?= g\n").unwrap();
        let b = ProjectBackup::take(&dir, &MIGRATED_FILES).unwrap();
        fs::write(dir.join("Makefile"), b"new").unwrap();
        fs::write(dir.join("config.mk"), b"OROSMO_VERSION := 0.6.2\n").unwrap();
        fs::write(dir.join("config.local.mk"), b"# created").unwrap();
        assert!(b.restore().is_empty());
        assert_eq!(fs::read(dir.join("Makefile")).unwrap(), b"old makefile");
        assert_eq!(fs::read(dir.join("config.mk")).unwrap(), b"PROJECT_NAME ?= g\n");
        assert!(!dir.join("config.local.mk").exists() && !dir.join(".gitignore").exists());

        let [e, mk] = engine_override(Path::new("/h/engines/0.6.2"));
        assert_eq!((e.as_str(), mk.as_str()), ("ENGINE_DIR=/h/engines/0.6.2", "_ENGINE_MK=/h/engines/0.6.2/make/engine.mk"));
        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn replace_binary_does_not_write_through_a_planted_link() {
        let dir = home::tests::temp_dir("replace");
        let outside = dir.join("personal.txt");
        fs::write(&outside, b"precious").unwrap();
        let dest = dir.join("orosmo");
        fs::write(&dest, b"old tool").unwrap();
        std::os::unix::fs::symlink(&outside, dir.join("orosmo.new")).unwrap();
        replace_binary(&dest, b"new tool").unwrap();
        assert_eq!(fs::read(&outside).unwrap(), b"precious");
        assert_eq!(fs::read(&dest).unwrap(), b"new tool");
        assert!(!dir.join("orosmo.new").exists());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn migrate_disables_an_engine_dir_pointing_to_the_vendored_engine() {
        let dir = home::tests::temp_dir("vendordir");
        fs::create_dir_all(dir.join("orosmo")).unwrap();
        fs::write(dir.join("config.local.mk"), "ENGINE_DIR := orosmo/\n_ENGINE_MK := orosmo/make/engine.mk\nCXX := g++-14\n").unwrap();
        let abs = format!(
            "ENGINE_DIR ?= {}\nENGINE_DIR := /opt/other\n_ENGINE_MK := {}\n_ENGINE_MK ?= /opt/other/make/engine.mk\n",
            dir.join("orosmo").display(),
            dir.join("orosmo").join("make").join("engine.mk").display()
        );
        fs::write(dir.join("config.mk"), &abs).unwrap();
        disable_vendored_engine_dir(&dir).unwrap();
        let local = fs::read_to_string(dir.join("config.local.mk")).unwrap();
        assert_eq!(project::read_var(&local, "ENGINE_DIR"), None);
        assert_eq!(project::read_var(&local, "_ENGINE_MK"), None);
        assert_eq!(project::read_var(&local, "CXX").as_deref(), Some("g++-14"));
        let cfg = fs::read_to_string(dir.join("config.mk")).unwrap();
        assert!(cfg.lines().next().unwrap().starts_with("# ENGINE_DIR ?="));
        assert_eq!(project::read_var(&cfg, "ENGINE_DIR").as_deref(), Some("/opt/other"), "another engine is kept");
        // `_ENGINE_MK` absolu vers orosmo/ : désactivé ; vers un autre SDK : gardé.
        assert_eq!(project::read_var(&cfg, "_ENGINE_MK").as_deref(), Some("/opt/other/make/engine.mk"));
        let _ = fs::remove_dir_all(&dir);
    }
}
