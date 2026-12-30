# Makefile — Orosmo engine root
#
# ── vcpkg ─────────────────────────────────────────────────────────────────────
#   make install-deps          install engine vcpkg deps
#   make install-deps-demo     install demo vcpkg deps
#   make install-deps-all      both
#
# ── Engine (mk/, src/, include/) ───────────────────────────────────────────────────────
#   make debug                 build engine archives (debug)
#   make release               build engine archives (release)
#   make engine                build debug+release, dist, tools, and apps/demo/orosmo/
#   make dist                  package engine → dist/orosmo-pkg-<platform>.zip
#   make engine-tool           build the orosmo scaffolding tool (dist/orosmo-<platform>)
#   make sync-demo             fast sync of current BUILD_TYPE into demo/orosmo/
#   make install-demo          copy full dist package into demo/orosmo/
#   make clean / fclean        remove engine build artifacts (debug, dev and release; BUILD_TYPE=x: that one only)
#
# ── Demo (apps/demo/) ──────────────────────────────────────────────────────────────
#   make demo-debug            build demo (debug)
#   make demo-release          build demo (release)
#   make run                   run last built binary (debug or release, whichever is newer); builds debug if none exists
#                              options of the demo : make run ARGS="--scene lighting" (run-debug and run-release too)
#   make run-debug             build debug if needed, then run it
#   make run-release           build release if needed, then run it
#   make demo-run              alias for make run
#   make demo-install [pkg…]   add vcpkg dep(s) to demo
#   make demo-search kw        search vcpkg catalog
#   make demo-clean / fclean   remove demo build artifacts
#   make demo-package          demo release built against the engine package -> dist/orosmo-demo-<platform>.tar.gz (.zip)
#
# ── Simple API example (tools/engine-sdk/examples/complet) ─────────────────────────
#   make exemple               build it as a user project (build/exemple/projet), only what changed ; EXEMPLE_TYPE=release
#   make exemple-run           same, then run it : ARGS="--api opengl"
#   make addon-cost            MOD-10: the same effect in the engine and as an addon: picture, instructions and time compared (GPU)
#
# ── Architecture checks (docs/03 §8) — all blocking since M2: layers, API isolation (graphics APIs, GLFW, <windows.h>),
#    self-contained headers. Each script exits 1 on a violation (same commands as the CI). ──
# ── Affichage : dans un terminal, `make <buts>` passe par tools/build_progress.py (barre de progression, fichiers compilés, en
#    cours, à jour, restants). Commandes complètes : `make V=1 …` ; sans barre : `ORS_NO_PROGRESS=1 make …`. Hors terminal (CI,
#    redirection) et dans un sous-make : make habituel. ──
_ORS_FIRST := $(firstword $(MAKEFLAGS))
_ORS_DRY   := $(if $(filter -%,$(_ORS_FIRST)),,$(findstring n,$(_ORS_FIRST))$(findstring q,$(_ORS_FIRST)))
_ORS_WRAP  := $(if $(or $(ORS_PROGRESS),$(ORS_NO_PROGRESS),$(filter 1,$(V)),$(_ORS_DRY),$(filter-out 0,$(MAKELEVEL))),,$(shell test -t 2 && command -v python3 >/dev/null 2>&1 && echo 1))
ifeq ($(_ORS_WRAP),1)
_ORS_GOALS := $(or $(MAKECMDGOALS),ors-default-goal)
.PHONY: $(_ORS_GOALS)
$(firstword $(_ORS_GOALS)):
	@python3 tools/build_progress.py $(MAKE) $(MAKECMDGOALS)
# Les autres buts ne font rien (le script les transmet tous) ; le premier, même répété (`make check check`), garde sa recette.
_ORS_OTHERS := $(filter-out $(firstword $(_ORS_GOALS)),$(_ORS_GOALS))
ifneq ($(_ORS_OTHERS),)
$(sort $(_ORS_OTHERS)):
	@:
endif
else

# Les cibles de ce fichier appellent des sous-make (parallèles chacun en interne) : elles-mêmes s'exécutent l'une après l'autre,
# car plusieurs synchronisent le même SDK partagé (sync-demo remplace apps/demo/orosmo/includes) et `make -j2 viewer gallery`
# ferait disparaître les en-têtes sous la compilation de l'autre.
.NOTPARALLEL:

.PHONY: check check-repo check-layers check-api check-headers check-determinism check-game-static compile-commands
check: check-repo check-layers check-api check-headers check-determinism check-game-static

compile-commands:
	@python3 tools/gen_compile_commands.py --build-type $(BUILD_TYPE) --cxx "$(CXX)" --cc "$(CC)"

check-repo:
	@sh tools/check-repo.sh

check-layers:
	@python3 tools/check_layers.py --strict

check-api:
	@python3 tools/check_api_isolation.py --strict

check-headers:
	@python3 tools/check_headers.py --strict

# SIM-01 (A79 L3) : ni fonction transcendante, ni rand(), ni horloge dans le chemin rejoué de la simulation.
check-determinism:
	@python3 tools/check_deterministic_math.py

# GAME-02 (A79 L5, règle 13) : aucun état modifiable dans la bibliothèque de jeu, vérifié sur le binaire (nm).
check-game-static:
	@python3 tools/check_game_static.py

# ── Combined ──────────────────────────────────────────────────────────────────
#   make all-debug             engine debug → sync → demo debug
#   make all-release           engine release → sync → demo release
#   make clean-all             remove all engine/demo artifacts and vcpkg installs
#   make setup                 install engine deps + make engine + demo deps + demo debug
#   make setup-run             setup + run demo
#
# ── Release ───────────────────────────────────────────────────────────────────
#   make publish               bump patch (0.1.0 → 0.1.1), commit, tag, push
#   make publish VERSION=x.y.z bump to exact version, commit, tag, push
#                              Must be on main/master. VERSION must be > current.

SHELL      := sh
VCPKG      ?= vcpkg
BUILD_TYPE ?= debug
ENGINE_MK  := mk/engine.mk

# ── Linux (x86_64, arm64): link the apt packages into vcpkg_installed/ automatically ────────────
# Prerequisites (README.md): the apt packages, then `vcpkg install` at the repository root (vcpkg.json: glad, glm, msdfgen...).
# tools/setup-linux-deps.sh adds the apt packages to vcpkg_installed/<triplet>/ (marker file .apt-linked); make runs it
# when the marker is missing (first build, after `make clean-all`) or when include/glm is still the link to apt's glm of an
# install made before 2026-12-11 (glm now comes from vcpkg on Linux too: the script removes the link and asks for
# `vcpkg install`). `make setup` runs it again after `vcpkg install`.
_DEPS_OS   := $(shell uname -s 2>/dev/null)
_DEPS_ARCH := $(shell uname -m 2>/dev/null)
ifeq ($(_DEPS_OS),Linux)
_DEPS_TRIPLET := $(if $(filter x86_64,$(_DEPS_ARCH)),x64-linux,$(if $(filter aarch64 arm64,$(_DEPS_ARCH)),arm64-linux))
ifneq ($(_DEPS_TRIPLET),)
# Goals that compile nothing, or that install the dependencies: skipped only when every goal is one of them (`make fclean all-debug`
# is not).
_DEPS_FREE_GOALS := clean clean-all fclean demo-clean demo-fclean check check-repo check-layers check-api check-headers \
    check-determinism check-game-static info help setup setup-run install-deps install-deps-demo \
    install-deps-all
ifneq ($(filter-out $(_DEPS_FREE_GOALS),$(or $(MAKECMDGOALS),all)),)
# `bad` : glm missing (even with the marker), or still a link to apt's.
_DEPS_GLM := $(shell g=vcpkg_installed/$(_DEPS_TRIPLET)/include/glm; [ -f $$g/glm.hpp ] && [ ! -L $$g ] || echo bad)
ifneq ($(_DEPS_GLM)$(if $(wildcard vcpkg_installed/$(_DEPS_TRIPLET)/.apt-linked),,missing),)
$(info [deps] apt packages not linked yet, or glm of vcpkg missing: running tools/setup-linux-deps.sh)
_DEPS_RC := $(shell TRIPLET=$(_DEPS_TRIPLET) sh tools/setup-linux-deps.sh 1>&2; echo $$?)
ifneq ($(_DEPS_RC),0)
# Without vcpkg's glm the compiler would silently take /usr/include/glm (libglm-dev), if it is still installed.
ifneq ($(shell g=vcpkg_installed/$(_DEPS_TRIPLET)/include/glm; [ -f $$g/glm.hpp ] && [ ! -L $$g ] && echo ok),ok)
$(error glm now comes from vcpkg and is missing: do what the message above says, then 'make fclean demo-fclean', then make again)
endif
$(warning tools/setup-linux-deps.sh failed (see above): install the apt packages and run 'vcpkg install' as described in README.md)
endif
endif
endif
endif
endif

# In-repo layout: demo resources, shaders and tests live at the repository root; the engine is the SDK synced into
# apps/demo/orosmo/ (sync-demo), never an installed version.
# DEMO_NAME : name of the demo's release binary (apps/demo/bin/release/$(DEMO_NAME)). apps/demo/config.mk stays the template
# copied by `orosmo init` (PROJECT_NAME ?= {{PROJECT_NAME}}): the name comes from here, so a clean clone builds
# bin/release/Orosmo (A158 point 3 ; tools/perf_compare.py and tools/lighting_costs.py use the same name).
# SIMPLE_GAME= : the demo is not a game of the simple API (only its `lighting` scene uses it, started by its own options) :
# `make release` neither plays its scenes nor runs `--check-preload`, which the demo does not know (G1219).
DEMO_NAME  := Orosmo
DEMO_ARGS  := ENGINE_DIR=orosmo RES_DIR=../../res SHADER_DIR=../../shaders TEST_DIR=../../tests ICON_NAME=../../res/public/icon.ico \
              PROJECT_NAME=$(DEMO_NAME) SIMPLE_GAME=

# ── vcpkg ─────────────────────────────────────────────────────────────────────
.PHONY: install-deps install-deps-demo install-deps-all

install-deps:
	$(MAKE) -f $(ENGINE_MK) install VCPKG=$(VCPKG)

install-deps-demo:
	$(MAKE) -C apps/demo $(DEMO_ARGS) install VCPKG=$(VCPKG)

install-deps-all: install-deps install-deps-demo

# ── Engine ────────────────────────────────────────────────────────────────────
.PHONY: debug dev release engine dist engine-tool sync-demo install-demo clean fclean info

