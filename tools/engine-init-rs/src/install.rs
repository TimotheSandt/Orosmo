//! Paquet du moteur : somme SHA-256 (`SHA256SUMS` de la release) et extraction sûre et atomique.

use std::fs;
use std::io::{self, Cursor, Read};
use std::path::{Path, PathBuf};
use zip::ZipArchive;

pub fn sha256_hex(bytes: &[u8]) -> String {
    let d = ring::digest::digest(&ring::digest::SHA256, bytes);
    d.as_ref().iter().map(|b| format!("{b:02x}")).collect()
}

/// Somme attendue pour `name` dans un fichier au format de `sha256sum` (`<hex>  <nom>` ou `<hex> *<nom>`).
pub fn expected_sha256(sums: &str, name: &str) -> Option<String> {
    sums.lines().find_map(|line| {
        let (hash, file) = line.trim().split_once(char::is_whitespace)?;
        let file = file.trim_start().trim_start_matches('*');
        let file = file.rsplit(['/', '\\']).next().unwrap_or(file);
        (file == name && hash.len() == 64 && hash.chars().all(|c| c.is_ascii_hexdigit())).then(|| hash.to_ascii_lowercase())
    })
}

#[derive(Debug, PartialEq, Eq)]
pub enum Checksum {
    Verified,
    /// Release sans `SHA256SUMS` (versions antérieures au contrat) : avertissement, pas d'échec.
    NoSumsFile,
}

/// Vérifie `bytes` contre `SHA256SUMS`. Un fichier présent mais sans ligne pour `name`, ou une somme différente : erreur.
pub fn verify_checksum(bytes: &[u8], name: &str, sums: Option<&str>) -> Result<Checksum, String> {
    let Some(sums) = sums else { return Ok(Checksum::NoSumsFile) };
    let expected = expected_sha256(sums, name).ok_or_else(|| format!("SHA256SUMS has no entry for {name}"))?;
    let actual = sha256_hex(bytes);
    if actual == expected {
        Ok(Checksum::Verified)
    } else {
        Err(format!("checksum mismatch for {name}: expected {expected}, got {actual} (corrupted or tampered download)"))
    }
}

/// Relative path made only of normal components, or None if `path` could leave the destination: a `..` component, an
/// absolute path (leading `/` or `\\`), or a drive / stream prefix (`C:`, `file:stream`). `.` and empty components are dropped.
pub fn safe_relative(path: &str) -> Option<PathBuf> {
    if path.starts_with('/') || path.starts_with('\\') {
        return None;
    }
    let mut out = PathBuf::new();
    for part in path.split(['/', '\\']) {
        match part {
            "" | "." => continue,
            ".." => return None,
            p if p.contains(':') => return None,
            p => out.push(p),
        }
    }
    if out.as_os_str().is_empty() { None } else { Some(out) }
}

/// Le paquet a un dossier de tête (`pkg-<plateforme>/…`) : il est retiré.
pub fn strip_top_dir(path: &str) -> &str {
    match path.find('/') {
        Some(i) => &path[i + 1..],
        None => "",
    }
}

/// Refuse d'écrire à travers un lien symbolique (ou une jonction) déjà présent : `dest_root` ou un composant de `rel`. Le dossier
/// `orosmo/` d'un projet (mode vendorisé, `orosmo update`) vient peut-être d'un dépôt cloné : un lien y ferait écrire ailleurs.
fn refuse_symlinks(dest_root: &Path, rel: &Path) -> Result<(), String> {
    let check = |p: &Path| match fs::symlink_metadata(p) {
        Ok(m) if m.file_type().is_symlink() => Err(format!("refusing to write through the symbolic link {}", p.display())),
        _ => Ok(()),
    };
    check(dest_root)?;
    let mut p = dest_root.to_path_buf();
    for c in rel.components() {
        p.push(c);
        check(&p)?;
    }
    Ok(())
}

/// Bornes de l'archive d'un module, qui peut venir de n'importe qui : au-delà, elle est refusée avant de remplir le disque.
pub const MODULE_LIMITS: Limits = Limits { files: 20_000, bytes: 1 << 30 };

