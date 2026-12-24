//! Modèles de départ d'`orosmo init --template <nom>` (MOD-09).
//!
//! Ceux de l'outil (`BUILTIN`), et ceux de l'utilisateur : `orosmo template add <nom> [projet]` copie un projet dans
//! `$OROSMO_HOME/templates/<nom>/`, sans ce que la compilation produit. `$OROSMO_HOME/templates/default` nomme le modèle pris
//! quand `--template` manque ; sans ce fichier, `starter`.

use std::fs;
use std::path::{Path, PathBuf};

use crate::home::orosmo_home;
use crate::{is_orosmo_project, is_text_file, manifest, project, render};

pub const STARTER: &str = "starter";
pub const SIMPLE: &str = "simple";
const DEFAULT_FILE: &str = "default";
const USAGE: &str = "usage: orosmo template list | add <name> [project] [--force] | remove <name> | set-default <name>";

pub const BUILTIN: [(&str, &str); 4] = [
    ("minimal", "one scene in one file"),
    (STARTER, "window, renderer and game logic reloaded while the program runs"),
    (SIMPLE, "scenes with the simple API, one file each, reloaded while the game runs"),
    ("demo", "complete game: menu, scenes, settings, sounds, objects in files (examples/complet of the engine)"),
];

/// Ce qu'un projet ne transmet pas à son modèle : sorties de compilation, moteur copié, réglages de la machine
/// (`.gitignore` du gabarit). À la racine du projet seulement.
const NOT_COPIED: [&str; 12] = [
    "bin", "obj", "build", "Generated", "logs", "orosmo", "orosmo.old", "vcpkg_installed", "config.local.mk", "compile_commands.json",
    "orosmo.exe", "imgui.ini",
];

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Template {
    /// Sources embarquées dans l'outil ; Makefile, `config.mk` et `.gitignore` sont ceux de l'outil.
    Embedded(&'static [u8]),
    /// Exemple complet, pris dans le moteur du projet : il correspond ainsi toujours à sa version.
    Demo,
    /// Projet enregistré par l'utilisateur, copié en entier.
    User(PathBuf),
}

fn templates_dir(home: &Path) -> PathBuf {
    home.join("templates")
}

fn is_builtin(name: &str) -> bool {
    BUILTIN.iter().any(|(n, _)| *n == name)
}

fn user_templates(home: &Path) -> Vec<String> {
    let mut out: Vec<String> = fs::read_dir(templates_dir(home))
        .into_iter()
        .flatten()
        .flatten()
        .filter(|e| e.path().is_dir())
        .filter_map(|e| e.file_name().to_str().map(str::to_string))
        .filter(|n| manifest::valid_name(n).is_ok())
        .collect();
    out.sort();
    out
}

/// Nom du modèle par défaut (`starter` si l'utilisateur n'a rien choisi).
fn default_name(home: Option<&Path>) -> String {
    home.and_then(|h| fs::read_to_string(templates_dir(h).join(DEFAULT_FILE)).ok())
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| STARTER.to_string())
}

/// Modèle nommé, ou celui par défaut sans nom. `embedded` : archives des modèles de l'outil.
pub fn resolve(home: Option<&Path>, given: Option<&str>, embedded: impl Fn(&str) -> &'static [u8]) -> Result<(String, Template), String> {
    let name = given.map_or_else(|| default_name(home), str::to_string);
    if name == "demo" {
        return Ok((name, Template::Demo));
    }
    if is_builtin(&name) {
        let zip = embedded(&name);
        return Ok((name, Template::Embedded(zip)));
    }
    let known = || {
        let mut names: Vec<String> = BUILTIN.iter().map(|(n, _)| n.to_string()).collect();
        names.extend(home.map(user_templates).unwrap_or_default());
        names.join(", ")
    };
    match home.map(|h| templates_dir(h).join(&name)).filter(|d| manifest::valid_name(&name).is_ok() && d.is_dir()) {
        Some(dir) => Ok((name, Template::User(dir))),
        None if given.is_none() => Err(format!("the default template \"{name}\" no longer exists: choose another (`orosmo template set-default {STARTER}`)")),
        None => Err(format!("unknown template \"{name}\" (available: {})", known())),
    }
}

