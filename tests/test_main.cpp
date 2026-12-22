// Point d'entrée des tests (doctest). Options : voir `--help` (filtres `-ts=`, `-tc=`, liste `-ltc`).
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdio>
#include <cstdlib>

#include <orosmo/core/log.hpp>
#include <orosmo/platform/window.hpp>

// Pile au plantage (G1158) : hors ASan, qui imprime déjà la sienne. glibc et macOS fournissent <execinfo.h>.
#if !defined(__SANITIZE_ADDRESS__) && ((defined(__linux__) && defined(__GLIBC__)) || defined(__APPLE__))
#define OROSMO_TEST_CRASH_STACK 1
#include <csignal>
#include <cstddef>
#include <iterator>
#include <execinfo.h>
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__)
// libshaderc 2023.8 (Ubuntu 24.04, apt) alloue ses options avec `operator new` et les libère avec `free` : ASan signale un
// alloc-dealloc-mismatch qui ne vient pas de notre code. On désactive CE contrôle seulement, pour les tests (docs/GAPS.md G76).
extern "C" const char *__asan_default_options() { return "alloc_dealloc_mismatch=0"; }
#endif

// Diagnostic : écrit « [trace] suite :: cas » (stderr, vidé aussitôt) au début de chaque cas quand DOCTEST_TRACE ou CI est défini. Un
// plantage (accès invalide, erreur de bus) avant la fin du rapport laisse sinon la sortie standard, mise en tampon, sans le nom du cas
// fautif.
namespace
{
struct TraceListener : doctest::IReporter
{
    explicit TraceListener(const doctest::ContextOptions &) {}
    static bool enabled() { return std::getenv("DOCTEST_TRACE") != nullptr || std::getenv("CI") != nullptr; }
    void report_query(const doctest::QueryData &) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats &) override {}
    void test_case_start(const doctest::TestCaseData &tc) override
    {
        if (enabled())
        {
            std::fprintf(stderr, "[trace] %s :: %s\n", tc.m_test_suite, tc.m_name);
            std::fflush(stderr);
        }
    }
    void test_case_reenter(const doctest::TestCaseData &) override {}
    void test_case_end(const doctest::CurrentTestCaseStats &) override {}
    void test_case_exception(const doctest::TestCaseException &) override {}
    void subcase_start(const doctest::SubcaseSignature &) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData &) override {}
    void log_message(const doctest::MessageData &) override {}
    void test_case_skipped(const doctest::TestCaseData &) override {}
};
} // namespace
DOCTEST_REGISTER_LISTENER("trace", 1, TraceListener);

#if defined(OROSMO_TEST_CRASH_STACK)
// doctest pose ses propres gestionnaires pendant les tests : au signal, il écrit le rapport, remet le gestionnaire d'avant (celui-ci)
// puis relance le signal. Ce gestionnaire, appelé dans le fil fautif, écrit alors la pile sur stderr (une ligne par adresse,
// `binaire(+décalage)` pour les tests, symboles des bibliothèques partagées comme Mesa), puis remet l'action par défaut et relance :
// le code de sortie reste celui du signal. Un SIGSEGV unique de la CI arm64 (G1158) n'avait laissé aucune pile.
namespace
{
constexpr int kCrashSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
struct sigaction gPreviousCrashActions[std::size(kCrashSignals)] = {};

void printCrashStack(int signal)
{
    static constexpr char kHeader[] = "[crash] pile du fil fautif :\n";
    (void)!write(STDERR_FILENO, kHeader, sizeof(kHeader) - 1);
    void *frames[64];
    const int count = backtrace(frames, static_cast<int>(std::size(frames)));
    backtrace_symbols_fd(frames, count, STDERR_FILENO);
    for (std::size_t i = 0; i < std::size(kCrashSignals); ++i)
    {
        if (kCrashSignals[i] == signal)
        {
            sigaction(signal, &gPreviousCrashActions[i], nullptr);
        }
    }
    raise(signal);
}

void installCrashStackHandler()
{
    void *warmup[1];
    (void)backtrace(warmup, 1); // charge libgcc maintenant : backtrace() peut allouer à son premier appel
    struct sigaction action = {};
    action.sa_handler = printCrashStack;
    sigemptyset(&action.sa_mask);
    for (std::size_t i = 0; i < std::size(kCrashSignals); ++i)
    {
        sigaction(kCrashSignals[i], &action, &gPreviousCrashActions[i]);
    }
}
} // namespace
#endif

int main(int argc, char **argv)
{
    orosmo::core::Logger::SetMinimumLevel(orosmo::core::L_FATAL);
#if defined(OROSMO_TEST_CRASH_STACK)
    installCrashStackHandler();
#endif

#if defined(__linux__)
    // Les tests créent des fenêtres cachées. Sous Wayland, une fenêtre jamais affichée ne reçoit pas de rappel d'image : une
    // présentation avec vsync (FIFO) y attend sans fin (G191). Sous une session Wayland qui a aussi X11 (XWayland), les tests
    // passent donc par X11, comme la CI (xvfb). ENGINE_TEST_WAYLAND=1 garde Wayland (cas sans fenêtre cachée seulement).
    if (std::getenv("WAYLAND_DISPLAY") != nullptr && std::getenv("DISPLAY") != nullptr && std::getenv("ENGINE_TEST_WAYLAND") == nullptr)
    {
        orosmo::platform::preferX11Platform(); // GLFW 3.4+ ; sans effet avant
    }
#endif

    doctest::Context context;
    context.applyCommandLine(argc, argv);
    return context.run();
}
