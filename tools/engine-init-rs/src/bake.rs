//! `orosmo bake` (M10 L7b) : construit le jeu (debug, comme `orosmo run`), lui demande ses scènes (`--list-scenes`), puis le
//! lance une fois par scène avec `--bake-scene <scène> --headless` : chaque scène qui déclare un fichier d'éclairage précalculé
//! (`Scene::bakedLighting`) est cuite dans ce fichier, relatif au dossier `assets/` du projet. L'outil ne contient aucun code de
//! rendu : le jeu cuit lui-même, l'outil le lance et lit ses marqueurs sur la sortie standard (variable `ORS_PROGRESS=1`) :
//!
//! - `@@ors scene <nom>` : une scène du jeu (`--list-scenes`) ;
//! - `@@ors baked <ms> <chemin absolu>` : un fichier écrit (un par fichier : plusieurs par scène possibles, G1002) ;
//! - `@@ors bake-none <nom>` : la scène ne déclare aucun fichier.

use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::time::Instant;

use crate::makerun::{self, Output};

#[derive(Debug, PartialEq, Eq)]
pub struct BakeOptions {
    /// Scènes nommées (dans l'ordre, sans doublon) ; vide : toutes celles du jeu.
    pub scenes: Vec<String>,
    /// `low`, `medium` ou `high` (`--bake-quality` du jeu) ; None : celle du jeu (medium).
    pub quality: Option<String>,
    /// `vulkan`, `opengl` ou `metal` (`--api` du jeu) ; None : celle du jeu (Vulkan, repli OpenGL).
    pub api: Option<String>,
    /// M10 bis L14 : `cpu`, `gpu` ou `auto` (`--lightmapper` du jeu) ; None : celui du jeu (CPU par défaut).
    pub lightmapper: Option<String>,
    pub dir: PathBuf,
}

pub fn parse_options(args: &[String]) -> Result<BakeOptions, String> {
    let mut o = BakeOptions { scenes: Vec::new(), quality: None, api: None, lightmapper: None, dir: PathBuf::from(".") };
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--quality" => {
                let q = it.next().ok_or("--quality expects low, medium or high")?;
                if !matches!(q.as_str(), "low" | "medium" | "high") {
                    return Err(format!("invalid value for --quality (low, medium or high): {q}"));
                }
                o.quality = Some(q.clone());
            }
            "--api" => {
                let api = it.next().ok_or("--api expects vulkan or opengl")?;
                if !matches!(api.as_str(), "vulkan" | "opengl" | "metal") {
                    return Err(format!("invalid value for --api (vulkan or opengl): {api}"));
                }
                o.api = Some(api.clone());
            }
            "--lightmapper" => {
                let l = it.next().ok_or("--lightmapper expects cpu, gpu or auto")?;
                if !matches!(l.as_str(), "cpu" | "gpu" | "auto") {
                    return Err(format!("invalid value for --lightmapper (cpu, gpu or auto): {l}"));
                }
                o.lightmapper = Some(l.clone());
            }
            "-C" => o.dir = PathBuf::from(it.next().ok_or("-C expects a project directory")?),
            other if other.starts_with('-') => return Err(format!("unknown argument for bake: {other}")),
            scene => {
                if !o.scenes.iter().any(|s| s == scene) {
                    o.scenes.push(scene.to_string());
                }
            }
        }
    }
    if !o.dir.join("Makefile").is_file() {
        return Err(format!("no Makefile in '{}': not an Orosmo project directory", o.dir.display()));
    }
    Ok(o)
}

#[derive(Debug, PartialEq, Eq)]
pub enum Marker {
    Scene(String),
    Baked { ms: u64, file: PathBuf },
    NoFile(String),
}

pub fn parse_marker(raw: &str) -> Option<Marker> {
    let rest = raw.trim_end_matches(['\r', '\n']).strip_prefix("@@ors ")?;
    let (kind, value) = rest.split_once(' ')?;
    match kind {
        "scene" if !value.is_empty() => Some(Marker::Scene(value.to_string())),
        "bake-none" if !value.is_empty() => Some(Marker::NoFile(value.to_string())),
        "baked" => {
            let (ms, file) = value.split_once(' ')?;
            let ms = ms.parse().ok()?;
            (!file.is_empty()).then(|| Marker::Baked { ms, file: PathBuf::from(file) })
        }
        _ => None,
    }
}