/// Version du moteur du projet enregistré : le nouveau projet la garde, puisqu'il se construit avec elle.
pub fn engine_version(dir: &Path) -> Option<String> {
    project::read_orosmo_version(&fs::read_to_string(dir.join("config.mk")).ok()?)
}

/// Fichiers d'un projet à copier : tous, sauf `NOT_COPIED` et les dossiers cachés de sa racine (.git, .vscode, .cache…).
fn files_to_copy(project: &Path) -> Result<Vec<PathBuf>, String> {
    files_under(project, |name, is_dir| NOT_COPIED.contains(&name) || (is_dir && name.starts_with('.')))
}

/// Fichiers sous `root` (chemins relatifs), triés, sauf ce que `skip(nom, dossier)` écarte à sa racine et tout `.git`
/// (sous-module). Un lien symbolique est refusé : sa cible n'irait pas avec la copie.
fn files_under(root: &Path, skip: impl Fn(&str, bool) -> bool) -> Result<Vec<PathBuf>, String> {
    let mut out = Vec::new();
    let mut todo = vec![PathBuf::new()];
    while let Some(dir) = todo.pop() {
        let at_root = dir.as_os_str().is_empty();
        let full = root.join(&dir);
        for entry in fs::read_dir(&full).map_err(|e| format!("cannot read {}: {e}", full.display()))? {
            let entry = entry.map_err(|e| format!("cannot read {}: {e}", full.display()))?;
            let name = entry.file_name().to_string_lossy().into_owned();
            let kind = entry.file_type().map_err(|e| format!("cannot read {}: {e}", entry.path().display()))?;
            if name == ".git" || (at_root && skip(&name, kind.is_dir())) {
                continue;
            }
            let rel = dir.join(entry.file_name());
            if kind.is_symlink() {
                return Err(format!("{}: symbolic links cannot go into a template", rel.display()));
            }
            if kind.is_dir() { todo.push(rel) } else { out.push(rel) }
        }
    }
    out.sort();
    Ok(out)
}

/// Écrit `dest` : le fichier d'un moteur installé peut être en lecture seule, la copie doit rester modifiable.
fn write_file(dest: &Path, data: &[u8], source: &Path) -> Result<(), String> {
    let failed = |e: std::io::Error| format!("failed to write {}: {e}", dest.display());
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent).map_err(failed)?;
    }
    fs::write(dest, data).map_err(failed)?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        if fs::metadata(source).is_ok_and(|m| m.permissions().mode() & 0o111 != 0) {
            fs::set_permissions(dest, fs::Permissions::from_mode(0o755)).map_err(failed)?;
        }
    }
    #[cfg(not(unix))]
    let _ = source;
    Ok(())
}

fn read_file(path: &Path) -> Result<Vec<u8>, String> {
    fs::read(path).map_err(|e| format!("cannot read {}: {e}", path.display()))
}

/// Fichiers qu'un modèle écrit dans un projet : (destination relative, source).
type Plan = Vec<(PathBuf, PathBuf)>;

/// Refuse d'écraser : `init` sur place, dans un dossier qui a déjà un de ces fichiers, n'écrit rien.
fn refuse_overwrite(plan: &Plan, dir: &Path) -> Result<(), String> {
    match plan.iter().find(|(rel, _)| dir.join(rel).exists()) {
        Some((rel, _)) => Err(format!("{} already exists: this template would overwrite it (nothing was written)", dir.join(rel).display())),
        None => Ok(()),
    }
}

