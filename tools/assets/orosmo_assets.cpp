// orosmo-assets (API-21) : compile le dossier d'assets d'un projet en fichiers `.asset`.
//   orosmo-assets <dossier-source> <dossier-sortie> [--quiet] [--preload-only]
// API-36 : compile aussi le préchargement de chaque scène (`preload/<scène>.preload.json` -> `.preload.asset`) ; `--preload-only` :
// seulement lui (`make release`, après le test des scènes qui a pu l'écrire).
// Appelé par `make assets` / `make release` du projet (qui le construit depuis ce fichier avec le moteur installé) et par
// `orosmo build-assets`. Code de retour : 0 tout est compilé, 1 au moins un fichier en erreur (les autres sont compilés), 2 usage.
// Messages : une ligne `fichier: champ: erreur` par problème, sur la sortie d'erreur.
#include <orosmo/assets/asset_build.hpp>

#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char **argv)
{
    bool quiet = false;
    bool preloadOnly = false;
    std::string paths[2];
    int n = 0;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--quiet") == 0)
            quiet = true;
        else if (std::strcmp(argv[i], "--preload-only") == 0)
            preloadOnly = true;
        else if (n < 2)
            paths[n++] = argv[i];
        else
            n = 3;
    }
    if (n != 2)
    {
        std::fprintf(stderr, "usage: orosmo-assets <assets-folder> <output-folder> [--quiet] [--preload-only]\n");
        return 2;
    }
    orosmo::assets::BuildOptions options;
    options.root = paths[0];
    options.out = paths[1];
    options.preloadOnly = preloadOnly;
    const auto report = orosmo::assets::buildAssets(options);
    if (!report)
    {
        std::fprintf(stderr, "orosmo-assets: %s\n", report.error().message.c_str());
        return 1;
    }
    for (const std::string &w : report->warnings)
        std::fprintf(stderr, "warning: %s\n", w.c_str());
    for (const auto &f : report->failures)
    {
        // Les erreurs d'analyse nomment déjà le fichier : pas de doublon.
        const bool named = f.error.message.rfind(f.file + ":", 0) == 0;
        std::fprintf(stderr, "error: %s%s%s [%s]\n", named ? "" : f.file.c_str(), named ? "" : ": ", f.error.message.c_str(),
                     orosmo::core::toString(f.error.code));
    }
    if (!quiet)
    {
        for (const std::string &r : report->removed)
            std::printf("orosmo-assets: removed %s (no source left)\n", r.c_str());
        std::printf("orosmo-assets: %zu written, %zu up to date, %zu failed (%s -> %s)\n", report->written.size(), report->unchanged.size(),
                    report->failures.size(), paths[0].c_str(), paths[1].c_str());
    }
    return report->ok() ? 0 : 1;
}