/// Ce qu'a donné le lancement du jeu pour une scène.
#[derive(Debug, PartialEq, Eq)]
pub enum Outcome {
    /// Code 0 et au moins un fichier annoncé : (durée de la cuisson en ms, fichier).
    Baked(Vec<(u64, PathBuf)>),
    /// La scène ne déclare aucun fichier.
    NoFile,
    /// Tout le reste (code non nul, aucun fichier annoncé) : code de sortie (-1 : tué par un signal).
    Failed(i32),
}

pub fn classify(code: i32, markers: &[Marker]) -> Outcome {
    if markers.iter().any(|m| matches!(m, Marker::NoFile(_))) {
        return Outcome::NoFile;
    }
    let files: Vec<(u64, PathBuf)> = markers
        .iter()
        .filter_map(|m| match m {
            Marker::Baked { ms, file } => Some((*ms, file.clone())),
            _ => None,
        })
        .collect();
    if code == 0 && !files.is_empty() { Outcome::Baked(files) } else { Outcome::Failed(if code == 0 { 1 } else { code }) }
}

struct GameRun {
    code: i32,
    markers: Vec<Marker>,
    /// Les lignes qui ne sont pas des marqueurs (journal, erreurs), sortie d'erreur à la fin.
    text: Vec<String>,
}

fn run_game(bin: &Path, dir: &Path, args: &[String]) -> Result<GameRun, String> {
    let out = Command::new(bin)
        .args(args)
        .current_dir(dir)
        .env("ORS_PROGRESS", "1")
        .stdin(Stdio::null())
        .output()
        .map_err(|e| format!("failed to start {}: {e}", bin.display()))?;
    let mut markers = Vec::new();
    let mut text = Vec::new();
    for line in String::from_utf8_lossy(&out.stdout).lines().chain(String::from_utf8_lossy(&out.stderr).lines()) {
        match parse_marker(line) {
            Some(m) => markers.push(m),
            None if !line.trim().is_empty() => text.push(line.to_string()),
            None => {}
        }
    }
    Ok(GameRun { code: out.status.code().unwrap_or(-1), markers, text })
}

fn game_args(o: &BakeOptions, first: &[&str]) -> Vec<String> {
    let mut a: Vec<String> = first.iter().map(|s| s.to_string()).collect();
    a.push("--headless".to_string());
    if let Some(api) = &o.api {
        a.extend(["--api".to_string(), api.clone()]);
    }
    a
}

/// Chemin montré : relatif au projet quand le fichier y est.
fn shown(file: &Path, dir: &Path) -> String {
    let project = std::path::absolute(dir).ok().and_then(|d| d.canonicalize().ok());
    let full = file.canonicalize().unwrap_or_else(|_| file.to_path_buf());
    match project.as_deref().and_then(|p| full.strip_prefix(p).ok()) {
        Some(rel) => rel.display().to_string(),
        None => file.display().to_string(),
    }
}

fn tail(text: &[String], lines: usize) -> String {
    text[text.len().saturating_sub(lines)..].iter().map(|l| format!("      | {l}\n")).collect()
}