fn demo_plan(engine: &Path) -> Result<Plan, String> {
    let example = engine.join("examples").join("complet");
    if !example.join("src").is_dir() {
        return Err(format!("this engine has no complete example ({})", example.display()));
    }
    let mut plan = Plan::new();
    // Le res/ d'un projet remplace celui du moteur : on y met d'abord la police et les thèmes du moteur.
    // Le README de l'exemple parle du dépôt du moteur : seuls ces dossiers vont dans le projet.
    for (from, to) in [(engine.join("res"), "res"), (example.join("res"), "res"), (example.join("assets"), "assets"), (example.join("src"), "src")] {
        for rel in files_under(&from, |_, _| false)? {
            let dest = Path::new(to).join(&rel);
            plan.retain(|(d, _)| *d != dest);
            plan.push((dest, from.join(rel)));
        }
    }
    Ok(plan)
}

/// Le moteur `engine` a l'exemple complet.
pub fn check_demo(engine: &Path) -> Result<(), String> {
    demo_plan(engine).map(|_| ())
}

/// Copie l'exemple complet du moteur `engine` dans `dir`.
pub fn create_demo(engine: &Path, dir: &Path) -> Result<(), String> {
    let plan = demo_plan(engine)?;
    refuse_overwrite(&plan, dir)?;
    for (rel, source) in &plan {
        write_file(&dir.join(rel), &read_file(source)?, source)?;
    }
    println!("  [ok] src/, assets/, res/ ({} files)", plan.len());
    Ok(())
}

/// Copie le modèle de l'utilisateur dans `dir`, avec le nom du projet et la version du moteur dans `config.mk`. Un texte qui
/// contient `{{PROJECT_NAME}}` est rempli, comme dans les modèles de l'outil.
pub fn create_from_user(template: &Path, dir: &Path, name: &str, version: &str) -> Result<(), String> {
    let plan: Plan = files_to_copy(template)?.into_iter().map(|rel| (rel.clone(), template.join(rel))).collect();
    refuse_overwrite(&plan, dir)?;
    for (rel, source) in &plan {
        let mut data = read_file(source)?;
        if rel == Path::new("config.mk") {
            let text = String::from_utf8(data).map_err(|_| format!("{} is not UTF-8 text", source.display()))?;
            let text = render(&project::set_orosmo_version(&text, version), name);
            let text = project::set_var(&text, "PROJECT_NAME", name);
            data = project::set_existing_var(&text, "PACKAGE", &name.to_lowercase().replace(' ', "-")).into_bytes();
        } else if is_text_file(&rel.to_string_lossy()) && let Ok(text) = std::str::from_utf8(&data) && text.contains("{{") {
            data = render(text, name).into_bytes();
        }
        write_file(&dir.join(rel), &data, source)?;
    }
    println!("  [ok] {} files", plan.len());
    Ok(())
}

pub fn cmd_template(args: &[String]) -> Result<(), String> {
    let mut args = args.to_vec();
    let force = crate::take_flag(&mut args, "--force");
    crate::reject_unknown_options(&args, "template")?;
    let words: Vec<&str> = args.iter().map(String::as_str).collect();
    let home = orosmo_home()?;
    match words.as_slice() {
        ["list"] => {
            print!("{}", listing(&home));
            Ok(())
        }
        ["add", name] => add(&home, name, Path::new("."), force),
        ["add", name, dir] => add(&home, name, Path::new(dir), force),
        ["remove", name] => remove(&home, name),
        ["set-default", name] => set_default(&home, name),
        _ => Err(USAGE.to_string()),
    }
}

fn listing(home: &Path) -> String {
    let default = default_name(Some(home));
    let user = user_templates(home);
    let mut out = String::new();
    let lines = BUILTIN.iter().map(|(n, d)| (n.to_string(), d.to_string()));
    for (name, about) in lines.chain(user.iter().map(|n| (n.clone(), format!("yours ({})", templates_dir(home).join(n).display())))) {
        out += &format!("{} {name:<16} {about}\n", if name == default { '*' } else { ' ' });
    }
    if !is_builtin(&default) && !user.contains(&default) {
        out += &format!("the default template \"{default}\" no longer exists\n");
    }
    out + "* : used by `orosmo init` without --template\n"
}