debug dev release:
	$(MAKE) -f $(ENGINE_MK) BUILD_TYPE=$@ $@

engine:
	$(MAKE) -f $(ENGINE_MK) engine

dist:
	$(MAKE) -f $(ENGINE_MK) dist

engine-tool:
	$(MAKE) -f $(ENGINE_MK) engine-tool

sync-demo:
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=$(BUILD_TYPE)

install-demo:
	$(MAKE) -f $(ENGINE_MK) install-demo

# Sans BUILD_TYPE sur la ligne de commande : debug, dev et release (le BUILD_TYPE par défaut de ce fichier, debug, n'était pas
# transmis et mk/engine.mk nettoyait seulement release). `make fclean BUILD_TYPE=debug` : ce type seulement.
_CLEAN_TYPES := $(if $(filter command line,$(origin BUILD_TYPE)),$(BUILD_TYPE),debug dev release)
clean:
	@for t in $(_CLEAN_TYPES); do $(MAKE) -f $(ENGINE_MK) clean BUILD_TYPE=$$t || exit 1; done

fclean:
	@for t in $(_CLEAN_TYPES); do $(MAKE) -f $(ENGINE_MK) fclean BUILD_TYPE=$$t || exit 1; done

# ── Demo ──────────────────────────────────────────────────────────────────────
# demo-test builds (release) and runs apps/demo's test suite
.PHONY: demo-test demo-debug demo-dev demo-release run run-debug run-release demo-run demo-clean demo-fclean
.PHONY: demo-install demo-search

demo-debug:
	$(MAKE) -C apps/demo $(DEMO_ARGS) debug

demo-dev:
	$(MAKE) -C apps/demo $(DEMO_ARGS) dev

demo-release:
	$(MAKE) -C apps/demo $(DEMO_ARGS) release

run:
	$(MAKE) -C apps/demo $(DEMO_ARGS) run

run-debug:
	$(MAKE) -C apps/demo $(DEMO_ARGS) run-debug

run-release:
	$(MAKE) -C apps/demo $(DEMO_ARGS) run-release

demo-run: run

demo-test:
	$(MAKE) -f $(ENGINE_MK) BUILD_TYPE=release release
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=release
	$(MAKE) -C apps/demo $(DEMO_ARGS) test

# Tests sans GPU ni fenêtre (unitaires) / seulement ceux qui en demandent un (intégration graphique : contexte OpenGL hors écran,
# fenêtre). `make demo-test` exécute les deux. ENGINE_TEST_REQUIRE_GPU=1 fait échouer (au lieu d'ignorer) un test GPU sans pilote.
# Un cas qui crée un périphérique va dans une suite de cette liste : suite entière, ou « <suite>/gpu » donnée au cas par
# `* doctest::test_suite("<suite>/gpu")` quand le reste de la suite n'a pas besoin de GPU. `demo-test-unit` pose
# ENGINE_TEST_NO_GPU=1 : les aides de création de périphérique des tests (tests/rhi/backends.hpp, gpu_fixture.hpp,
# tests/app/application_tests.cpp) y échouent au lieu d'ouvrir un pilote (A79 L15).
GPU_TEST_SUITES := rhi/opengl*,rhi/vulkan*,rhi/backend*,renderer/*,platform/window,ui/render,*/gpu,app/application-gpu,app/simple/gpu,anim/animated-model,anim/crowd,assets/texture
.PHONY: demo-test-unit demo-test-gpu
demo-test-unit: export ENGINE_TEST_NO_GPU := 1
demo-test-unit:
	$(MAKE) -f $(ENGINE_MK) BUILD_TYPE=release release
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=release
	$(MAKE) -C apps/demo $(DEMO_ARGS) TEST_ARGS='--test-suite-exclude=$(GPU_TEST_SUITES)' test
demo-test-gpu:
	$(MAKE) -f $(ENGINE_MK) BUILD_TYPE=release release
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=release
	$(MAKE) -C apps/demo $(DEMO_ARGS) TEST_ARGS='--test-suite=$(GPU_TEST_SUITES)' test

# ── Demo headless captures (HUD, UI tabs, themes, dropdown/tooltip/dialog/menu/notification) ──
DEMO_BIN := apps/demo/bin/debug/main$(if $(filter Windows_NT,$(OS)),.exe)
.PHONY: demo-capture demo-vulkan-check
demo-capture: all-debug
	./$(DEMO_BIN) --api opengl --headless --ui hud --capture build/demo-capture/hud --capture-frames 5
	./$(DEMO_BIN) --api opengl --headless --ui off --shadows on --capture build/demo-capture/shadows --capture-frames 5
	@# REN-07/08 (A162 point 29) : ombres en cascade et scène mixte (transparents, 2D du monde) comparées à leurs références.
	python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-demo-shadows-1280x720.png build/demo-capture/shadows/scene.png \
	    --tolerance 8 --max-diff-percent 2
	./$(DEMO_BIN) --api opengl --headless --ui off --scene mixed --capture build/demo-capture/mixed --capture-frames 5
	python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-mixed-1280x720.png build/demo-capture/mixed/scene.png \
	    --tolerance 8 --max-diff-percent 2
	@# M10, M10 bis (A162 point 30) : scène de l'éclairage avancé, image fixée par le nombre d'images (pas par l'horloge).
	./$(DEMO_BIN) --api opengl --headless --scene lighting --capture build/demo-capture/lighting --capture-frames 5
	python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-lighting-1280x720.png build/demo-capture/lighting/scene.png \
	    --tolerance 8 --max-diff-percent 2
	for tab in scene widgets controls color windows layout themes; do \
	    ./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab $$tab --capture build/demo-capture/dark-$$tab --capture-frames 5 || exit 1; done
	./$(DEMO_BIN) --api opengl --headless --ui full --theme light --tab widgets --capture build/demo-capture/light-widgets --capture-frames 5
	./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab widgets --click fruit --capture build/demo-capture/dark-dropdown-open --capture-frames 5
	./$(DEMO_BIN) --api opengl --headless --ui full --theme light --tab widgets --hover volume --capture-frames 60 --capture build/demo-capture/light-tooltip
	./$(DEMO_BIN) --api opengl --headless --ui full --theme framed --tab themes --capture build/demo-capture/framed-themes --capture-frames 5
	@# Thème argile (charte du site) : onglet Contrôles avec l'anneau de focus, l'image de la Fig. 4 de la vitrine.
	./$(DEMO_BIN) --api opengl --headless --ui full --theme argile --tab controls --focus detailMedium --capture build/demo-capture/argile-controls-focus --capture-frames 5
	test -s build/demo-capture/argile-controls-focus/ui.png
	./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab windows --click openDialog --capture build/demo-capture/dark-dialog --capture-frames 5
	./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab windows --click menuFile --capture build/demo-capture/dark-menu --capture-frames 5
	./$(DEMO_BIN) --api opengl --headless --ui full --theme light --tab windows --click notifyWarning --capture build/demo-capture/light-notification --capture-frames 5
	@# REN-17/18 : post-traitements (--post hdr|bloom|full) comparés à leurs références (tolérance de llvmpipe contre un GPU).
	for post in hdr bloom full; do \
	    ./$(DEMO_BIN) --api opengl --headless --ui off --post $$post --capture build/demo-capture/post-$$post --capture-frames 5 || exit 1; \
	    python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-post-$$post-1280x720.png build/demo-capture/post-$$post/scene.png \
	        --tolerance 8 --max-diff-percent 2 || exit 1; done
	./$(DEMO_BIN) --api opengl --headless --ui off --scene mixed --post full --capture build/demo-capture/mixed-post-full --capture-frames 5
	python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-mixed-post-full-1280x720.png build/demo-capture/mixed-post-full/scene.png \
	    --tolerance 8 --max-diff-percent 2
	@# REN-39 : ombre des vitres tramée (--transparent-shadow dithered) comparée à sa référence.
	./$(DEMO_BIN) --api opengl --headless --ui off --scene mixed --shadows on --transparent-shadow dithered --capture build/demo-capture/mixed-shadow-dithered --capture-frames 5
	python3 tools/compare_png.py docs/BASELINE/reference/scene-opengl-mixed-shadow-dithered-1280x720.png build/demo-capture/mixed-shadow-dithered/scene.png \
	    --tolerance 8 --max-diff-percent 2
	@# M6 : personnage skinné animé (glTF généré puis importé) et foule de 1000 agents (un draw call par primitive skinnée).
	./$(DEMO_BIN) --api opengl --headless --ui hud --scene anim --capture build/demo-capture/anim --capture-frames 30
	test -s build/demo-capture/anim/scene.png
	@# UI-04, UI-10 (A79 lot L10) : outils de debug (F12) ouverts sur chaque onglet, au-dessus de l'interface complète.
	for tab in widgets console entities profiler; do \
	    ./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab widgets --debug-tab $$tab --capture build/demo-capture/debug-tools-$$tab --capture-frames 30 || exit 1; \
	    test -s build/demo-capture/debug-tools-$$tab/ui.png || exit 1; done
	test -s build/demo-capture/dark-widgets/ui.png
	test -s build/demo-capture/light-widgets/ui.png
	@# compare_png.py : code 0 = identiques (erreur ici) ; 1 + ligne DIFFERENT = images différentes (attendu) ; autre = erreur d'exécution.
	@out=$$(python3 tools/compare_png.py build/demo-capture/dark-widgets/ui.png build/demo-capture/light-widgets/ui.png); rc=$$?; \
	if [ $$rc -eq 0 ]; then echo "demo-capture : les captures dark et light sont identiques"; exit 1; \
	elif [ $$rc -eq 1 ] && printf '%s\n' "$$out" | grep -q '^DIFFERENT'; then echo "demo-capture : OK (dark != light)"; \
	else echo "demo-capture : erreur du comparateur (code $$rc) : $$out"; exit 1; fi
	@# UI-09 : focus clavier sur un bouton radio de l'onglet Contrôles, anneau de focus du thème comparé à sa référence, et absent sans focus.
	./$(DEMO_BIN) --api opengl --headless --ui full --theme dark --tab controls --focus detailMedium --capture build/demo-capture/dark-controls-focus --capture-frames 5
	python3 tools/compare_png.py docs/BASELINE/reference/ui-opengl-controls-focus-1280x720.png build/demo-capture/dark-controls-focus/ui.png \
	    --tolerance 8 --max-diff-percent 2
	@out=$$(python3 tools/compare_png.py build/demo-capture/dark-controls/ui.png build/demo-capture/dark-controls-focus/ui.png); rc=$$?; \
	if [ $$rc -eq 0 ]; then echo "demo-capture : l'anneau de focus n'est pas dessiné"; exit 1; \
	elif [ $$rc -eq 1 ] && printf '%s\n' "$$out" | grep -q '^DIFFERENT'; then echo "demo-capture : OK (anneau de focus)"; \
	else echo "demo-capture : erreur du comparateur (code $$rc) : $$out"; exit 1; fi

