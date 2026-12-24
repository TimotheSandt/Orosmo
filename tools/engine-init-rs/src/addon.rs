//! `orosmo addon …` : modules et addons (M11). Ici : `check` (MOD-01).

use std::path::Path;

use semver::Version;
use serde_json::json;

use crate::manifest::{self, FILE_NAME, Level, Manifest, Problem};

const USAGE: &str = "usage: orosmo addon check [dir] [--json]";

pub fn cmd_addon(args: &[String], engine_version: &str) -> Result<i32, String> {
    match args.first().map(String::as_str) {
        Some("check") => cmd_check(&args[1..], engine_version),
        Some(other) => Err(format!("unknown addon command: {other}\n{USAGE}")),
        None => Err(USAGE.to_string()),
    }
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
        println!("{}", report(ok, found.as_ref(), compatible, &problems));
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

fn report(ok: bool, m: Option<&Manifest>, compatible: Option<bool>, problems: &[Problem]) -> String {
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
            "dependencies": requirements(&m.dependencies), "vcpkg": m.vcpkg,
            "provides": {"renderFeatures": m.render_features, "components": m.components},
        })
    });
    let value = json!({"ok": ok, "module": module, "engineCompatible": compatible, "problems": problems});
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
        assert_eq!(cmd_addon(&args(&["check"]), "0.11.2"), Ok(1));

        let text = r#"{"schema": 1, "name": "fog", "version": "1.2.0", "engine": "^0.11", "description": "Fog", "license": "MIT",
                       "sources": ["src"], "dependencies": {"noise": "^1.0"}}"#;
        fs::write(root.join(FILE_NAME), text).unwrap();
        assert_eq!(cmd_addon(&args(&["check"]), "0.11.2"), Ok(1)); // src/ absent
        fs::create_dir_all(root.join("src")).unwrap();
        fs::write(root.join("src/fog.cpp"), "").unwrap();
        assert_eq!(cmd_addon(&args(&["check", "--json"]), "0.11.2"), Ok(0));
        // Un moteur incompatible se lit dans le rapport, sans rendre le module fautif.
        assert_eq!(cmd_addon(&args(&["check"]), "0.12.0"), Ok(0));

        let (m, problems) = check(&root);
        let json: serde_json::Value = serde_json::from_str(&report(true, m.as_ref(), Some(true), &problems)).unwrap();
        assert_eq!(json["module"]["name"], "fog");
        assert_eq!(json["module"]["dependencies"]["noise"], "^1.0");
        assert_eq!(json["problems"].as_array().unwrap().len(), 0);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn unknown_commands_and_options_are_refused() {
        let args = |a: &[&str]| -> Vec<String> { a.iter().map(|s| s.to_string()).collect() };
        assert!(cmd_addon(&args(&[]), "0.11.0").is_err());
        assert!(cmd_addon(&args(&["chek"]), "0.11.0").unwrap_err().contains("chek"));
        assert!(cmd_addon(&args(&["check", "--strict"]), "0.11.0").is_err());
        assert!(cmd_addon(&args(&["check", "a", "b"]), "0.11.0").is_err());
    }
}