fn check_user_name(name: &str) -> Result<(), String> {
    if is_builtin(name) || name == DEFAULT_FILE {
        return Err(format!("\"{name}\" is a name of the tool: choose another"));
    }
    manifest::valid_name(name)
}

fn add(home: &Path, name: &str, project: &Path, force: bool) -> Result<(), String> {
    check_user_name(name)?;
    if !is_orosmo_project(project) || !project.join("Makefile").is_file() || !project.join("config.mk").is_file() {
        return Err(format!("{} is not an Orosmo project (Makefile and config.mk of `orosmo init`)", project.display()));
    }
    let dest = templates_dir(home).join(name);
    if dest.exists() && !force {
        return Err(format!("the template \"{name}\" already exists (--force replaces it)"));
    }
    let files = files_to_copy(project)?;
    // Copie complète à côté, puis renommage : un échec garde l'ancien modèle.
    let tmp = templates_dir(home).join(format!(".tmp-{name}-{}", std::process::id()));
    let copied = files.iter().try_for_each(|rel| {
        let source = project.join(rel);
        write_file(&tmp.join(rel), &read_file(&source)?, &source)
    });
    if let Err(e) = copied.and_then(|()| replace_dir(&tmp, &dest)) {
        let _ = fs::remove_dir_all(&tmp);
        return Err(e);
    }
    println!("Template \"{name}\" saved ({} files in {})", files.len(), dest.display());
    println!("  orosmo init <project> --template {name}");
    println!("  orosmo template set-default {name}   # used without --template");
    Ok(())
}

/// Met `new` à la place de `dest`. L'ancien est mis de côté et n'est effacé qu'après : un échec le remet.
fn replace_dir(new: &Path, dest: &Path) -> Result<(), String> {
    let old = new.with_extension("old");
    let had_old = dest.exists();
    if had_old {
        fs::rename(dest, &old).map_err(|e| format!("failed to replace {}: {e}", dest.display()))?;
    }
    if let Err(e) = fs::rename(new, dest) {
        let kept = if had_old { fs::rename(&old, dest) } else { Ok(()) };
        let lost = kept.err().map(|e| format!("; the previous one is in {} ({e})", old.display())).unwrap_or_default();
        return Err(format!("failed to create {}: {e}{lost}", dest.display()));
    }
    if had_old {
        let _ = fs::remove_dir_all(&old);
    }
    Ok(())
}

fn remove(home: &Path, name: &str) -> Result<(), String> {
    check_user_name(name)?;
    let dir = templates_dir(home).join(name);
    if !dir.is_dir() {
        return Err(format!("no template \"{name}\" in {}", templates_dir(home).display()));
    }
    fs::remove_dir_all(&dir).map_err(|e| format!("failed to remove {}: {e}", dir.display()))?;
    println!("Template \"{name}\" removed");
    if default_name(Some(home)) == name {
        set_default(home, STARTER)?;
    }
    Ok(())
}