# M4 : la démo donne la même image dans la tolérance en Vulkan et en OpenGL, et les couches de validation Vulkan (synchronisation
# comprise) restent silencieuses (0 message). `make demo-vulkan-check FULL=1` ajoute tous les onglets de demo-capture.
demo-vulkan-check: all-debug
	python3 tools/demo_parity.py --bin $(DEMO_BIN) --out build/demo-parity $(if $(FULL),--full)

# ── Démo à télécharger (M10 bis L18, A139 Q22) ───────────────────────────────────────────────────────────────────────────
#   make demo-package   la démo release construite comme le projet d'un utilisateur : ses sources (apps/demo : src/, assets/,
#                       Makefile, config.mk) copiées dans build/demo-package/<plateforme>/projet, compilées contre le paquet du
#                       moteur (dist/orosmo-pkg-<plateforme>.zip, construit s'il manque : bibliothèques tierces statiques de deps/,
#                       shaders, police et thèmes du paquet), sans libstdc++ ni libgcc partagées ; puis archivée avec ce
#                       qu'elle lit à l'exécution (res/ : shaders, police, thèmes ; assets/ compilés par `make release`), un
#                       README (apps/demo/package/README.md), LICENSE, THIRD_PARTY_NOTICES.md et les licences de deps/ :
#                       dist/orosmo-demo-<plateforme>.tar.gz (Windows : .zip). Même commande en CI (build-engine.yml).
#   La démo cherche res/ et assets/ à côté de son programme (setWorkingDirectoryToExecutable) : l'archive se lance de n'importe où.
DEMO_PKG_PLATFORM = $(shell $(MAKE) -s -f $(ENGINE_MK) print-platform)
DEMO_PKG_ROOT     = build/demo-package/$(DEMO_PKG_PLATFORM)
DEMO_PKG_NAME     = orosmo-demo-$(DEMO_PKG_PLATFORM)
DEMO_PKG_ENGINE   = $(abspath $(DEMO_PKG_ROOT))/engine/pkg-$(DEMO_PKG_PLATFORM)
DEMO_PKG_OUT      = $(DEMO_PKG_ROOT)/$(DEMO_PKG_NAME)
DEMO_PKG_EXE      = $(if $(filter Windows_NT,$(OS)),.exe)
# Bibliothèques du compilateur liées dans le programme : Windows (MinGW) sans libstdc++-6.dll, libgcc_s_seh-1.dll ni
# libwinpthread-1.dll à côté ; Linux sans dépendre de la version de libstdc++ du système (glibc reste partagée).
DEMO_PKG_LDLIBS   = $(if $(filter Windows_NT,$(OS)),-static,-static-libstdc++ -static-libgcc)
.PHONY: demo-package
demo-package:
	@# Un paquet déjà dans dist/ est repris tel quel (la CI le construit juste avant) : en local, supprimer dist/orosmo-pkg-*.zip
	@# pour construire la démo contre le moteur des sources actuelles.
	@p=$(DEMO_PKG_PLATFORM); if test -f dist/orosmo-pkg-$$p.zip; then \
	    echo "demo-package : paquet existant repris : dist/orosmo-pkg-$$p.zip (le supprimer pour le refaire)"; \
	    else $(MAKE) -f $(ENGINE_MK) dist/orosmo-pkg-$$p.zip; fi
	rm -rf $(DEMO_PKG_ROOT)
	mkdir -p $(DEMO_PKG_ROOT)/engine $(DEMO_PKG_ROOT)/projet
	cd $(DEMO_PKG_ROOT)/engine && unzip -q "$(abspath dist)/orosmo-pkg-$(DEMO_PKG_PLATFORM).zip"
	test -f "$(DEMO_PKG_ENGINE)/make/engine.mk" && test -d "$(DEMO_PKG_ENGINE)/deps/lib"
	cp -r apps/demo/src apps/demo/assets apps/demo/Makefile apps/demo/config.mk $(DEMO_PKG_ROOT)/projet/
	@# Moteur imposé (ENGINE_DIR et _ENGINE_MK, comme `orosmo build` : un config.local.mk ne les change pas), nom et SIMPLE_GAME
	@# du dépôt (DEMO_ARGS).
	$(MAKE) -C $(DEMO_PKG_ROOT)/projet release ENGINE_DIR="$(DEMO_PKG_ENGINE)" _ENGINE_MK="$(DEMO_PKG_ENGINE)/make/engine.mk" \
	    PROJECT_NAME=$(DEMO_NAME) ICON_NAME="$(abspath res/public/icon.ico)" SIMPLE_GAME= EXTRA_LDLIBS="$(DEMO_PKG_LDLIBS)"
	mkdir -p $(DEMO_PKG_OUT)
	cp -r $(DEMO_PKG_ROOT)/projet/bin/release/. $(DEMO_PKG_OUT)/
	test -x $(DEMO_PKG_OUT)/$(DEMO_NAME)$(DEMO_PKG_EXE) && test -d $(DEMO_PKG_OUT)/res/shader/rhi && test -d $(DEMO_PKG_OUT)/res/themes \
	    && test -d $(DEMO_PKG_OUT)/res/fonts && test -s $(DEMO_PKG_OUT)/assets/verre.asset
	sed "s/@VERSION@/$$(cat "$(DEMO_PKG_ENGINE)/VERSION")/g; s/@PLATFORM@/$(DEMO_PKG_PLATFORM)/g; s/@PROGRAM@/$(DEMO_NAME)$(DEMO_PKG_EXE)/g" \
	    apps/demo/package/README.md > $(DEMO_PKG_OUT)/README.md
	cp LICENSE THIRD_PARTY_NOTICES.md $(DEMO_PKG_OUT)/
	mkdir -p $(DEMO_PKG_OUT)/licenses && cp -r "$(DEMO_PKG_ENGINE)/deps/licenses/." $(DEMO_PKG_OUT)/licenses/
	@# Aucune bibliothèque partagée dans l'archive (tout est lié dans le programme) ; dans le programme, seulement celles du système.
	@test -z "$$(find $(DEMO_PKG_OUT) \( -name '*.so' -o -name '*.so.*' -o -name '*.dll' -o -name '*.dylib' -o -name '*.a' \) -print)" \
	    || { echo "demo-package : bibliothèque dans l'archive"; exit 1; }
	@if command -v ldd >/dev/null 2>&1 && [ "$$(uname -s)" = Linux ]; then \
	    ldd $(DEMO_PKG_OUT)/$(DEMO_NAME) | tee $(DEMO_PKG_ROOT)/ldd.txt; \
	    ! grep -E 'libstdc\+\+|libgcc_s|libshaderc|libfreetype|libpng|libbrotli|libglfw|not found' $(DEMO_PKG_ROOT)/ldd.txt \
	    || { echo "demo-package : bibliothèque partagée inattendue (ci-dessus)"; exit 1; }; fi
	@# Windows (MinGW) : les DLL importées sont affichées ; échec si une DLL de MinGW ou d'une dépendance tierce reste (-static).
	@if [ "$(OS)" = Windows_NT ] && command -v objdump >/dev/null 2>&1; then \
	    objdump -p $(DEMO_PKG_OUT)/$(DEMO_NAME).exe | grep 'DLL Name' | tee $(DEMO_PKG_ROOT)/dlls.txt; \
	    ! grep -iE 'libstdc\+\+|libgcc_s|libwinpthread|libfreetype|libpng|libbrotli|libbz2|zlib1|glfw3|libshaderc' $(DEMO_PKG_ROOT)/dlls.txt \
	    || { echo "demo-package : DLL inattendue (ci-dessus)"; exit 1; }; fi
	mkdir -p dist
	@if [ "$(OS)" = Windows_NT ]; then \
	    rm -f dist/$(DEMO_PKG_NAME).zip && cd $(DEMO_PKG_ROOT) && zip -qr "$(abspath dist)/$(DEMO_PKG_NAME).zip" $(DEMO_PKG_NAME); \
	else \
	    tar -czf dist/$(DEMO_PKG_NAME).tar.gz -C $(DEMO_PKG_ROOT) $(DEMO_PKG_NAME); fi
	@ls -l dist/$(DEMO_PKG_NAME).*