#[derive(Debug, Clone, Copy)]
pub struct Limits {
    pub files: usize,
    /// Taille totale une fois extraite.
    pub bytes: u64,
}

/// Extrait un module dans `dest_root` : `marker` (son manifeste) est à la racine de l'archive, ou dans son seul dossier de tête.
pub fn extract_module_zip(bytes: &[u8], dest_root: &Path, marker: &str, limits: Limits) -> Result<usize, String> {
    let mut archive = ZipArchive::new(Cursor::new(bytes)).map_err(|e| format!("not a zip archive: {e}"))?;
    let names: Vec<String> = (0..archive.len()).filter_map(|i| archive.by_index_raw(i).ok().map(|e| e.name().to_string())).collect();
    if names.iter().any(|n| n == marker) {
        return extract_entries(bytes, dest_root, |n| n, Some(limits));
    }
    let heads: std::collections::BTreeSet<&str> = names.iter().map(|n| n.split('/').next().unwrap_or(n)).collect();
    if heads.len() == 1 && names.iter().any(|n| strip_top_dir(n) == marker) {
        return extract_entries(bytes, dest_root, strip_top_dir, Some(limits));
    }
    Err(format!("no {marker} at the root of the archive, nor in its single top folder"))
}

/// Extrait le paquet du moteur, sans son dossier de tête.
pub fn extract_zip_into(bytes: &[u8], dest_root: &Path) -> Result<usize, String> {
    extract_entries(bytes, dest_root, strip_top_dir, None)
}

/// Extrait l'archive dans `dest_root` (créé au besoin) ; `rel_of` donne le chemin de chaque entrée. Chacune doit rester dans
/// `dest_root` (paquet non fiable), sans passer par un lien symbolique déjà présent dans `dest_root` (dossier existant non fiable).
fn extract_entries(bytes: &[u8], dest_root: &Path, rel_of: fn(&str) -> &str, limits: Option<Limits>) -> Result<usize, String> {
    refuse_symlinks(dest_root, Path::new(""))?;
    fs::create_dir_all(dest_root).map_err(|e| format!("failed to create {}: {e}", dest_root.display()))?;
    let mut archive = ZipArchive::new(Cursor::new(bytes)).map_err(|e| format!("failed to open the zip archive: {e}"))?;
    let too_big = |l: Limits| format!("the archive is too big for a module (more than {} files or {} MiB)", l.files, l.bytes >> 20);
    if let Some(l) = limits.filter(|l| archive.len() > l.files) {
        return Err(too_big(l));
    }
    let mut left = limits.map_or(u64::MAX, |l| l.bytes);
    let mut count = 0;
    for i in 0..archive.len() {
        let mut entry = archive.by_index(i).map_err(|e| format!("failed to read zip entry {i}: {e}"))?;
        let raw = entry.name().to_string();
        let rel = rel_of(&raw);
        if rel.is_empty() {
            continue;
        }
        let safe = safe_relative(rel).ok_or_else(|| format!("unsafe path in the archive: {raw}"))?;
        refuse_symlinks(dest_root, &safe)?;
        let dest = dest_root.join(safe);
        if entry.is_dir() {
            fs::create_dir_all(&dest).map_err(|e| format!("failed to create {}: {e}", dest.display()))?;
            continue;
        }
        if let Some(p) = dest.parent() {
            fs::create_dir_all(p).map_err(|e| format!("failed to create {}: {e}", p.display()))?;
        }
        let mut out = fs::File::create(&dest).map_err(|e| format!("failed to create {}: {e}", dest.display()))?;
        // La taille annoncée par l'archive peut mentir : c'est celle écrite qui compte.
        let written = io::copy(&mut (&mut entry).take(left.saturating_add(1)), &mut out).map_err(|e| format!("failed to write {}: {e}", dest.display()))?;
        left = match (left.checked_sub(written), limits) {
            (Some(left), _) => left,
            (None, Some(l)) => return Err(too_big(l)),
            (None, None) => 0,
        };
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            if let Some(mode) = entry.unix_mode() {
                let _ = fs::set_permissions(&dest, fs::Permissions::from_mode(mode & 0o777));
            }
        }
        count += 1;
    }
    Ok(count)
}