fn set_default(home: &Path, name: &str) -> Result<(), String> {
    if !is_builtin(name) && !user_templates(home).iter().any(|n| n == name) {
        return Err(format!("unknown template \"{name}\" (see `orosmo template list`)"));
    }
    let dir = templates_dir(home);
    fs::create_dir_all(&dir).map_err(|e| format!("failed to create {}: {e}", dir.display()))?;
    let file = dir.join(DEFAULT_FILE);
    fs::write(&file, format!("{name}\n")).map_err(|e| format!("failed to write {}: {e}", file.display()))?;
    println!("`orosmo init` now starts from \"{name}\"");
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::home::tests::temp_dir;

    fn write(root: &Path, rel: &str, text: &str) {
        let p = root.join(rel);
        fs::create_dir_all(p.parent().unwrap()).unwrap();
        fs::write(p, text).unwrap();
    }
    fn read(root: &Path, rel: &str) -> String {
        fs::read_to_string(root.join(rel)).unwrap_or_else(|e| panic!("{rel}: {e}"))
    }
    fn embedded(name: &str) -> &'static [u8] {
        if name == STARTER { b"starter" } else { b"other" }
    }

    /// Projet tel qu'`orosmo init` puis une compilation le laissent.
    fn project(root: &Path) -> PathBuf {
        let p = root.join("MyGame");
        write(&p, "config.mk", "OROSMO_VERSION := 0.9.0\nPROJECT_NAME        ?= MyGame # title\nPACKAGE            ?= mygame\nEXTRA_LDLIBS   ?= -lfmt\n");
        for (f, text) in [
            ("Makefile", "# @engine-template-hash: 1\nall:\n"), (".gitignore", "bin/\n"), ("src/main.cpp", "// {{PROJECT_NAME}} MyGame\n"),
            ("src/build/keep.cpp", "x"), ("assets/a.png", "{{PROJECT_NAME}}"), ("bin/debug/main", "x"), ("obj/a.o", "x"),
            (".git/config", "x"), (".vscode/s.json", "x"), ("lib/sub/.git", "x"), ("config.local.mk", "x"), ("orosmo/VERSION", "x"),
        ] {
            write(&p, f, text);
        }
        p
    }

    #[test]
    fn a_saved_project_gives_new_projects() {
        let root = temp_dir("template-user");
        let (home, source) = (root.join("home"), project(&root));
        add(&home, "mine", &source, false).unwrap();
        // Sources et réglages seulement ; `build` n'est écarté qu'à la racine.
        let saved = files_to_copy(&home.join("templates/mine")).unwrap();
        let names: Vec<String> = saved.iter().map(|p| p.to_string_lossy().replace('\\', "/")).collect();
        assert_eq!(names, [".gitignore", "Makefile", "assets/a.png", "config.mk", "src/build/keep.cpp", "src/main.cpp"]);

        let (name, template) = resolve(Some(&home), Some("mine"), embedded).unwrap();
        assert_eq!((name.as_str(), &template), ("mine", &Template::User(home.join("templates/mine"))));
        assert_eq!(engine_version(&home.join("templates/mine")).as_deref(), Some("0.9.0"));
        let new = root.join("Next Game");
        create_from_user(&home.join("templates/mine"), &new, "Next Game", "0.10.0").unwrap();
        assert_eq!(read(&new, "config.mk"), "OROSMO_VERSION := 0.10.0\nPROJECT_NAME        ?= Next Game\nPACKAGE            ?= next-game\nEXTRA_LDLIBS   ?= -lfmt\n");
        assert_eq!(read(&new, "src/main.cpp"), "// Next Game MyGame\n"); // seul le repère est rempli
        assert_eq!(read(&new, "assets/a.png"), "{{PROJECT_NAME}}"); // pas un texte
        assert_eq!(read(&new, "Makefile"), read(&source, "Makefile")); // `orosmo update` le suit toujours

        // Jamais par-dessus des fichiers existants, et rien n'est écrit alors.
        let used = root.join("used");
        write(&used, "src/main.cpp", "mine");
        assert!(create_from_user(&home.join("templates/mine"), &used, "used", "0.10.0").unwrap_err().contains("main.cpp"));
        assert!(!used.join("config.mk").exists() && read(&used, "src/main.cpp") == "mine");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn names_defaults_and_errors() {
        let root = temp_dir("template-names");
        let (home, source) = (root.join("home"), project(&root));
        let named = |n: Option<&str>| resolve(Some(&home), n, embedded).map(|(n, _)| n);
        assert_eq!(resolve(None, None, embedded), Ok((STARTER.to_string(), Template::Embedded(b"starter"))));
        assert_eq!(resolve(None, Some("demo"), embedded), Ok(("demo".to_string(), Template::Demo)));
        let e = named(Some("nope")).unwrap_err();
        assert!(e.contains("minimal, starter, simple, demo"), "{e}");
        assert!(named(Some("../engines")).is_err());

        for bad in ["starter", "default", "My", "../x"] {
            assert!(add(&home, bad, &source, false).is_err(), "{bad}");
        }
        assert!(add(&home, "mine", &root, false).unwrap_err().contains("not an Orosmo project"));
        add(&home, "mine", &source, false).unwrap();
        assert!(add(&home, "mine", &source, false).unwrap_err().contains("--force"));
        write(&source, "src/new.cpp", "x");
        add(&home, "mine", &source, true).unwrap();
        assert!(home.join("templates/mine/src/new.cpp").is_file());
        // Un remplacement qui échoue garde l'ancien, et rien ne traîne.
        assert!(replace_dir(&home.join("absent"), &home.join("templates/mine")).is_err());
        assert!(home.join("templates/mine/src/new.cpp").is_file());
        assert_eq!(fs::read_dir(home.join("templates")).unwrap().count(), 1);
        assert!(named(Some("nope")).unwrap_err().contains("demo, mine"));

        // Défaut : choisi, montré, puis remis à `starter` quand son modèle est retiré.
        assert!(set_default(&home, "nope").is_err());
        set_default(&home, "mine").unwrap();
        assert_eq!(named(None).as_deref(), Ok("mine"));
        assert!(listing(&home).contains("* mine") && listing(&home).contains("  starter"));
        remove(&home, "mine").unwrap();
        assert_eq!(named(None).as_deref(), Ok(STARTER));
        assert!(remove(&home, "mine").is_err() && remove(&home, "starter").is_err());
        // Dossier effacé à la main : une erreur claire, pas un autre modèle en silence.
        add(&home, "mine", &source, false).unwrap();
        set_default(&home, "mine").unwrap();
        fs::remove_dir_all(home.join("templates/mine")).unwrap();
        assert!(named(None).unwrap_err().contains("set-default starter"));
        assert!(listing(&home).contains("\"mine\" no longer exists"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn the_demo_comes_from_the_engine() {
        let root = temp_dir("template-demo");
        let engine = root.join("engine");
        assert!(check_demo(&engine).unwrap_err().contains("no complete example"));
        for (f, text) in [
            ("res/fonts/a.ttf", "font"), ("res/themes/dark.json", "engine"), ("examples/complet/res/themes/dark.json", "example"),
            ("examples/complet/res/sons/a.ogg", "ogg"), ("examples/complet/src/main.cpp", "main"), ("examples/complet/assets/b.json", "{}"),
            ("examples/complet/README.md", "make exemple"), ("examples/complet/src/build/c.cpp", "c"),
        ] {
            write(&engine, f, text);
        }
        // Un moteur installé est en lecture seule ; le projet ne l'est pas.
        let theme = engine.join("examples/complet/res/themes/dark.json");
        let mut rights = fs::metadata(&theme).unwrap().permissions();
        rights.set_readonly(true);
        fs::set_permissions(&theme, rights.clone()).unwrap();
        // Sur place, dans un dépôt qui a déjà son README.
        let dir = root.join("game");
        write(&dir, "README.md", "mine");
        create_demo(&engine, &dir).unwrap();
        assert_eq!((read(&dir, "README.md").as_str(), read(&dir, "src/build/c.cpp").as_str()), ("mine", "c"));
        assert_eq!((read(&dir, "res/fonts/a.ttf").as_str(), read(&dir, "res/themes/dark.json").as_str()), ("font", "example"));
        assert_eq!((read(&dir, "src/main.cpp").as_str(), read(&dir, "assets/b.json").as_str()), ("main", "{}"));
        assert!(!fs::metadata(dir.join("res/themes/dark.json")).unwrap().permissions().readonly());
        #[allow(clippy::permissions_set_readonly_false)]
        rights.set_readonly(false);
        fs::set_permissions(&theme, rights).unwrap();
        fs::remove_dir_all(&root).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn a_symbolic_link_is_refused() {
        let root = temp_dir("template-link");
        let source = project(&root);
        std::os::unix::fs::symlink("/etc/hostname", source.join("src/link")).unwrap();
        assert!(add(&root.join("home"), "mine", &source, false).unwrap_err().contains("symbolic links"));
        assert!(!root.join("home/templates/mine").exists());
        fs::remove_dir_all(&root).unwrap();
    }
}