/// `orosmo bake [scène…] [--quality low|medium|high] [--api vulkan|opengl] [--lightmapper cpu|gpu|auto] [-C dir]`. Code 0 : tout est cuit, ou rien à cuire ;
/// code de make si le jeu ne se construit pas ; 1 si une scène échoue.
pub fn cmd_bake(args: &[String], program: &dyn Fn(&Path) -> PathBuf) -> Result<i32, String> {
    let o = parse_options(args)?;
    let started = Instant::now();
    let code = makerun::run_make(&o.dir, &crate::make_goals("debug"), Output::Human)?;
    if code != 0 {
        eprintln!("bake: the game did not build (make exit code {code}): nothing baked");
        return Ok(code);
    }
    let bin = program(&o.dir);
    if !bin.is_file() {
        return Err(format!("built program not found: {}", bin.display()));
    }

    let listed = run_game(&bin, &o.dir, &game_args(&o, &["--list-scenes"]))?;
    let all: Vec<String> = listed
        .markers
        .iter()
        .filter_map(|m| match m {
            Marker::Scene(s) => Some(s.clone()),
            _ => None,
        })
        .collect();
    if listed.code != 0 || all.is_empty() {
        return Err(format!(
            "bake: the game did not list its scenes (exit code {}): orosmo bake needs a game of the simple API (oro::Game, \
             addScene)\n{}",
            listed.code,
            tail(&listed.text, 15)
        ));
    }
    let unknown: Vec<&str> = o.scenes.iter().filter(|s| !all.contains(s)).map(String::as_str).collect();
    if !unknown.is_empty() {
        return Err(format!("bake: no scene named {} (the scenes of the game: {})", unknown.join(", "), all.join(", ")));
    }
    let named = !o.scenes.is_empty();
    let targets = if named { o.scenes.clone() } else { all.clone() };
    let width = targets.iter().map(String::len).max().unwrap_or(0);

    println!(
        "bake: {} scene(s) to look at{}{}",
        targets.len(),
        o.quality.as_deref().map(|q| format!(", quality {q}")).unwrap_or_default(),
        o.lightmapper.as_deref().map(|l| format!(", lightmapper {l}")).unwrap_or_default()
    );
    let (mut baked, mut failed) = (0usize, 0usize);
    let mut without = Vec::new();
    for scene in &targets {
        let mut args = game_args(&o, &["--bake-scene", scene]);
        if let Some(q) = &o.quality {
            args.extend(["--bake-quality".to_string(), q.clone()]);
        }
        if let Some(l) = &o.lightmapper {
            args.extend(["--lightmapper".to_string(), l.clone()]);
        }
        let run_started = Instant::now();
        let run = run_game(&bin, &o.dir, &args)?;
        let seconds = run_started.elapsed().as_secs_f64();
        match classify(run.code, &run.markers) {
            Outcome::Baked(files) => {
                baked += 1;
                for (ms, file) in files {
                    println!("  baked   {scene:<width$}  {}  ({:.1} s bake, {seconds:.1} s in all)", shown(&file, &o.dir), ms as f64 / 1000.0);
                }
            }
            Outcome::NoFile if !named => {
                println!("  skip    {scene:<width$}  no baked lighting file");
                without.push(scene.clone());
            }
            Outcome::NoFile => {
                failed += 1;
                println!("  FAILED  {scene:<width$}  declares no baked lighting file (Scene::bakedLighting)");
            }
            Outcome::Failed(code) => {
                failed += 1;
                println!("  FAILED  {scene:<width$}  exit code {code}, {seconds:.1} s; last lines of its output:\n{}", tail(&run.text, 15));
            }
        }
    }
    let total = started.elapsed().as_secs_f64();
    if baked == 0 && failed == 0 {
        println!("bake: nothing to bake: no scene declares a baked lighting file (Scene::bakedLighting), {total:.1} s");
        return Ok(0);
    }
    println!("bake: {baked} scene(s) baked, {} without a file, {failed} failed, {total:.1} s", without.len());
    Ok(if failed > 0 { 1 } else { 0 })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn project(name: &str, makefile: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("orosmo_bake_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("Makefile"), makefile).unwrap();
        dir
    }

    fn args(dir: &Path, a: &[&str]) -> Vec<String> {
        a.iter().map(|s| s.to_string()).chain(["-C".to_string(), dir.display().to_string()]).collect()
    }

    #[test]
    fn options() {
        let dir = project("options", "debug:\n");
        let o = parse_options(&args(&dir, &["salle", "--quality", "high", "couloir", "salle", "--api", "opengl"])).unwrap();
        assert_eq!(o.scenes, ["salle", "couloir"]); // ordre gardé, doublon retiré
        assert_eq!((o.quality.as_deref(), o.api.as_deref()), (Some("high"), Some("opengl")));
        let none = parse_options(&args(&dir, &[])).unwrap();
        assert!(none.scenes.is_empty() && none.quality.is_none() && none.api.is_none() && none.lightmapper.is_none());
        // M10 bis L14 : --lightmapper cpu|gpu|auto.
        for l in ["cpu", "gpu", "auto"] {
            assert_eq!(parse_options(&args(&dir, &["--lightmapper", l])).unwrap().lightmapper.as_deref(), Some(l));
        }
        for bad in [&["--quality", "ultra"][..], &["--quality"], &["--api", "dx12"], &["--api"], &["--release"], &["--bake-scene"],
                    &["--lightmapper", "cuda"], &["--lightmapper"]] {
            assert!(parse_options(&args(&dir, bad)).is_err(), "{bad:?}");
        }
        assert!(parse_options(&["-C".to_string(), "/nonexistent-orosmo-dir".to_string()]).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn markers_and_outcomes() {
        assert_eq!(parse_marker("@@ors scene salle\r"), Some(Marker::Scene("salle".into())));
        assert_eq!(parse_marker("@@ors bake-none menu"), Some(Marker::NoFile("menu".into())));
        assert_eq!(
            parse_marker("@@ors baked 412 /p/assets/a b.oglight"),
            Some(Marker::Baked { ms: 412, file: PathBuf::from("/p/assets/a b.oglight") })
        );
        for noise in ["@@ors baked x /p", "@@ors baked 12", "@@ors scene", "scene salle", "[INFO] @@ors scene x", "@@ors begin a b CXX"] {
            assert_eq!(parse_marker(noise), None, "{noise}");
        }
        let baked = Marker::Baked { ms: 3, file: PathBuf::from("/f") };
        assert_eq!(classify(0, &[baked]), Outcome::Baked(vec![(3, PathBuf::from("/f"))]));
        assert_eq!(classify(1, &[Marker::NoFile("m".into())]), Outcome::NoFile);
        assert_eq!(classify(0, &[]), Outcome::Failed(1)); // code 0 sans fichier : un échec
        assert_eq!(classify(139, &[Marker::Baked { ms: 3, file: PathBuf::from("/f") }]), Outcome::Failed(139));
    }

    #[test]
    fn a_game_that_does_not_build_bakes_nothing() {
        let dir = project("nobuild", "debug:\n\t@echo 'src/main.cpp:1:1: error: nope'; exit 2\n");
        let program = |_: &Path| -> PathBuf { panic!("the game must not run") };
        assert_eq!(cmd_bake(&args(&dir, &[]), &program), Ok(2));
        let _ = fs::remove_dir_all(&dir);
    }

    // Un faux jeu (script) : trois scènes, `menu` sans fichier ; les autres écrivent assets/lighting/<scène>.oglight.
    #[cfg(unix)]
    fn fake_game(name: &str, scenes: &str) -> (PathBuf, PathBuf) {
        use std::os::unix::fs::PermissionsExt;
        let dir = project(name, "debug:\n\t@true\n");
        let bin = dir.join("bin").join("debug").join("main");
        fs::create_dir_all(bin.parent().unwrap()).unwrap();
        let script = format!(
            "#!/bin/sh\n\
             case \"$1\" in\n\
             --list-scenes) for s in {scenes}; do echo \"@@ors scene $s\"; done ;;\n\
             --bake-scene)\n\
               test \"$3\" = --headless || exit 9\n\
               case \"$2\" in\n\
               menu) echo \"@@ors bake-none menu\"; echo 'no file' >&2; exit 1 ;;\n\
               casse) echo 'crash' >&2; exit 3 ;;\n\
               chemin) mkdir -p assets/lighting && for k in 0 1 2; do printf k > \"assets/lighting/chemin.k$k.oglight\"; \
                  echo \"@@ors baked $k $(pwd)/assets/lighting/chemin.k$k.oglight\"; done ;;\n\
               *) mkdir -p assets/lighting && printf '%s' \"$*\" > \"assets/lighting/$2.oglight\" && \
                  echo \"@@ors baked 7 $(pwd)/assets/lighting/$2.oglight\" ;;\n\
               esac ;;\n\
             esac\n"
        );
        fs::write(&bin, script).unwrap();
        fs::set_permissions(&bin, fs::Permissions::from_mode(0o755)).unwrap();
        (dir, bin)
    }

    #[cfg(unix)]
    #[test]
    fn every_scene_that_declares_a_file_is_baked() {
        let (dir, bin) = fake_game("all", "couloir menu salle");
        let program = move |_: &Path| bin.clone();
        assert_eq!(cmd_bake(&args(&dir, &["--quality", "low", "--api", "opengl"]), &program), Ok(0));
        let salle = fs::read_to_string(dir.join("assets/lighting/salle.oglight")).unwrap();
        assert_eq!(salle, "--bake-scene salle --headless --api opengl --bake-quality low");
        assert!(dir.join("assets/lighting/couloir.oglight").is_file());
        assert!(!dir.join("assets/lighting/menu.oglight").exists());
        // M10 bis L14 : --lightmapper passe au jeu après la qualité.
        assert_eq!(cmd_bake(&args(&dir, &["salle", "--lightmapper", "gpu"]), &program), Ok(0));
        let gpu = fs::read_to_string(dir.join("assets/lighting/salle.oglight")).unwrap();
        assert_eq!(gpu, "--bake-scene salle --headless --lightmapper gpu");
        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn unknown_scene_scene_without_file_failed_scene_nothing_to_bake() {
        let (dir, bin) = fake_game("errors", "casse menu salle");
        let program = move |_: &Path| bin.clone();
        // Scène inconnue : refusée avant toute cuisson.
        let unknown = cmd_bake(&args(&dir, &["salle", "cave"]), &program).unwrap_err();
        assert!(unknown.contains("cave") && unknown.contains("casse, menu, salle"), "{unknown}");
        assert!(!dir.join("assets").exists());
        // Scène nommée sans fichier : un échec ; parmi toutes, elle est seulement sautée (mais `casse` échoue).
        assert_eq!(cmd_bake(&args(&dir, &["menu"]), &program), Ok(1));
        assert_eq!(cmd_bake(&args(&dir, &["salle"]), &program), Ok(0));
        assert_eq!(cmd_bake(&args(&dir, &[]), &program), Ok(1));
        let _ = fs::remove_dir_all(&dir);
        // Aucune scène ne déclare de fichier : message clair, code 0.
        let (dir, bin) = fake_game("nothing", "menu");
        let program = move |_: &Path| bin.clone();
        assert_eq!(cmd_bake(&args(&dir, &[]), &program), Ok(0));
        let _ = fs::remove_dir_all(&dir);
    }

    // M10 L7d : une scène avec une lumière sur un chemin (keyframed bake) écrit et annonce un fichier par keyframe : tous lus.
    #[cfg(unix)]
    #[test]
    fn a_scene_with_keyframes_writes_one_file_each() {
        let markers: Vec<Marker> = (0..3).map(|k| Marker::Baked { ms: k, file: PathBuf::from(format!("/p/salle.k{k}.oglight")) }).collect();
        match classify(0, &markers) {
            Outcome::Baked(files) => assert_eq!(files.iter().map(|(_, f)| f.display().to_string()).collect::<Vec<_>>(),
                                                ["/p/salle.k0.oglight", "/p/salle.k1.oglight", "/p/salle.k2.oglight"]),
            other => panic!("{other:?}"),
        }
        let (dir, bin) = fake_game("keyframes", "chemin salle");
        let program = move |_: &Path| bin.clone();
        assert_eq!(cmd_bake(&args(&dir, &["chemin"]), &program), Ok(0));
        for k in 0..3 {
            assert!(dir.join(format!("assets/lighting/chemin.k{k}.oglight")).is_file(), "keyframe {k}");
        }
        assert!(!dir.join("assets/lighting/chemin.oglight").exists());
        let _ = fs::remove_dir_all(&dir);
    }
}