fn unique_sibling(dest: &Path, tag: &str) -> PathBuf {
    let stamp = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map(|d| d.as_nanos()).unwrap_or(0);
    let name = dest.file_name().and_then(|n| n.to_str()).unwrap_or("engine");
    dest.with_file_name(format!(".{tag}-{name}-{}-{stamp}", std::process::id()))
}

/// Met `new` à la place de `dest`. L'ancien est mis de côté et n'est effacé qu'après : un échec le remet.
pub fn replace_dir(new: &Path, dest: &Path) -> Result<(), String> {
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

/// Fichiers sans lesquels un dossier n'est pas un moteur utilisable (le Makefile du gabarit inclut `make/engine.mk`).
pub const REQUIRED_PACKAGE_FILES: [&str; 1] = ["make/engine.mk"];

/// Extrait dans un dossier temporaire voisin, puis le renomme en `dest` : `dest` est complet ou absent, jamais à moitié.
/// Un paquet incomplet (sans `make/engine.mk`) est refusé avant de toucher à `dest`.
/// `replace` : un `dest` existant est remplacé (mis de côté, puis supprimé après le renommage).
pub fn install_tree_atomic(bytes: &[u8], dest: &Path, replace: bool) -> Result<usize, String> {
    if dest.exists() && !replace {
        return Err(format!("{} already exists", dest.display()));
    }
    let tmp = unique_sibling(dest, "tmp");
    let extracted = extract_zip_into(bytes, &tmp).and_then(|n| {
        match REQUIRED_PACKAGE_FILES.iter().find(|f| !tmp.join(f).is_file()) {
            Some(f) => Err(format!("not an Orosmo engine package: {f} is missing (the installed engine is left unchanged)")),
            None => Ok(n),
        }
    });
    let count = match extracted {
        Ok(n) => n,
        Err(e) => {
            let _ = fs::remove_dir_all(&tmp);
            return Err(e);
        }
    };
    // Relu au moment de publier : une autre installation a pu créer `dest` pendant l'extraction.
    if dest.exists() && !replace {
        let _ = fs::remove_dir_all(&tmp);
        return Err(format!("{} already exists", dest.display()));
    }
    let old = if dest.exists() {
        let old = unique_sibling(dest, "old");
        if let Err(e) = fs::rename(dest, &old) {
            let _ = fs::remove_dir_all(&tmp);
            return Err(format!("failed to move aside {}: {e}", dest.display()));
        }
        Some(old)
    } else {
        None
    };
    if let Err(e) = fs::rename(&tmp, dest) {
        let _ = fs::remove_dir_all(&tmp);
        if let Some(old) = &old
            && let Err(e2) = fs::rename(old, dest)
        {
            return Err(format!(
                "failed to move the engine into {}: {e}; restoring the previous engine failed too ({e2}): it is kept in {}",
                dest.display(),
                old.display()
            ));
        }
        return Err(format!("failed to move the engine into {}: {e}", dest.display()));
    }
    if let Some(old) = old {
        let _ = fs::remove_dir_all(old);
    }
    Ok(count)
}

/// Le paquet contient-il `rel` (chemin sous le dossier de tête) ?
/// Même normalisation que l'extraction (`safe_relative`) : `pkg/./make//engine.mk` compte, un chemin dangereux jamais.
pub fn zip_has_file(bytes: &[u8], rel: &str) -> bool {
    let Some(want) = safe_relative(rel) else { return false };
    // Une entrée répertoire (`make/engine.mk/`) n'est pas le fichier demandé.
    let Ok(mut a) = ZipArchive::new(Cursor::new(bytes)) else { return false };
    (0..a.len()).any(|i| {
        a.by_index_raw(i).is_ok_and(|e| !e.is_dir() && safe_relative(strip_top_dir(e.name())).as_ref() == Some(&want))
    })
}

/// Contenu du fichier `VERSION` à la racine du paquet, s'il existe.
pub fn zip_version(bytes: &[u8]) -> Option<String> {
    let mut archive = ZipArchive::new(Cursor::new(bytes)).ok()?;
    for i in 0..archive.len() {
        let mut entry = archive.by_index(i).ok()?;
        if strip_top_dir(entry.name()) == "VERSION" {
            let mut s = String::new();
            entry.read_to_string(&mut s).ok()?;
            let v = s.trim().to_string();
            return (!v.is_empty()).then_some(v);
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::home::tests::temp_dir;
    use std::io::Write;
    use zip::write::SimpleFileOptions;

    fn make_zip(entries: &[(&str, &[u8])]) -> Vec<u8> {
        let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
        for (name, data) in entries {
            w.start_file(*name, SimpleFileOptions::default()).unwrap();
            w.write_all(data).unwrap();
        }
        w.finish().unwrap().into_inner()
    }

    #[test]
    fn package_paths_cannot_leave_the_destination() {
        assert_eq!(safe_relative("includes/orosmo/core.hpp"), Some(PathBuf::from("includes/orosmo/core.hpp")));
        assert_eq!(safe_relative("./lib//release/x.a"), Some(PathBuf::from("lib/release/x.a")));
        assert_eq!(safe_relative(strip_top_dir("pkg/../Makefile")), None);
        assert_eq!(safe_relative("a/../../b"), None);
        assert_eq!(safe_relative("/etc/passwd"), None);
        assert_eq!(safe_relative("\\server\\share"), None);
        assert_eq!(safe_relative("C:/Windows/x"), None);
        assert_eq!(safe_relative("a\\..\\..\\b"), None);
    }

    #[test]
    fn sha256_known_vector_and_sums_file() {
        assert_eq!(sha256_hex(b"abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        let good = sha256_hex(b"payload");
        let sums = format!("{}  orosmo-linux-x64\n{good}  orosmo-pkg-linux-x64.zip\n", "0".repeat(64));
        assert_eq!(verify_checksum(b"payload", "orosmo-pkg-linux-x64.zip", Some(&sums)), Ok(Checksum::Verified));
        let star = format!("{}  *orosmo-pkg-linux-x64.zip\n", good.to_uppercase());
        assert_eq!(verify_checksum(b"payload", "orosmo-pkg-linux-x64.zip", Some(&star)), Ok(Checksum::Verified));
        // Mauvaise somme, entrée absente : refus. Pas de SHA256SUMS (ancienne release) : accepté avec avertissement.
        assert!(verify_checksum(b"tampered", "orosmo-pkg-linux-x64.zip", Some(&sums)).is_err());
        assert!(verify_checksum(b"payload", "orosmo-pkg-macos-arm64.zip", Some(&sums)).is_err());
        assert_eq!(verify_checksum(b"payload", "x.zip", None), Ok(Checksum::NoSumsFile));
    }

    #[test]
    fn atomic_install_and_refused_archive() {
        let root = temp_dir("install");
        let dest = root.join("engines").join("0.6.2");
        let good = make_zip(&[("pkg-linux-x64/VERSION", b"0.6.2\n"), ("pkg-linux-x64/make/engine.mk", b"# mk\n")]);
        assert_eq!(zip_version(&good).as_deref(), Some("0.6.2"));
        assert_eq!(install_tree_atomic(&good, &dest, false), Ok(2));
        assert!(dest.join("make/engine.mk").is_file());
        assert!(install_tree_atomic(&good, &dest, false).is_err());

        // Une entrée qui sort de la destination : refus, et ni la destination ni un dossier temporaire ne restent.
        let evil = make_zip(&[("pkg/ok.txt", b"x"), ("pkg/../../escape.txt", b"x")]);
        let dest2 = root.join("engines").join("0.7.0");
        assert!(install_tree_atomic(&evil, &dest2, false).unwrap_err().contains("unsafe path"));
        assert!(!dest2.exists());
        assert!(!root.join("escape.txt").exists());
        let leftovers: Vec<_> = fs::read_dir(root.join("engines")).unwrap().flatten().map(|e| e.file_name()).collect();
        assert_eq!(leftovers, vec![std::ffi::OsString::from("0.6.2")]);

        // Paquet incomplet (sans make/engine.mk), même avec --force : refusé, le moteur installé reste intact.
        let partial = make_zip(&[("pkg/VERSION", b"0.6.2\n")]);
        assert!(install_tree_atomic(&partial, &dest, true).unwrap_err().contains("make/engine.mk"));
        assert!(dest.join("make/engine.mk").is_file());

        // Remplacement (--force) : l'ancien contenu disparaît.
        let newer = make_zip(&[("pkg/VERSION", b"0.6.2\n"), ("pkg/make/engine.mk", b"# mk 2\n"), ("pkg/new.txt", b"n")]);
        fs::write(dest.join("stale.txt"), b"old").unwrap();
        assert_eq!(install_tree_atomic(&newer, &dest, true), Ok(3));
        assert!(!dest.join("stale.txt").exists());
        assert_eq!(fs::read(dest.join("make/engine.mk")).unwrap(), b"# mk 2\n");
        let leftovers: Vec<_> = fs::read_dir(root.join("engines")).unwrap().flatten().map(|e| e.file_name()).collect();
        assert_eq!(leftovers, vec![std::ffi::OsString::from("0.6.2")]);
        let _ = fs::remove_dir_all(&root);
    }

    #[cfg(unix)]
    #[test]
    fn extraction_does_not_follow_existing_symlinks() {
        let root = temp_dir("symlink");
        let outside = root.join("outside");
        fs::create_dir_all(&outside).unwrap();
        fs::write(outside.join("VERSION"), b"precious").unwrap();
        let pkg = make_zip(&[("pkg/VERSION", b"0.6.2\n"), ("pkg/make/engine.mk", b"# mk\n")]);

        // Fichier lien : orosmo/VERSION -> outside/VERSION.
        let vendored = root.join("game").join("orosmo");
        fs::create_dir_all(&vendored).unwrap();
        std::os::unix::fs::symlink(outside.join("VERSION"), vendored.join("VERSION")).unwrap();
        assert!(extract_zip_into(&pkg, &vendored).unwrap_err().contains("symbolic link"));
        assert_eq!(fs::read(outside.join("VERSION")).unwrap(), b"precious");

        // Dossier lien : orosmo/make -> outside.
        fs::remove_file(vendored.join("VERSION")).unwrap();
        std::os::unix::fs::symlink(&outside, vendored.join("make")).unwrap();
        assert!(extract_zip_into(&pkg, &vendored).unwrap_err().contains("symbolic link"));
        assert!(!outside.join("engine.mk").exists());

        // orosmo/ lui-même est un lien.
        let linked = root.join("game2").join("orosmo");
        fs::create_dir_all(linked.parent().unwrap()).unwrap();
        std::os::unix::fs::symlink(&outside, &linked).unwrap();
        assert!(extract_zip_into(&pkg, &linked).unwrap_err().contains("symbolic link"));
        assert_eq!(fs::read(outside.join("VERSION")).unwrap(), b"precious");

        // Sans lien : extraction normale.
        let clean = root.join("game3").join("orosmo");
        assert_eq!(extract_zip_into(&pkg, &clean), Ok(2));
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn required_file_lookup_uses_the_extractor_normalisation() {
        let z = make_zip(&[("pkg/./make//engine.mk", b"# mk\n")]);
        assert!(zip_has_file(&z, "make/engine.mk"));
        let evil = make_zip(&[("pkg/x/../make/engine.mk", b"# mk\n")]);
        assert!(!zip_has_file(&evil, "make/engine.mk"));
        assert!(!zip_has_file(&make_zip(&[("pkg/VERSION", b"1")]), "make/engine.mk"));
        // Un répertoire du même nom n'est pas le fichier.
        let mut w = zip::ZipWriter::new(Cursor::new(Vec::new()));
        w.add_directory("pkg/make/engine.mk/", SimpleFileOptions::default()).unwrap();
        w.start_file("pkg/VERSION", SimpleFileOptions::default()).unwrap();
        let dir_entry = w.finish().unwrap().into_inner();
        assert!(!zip_has_file(&dir_entry, "make/engine.mk"));
    }
}