# ── BLD-02 / A76 : de bout en bout depuis le paquet (sans les sources du moteur ni vcpkg), par le chemin de l'utilisateur ──
#   make e2e-init   paquet + outil `orosmo` construits ; OROSMO_HOME isolé dans build/e2e/<date>/home ; l'outil y est copié dans
#                   bin/ (comme install.sh) et mis en tête du PATH ;
#                   `orosmo install --package <zip>` installe le moteur dans home/engines/<version>, mis ensuite en LECTURE
#                   SEULE : rien ne doit y écrire ; contenu vérifié (deps/ sans bibliothèque partagée, VERSION, LICENSE,
#                   aucun module procédural) ;
#                   `orosmo init` d'un projet neuf (sans réseau : OROSMO_DOWNLOAD_BASE = un faux dossier de release avec
#                   SHA256SUMS), `make debug` SANS ENGINE_DIR (le Makefile du projet trouve le moteur par `orosmo path`),
#                   aucun vcpkg_installed, Generated/ dans le projet ; `orosmo build --json` ; `orosmo run -- --api opengl
#                   --headless …` (capture) si E2E_RUN_GRAPHICS=1 ; code du tutoriel 3D du site extrait de la page et compilé
#                   (A79 L14) ; exemple minimal copié hors du moteur et compilé ; CMake.
#   Chaque lancement a son dossier (rien n'est effacé ; les droits d'écriture du moteur installé sont rendus à la fin).
E2E_RUN      := build/e2e/$(shell date +%Y%m%d-%H%M%S)
E2E_PLATFORM  = $(shell $(MAKE) -s -f $(ENGINE_MK) print-platform)
E2E_EXE       = $(if $(filter Windows_NT,$(OS)),.exe)
# 1 : e2e-init lance aussi le projet créé (OpenGL 4.3 requis : Linux, ou Mesa sous xvfb). 0 : seulement compiler et lier (macOS ≤ 4.1, Windows sans GPU).
E2E_RUN_GRAPHICS ?= 1
# GAME-06 : durée maximale « .cpp du jeu modifié -> code rechargé » (5 s sur la machine de référence ; plus large en CI).
E2E_RELOAD_MAX ?= 5
E2E_HOME      = $(abspath $(E2E_RUN))/home
E2E_PKG       = $(abspath dist)/orosmo-pkg-$(E2E_PLATFORM).zip
E2E_TOOL      = $(E2E_HOME)/bin/orosmo$(E2E_EXE)
# Environnement de l'utilisateur après install.sh : OROSMO_HOME, outil dans le PATH ; faux serveur de release (aucun réseau).
# Les commandes `orosmo` partent d'un environnement de shell (sans les variables du make appelant) ; `$(MAKE)` garde son jobserver.
# bin/ entre dans le PATH par `pwd` : sous MSYS2, un chemin D:/… casserait le PATH (séparé par « : »).
E2E_VARS      = OROSMO_HOME="$(E2E_HOME)" OROSMO_DOWNLOAD_BASE="$(abspath $(E2E_RUN))/release" PATH="$$(cd "$(E2E_HOME)/bin" && pwd):$$PATH"
E2E_ENV       = env -u ENGINE_DIR $(E2E_VARS)
E2E_SH        = env -u ENGINE_DIR -u MAKEFLAGS -u MFLAGS -u MAKELEVEL $(E2E_VARS)
# Dossier du moteur installé : écrit par `orosmo path` pendant la recette (lu par le shell, pas par make).
E2E_ENGINE    = $$(cat "$(abspath $(E2E_RUN))/engine-dir")
.PHONY: e2e-init
e2e-init:
	$(MAKE) -f $(ENGINE_MK) engine-tool
	mkdir -p $(E2E_HOME)/bin $(E2E_RUN)/release $(E2E_RUN)/minimal
	cp "$(abspath dist)/orosmo-$(E2E_PLATFORM)$(E2E_EXE)" "$(E2E_TOOL)"
	cp "$(E2E_PKG)" $(E2E_RUN)/release/
	cd $(E2E_RUN)/release && { sha256sum orosmo-pkg-$(E2E_PLATFORM).zip 2>/dev/null || shasum -a 256 orosmo-pkg-$(E2E_PLATFORM).zip; } > SHA256SUMS
	$(E2E_SH) orosmo install --package "$(E2E_PKG)"
	v=$$(ls "$(E2E_HOME)/engines") && $(E2E_SH) orosmo path "$$v" > "$(abspath $(E2E_RUN))/engine-dir"
	@echo "e2e-init : moteur installé dans $(E2E_ENGINE)"
	test -x "$(E2E_ENGINE)/tools/cui$(E2E_EXE)"
	test -f "$(E2E_ENGINE)/tools/build_progress.py"   # barre de progression du projet (Makefile du modèle)
	test -s "$(E2E_ENGINE)/VERSION" && test -s "$(E2E_ENGINE)/LICENSE"
	test -d "$(E2E_ENGINE)/deps/include" && test -d "$(E2E_ENGINE)/deps/lib"
	@test -z "$$(find "$(E2E_ENGINE)/deps" \( -name '*.so' -o -name '*.so.*' -o -name '*.dylib' -o -name '*.dll' -o -name 'libvulkan*' \) -print)" \
	    || { echo "e2e-init : bibliothèque partagée ou chargeur Vulkan dans deps/"; exit 1; }
	@e="$(E2E_ENGINE)"; for f in includes/orosmo/world includes/orosmo/renderer/terrain_renderer.hpp \
	    lib/debug/libworld.a lib/release/libworld.a lib/debug/libterrain_renderer.a lib/release/libterrain_renderer.a \
	    shaders/rhi/terrain.vert shaders/rhi/terrain.frag examples/terrain_gen examples/terrain_viewer; do \
	    test ! -e "$$e/$$f" || { echo "e2e-init : module procédural dans le paquet : $$f"; exit 1; }; done
	cp "$(E2E_ENGINE)/examples/minimal/main.cpp" "$(E2E_ENGINE)/examples/minimal/Makefile" $(E2E_RUN)/minimal/
	chmod -R a-w "$(E2E_ENGINE)"
	cd $(E2E_RUN) && $(E2E_SH) orosmo init mygame
	test ! -e $(E2E_RUN)/mygame/vcpkg_installed && test ! -e $(E2E_RUN)/mygame/orosmo
	grep -q "^OROSMO_VERSION *:= *$$(cat "$(E2E_ENGINE)/VERSION")" $(E2E_RUN)/mygame/config.mk
	@# Sans ENGINE_DIR : le Makefile du projet appelle `orosmo path $(OROSMO_VERSION)` (outil trouvé dans le PATH).
	cd $(E2E_RUN)/mygame && $(E2E_ENV) $(MAKE) debug
	test -n "$$(find $(E2E_RUN)/mygame/Generated -name '*.gen.cpp')"   # sortie de cui dans le projet
	@# API-07 : l'exemple complet de l'API simple, livré dans le paquet, se construit comme un projet (et se lance avec un GPU).
	@# MOD-09 : `--template demo` prend cet exemple dans le moteur : src/, assets/ (API-22) et res/ (ses sons, API-17, et la police et les
	@# thèmes du moteur), modifiables même si le moteur est en lecture seule.
	cd $(E2E_RUN) && $(E2E_SH) orosmo init exemple --template demo
	test -w $(E2E_RUN)/exemple/src/main.cpp && test -d $(E2E_RUN)/exemple/res/fonts && test -d $(E2E_RUN)/exemple/res/themes
	test -s $(E2E_RUN)/exemple/res/sons/rebond.ogg && test -s $(E2E_RUN)/exemple/res/sons/menu.ogg
	@# API-22 : les objets et le groupe de l'exemple (assets/) ; `make release` les compile, le programme final lit les `.asset`.
	cd $(E2E_RUN)/exemple && $(E2E_ENV) $(MAKE) release
	cd $(E2E_RUN)/exemple && test -s bin/release/assets/rochers.asset && test -s bin/release/assets/props/rocher.asset && test -s bin/release/assets/props/borne.asset
	@# API-33, API-36 : `make release` a joué les scènes jamais analysées (debug, sans fenêtre) avant la version finale : un fichier
	@# par scène dans assets/preload/, compilé en `.preload.asset` à côté du programme ; la version finale les trouve (--check-preload).
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/exemple && test ! -e assets/preload.learned.json && test ! -e bin/release/assets/preload.learned.json \
	      && for s in menu balle collecte chargement; do test -s assets/preload/$$s.preload.json && test -s bin/release/assets/preload/$$s.preload.asset \
	           && grep -q "\"scene\": \"$$s\"" assets/preload/$$s.preload.json || { echo "e2e-init : scène $$s sans préchargement appris"; exit 1; }; done \
	      && ./bin/release/exemple$(E2E_EXE) --check-preload > ../check-preload.txt 2>&1 && grep -q 'scenes were analysed' ../check-preload.txt \
	      && ! grep -q 'warning' ../check-preload.txt; \
	  fi
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/exemple && ./bin/release/exemple$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/capture-exemple" --capture-frames 5 \
	      && test -s "$(abspath $(E2E_RUN))/capture-exemple/ui.png"; \
	  fi
	@# API-21 : le dossier assets/ du projet (un objet, un groupe, un LOD) n'est compilé qu'en release (`orosmo build-assets` ou
	@# `make release`) ; debug ne compile rien ; deux compilations donnent les mêmes octets.
	@# G846 : make 3.81 (macOS) compare les dates à la seconde près ; copiés dans la seconde de `make release`, les fichiers ne sont
	@# pas plus récents que l'estampille : on la retire (et de même avant chaque fichier écrit juste après une compilation).
	cp -r tools/e2e/assets/. $(E2E_RUN)/exemple/assets/ && rm -f $(E2E_RUN)/exemple/obj/release/assets.stamp
	cd $(E2E_RUN)/exemple && $(E2E_ENV) $(MAKE) debug && test ! -e bin/debug/assets
	@# API-22 : le programme de debug lit les JSON de assets/ (le menu charge le groupe `rochers` ; une erreur arrête le jeu, code 1).
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/exemple && ./bin/debug/main$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/capture-exemple-debug" --capture-frames 5 \
	      && test -s "$(abspath $(E2E_RUN))/capture-exemple-debug/ui.png"; \
	  fi
	cd $(E2E_RUN)/exemple && $(E2E_SH) orosmo build-assets
	cd $(E2E_RUN)/exemple && test -s bin/release/assets/scene.asset && test -s bin/release/assets/props/quad.asset && test -s bin/release/assets/props/cube.asset
	cd $(E2E_RUN)/exemple && rm -rf "$(abspath $(E2E_RUN))/assets-1" && cp -r bin/release/assets "$(abspath $(E2E_RUN))/assets-1" \
	    && rm -rf bin/release/assets obj/release/assets.stamp && $(E2E_SH) orosmo build-assets && diff -r bin/release/assets "$(abspath $(E2E_RUN))/assets-1"
	cd $(E2E_RUN)/exemple && rm -f obj/release/assets.stamp && printf '{"version":1,"mesh":"props/ghost.glb"}' > assets/broken.object.json \
	    && { ! $(E2E_ENV) $(MAKE) assets 2>"$(abspath $(E2E_RUN))/assets-error.txt"; } && grep -q "broken.object.json" "$(abspath $(E2E_RUN))/assets-error.txt" && rm assets/broken.object.json
	@# API-09 : le programme de départ de `orosmo init --simple` se construit (et se lance avec un GPU).
	cd $(E2E_RUN) && $(E2E_SH) orosmo init simplegame --simple
	cd $(E2E_RUN)/simplegame && $(E2E_ENV) $(MAKE) release
	@# API-36 : sa scène, jamais analysée, est jouée par `make release` (un projet sans assets/ le reçoit), compilée, trouvée.
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/simplegame && test -s assets/preload/level.preload.json && test -s bin/release/assets/preload/level.preload.asset \
	      && ./bin/release/simplegame$(E2E_EXE) --check-preload > ../check-preload-simple.txt 2>&1 && grep -q 'scenes were analysed' ../check-preload-simple.txt; \
	  fi
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/simplegame && ./bin/release/simplegame$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/capture-simple" --capture-frames 5 \
	      && test -s "$(abspath $(E2E_RUN))/capture-simple/ui.png"; \
	  fi
	@# MOD-09 : modèle `minimal`, puis ce projet enregistré comme modèle par défaut : un projet neuf en part, sans les sorties de
	@# compilation, et se construit.
	cd $(E2E_RUN) && $(E2E_SH) orosmo init minimalgame --template minimal
	cd $(E2E_RUN)/minimalgame && $(E2E_ENV) $(MAKE) debug
	cd $(E2E_RUN) && $(E2E_SH) orosmo template add mine minimalgame && $(E2E_SH) orosmo template set-default mine && $(E2E_SH) orosmo template list
	cd $(E2E_RUN) && $(E2E_SH) orosmo init frommine && test ! -e frommine/bin && test ! -e frommine/obj \
	    && grep -q "^PROJECT_NAME  *?= frommine$$" frommine/config.mk
	cd $(E2E_RUN)/frommine && $(E2E_ENV) $(MAKE) debug
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/frommine && ./bin/debug/main$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/capture-frommine" --capture-frames 5 \
	      && test -s "$(abspath $(E2E_RUN))/capture-frommine/scene.png"; \
	  fi
	cd $(E2E_RUN) && $(E2E_SH) orosmo template remove mine
	@# MOD-03 (M11 L3) : deux addons (tools/e2e/addon : sources C++ et C, shaders, ressources ; archive précompilée) installés puis
	@# compilés et liés sans toucher au Makefile du projet ; appelés par le programme et par la bibliothèque de jeu rechargeable. Un
	@# addon retiré ne laisse rien dans la version finale.
	cp -r tools/e2e/addon $(E2E_RUN)/addon && mkdir -p $(E2E_RUN)/addon/closed/lib
	cd $(E2E_RUN)/addon/closed && $(CXX) -std=c++23 -O1 -fPIC -Iinclude -c closed.cpp -o closed.o && $(AR) rcs lib/libclosed.a closed.o \
	    && sed -e "s/@ENGINE@/$$(cat "$(E2E_ENGINE)/VERSION")/" -e "s/@PLATFORM@/$(E2E_PLATFORM)/" module.json.in > module.json
	cd $(E2E_RUN) && $(E2E_SH) orosmo init addongame --template simple && $(E2E_SH) orosmo addon add -C addongame addon/closed addon/tint
	cp $(E2E_RUN)/addon/game/main.cpp $(E2E_RUN)/addongame/src/ && cp $(E2E_RUN)/addon/game/scenes/level.hpp $(E2E_RUN)/addongame/src/scenes/
	cd $(E2E_RUN)/addongame && $(E2E_ENV) $(MAKE) debug && ./bin/debug/main$(E2E_EXE) | grep -q "program: tint 42" \
	    && test -s bin/debug/res/addons/tint/shader/tint.frag && test -s bin/debug/res/addons/tint/res/tint.txt
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/addongame && ./bin/debug/main$(E2E_EXE) --api opengl --headless --capture "$(abspath $(E2E_RUN))/capture-addon" \
	        --capture-frames 2 > ../addon-run.txt 2>&1 && grep -q "module: tint started" ../addon-run.txt \
	      && grep -q "game: tint 7, closed 5" ../addon-run.txt; \
	  fi
	cd $(E2E_RUN)/addongame && $(E2E_ENV) $(MAKE) release OROSMO_PRELOAD=learn && ./bin/release/addongame$(E2E_EXE) | grep -q "program: tint 42" \
	    && test -d bin/release/res/addons/tint
	cd $(E2E_RUN)/addongame && { ! $(E2E_SH) orosmo addon remove tint 2>/dev/null; } && $(E2E_SH) orosmo addon remove closed && $(E2E_SH) orosmo addon remove tint \
	    && test ! -e addons && test ! -e orosmo.lock
	cp $(E2E_RUN)/simplegame/src/main.cpp $(E2E_RUN)/addongame/src/ && cp $(E2E_RUN)/simplegame/src/scenes/level.hpp $(E2E_RUN)/addongame/src/scenes/
	cd $(E2E_RUN)/addongame && $(E2E_ENV) $(MAKE) release OROSMO_PRELOAD=learn && test ! -e bin/release/res/addons
	@# Un jeu qui a son propre res/addons/ le garde dans la version finale (revue de #220).
	cp -r "$(E2E_ENGINE)/res" $(E2E_RUN)/addongame/res && chmod -R u+w $(E2E_RUN)/addongame/res && mkdir -p $(E2E_RUN)/addongame/res/addons \
	    && echo mine > $(E2E_RUN)/addongame/res/addons/mine.txt
	cd $(E2E_RUN)/addongame && $(E2E_ENV) $(MAKE) release OROSMO_PRELOAD=learn && test -s bin/release/res/addons/mine.txt
	@# MOD-04 (M11 L7) : le module pilote, film-grain, dans un projet générique. Sans lui, aucun module ; ajouté par son nom (mode livré
	@# avec le moteur), l'image change et reste la même d'un lancement à l'autre ; empaqueté puis installé depuis l'archive (mode addon),
	@# ce sont les mêmes fichiers.
	cd $(E2E_RUN) && $(E2E_SH) orosmo init graingame --template minimal && test ! -e graingame/addons
	cd $(E2E_RUN)/graingame && $(E2E_SH) orosmo addon list --available | grep -q "film-grain"
	cd $(E2E_RUN)/graingame && $(E2E_ENV) $(MAKE) debug
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN)/graingame && ./bin/debug/main$(E2E_EXE) --api opengl --headless --capture "$(abspath $(E2E_RUN))/grain-off" --capture-frames 5; \
	  fi
	cd $(E2E_RUN)/graingame && $(E2E_SH) orosmo addon add film-grain && $(E2E_ENV) $(MAKE) debug && test -s bin/debug/res/addons/film-grain/res/grain.png
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    for i in 1 2; do (cd $(E2E_RUN)/graingame && ./bin/debug/main$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/grain-on-$$i" --capture-frames 5) || exit 1; done; \
	    python3 tools/compare_png.py $(E2E_RUN)/grain-on-1/scene.png $(E2E_RUN)/grain-on-2/scene.png --tolerance 0 || exit 1; \
	    out=$$(python3 tools/compare_png.py $(E2E_RUN)/grain-off/scene.png $(E2E_RUN)/grain-on-1/scene.png); rc=$$?; \
	    if [ $$rc -ne 1 ] || ! printf '%s\n' "$$out" | grep -q '^DIFFERENT'; then echo "e2e-init : film-grain ne change pas l'image ($$out)"; exit 1; fi; \
	  fi
	cp $(E2E_RUN)/graingame/orosmo.lock $(E2E_RUN)/grain-bundled.lock
	cd $(E2E_RUN) && $(E2E_SH) orosmo addon pack "$(CURDIR)/modules/film-grain" -o packed && $(E2E_SH) orosmo addon add -C graingame packed/orosmo-addon-film-grain-*.zip
	@test "$$(grep sha256 $(E2E_RUN)/grain-bundled.lock)" = "$$(grep sha256 $(E2E_RUN)/graingame/orosmo.lock)" \
	    || { echo "e2e-init : le module empaqueté n'est pas celui du moteur"; exit 1; }
	@# MOD-11 (M11 L10) : l'exemple d'addon de rendu du guide (calcul, tampons gardés, culling et dessin indirect), pris dans le paquet, avec
	@# film-grain : construit, il change l'image, qui est la même d'un lancement à l'autre.
	cd $(E2E_RUN)/graingame && $(E2E_SH) orosmo addon add "$(E2E_ENGINE)/examples/render-addon" && $(E2E_ENV) $(MAKE) debug \
	    && test -s bin/debug/res/addons/block-field/shader/cull.comp
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    for i in 1 2; do (cd $(E2E_RUN)/graingame && ./bin/debug/main$(E2E_EXE) --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/blocks-$$i" --capture-frames 5) || exit 1; done; \
	    python3 tools/compare_png.py $(E2E_RUN)/blocks-1/scene.png $(E2E_RUN)/blocks-2/scene.png --tolerance 0 || exit 1; \
	    out=$$(python3 tools/compare_png.py $(E2E_RUN)/grain-on-1/scene.png $(E2E_RUN)/blocks-1/scene.png); rc=$$?; \
	    if [ $$rc -ne 1 ] || ! printf '%s\n' "$$out" | grep -q '^DIFFERENT'; then echo "e2e-init : render-addon ne change pas l'image ($$out)"; exit 1; fi; \
	  fi
	@# G1512 : le dernier addon retiré, le programme est refait sans lui et retrouve l'image de départ ; rien à refaire ensuite.
	@# La date du programme est mise dans le futur : il est refait même si aucun fichier n'est plus récent (make 3.81 de macOS, dates à la seconde).
	touch -t 203001010000 $(E2E_RUN)/graingame/bin/debug/main$(E2E_EXE)
	cd $(E2E_RUN)/graingame && grep -aq block_field bin/debug/main$(E2E_EXE) && $(E2E_SH) orosmo addon remove film-grain \
	    && $(E2E_SH) orosmo addon remove block-field && $(E2E_ENV) $(MAKE) debug
	@if grep -aq -e block_field -e film_grain $(E2E_RUN)/graingame/bin/debug/main$(E2E_EXE); then \
	    echo "e2e-init : un addon retiré est encore dans le programme"; exit 1; fi
	@cp -p $(E2E_RUN)/graingame/bin/debug/main$(E2E_EXE) $(E2E_RUN)/grain-removed && cd $(E2E_RUN)/graingame && $(E2E_ENV) $(MAKE) debug \
	    && { test ! bin/debug/main$(E2E_EXE) -nt ../grain-removed || { echo "e2e-init : programme refait sans raison"; exit 1; }; }
	@if (cd $(E2E_RUN)/graingame && $(E2E_ENV) ORS_PROGRESS=1 $(MAKE) -n debug) | grep '@@ors begin'; then \
	    echo "e2e-init : la barre de progression annonce du travail sur un projet à jour"; exit 1; fi
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    (cd $(E2E_RUN)/graingame && ./bin/debug/main$(E2E_EXE) --api opengl --headless --capture "$(abspath $(E2E_RUN))/grain-removed-image" \
	        --capture-frames 5) && python3 tools/compare_png.py $(E2E_RUN)/grain-off/scene.png $(E2E_RUN)/grain-removed-image/scene.png --tolerance 0; \
	  fi
	@# M10 L7b : `orosmo bake` sur un projet --simple à trois scènes (tools/e2e/bake/src) : deux fichiers d'éclairage cuits, mêmes
	@# octets au second bake, scène inconnue et scène sans fichier refusées (tools/e2e_bake.py ; aussi `make e2e-bake`).
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    cd $(E2E_RUN) && $(E2E_SH) orosmo init bakegame --simple && cd "$(CURDIR)" \
	      && python3 tools/sync_tree.py $(E2E_RUN)/bakegame/src tools/e2e/bake/src \
	      && $(E2E_SH) python3 tools/e2e_bake.py --project $(E2E_RUN)/bakegame --tool "$(E2E_TOOL)" --api opengl --quality low \
	          --record $(E2E_RUN)/bake.txt; \
	  fi
	@# API-29 : scènes dans la bibliothèque de jeu (src/game/scenes.cpp) ; la version finale n'a ni constructeur ni chargeur.
	@syms=$$(nm -C $(E2E_RUN)/simplegame/bin/release/simplegame$(E2E_EXE)) || { echo "e2e-init : nm a échoué, contrôle GAME-07 impossible"; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E 'orosmo::platform::DynamicLibrary|GameModule::load\(|BuildScheduler|makeProjectBuilder|ViewHost::mountFromLibrary' \
	    || { echo "e2e-init : code de rechargement dans la version finale (--simple)"; exit 1; }
	@# API-29 : en debug, programme lancé avec --reload auto, une scène modifiée est recompilée (par le programme) et rechargée sans
	@# fermer, ses valeurs gardées ; temps mesuré (même limite que GAME-06).
	cd $(E2E_RUN)/simplegame && $(E2E_ENV) $(MAKE) debug
	test -n "$$(find $(E2E_RUN)/simplegame/bin/debug \( -name 'game.so' -o -name 'game.dylib' -o -name 'game.dll' \) -print)"
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    $(E2E_SH) python3 tools/e2e_simple_reload.py --project $(E2E_RUN)/simplegame --exe bin/debug/main$(E2E_EXE) \
	        --max $(E2E_RELOAD_MAX) --record $(E2E_RUN)/simple-reload.txt; \
	  fi
	@# A79 L5 : `make debug` construit la logique de jeu (src/game/) en bibliothèque rechargeable, à côté de l'exécutable.
	test -n "$$(find $(E2E_RUN)/mygame/bin/debug \( -name 'game.so' -o -name 'game.dylib' -o -name 'game.dll' \) -print)"
	@# `make release` la lie statiquement, sans code de rechargement (GAME-07).
	cd $(E2E_RUN)/mygame && $(E2E_ENV) $(MAKE) release
	@syms=$$(nm -C $(E2E_RUN)/mygame/bin/release/mygame$(E2E_EXE)) || { echo "e2e-init : nm a échoué, contrôle GAME-07 impossible"; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E 'orosmo::platform::DynamicLibrary|GameModule::load\(|DynamicReloader|ViewHost::mountFromLibrary|DevReloader|runCommand' \
	    || { echo "e2e-init : code de rechargement dans la version finale"; exit 1; }
	@# 2e build (copy_res recopie les ressources du moteur en lecture seule : elles doivent rester inscriptibles, G220).
	cd $(E2E_RUN)/mygame && $(E2E_SH) orosmo build --json > ../build.json
	@# Motif sans guillemets doubles : sous mingw32-make (Windows), '"…"' arrive à grep avec des barres obliques inverses.
	grep -q 'event.:.done' $(E2E_RUN)/build.json || { echo "e2e-init : pas d'événement done dans build.json :"; tail -n 20 $(E2E_RUN)/build.json; exit 1; }
	@if [ "$(E2E_RUN_GRAPHICS)" = 1 ]; then \
	    echo "e2e-init : orosmo run (OpenGL, sans fenêtre)"; \
	    cd $(E2E_RUN)/mygame && $(E2E_SH) orosmo run -- --api opengl --headless \
	        --capture "$(abspath $(E2E_RUN))/capture" --capture-frames 3 \
	      && test -s "$(abspath $(E2E_RUN))/capture/scene.png" && test -s "$(abspath $(E2E_RUN))/capture/ui.png" \
	    && echo "e2e-init : HUD sans bibliothèque de jeu" \
	      && cd "$(abspath $(E2E_RUN))/mygame" && lib=$$(find bin/debug -name 'game.so' -o -name 'game.dylib' -o -name 'game.dll') \
	      && mv "$$lib" "$$lib.off" \
	      && { ./bin/debug/main$(E2E_EXE) --api opengl --headless --capture "$(abspath $(E2E_RUN))/capture-nogame" \
	             --capture-frames 3 > ../nogame.txt 2>&1; code=$$?; mv "$$lib.off" "$$lib"; test $$code = 0; } \
	      && grep -q 'Game logic not started' ../nogame.txt && ! grep -q 'HUD view not built' ../nogame.txt; \
	  else \
	    echo "e2e-init : lancement graphique sauté (E2E_RUN_GRAPHICS=0 : exécuteur sans OpenGL 4.3, projet seulement compilé et lié)"; \
	  fi
	@# GAME-06 (A79 L7) : projet de même Makefile et même src/game/ que mygame, avec un hôte sans GPU
	@# (tools/e2e/reload_host.cpp). `make game` ne refait que la bibliothèque, avec ccache s'il est là (un faux suffit ici) ;
	@# puis, programme lancé, un .cpp du jeu est modifié, reconstruit par `orosmo build --game` et rechargé, temps mesuré.
	mkdir -p $(E2E_RUN)/reload/src $(E2E_RUN)/fake-ccache
	cp $(E2E_RUN)/mygame/Makefile $(E2E_RUN)/mygame/config.mk $(E2E_RUN)/reload/
	cp -r $(E2E_RUN)/mygame/src/game $(E2E_RUN)/reload/src/
	cp tools/e2e/reload_host.cpp $(E2E_RUN)/reload/src/main.cpp
	cd $(E2E_RUN)/reload && $(E2E_ENV) $(MAKE) debug
	printf '#!/bin/sh\nexec "$$@"\n' > $(E2E_RUN)/fake-ccache/ccache
	chmod +x $(E2E_RUN)/fake-ccache/ccache
	cd $(E2E_RUN)/reload && $(E2E_ENV) PATH="$$(cd ../fake-ccache && pwd):$$(cd "$(E2E_HOME)/bin" && pwd):$$PATH" \
	    $(MAKE) -n -W src/game/game.cpp game > ../game-goal.txt
	grep -q 'ccache .*src/game/game\.cpp' $(E2E_RUN)/game-goal.txt
	@! grep -E 'src/main\.cpp|-o bin/debug/main(\.exe)?( |$$)' $(E2E_RUN)/game-goal.txt \
	    || { echo "e2e-init : make game refait autre chose que la bibliothèque de jeu"; exit 1; }
	$(E2E_SH) python3 tools/e2e_reload.py --project $(E2E_RUN)/reload --tool "$(E2E_TOOL)" \
	    --exe bin/debug/main$(E2E_EXE) --max $(E2E_RELOAD_MAX) --record $(E2E_RUN)/reload.txt
	@# UI-08 (A79 L8) : même Makefile, même src/game/ et même vue src/HudView.cui que mygame, avec un hôte sans GPU
	@# (tools/e2e/view_reload_host.cpp). Programme lancé, un .cui invalide garde l'ancienne vue (erreur signalée), puis un .cui
	@# valide avec un widget de plus est recompilé avec la bibliothèque de jeu (lancé par le programme) et l'arbre recréé, temps mesuré.
	mkdir -p $(E2E_RUN)/views/src
	cp $(E2E_RUN)/mygame/Makefile $(E2E_RUN)/mygame/config.mk $(E2E_RUN)/views/
	cp -r $(E2E_RUN)/mygame/src/game $(E2E_RUN)/views/src/
	cp $(E2E_RUN)/mygame/src/HudView.cui $(E2E_RUN)/mygame/src/hud_state.hpp $(E2E_RUN)/views/src/
	cp tools/e2e/view_reload_host.cpp $(E2E_RUN)/views/src/main.cpp
	cd $(E2E_RUN)/views && $(E2E_ENV) $(MAKE) debug
	@# Changer CUI_IN_GAME sans `make clean` recompile les objets qui voient -DOROSMO_CUI_RELOADABLE.
	cd $(E2E_RUN)/views && $(E2E_ENV) $(MAKE) -n CUI_IN_GAME=0 debug > ../cui-flag.txt
	grep -q 'src/main\.cpp' $(E2E_RUN)/cui-flag.txt || { echo "e2e-init : CUI_IN_GAME changé, src/main.cpp pas recompilé"; exit 1; }
	$(E2E_SH) python3 tools/e2e_view_reload.py --project $(E2E_RUN)/views --build "\"$(E2E_TOOL)\" build --game" \
	    --exe bin/debug/main$(E2E_EXE) --max $(E2E_RELOAD_MAX) --record $(E2E_RUN)/view-reload.txt
	@# A79 L14 : le tutoriel 3D du site (site/src/content/docs/demarrer/tutoriel-jeu-3d.md), extrait des blocs de code de la page
	@# et compilé dans un projet `orosmo init`, comme le lecteur le fait. Pas lancé : il faut un modèle glTF animé (hors dépôt).
	cd $(E2E_RUN) && $(E2E_SH) orosmo init tutorial
	python3 tools/extract_doc_code.py site/src/content/docs/demarrer/tutoriel-jeu-3d.md --out $(E2E_RUN)/tutorial \
	    --remove src/HudView.cui --remove src/hud_state.hpp
	cd $(E2E_RUN)/tutorial && $(E2E_ENV) $(MAKE) debug
	test -x $(E2E_RUN)/tutorial/bin/debug/main$(E2E_EXE)
	$(MAKE) -C $(E2E_RUN)/minimal ENGINE_DIR="$(E2E_ENGINE)"
	$(E2E_RUN)/minimal/bin/minimal$(E2E_EXE) > $(E2E_RUN)/minimal.txt
	@echo "e2e-init : sortie de l'exemple minimal :"; cat $(E2E_RUN)/minimal.txt
	grep -q 524800 $(E2E_RUN)/minimal.txt
	@# doctor avec le même OROSMO_HOME que install/init (G219).
	cd $(E2E_RUN)/mygame && $(E2E_SH) orosmo doctor
	cd $(E2E_RUN)/mygame && $(E2E_ENV) $(MAKE) compile-commands
	test -s $(E2E_RUN)/mygame/compile_commands.json
	@if command -v cmake >/dev/null 2>&1; then \
	    mkdir -p $(E2E_RUN)/cmake-test && \
	    printf 'cmake_minimum_required(VERSION 3.20)\nproject(orosmo_cmake_e2e LANGUAGES CXX)\nfind_package(Orosmo REQUIRED)\nadd_executable(minimal "%s")\ntarget_link_libraries(minimal PRIVATE Orosmo::Orosmo)\n' \
	        "$(abspath $(E2E_RUN)/minimal/main.cpp)" > $(E2E_RUN)/cmake-test/CMakeLists.txt && \
	    cmake -S $(E2E_RUN)/cmake-test -B $(E2E_RUN)/cmake-test/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(E2E_ENGINE)" && \
	    cmake --build $(E2E_RUN)/cmake-test/build && \
	    $(E2E_RUN)/cmake-test/build/minimal$(E2E_EXE) > $(E2E_RUN)/cmake-minimal.txt && \
	    grep -q 524800 $(E2E_RUN)/cmake-minimal.txt; \
	fi
	@# Lecture seule tenue jusqu'ici ; droits rendus pour pouvoir effacer build/.
	chmod -R u+w "$(E2E_ENGINE)"
	@echo "e2e-init : OK ($(E2E_RUN) : orosmo install --package, moteur en lecture seule dans OROSMO_HOME, orosmo init, make sans ENGINE_DIR (orosmo path), orosmo build --json, orosmo run headless si E2E_RUN_GRAPHICS=1, scènes --simple rechargées, doctor, Make + CMake, compile_commands.json, exemple minimal)"

# ── API-23 : l'exemple complet de l'API simple, reconstruit vite après une modification ──
#   make exemple       paquet du moteur (archives de EXEMPLE_TYPE seulement, incrémental) et outil `orosmo` construits ; paquet
#                      recopié dans un OROSMO_HOME stable (build/exemple/home/engines/<version>), fichier par fichier et seulement
#                      ce qui a changé ; projet créé UNE fois par `orosmo init` (build/exemple/projet), puis src/, assets/ et res/
#                      synchronisés depuis tools/engine-sdk/examples/complet à chaque appel (res/ : celui du moteur + celui de
#                      l'exemple) ; config.local.mk y donne ENGINE_DIR ; puis `make $(EXEMPLE_TYPE)` dans le projet. Les fichiers
#                      inchangés gardent leur date : un fichier de l'exemple modifié ne recompile que le jeu, le moteur modifié
#                      est repris (en-têtes et archives qui ont changé).
#   make exemple-run   pareil, puis lance le jeu depuis le projet : `make exemple-run ARGS="--api opengl"`.
#   EXEMPLE_TYPE=release (défaut : debug, API-28 : les outils de debug, F12, n'existent qu'en debug et dev). Le projet se
#   garde ; effacer build/exemple pour repartir de zéro.
EXEMPLE_TYPE    ?= debug
EXEMPLE_DIR     := build/exemple
EXEMPLE_SOURCE  := tools/engine-sdk/examples/complet
EXEMPLE_HOME     = $(abspath $(EXEMPLE_DIR))/home
EXEMPLE_PROJECT  = $(abspath $(EXEMPLE_DIR))/projet
EXEMPLE_STAGING  = dist/pkg-$(E2E_PLATFORM)
EXEMPLE_TOOL     = $(abspath dist)/orosmo-$(E2E_PLATFORM)$(E2E_EXE)
EXEMPLE_BIN      = $(if $(filter debug,$(EXEMPLE_TYPE)),bin/debug/main,bin/$(EXEMPLE_TYPE)/projet)$(E2E_EXE)
# Aucun réseau : `orosmo init` prend le moteur installé (dossier de release vide, l'outil retombe sur la version installée).
EXEMPLE_SH       = env -u ENGINE_DIR -u MAKEFLAGS -u MFLAGS -u MAKELEVEL OROSMO_HOME="$(EXEMPLE_HOME)" \
                   OROSMO_DOWNLOAD_BASE="$(abspath $(EXEMPLE_DIR))/release"
.PHONY: exemple exemple-run
exemple:
	@case "$(EXEMPLE_TYPE)" in debug|dev|release) ;; *) echo "exemple : EXEMPLE_TYPE vaut debug, dev ou release"; exit 1 ;; esac
	$(MAKE) -f $(ENGINE_MK) dist DIST_TYPES=$(EXEMPLE_TYPE)
	$(MAKE) -f $(ENGINE_MK) "dist/orosmo-$(E2E_PLATFORM)$(E2E_EXE)"
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && python3 tools/sync_tree.py --keep lib "$(EXEMPLE_HOME)/engines/$$v" "$(EXEMPLE_STAGING)"
	@mkdir -p "$(EXEMPLE_DIR)/release"
	@if [ ! -f "$(EXEMPLE_PROJECT)/Makefile" ]; then \
	    test ! -e "$(EXEMPLE_PROJECT)" || { echo "exemple : $(EXEMPLE_PROJECT) existe sans Makefile : l'effacer"; exit 1; }; \
	    cd "$(EXEMPLE_DIR)" && $(EXEMPLE_SH) "$(EXEMPLE_TOOL)" init projet || exit 1; fi
	@python3 tools/sync_tree.py "$(EXEMPLE_PROJECT)/src" $(EXEMPLE_SOURCE)/src
	@python3 tools/sync_tree.py "$(EXEMPLE_PROJECT)/assets" $(EXEMPLE_SOURCE)/assets
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && python3 tools/sync_tree.py "$(EXEMPLE_PROJECT)/res" "$(EXEMPLE_HOME)/engines/$$v/res" $(EXEMPLE_SOURCE)/res
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && printf 'ENGINE_DIR := %s\n' "$(EXEMPLE_HOME)/engines/$$v" > "$(EXEMPLE_DIR)/config.local.mk" \
	    && { cmp -s "$(EXEMPLE_DIR)/config.local.mk" "$(EXEMPLE_PROJECT)/config.local.mk" || cp "$(EXEMPLE_DIR)/config.local.mk" "$(EXEMPLE_PROJECT)/config.local.mk"; }
	cd "$(EXEMPLE_PROJECT)" && $(EXEMPLE_SH) $(MAKE) $(EXEMPLE_TYPE)
	@echo "exemple : $(EXEMPLE_PROJECT)/$(EXEMPLE_BIN)  (make exemple-run ARGS=\"--api opengl\")"

exemple-run: exemple
	cd "$(EXEMPLE_PROJECT)" && ./$(EXEMPLE_BIN) $(ARGS)

# ── MOD-10 (M11 L8) : un addon est-il aussi rapide que le moteur ? ──────────
#   make addon-cost      moteur release recopié dans un OROSMO_HOME stable (build/addon-cost/home), projet créé une fois par `orosmo
#                        init --template minimal`, où tools/addon_cost.py recopie le bloom du moteur dans un addon ; construit en
#                        release, puis image, instructions et temps comparés : le même effet dans le moteur et en addon. Il faut un GPU ;
#                        rien d'autre ne doit l'occuper. ADDON_COST_ARGS="--api vulkan --runs 12 --out FICHIER.json".
#   make addon-cost-build / make addon-cost-run : l'un puis l'autre.
ADDON_COST_DIR     := build/addon-cost
ADDON_COST_HOME     = $(abspath $(ADDON_COST_DIR))/home
ADDON_COST_PROJECT  = $(abspath $(ADDON_COST_DIR))/projet
ADDON_COST_SH       = env -u ENGINE_DIR -u MAKEFLAGS -u MFLAGS -u MAKELEVEL OROSMO_HOME="$(ADDON_COST_HOME)" \
                      OROSMO_DOWNLOAD_BASE="$(abspath $(ADDON_COST_DIR))/release"
ADDON_COST_ARGS    ?=
.PHONY: addon-cost addon-cost-build addon-cost-run
addon-cost: addon-cost-build
	$(MAKE) addon-cost-run

addon-cost-build:
	$(MAKE) -f $(ENGINE_MK) dist DIST_TYPES=release
	$(MAKE) -f $(ENGINE_MK) "dist/orosmo-$(E2E_PLATFORM)$(E2E_EXE)"
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && python3 tools/sync_tree.py --keep lib "$(ADDON_COST_HOME)/engines/$$v" "$(EXEMPLE_STAGING)"
	@mkdir -p "$(ADDON_COST_DIR)/release"
	@if [ ! -f "$(ADDON_COST_PROJECT)/Makefile" ]; then \
	    test ! -e "$(ADDON_COST_PROJECT)" || { echo "addon-cost : $(ADDON_COST_PROJECT) existe sans Makefile : l'effacer"; exit 1; }; \
	    cd "$(ADDON_COST_DIR)" && $(ADDON_COST_SH) "$(EXEMPLE_TOOL)" init projet --template minimal || exit 1; fi
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && printf 'ENGINE_DIR := %s\n' "$(ADDON_COST_HOME)/engines/$$v" > "$(ADDON_COST_DIR)/config.local.mk" \
	    && { cmp -s "$(ADDON_COST_DIR)/config.local.mk" "$(ADDON_COST_PROJECT)/config.local.mk" || cp "$(ADDON_COST_DIR)/config.local.mk" "$(ADDON_COST_PROJECT)/config.local.mk"; }
	python3 tools/addon_cost.py copy --project "$(ADDON_COST_PROJECT)"
	cd "$(ADDON_COST_PROJECT)" && $(ADDON_COST_SH) "$(EXEMPLE_TOOL)" addon sync && $(ADDON_COST_SH) $(MAKE) release OROSMO_PRELOAD=learn

addon-cost-run:
	@# L'archive comparée est celle liée dans le programme : ENGINE_DIR de config.local.mk, écrit par addon-cost-build.
	e=$$(sed -n 's/^ENGINE_DIR := //p' "$(ADDON_COST_PROJECT)/config.local.mk") && python3 tools/addon_cost.py measure \
	    --exe "$(ADDON_COST_PROJECT)/bin/release/projet$(E2E_EXE)" --project "$(ADDON_COST_PROJECT)" --library "$$e/lib/release/librenderer.a" $(ADDON_COST_ARGS)

# ── M10 L7b : `orosmo bake` de bout en bout, vite refait ─────────────────────
#   make e2e-bake        comme `make exemple` (moteur debug recopié dans un OROSMO_HOME stable, build/e2e-bake/home ; projet créé
#                        une fois par `orosmo init --simple`, src/ synchronisé depuis tools/e2e/bake/src) ; puis
#                        tools/e2e_bake.py : `orosmo bake` cuit les deux scènes qui déclarent un fichier (et saute la troisième),
#                        un second bake donne les mêmes octets, une scène inconnue et une scène sans fichier sont refusées.
#   make e2e-bake-build  seulement la préparation (moteur, outil, projet construit) ; make e2e-bake-run : seulement le test.
#   E2E_BAKE_API=vulkan|opengl (défaut opengl). `make e2e-init` fait la même vérification dans son propre OROSMO_HOME.
E2E_BAKE_DIR      := build/e2e-bake
E2E_BAKE_HOME      = $(abspath $(E2E_BAKE_DIR))/home
E2E_BAKE_PROJECT   = $(abspath $(E2E_BAKE_DIR))/projet
E2E_BAKE_API      ?= opengl
E2E_BAKE_SH        = env -u ENGINE_DIR -u MAKEFLAGS -u MFLAGS -u MAKELEVEL OROSMO_HOME="$(E2E_BAKE_HOME)" \
                     OROSMO_DOWNLOAD_BASE="$(abspath $(E2E_BAKE_DIR))/release"
.PHONY: e2e-bake e2e-bake-build e2e-bake-run
e2e-bake: e2e-bake-build
	$(MAKE) e2e-bake-run

e2e-bake-build:
	$(MAKE) -f $(ENGINE_MK) dist DIST_TYPES=debug
	$(MAKE) -f $(ENGINE_MK) "dist/orosmo-$(E2E_PLATFORM)$(E2E_EXE)"
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && python3 tools/sync_tree.py --keep lib "$(E2E_BAKE_HOME)/engines/$$v" "$(EXEMPLE_STAGING)"
	@mkdir -p "$(E2E_BAKE_DIR)/release"
	@if [ ! -f "$(E2E_BAKE_PROJECT)/Makefile" ]; then \
	    test ! -e "$(E2E_BAKE_PROJECT)" || { echo "e2e-bake : $(E2E_BAKE_PROJECT) existe sans Makefile : l'effacer"; exit 1; }; \
	    cd "$(E2E_BAKE_DIR)" && $(E2E_BAKE_SH) "$(EXEMPLE_TOOL)" init projet --simple || exit 1; fi
	@python3 tools/sync_tree.py "$(E2E_BAKE_PROJECT)/src" tools/e2e/bake/src
	@v=$$(cat "$(EXEMPLE_STAGING)/VERSION") && printf 'ENGINE_DIR := %s\n' "$(E2E_BAKE_HOME)/engines/$$v" > "$(E2E_BAKE_DIR)/config.local.mk" \
	    && { cmp -s "$(E2E_BAKE_DIR)/config.local.mk" "$(E2E_BAKE_PROJECT)/config.local.mk" || cp "$(E2E_BAKE_DIR)/config.local.mk" "$(E2E_BAKE_PROJECT)/config.local.mk"; }
	cd "$(E2E_BAKE_PROJECT)" && $(E2E_BAKE_SH) $(MAKE) debug

e2e-bake-run:
	$(E2E_BAKE_SH) python3 tools/e2e_bake.py --project "$(E2E_BAKE_PROJECT)" --tool "$(EXEMPLE_TOOL)" --api $(E2E_BAKE_API) \
	    --record "$(abspath $(E2E_BAKE_DIR))/bake.txt"

# ── UI-11 : tests du compilateur du langage d'interface ──
#   make cui-test   tests unitaires (cargo test) + entrées invalides de bout en bout (binaire cui : messages fichier:ligne:colonne ;
#                   une erreur du C++ généré ramenée à la ligne du .cui par #line). Les vues valides sont compilées avec `make demo-test`.
CUI_BIN := tools/cui$(if $(filter Windows_NT,$(OS)),.exe)
.PHONY: cui-test
cui-test:
	$(MAKE) -f $(ENGINE_MK) cui-tool
	cargo test --manifest-path tools/Cargo.toml -p cui -p orosmo
	python3 tools/check_cui_errors.py --cui $(CUI_BIN) --cases tests/ui/cui_errors --out build/cui-errors --cxx auto

demo-clean:
	$(MAKE) -C apps/demo $(DEMO_ARGS) clean

demo-fclean:
	$(MAKE) -C apps/demo $(DEMO_ARGS) fclean

demo-install:
	$(MAKE) -C apps/demo $(DEMO_ARGS) install $(ARGS) LIBS=$(LIBS) VCPKG=$(VCPKG)

demo-search:
	$(MAKE) -C apps/demo $(DEMO_ARGS) search Q=$(Q) VCPKG=$(VCPKG)

# ── Combined ──────────────────────────────────────────────────────────────────
.PHONY: all-debug all-release clean-all setup setup-run

all-debug:
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=debug
	$(MAKE) -C apps/demo $(DEMO_ARGS) debug

all-release:
	$(MAKE) -f $(ENGINE_MK) sync-demo BUILD_TYPE=release
	$(MAKE) -C apps/demo $(DEMO_ARGS) release

clean-all:
	$(MAKE) -f $(ENGINE_MK) fclean BUILD_TYPE=debug
	$(MAKE) -f $(ENGINE_MK) fclean BUILD_TYPE=dev
	$(MAKE) -f $(ENGINE_MK) fclean BUILD_TYPE=release
	$(MAKE) -C apps/demo $(DEMO_ARGS) fclean
	@rm -rf vcpkg_installed apps/demo/vcpkg_installed apps/demo/orosmo/vcpkg_installed
	@echo "Removed all engine/demo build artifacts and vcpkg installs"

# install engine deps → prepare full engine → install demo deps → build demo
setup:
	$(MAKE) -f $(ENGINE_MK) install VCPKG=$(VCPKG)
	@if [ "$$(uname -s)" = Linux ]; then TRIPLET=$(_DEPS_TRIPLET) sh tools/setup-linux-deps.sh; fi
	$(MAKE) -f $(ENGINE_MK) engine
	$(MAKE) -C apps/demo $(DEMO_ARGS) install VCPKG=$(VCPKG)
	$(MAKE) -C apps/demo $(DEMO_ARGS) debug

setup-run: setup demo-run

# ── Publish ───────────────────────────────────────────────────────────────────
# make publish              — bump patch version (0.1.0 → 0.1.1)
# make publish VERSION=x.y.z — bump to exact version (must be > current)
# Requires: clean working tree, main or master branch.
.PHONY: publish
publish:
	@set -e; \
	CONFIG=mk/config.mk; \
	\
	BRANCH=$$(git rev-parse --abbrev-ref HEAD 2>/dev/null); \
	if [ "$$BRANCH" != "main" ] && [ "$$BRANCH" != "master" ]; then \
	    printf "error: publish requires main or master branch (current: %s)\n" "$$BRANCH"; \
	    exit 1; \
	fi; \
	\
	if ! git diff --quiet || ! git diff --cached --quiet; then \
	    printf "error: working tree has uncommitted changes -- commit or stash first\n"; \
	    exit 1; \
	fi; \
	\
	CURRENT=$$(awk '/^ENGINE_VERSION[[:space:]]*\?=/ { \
	    match($$0, /\?=[[:space:]]*/); \
	    print substr($$0, RSTART+RLENGTH) }' "$$CONFIG" | tr -d ' \t\r'); \
	if [ -z "$$CURRENT" ]; then \
	    printf "error: ENGINE_VERSION not found in %s\n" "$$CONFIG"; \
	    exit 1; \
	fi; \
	\
	if [ -n "$(VERSION)" ]; then \
	    NEW="$(VERSION)"; \
	    if ! printf '%s' "$$NEW" | grep -qE '^[0-9]+\.[0-9]+\.[0-9]+$$'; then \
	        printf "error: VERSION=%s is not valid semver (expected X.Y.Z)\n" "$$NEW"; \
	        exit 1; \
	    fi; \
	    VALID=$$(awk -v cur="$$CURRENT" -v new="$$NEW" 'BEGIN { \
	        split(cur,c,"."); split(new,n,"."); \
	        if (n[1]+0>c[1]+0 || \
	            (n[1]+0==c[1]+0 && n[2]+0>c[2]+0) || \
	            (n[1]+0==c[1]+0 && n[2]+0==c[2]+0 && n[3]+0>c[3]+0)) \
	            print "ok"; else print "fail" }'); \
	    if [ "$$VALID" != "ok" ]; then \
	        printf "error: VERSION=%s is not greater than current %s\n" "$$NEW" "$$CURRENT"; \
	        exit 1; \
	    fi; \
	else \
	    MAJ=$$(printf '%s' "$$CURRENT" | cut -d. -f1); \
	    MIN=$$(printf '%s' "$$CURRENT" | cut -d. -f2); \
	    PAT=$$(printf '%s' "$$CURRENT" | cut -d. -f3); \
	    NEW="$$MAJ.$$MIN.$$((PAT + 1))"; \
	fi; \
	\
	printf "Bumping %s -> %s\n" "$$CURRENT" "$$NEW"; \
	awk -v ver="$$NEW" '/^ENGINE_VERSION[[:space:]]*\?=/ \
	    { sub(/\?=.*/, "?= " ver) } 1' "$$CONFIG" > "$$CONFIG.tmp" \
	    && mv "$$CONFIG.tmp" "$$CONFIG"; \
	\
	git add "$$CONFIG"; \
	git commit -m "update version to $$NEW"; \
	git tag "v$$NEW"; \
	git push; \
	git push origin "v$$NEW"; \
	printf "Published v%s\n" "$$NEW"

# ── Info ──────────────────────────────────────────────────────────────────────
.PHONY: info
info:
	@printf "\n=== Engine ===\n"
	@$(MAKE) -f $(ENGINE_MK) info --no-print-directory
	@printf "=== Demo ===\n"
	@$(MAKE) -C apps/demo $(DEMO_ARGS) info --no-print-directory
	@printf "BUILD_TYPE  : $(BUILD_TYPE)\n"
	@printf "VCPKG       : $(VCPKG)\n\n"

endif # _ORS_WRAP
