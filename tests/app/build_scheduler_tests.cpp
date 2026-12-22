// API-29 (d) : la construction lancée par les sources modifiées. Fausse horloge et faux compilateur (promesses tenues par le test),
// sans GPU ni processus : dix enregistrements rapprochés donnent UNE construction ; jamais deux à la fois ; un changement pendant
// une construction en demande une seule autre, après elle ; `request` n'attend pas ; le résumé d'une sortie en erreur.
#include <doctest/doctest.h>

#include <orosmo/app/build_scheduler.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace app = orosmo::app;
using namespace std::chrono_literals;

namespace
{

struct FakeCompiler
{
    std::chrono::steady_clock::time_point now{};
    std::vector<std::promise<orosmo::core::Result<orosmo::platform::CommandResult>>> started;
    std::vector<std::string> commands;

    app::BuildSchedulerSettings settings()
    {
        app::BuildSchedulerSettings s;
        s.command = "make game BUILD_TYPE=debug";
        s.quietTime = 1000ms;
        s.clock = [this] { return now; };
        s.startBuild = [this](const std::string &command, const std::filesystem::path &)
        {
            commands.push_back(command);
            started.emplace_back();
            return started.back().get_future();
        };
        return s;
    }
    void finish(std::size_t index, int exitCode, std::string output)
    {
        started[index].set_value(orosmo::platform::CommandResult{exitCode, std::move(output)});
    }
};

} // namespace

TEST_SUITE("app/build")
{
    TEST_CASE("API-29 (d) ten saves close together: one build, once nothing changed for the quiet time")
    {
        FakeCompiler compiler;
        app::BuildScheduler scheduler(compiler.settings());
        for (int i = 0; i < 10; ++i) // un éditeur qui enregistre toutes les 100 ms (autosave de VS Code, frappe)
        {
            scheduler.changed();
            CHECK_FALSE(scheduler.poll().has_value());
            compiler.now += 100ms;
        }
        CHECK(compiler.started.empty());
        CHECK(scheduler.pending());
        compiler.now += 850ms; // 950 ms après le dernier : pas encore
        scheduler.poll();
        CHECK(compiler.started.empty());
        compiler.now += 50ms;
        scheduler.poll();
        REQUIRE(compiler.started.size() == 1);
        CHECK(scheduler.builds() == 1);
        CHECK(scheduler.building());
        CHECK_FALSE(scheduler.pending());
        CHECK(compiler.commands[0] == "make game BUILD_TYPE=debug");
        compiler.now += 2000ms;
        CHECK_FALSE(scheduler.poll().has_value()); // pas finie
        compiler.finish(0, 0, "LD game\n");
        compiler.now += 300ms;
        const auto outcome = scheduler.poll();
        REQUIRE(outcome.has_value());
        CHECK(outcome->ok);
        CHECK(outcome->milliseconds == doctest::Approx(2300.0));
        CHECK_FALSE(scheduler.building());
        CHECK_FALSE(scheduler.poll().has_value()); // rendue une fois
        CHECK(compiler.started.size() == 1);
    }

    TEST_CASE("API-29 (d) never two builds at once: changes during a build ask for ONE more, after it")
    {
        FakeCompiler compiler;
        app::BuildScheduler scheduler(compiler.settings());
        scheduler.request(); // F5 : sans attendre
        scheduler.poll();
        REQUIRE(compiler.started.size() == 1);
        for (int i = 0; i < 5; ++i)
        {
            scheduler.changed();
            scheduler.request();
            compiler.now += 2000ms;
            scheduler.poll();
        }
        CHECK(compiler.started.size() == 1); // toujours la première
        CHECK(scheduler.pending());
        compiler.finish(0, 2, "src/game/scenes.cpp:3:1: error: expected ';'\nmake: *** [Makefile:9: game] Error 1\n");
        const auto failed = scheduler.poll();
        REQUIRE(failed.has_value());
        CHECK_FALSE(failed->ok);
        CHECK(failed->exitCode == 2);
        CHECK(failed->summary.find("error: expected ';'") != std::string::npos);
        CHECK(compiler.started.size() == 2); // la suivante, une seule
        compiler.finish(1, 0, "");
        CHECK(scheduler.poll().has_value());
        compiler.now += 5000ms;
        scheduler.poll();
        CHECK(compiler.started.size() == 2);
        CHECK(scheduler.builds() == 2);
    }

    TEST_CASE("API-29 (d) a build that cannot start is an error, and the next change starts another")
    {
        app::BuildSchedulerSettings s;
        std::chrono::steady_clock::time_point now{};
        s.clock = [&now] { return now; };
        s.startBuild = [](const std::string &, const std::filesystem::path &)
        {
            std::promise<orosmo::core::Result<orosmo::platform::CommandResult>> refused;
            refused.set_value(orosmo::core::makeError(orosmo::core::ErrorCode::kIo, "sh: make: not found"));
            return refused.get_future();
        };
        app::BuildScheduler scheduler(std::move(s));
        scheduler.request();
        CHECK_FALSE(scheduler.poll().has_value()); // lancée
        const auto outcome = scheduler.poll();
        REQUIRE(outcome.has_value());
        CHECK_FALSE(outcome->ok);
        CHECK(outcome->summary == "sh: make: not found");
        scheduler.changed();
        now += 1000ms;
        scheduler.poll();
        CHECK(scheduler.builds() == 2);
    }

    TEST_CASE("API-29 the summary of a build: the lines of the errors, at most four ; else the last line")
    {
        CHECK(app::buildErrorSummary("a\nb: error: one\nc\nd: error: two\r\n") == "b: error: one\nd: error: two");
        CHECK(app::buildErrorSummary("x\ny\n\n") == "y");
        CHECK(app::buildErrorSummary("1 error\n2 error\n3 error\n4 error\n5 error\n") == "1 error\n2 error\n3 error\n4 error");
        CHECK(app::buildErrorSummary("").empty());
    }
}
