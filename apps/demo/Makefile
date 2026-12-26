# demo/Makefile — game project build system
#
# The engine is found in ENGINE_DIR, by priority:
#   1. ENGINE_DIR given (command line, environment, config.local.mk);
#   2. orosmo/ in the project (vendored engine: older projects, `orosmo init --vendor`, the demo in the engine repository);
#   3. `orosmo path $(OROSMO_VERSION)`: the engine installed by `orosmo install <version>` (OROSMO_VERSION in config.mk);
#   otherwise a clear error. Nothing is written into ENGINE_DIR: the CUI output goes to Generated/ in the project.
#
# ── Quick start ───────────────────────────────────────────────────────────────
#   make debug        build debug binary
#   make release      build release binary
#   make game         rebuild only the reloadable game library (src/game/), while the program runs
#   make test-scenes  simple API : play every scene (debug, no window), learn what each one loads (assets/preload/<scene>.preload.json)
#   make run          run last built binary
#   make clean        remove objects + Generated/
#   make fclean       remove objects, Generated/, and bin/
#
# ── Game dependencies (optional, vcpkg) ───────────────────────────────────────
#   The engine's own libraries come prebuilt with the engine (ENGINE_DIR/deps): no vcpkg, no `make install` needed.
#   make add-dep DEP=nlohmann-json   add & install a package for the game (vcpkg.json of the project)
#   make install-deps                install the packages of the project's vcpkg.json
#   make search-dep Q=json           search vcpkg catalog

SHELL := sh
-include config.mk
-include config.local.mk

# ── Toolchain ─────────────────────────────────────────────────────────────────
CXX          ?= g++
CC           ?= gcc
RC           ?= windres
CLANG_FORMAT ?= clang-format
CLANG_TIDY   ?= clang-tidy
VCPKG        ?= vcpkg
# GAME-06: ccache is used for every compilation when it is installed (`make CCACHE=` disables it).
CCACHE       ?= $(if $(shell command -v ccache 2>/dev/null),ccache)

# ── Engine integration ────────────────────────────────────────────────────────
# ENGINE_DIR resolution (see the top of this file). The orosmo tool: in PATH, else $(OROSMO_HOME)/bin (default ~/.orosmo/bin,
# %LOCALAPPDATA%/Orosmo/bin on Windows).
OROSMO_TOOL ?= orosmo
ifeq ($(strip $(ENGINE_DIR)),)
    ifneq ($(wildcard orosmo/make/engine.mk),)
        ENGINE_DIR := orosmo
    else ifneq ($(strip $(OROSMO_VERSION)),)
        _OROSMO_HOME := $(subst \,/,$(or $(OROSMO_HOME),$(if $(filter Windows_NT,$(OS)),$(LOCALAPPDATA)/Orosmo,$(HOME)/.orosmo)))
        _OROSMO_BIN  := $(or $(shell command -v $(OROSMO_TOOL) 2>/dev/null),$(wildcard $(_OROSMO_HOME)/bin/orosmo$(if $(filter Windows_NT,$(OS)),.exe)))
        _OROSMO_PATH := $(if $(_OROSMO_BIN),$(subst \,/,$(shell "$(_OROSMO_BIN)" path $(OROSMO_VERSION) 2>/dev/null)))
        # make splits words on spaces: a path with one (and no 8.3 short form, see `orosmo path`) is refused below (G214).
        ENGINE_DIR   := $(if $(word 2,$(_OROSMO_PATH)),,$(if $(wildcard $(_OROSMO_PATH)/make/engine.mk),$(_OROSMO_PATH)))
    endif
endif
_ENGINE_MK  ?= $(ENGINE_DIR)/make/engine.mk
_VCPKG_ROOT ?= vcpkg_installed

# ── Affichage : dans un terminal, `make <buts>` passe par $(ENGINE_DIR)/tools/build_progress.py (barre de progression : fichiers
#    compilés, en cours, à jour, restants). Commandes complètes : `make V=1 …` ; sans barre : `ORS_NO_PROGRESS=1 make …`. Hors
#    terminal, sous-make, paquet sans le script ou sans Python 3 : make habituel. ──
_ORS_SCRIPT := $(wildcard $(ENGINE_DIR)/tools/build_progress.py)
_ORS_FIRST  := $(firstword $(MAKEFLAGS))
_ORS_DRY    := $(if $(filter -%,$(_ORS_FIRST)),,$(findstring n,$(_ORS_FIRST))$(findstring q,$(_ORS_FIRST)))
_ORS_WRAP   := $(if $(or $(ORS_PROGRESS),$(ORS_NO_PROGRESS),$(filter 1,$(V)),$(_ORS_DRY),$(filter-out 0,$(MAKELEVEL)),$(if $(_ORS_SCRIPT),,none)),,$(shell test -t 2 && command -v python3 >/dev/null 2>&1 && echo 1))
ifeq ($(_ORS_WRAP),1)
_ORS_GOALS := $(or $(MAKECMDGOALS),ors-default-goal)
.PHONY: $(_ORS_GOALS)
$(firstword $(_ORS_GOALS)):
	@python3 "$(_ORS_SCRIPT)" $(MAKE) $(MAKECMDGOALS)
# Les autres buts ne font rien (le script les transmet tous) ; le premier, même répété (`make check check`), garde sa recette.
_ORS_OTHERS := $(filter-out $(firstword $(_ORS_GOALS)),$(_ORS_GOALS))
ifneq ($(_ORS_OTHERS),)
$(sort $(_ORS_OTHERS)):
	@:
endif
else

GAME_SRC_DIR := src
# A79 L5 : un projet qui a une logique de jeu rechargeable (src/game/*.cpp) se construit par défaut en debug (`make` =
# développement, bibliothèque rechargée à chaud) ; `make release` la lie statiquement. Sans src/game/ : release, comme avant.
BUILD_TYPE   ?= $(if $(wildcard src/game/*.cpp),debug,release)

ifneq ($(findstring debug,$(MAKECMDGOALS)),)
    BUILD_TYPE := debug
else ifneq ($(findstring dev,$(MAKECMDGOALS)),)
    BUILD_TYPE := dev
else ifneq ($(findstring release,$(MAKECMDGOALS)),)
    BUILD_TYPE := release
else ifneq ($(filter assets,$(MAKECMDGOALS)),)
    BUILD_TYPE := release
endif

_ENGINE_MK_FOUND := $(wildcard $(_ENGINE_MK))

ifeq ($(_ENGINE_MK_FOUND),)
    _DEMO_ENGINELESS_GOALS := install install-deps add-dep search search-dep clean fclean info
    ifeq ($(filter $(_DEMO_ENGINELESS_GOALS),$(MAKECMDGOALS)),)
        ifneq ($(strip $(ENGINE_DIR)),)
            $(error Engine not found: $(_ENGINE_MK) does not exist. Check ENGINE_DIR=$(ENGINE_DIR) (in the Orosmo repository: run "make sync-demo" from the root first))
        else ifeq ($(strip $(OROSMO_VERSION)),)
            $(error Engine not found: no orosmo/ folder and OROSMO_VERSION is not set in config.mk (add OROSMO_VERSION := x.y.z, or pass ENGINE_DIR=/path/to/engine))
        else ifeq ($(_OROSMO_BIN),)
            $(error Orosmo $(OROSMO_VERSION) not found: the orosmo tool is not installed (not in PATH nor in $(_OROSMO_HOME)/bin). Install it, then run "orosmo install $(OROSMO_VERSION)" (or pass ENGINE_DIR=/path/to/engine))
        else ifneq ($(word 2,$(_OROSMO_PATH)),)
            $(error Orosmo $(OROSMO_VERSION) is installed in "$(_OROSMO_PATH)", but make cannot use a path with spaces: set OROSMO_HOME to a folder without spaces and run "orosmo install $(OROSMO_VERSION)" again (or pass ENGINE_DIR=/path/without/spaces))
        else
            $(error Orosmo $(OROSMO_VERSION) is not installed: run "orosmo install $(OROSMO_VERSION)" (or pass ENGINE_DIR=/path/to/engine))
        endif
    endif

    _DEMO_UNAME := $(shell uname -s 2>/dev/null || echo Unknown)
    ifeq ($(OS),Windows_NT)
        ENGINE_OS := Windows
    else ifneq ($(filter Linux,$(_DEMO_UNAME)),)
        ENGINE_OS := Linux
    else ifneq ($(filter Darwin,$(_DEMO_UNAME)),)
        ENGINE_OS := Darwin
    else ifneq ($(filter MSYS% MINGW% CYGWIN%,$(_DEMO_UNAME)),)
        ENGINE_OS := Windows
    else
        ENGINE_OS := Linux
    endif

    ifeq ($(ENGINE_OS),Windows)
        ENGINE_VCPKG_TRIPLET ?= x64-mingw-static
        ENGINE_EXE_EXT       := .exe
    else ifeq ($(ENGINE_OS),Darwin)
        _DEMO_ARCH := $(shell uname -m 2>/dev/null)
        ifeq ($(_DEMO_ARCH),arm64)
            ENGINE_VCPKG_TRIPLET ?= arm64-osx
        else
            ENGINE_VCPKG_TRIPLET ?= x64-osx
        endif
        ENGINE_EXE_EXT :=
    else
        _DEMO_ARCH := $(shell uname -m 2>/dev/null)
        ifeq ($(_DEMO_ARCH),aarch64)
            ENGINE_VCPKG_TRIPLET ?= arm64-linux
        else
            ENGINE_VCPKG_TRIPLET ?= x64-linux
        endif
        ENGINE_EXE_EXT :=
    endif

    ENGINE_CXXFLAGS      :=
    ENGINE_INCLUDES      := -I$(GAME_SRC_DIR)
    ENGINE_LIBS          :=
    ENGINE_LINK_LIBS     :=
    ENGINE_LDFLAGS       :=
    ENGINE_GEN_DIR       := Generated
    GEN_CPP_SOURCES      :=
    GEN_REDIRECT_SOURCES :=
else
    include $(_ENGINE_MK)
endif

# ── Game-specific vcpkg (optional) ────────────────────────────────────────────
# Game deps are installed to $(_VCPKG_ROOT)/ (vcpkg_installed/ at the project root), separate from the engine's
# libraries (ENGINE_DIR/deps, read-only).
_GAME_VCPKG_DIR       = $(_VCPKG_ROOT)/$(ENGINE_VCPKG_TRIPLET)
_ADD_DEP_VCPKG_ROOT   = $(_VCPKG_ROOT)
_ADD_DEP_VCPKG_LIBDIR = $(_VCPKG_ROOT)/$(ENGINE_VCPKG_TRIPLET)/lib

GAME_CXXFLAGS = $(EXTRA_CXXFLAGS) \
    $(if $(wildcard $(_GAME_VCPKG_DIR)/include),-isystem $(_GAME_VCPKG_DIR)/include)
# Addons of the project (addons/, `orosmo addon`): compiled by engine.mk, with the packages of the game at hand.
ENGINE_ADDON_CXXFLAGS = $(EXTRA_CXXFLAGS) $(if $(wildcard $(_GAME_VCPKG_DIR)/include),-isystem $(_GAME_VCPKG_DIR)/include)
GAME_LDFLAGS  = \
    $(if $(wildcard $(_GAME_VCPKG_DIR)/lib),-L$(_GAME_VCPKG_DIR)/lib) \
    $(EXTRA_LDLIBS)

# ── Directories ───────────────────────────────────────────────────────────────
SRC_DIR  := src
OBJ_DIR  := obj/$(BUILD_TYPE)
BIN_DIR  := bin/$(BUILD_TYPE)
TEST_DIR  ?= tests
# Projet créé par `orosmo init` : sans res/ propre, les ressources du paquet (police, thèmes) ; shaders du RHI du paquet.
RES_DIR   ?= $(if $(wildcard res),res,$(if $(wildcard $(ENGINE_DIR)/res),$(ENGINE_DIR)/res,res))
# Shaders, copied to $(BIN_DIR)/res/shader (runtime path "res/shader/...").
# In the engine repo they live at the repository root; see DEMO_ARGS in the root Makefile.
SHADER_DIR ?= $(if $(wildcard $(ENGINE_DIR)/shaders),$(ENGINE_DIR)/shaders,)

# ── Build target name ─────────────────────────────────────────────────────────
ifeq ($(BUILD_TYPE),release)
    TARGET_NAME := $(PROJECT_NAME)
else
    TARGET_NAME := main
endif
TARGET := $(BIN_DIR)/$(TARGET_NAME)$(ENGINE_EXE_EXT)

# Fixed paths used by 'make run' to detect the newest built binary
_DBG_BIN := bin/debug/main$(ENGINE_EXE_EXT)
_REL_BIN := bin/release/$(PROJECT_NAME)$(ENGINE_EXE_EXT)

# ── Sources ───────────────────────────────────────────────────────────────────
SRCS_CPP := $(shell find $(SRC_DIR) -type f -name "*.cpp" 2>/dev/null)

# ── Logique de jeu (GAME-01, GAME-07 ; A79 L5) ────────────────────────────────
# Sources de $(GAME_MODULE_DIR) : en debug/dev, bibliothèque $(BIN_DIR)/game$(ENGINE_MODULE_EXT) chargée par l'exécutable
# (app::GameModule::load) et rechargée quand elle est reconstruite ; elle ne contient pas le moteur (engine_module_ldflags),
# l'exécutable l'exporte (engine_host_ldflags). En release : liées dans l'exécutable avec -DOROSMO_GAME_STATIC, sans code de
# rechargement. Après chaque édition de liens, la règle 13 est vérifiée sur le binaire (tools/check_game_static.py).
# UI-08 (A79 L8) : en debug/dev, le C++ généré des vues .cui est AUSSI compilé dans cette bibliothèque (rechargé avec elle ;
# l'exécutable, compilé avec -DOROSMO_CUI_RELOADABLE, construit ses vues par app::ViewHost). CUI_IN_GAME=0 : vues seulement dans
# l'exécutable, comme avant.
GAME_MODULE_DIR  ?= $(SRC_DIR)/game
CUI_IN_GAME      ?= 1
GAME_MODULE_SRCS := $(filter $(GAME_MODULE_DIR)/%,$(SRCS_CPP))
GAME_VIEW_OBJS   :=
ifneq ($(GAME_MODULE_SRCS),)
ifeq ($(BUILD_TYPE),release)
    GAME_CXXFLAGS += -DOROSMO_GAME_STATIC
else
    SRCS_CPP         := $(filter-out $(GAME_MODULE_SRCS),$(SRCS_CPP))
    GAME_MODULE      := $(BIN_DIR)/game$(ENGINE_MODULE_EXT)
    GAME_MODULE_OBJS := $(GAME_MODULE_SRCS:$(SRC_DIR)/%.cpp=$(OBJ_DIR)/gamelib/%.o)
    ifeq ($(CUI_IN_GAME),1)
        GAME_VIEW_OBJS   := $(GEN_CPP_SOURCES:$(ENGINE_GEN_DIR)/%.gen.cpp=$(OBJ_DIR)/gamelib/gen/%.o)
        GAME_MODULE_OBJS += $(GAME_VIEW_OBJS)
        GAME_CXXFLAGS    += $(if $(GAME_VIEW_OBJS),-DOROSMO_CUI_RELOADABLE)
    endif
endif
endif
SRCS_C   := $(shell find $(SRC_DIR) -type f -name "*.c"   2>/dev/null)

OBJS_CPP := $(SRCS_CPP:$(SRC_DIR)/%.cpp=$(OBJ_DIR)/src/%.o)
OBJS_C   := $(SRCS_C:$(SRC_DIR)/%.c=$(OBJ_DIR)/src/%.o)
GEN_OBJS := $(GEN_CPP_SOURCES:$(ENGINE_GEN_DIR)/%.gen.cpp=$(OBJ_DIR)/gen/%.o)
# Vues dans la bibliothèque de jeu : les mêmes objets sont aussi liés dans l'exécutable (un src/main.cpp qui appelle
# cui::build<Vue> directement marche encore, sans rechargement ; la structure de la vue est cachée, chaque binaire garde la sienne).
ALL_OBJS := $(OBJS_CPP) $(OBJS_C) $(if $(GAME_VIEW_OBJS),$(GAME_VIEW_OBJS),$(GEN_OBJS)) $(ENGINE_ADDON_OBJS)
TEST_GAME_OBJS := $(filter-out $(OBJ_DIR)/src/main.o $(GAME_MODULE_SRCS:$(SRC_DIR)/%.cpp=$(OBJ_DIR)/src/%.o),$(OBJS_CPP) $(OBJS_C))

# CUI_IN_GAME change les options (-DOROSMO_CUI_RELOADABLE) et les objets liés : une estampille par valeur, recréée quand la valeur
# change, fait recompiler les objets sans `make clean`.
CUI_STAMP :=
ifneq ($(GAME_MODULE),)
    CUI_STAMP := $(OBJ_DIR)/cui-in-game-$(CUI_IN_GAME).stamp
endif

# Windows icon resource
ICON_RC :=
ifneq ($(strip $(ICON_NAME)),)
ifneq ($(wildcard $(ICON_NAME)),)
ifeq ($(ENGINE_OS),Windows)
    ICON_OBJ := $(OBJ_DIR)/src/icon.o
    ALL_OBJS += $(ICON_OBJ)
endif
endif
endif

# Test sources
# tests/**/test_module/ : sources de bibliothèques chargées par les tests (platform::DynamicLibrary), pas de l'exécutable.
# tests/**/game_module/ : bibliothèque de jeu de test (A79 L5), construite en plusieurs versions, et sa version statique.
# tests/**/view_module/ : bibliothèques de jeu de test qui contiennent une vue .cui (UI-08, A79 L8), voir plus bas.
TEST_SRCS   := $(shell find $(TEST_DIR) -type f -name "*.cpp" -not -path "*/test_module/*" -not -path "*/game_module/*" -not -path "*/view_module/*" -not -path "*/scene_module/*" 2>/dev/null)
# UI-11 : les vues .cui des tests (sauf les cas d'erreur de cui_errors/) sont compilées par cui, puis avec les tests.
TEST_CUI_SRCS := $(shell find $(TEST_DIR) -type f -name "*.cui" -not -path "*/cui_errors/*" -not -path "*/view_module/*" 2>/dev/null)
TEST_GEN_CPP  := $(patsubst $(TEST_DIR)/%.cui,$(ENGINE_GEN_DIR)/tests/%.gen.cpp,$(TEST_CUI_SRCS))
TEST_GEN_OBJS := $(TEST_GEN_CPP:$(ENGINE_GEN_DIR)/%.gen.cpp=$(OBJ_DIR)/gen/%.o)
TEST_OBJS   := $(TEST_SRCS:$(TEST_DIR)/%.cpp=$(OBJ_DIR)/tests/%.o) $(TEST_GAME_OBJS) $(GEN_OBJS) $(TEST_GEN_OBJS) $(ENGINE_ADDON_OBJS)
TEST_TARGET := bin/tests/tests$(ENGINE_EXE_EXT)
# A79 L1 : bibliothèque de test chargée par tests/platform/dynamic_library_tests.cpp ; elle n'est liée à aucune archive du
# moteur et utilise celui de l'exécutable des tests (engine_host_ldflags / engine_module_ldflags, tools/engine-sdk/engine.mk).
TEST_MODULE_SRCS := $(shell find $(TEST_DIR) -type f -path "*/test_module/*.cpp" 2>/dev/null)
TEST_MODULE_OBJS := $(TEST_MODULE_SRCS:$(TEST_DIR)/%.cpp=$(OBJ_DIR)/tests/%.o)
TEST_MODULE      := $(if $(TEST_MODULE_SRCS),bin/tests/test_module$(ENGINE_MODULE_EXT))
# A79 L5 : bibliothèque de jeu de test (tests/app/game_module/game.cpp), une par version (corps de fonction différent, choisi par
# -DOROSMO_TEST_GAME_VARIANT_<v>), chargée et rechargée par tests/app/game_module_tests.cpp ; et la version finale statique
# (OROSMO_GAME_STATIC) liée dans bin/tests/test_game_static, lancée par `make test`.
TEST_GAME_DIR       := $(TEST_DIR)/app/game_module
TEST_GAME_SRC       := $(wildcard $(TEST_GAME_DIR)/game.cpp)
TEST_GAME_VARIANTS  := v1 v2 v3 badabi failinit
TEST_GAMELIB_OBJS   := $(if $(TEST_GAME_SRC),$(foreach v,$(TEST_GAME_VARIANTS),$(OBJ_DIR)/tests/app/game_module/game_$(v).o))
TEST_GAMES          := $(if $(TEST_GAME_SRC),$(foreach v,$(TEST_GAME_VARIANTS),bin/tests/test_game_$(v)$(ENGINE_MODULE_EXT)))
# API-29 : bibliothèque de scènes de test (tests/app/scene_module/scenes.cpp, OROSMO_SCENES), une par version (-DOROSMO_TEST_SCENES_<v>),
# chargée et rechargée par tests/app/simple_reload_tests.cpp ; contrôlée comme celles du jeu (moteur non copié, règle 13).
TEST_SCENES_DIR      := $(TEST_DIR)/app/scene_module
TEST_SCENES_SRC      := $(wildcard $(TEST_SCENES_DIR)/scenes.cpp)
TEST_SCENES_VARIANTS := v1 v2 v3
TEST_SCENES_OBJS     := $(if $(TEST_SCENES_SRC),$(foreach v,$(TEST_SCENES_VARIANTS),$(OBJ_DIR)/tests/app/scene_module/scenes_$(v).o))
TEST_SCENES          := $(if $(TEST_SCENES_SRC),$(foreach v,$(TEST_SCENES_VARIANTS),bin/tests/test_scenes_$(v)$(ENGINE_MODULE_EXT)))
# UI-08 (A79 L8) : une bibliothèque de jeu de test par version de la vue tests/app/view_module/<v>/HotView.cui (son C++ généré
# + tests/app/view_module/game.cpp), chargée et rechargée par tests/app/view_host_tests.cpp ; la v1 est aussi liée dans
# bin/tests/test_game_static (forme liée de app::ViewHost, sans le code de rechargement des vues).
TEST_VIEW_DIR      := $(TEST_DIR)/app/view_module
TEST_VIEW_VARIANTS := $(if $(wildcard $(TEST_VIEW_DIR)/game.cpp),v1 v2 v3)
TEST_VIEW_GEN      := $(foreach v,$(TEST_VIEW_VARIANTS),$(ENGINE_GEN_DIR)/tests/app/view_module/$(v)/HotView.gen.cpp)
TEST_VIEW_OBJS     := $(foreach v,$(TEST_VIEW_VARIANTS),$(OBJ_DIR)/tests/app/view_module/$(v)/HotView.o)
TEST_VIEW_GAME_OBJ := $(if $(TEST_VIEW_VARIANTS),$(OBJ_DIR)/tests/app/view_module/game.o)
TEST_VIEW_LIBS     := $(foreach v,$(TEST_VIEW_VARIANTS),bin/tests/test_view_$(v)$(ENGINE_MODULE_EXT))
TEST_GAME_STATIC_OBJS := $(if $(TEST_GAME_SRC),$(OBJ_DIR)/tests/app/game_module/static_game.o $(OBJ_DIR)/tests/app/game_module/static_main.o \
                         $(if $(TEST_VIEW_VARIANTS),$(OBJ_DIR)/tests/app/game_module/static_view.o))
TEST_GAME_STATIC    := $(if $(TEST_GAME_SRC),bin/tests/test_game_static$(ENGINE_EXE_EXT))
# Règle 13 vérifiée sur le binaire (tools/check_game_static.py, copié dans $(ENGINE_DIR)/tools) : rien si Python 3 manque.
_GAME_STATIC_CHECK  := $(if $(shell command -v python3 2>/dev/null),$(wildcard $(ENGINE_DIR)/tools/check_game_static.py))

# Style sources
BENCH_DIR    := benchmark
BENCH_SRCS   := $(shell find $(BENCH_DIR) -type f -name "*.cpp" 2>/dev/null)
BENCH_OBJS   := $(BENCH_SRCS:$(BENCH_DIR)/%.cpp=$(OBJ_DIR)/benchmark/%.o)
BENCH_TARGET := bin/benchmark/benchmark$(ENGINE_EXE_EXT)

STYLE_SRCS := $(shell find $(SRC_DIR) $(TEST_DIR) $(BENCH_DIR) -type f \( -name "*.h" -o -name "*.hpp" -o -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
LINT_FLAGS  := $(filter-out -flto=jobserver,$(ENGINE_CXXFLAGS))

# vcpkg platform-specific copy targets
ifeq ($(ENGINE_OS),Windows)
    COPY_EXTRA := copy_libs
else
    COPY_EXTRA :=
endif

# ── Main targets ──────────────────────────────────────────────────────────────
# `make` sans but = `all` (A79 L5 : développement si le projet a src/game/). Sans cette ligne, la première règle était celle des
# archives du moteur ($(ENGINE_LIBS) de engine.mk), qui ne construisait rien.
.DEFAULT_GOAL := all
.PHONY: all debug dev release run run-debug run-dev run-release

all debug dev release: $(TARGET) $(GAME_MODULE)

# ── Assets compilés (API-21) ──────────────────────────────────────────────────
# Les sources (*.object.json, *.group.json, maillages glTF, images) sont rangées dans $(ASSETS_DIR) (assets/ à la racine du projet).
# Le développement (debug, dev) ne compile rien : le jeu lit ces fichiers tels quels. Seul le build RELEASE (ou `make assets`, toujours
# en release) les compile en fichiers `.asset`, en miroir sous $(ASSETS_OUT) (bin/release/assets/ : à côté du programme et de res/).
# L'outil est construit ici depuis $(ENGINE_DIR)/tools/assets/orosmo_assets.cpp avec le moteur du projet ; sans assets/ rien ne change.
ASSETS_DIR      ?= assets
ASSETS_OUT      ?= $(BIN_DIR)/assets
ASSETS_TOOL_SRC := $(wildcard $(ENGINE_DIR)/tools/assets/orosmo_assets.cpp)
ASSETS_TOOL     := $(OBJ_DIR)/tools/orosmo-assets$(ENGINE_EXE_EXT)
ASSETS_STAMP    := $(OBJ_DIR)/assets.stamp
# API-36 : preload/ (written by the debug builds while they play) is compiled apart (--preload-only) : not a reason to compile all.
ASSETS_FILES    := $(shell find $(ASSETS_DIR) -type f -not -path '$(ASSETS_DIR)/preload/*' 2>/dev/null)
_ASSETS_READY   := $(and $(wildcard $(ASSETS_DIR)),$(ASSETS_TOOL_SRC))
ASSETS_GOAL     := $(if $(filter release,$(BUILD_TYPE)),$(if $(_ASSETS_READY),assets))
# Les prérequis d'une règle sont lus tout de suite : celle de `all debug dev release` (plus haut) a vu ASSETS_GOAL vide (API-22).
all debug dev release: $(ASSETS_GOAL)

.PHONY: assets
ifneq ($(ASSETS_TOOL_SRC),)
$(ASSETS_TOOL): $(ASSETS_TOOL_SRC) $(ENGINE_LIBS)
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_INCLUDES) $< $(ENGINE_LINK_LIBS) $(ENGINE_LDFLAGS) -o $@
	$(ors_end)
endif

ifneq ($(_ASSETS_READY),)
assets: $(ASSETS_STAMP)
	@./$(ASSETS_TOOL) "$(ASSETS_DIR)" "$(ASSETS_OUT)" --preload-only --quiet

$(ASSETS_STAMP): $(ASSETS_TOOL) $(ASSETS_FILES)
	@./$(ASSETS_TOOL) "$(ASSETS_DIR)" "$(ASSETS_OUT)"
	@mkdir -p "$(dir $@)" && touch "$@"
else
assets:
	@echo "assets: no $(ASSETS_DIR)/ folder in this project (or this engine has no tools/assets): nothing to compile" >&2; exit 1
endif

# ── Preload learned by playing (API-33, one file per scene : API-36) ─────────
# A game of the simple API (OROSMO_SCENES or addScene in src/) learns in its debug and dev builds what each scene loads in start
# and desyncStart, one file per scene : $(ASSETS_DIR)/preload/<scene>.preload.json (versioned with the project ; the game reads
# OROSMO_PRELOAD of config.mk : `learn`).
#   make test-scenes   plays every scene of the debug build, without a window, and refines their files ;
#   make release       with `test` in OROSMO_PRELOAD : first plays the scenes never analysed (no file yet ; --test-new-scenes ; a
#                      failure is a warning : the build goes on with the files as they are) ; the files are compiled beside the
#                      final program ($(ASSETS_OUT)/preload/<scene>.preload.asset, orosmo-assets --preload-only) ; then the final
#                      program names the scenes never analysed (--check-preload, warnings only).
OROSMO_PRELOAD    ?= learn test
PRELOAD_DIR       := $(ASSETS_DIR)/preload
PRELOAD_TEST_ARGS ?= --headless
SIMPLE_GAME       := $(if $(shell grep -rlE 'OROSMO_SCENES|addScene' $(SRC_DIR) 2>/dev/null),1)
_PRELOAD_TEST     := $(and $(SIMPLE_GAME),$(filter release,$(BUILD_TYPE)),$(filter test,$(OROSMO_PRELOAD)),preload-test)
_PRELOAD_RELEASE  := $(and $(SIMPLE_GAME),$(filter release,$(BUILD_TYPE)),preload-release)
all debug dev release: $(_PRELOAD_RELEASE)

.PHONY: test-scenes preload-test preload-release
test-scenes:
	@$(if $(SIMPLE_GAME),:,echo "test-scenes: no scene of the simple API in $(SRC_DIR)/ (OROSMO_SCENES, addScene)" >&2; exit 1)
	@$(MAKE) --no-print-directory BUILD_TYPE=debug debug
	./$(_DBG_BIN) --test-scenes $(PRELOAD_TEST_ARGS)

preload-test:
	@echo "preload: the scenes never analysed are played before the final build (OROSMO_PRELOAD = $(OROSMO_PRELOAD) ; all : make test-scenes)"
	@{ $(MAKE) --no-print-directory BUILD_TYPE=debug debug && ./$(_DBG_BIN) --test-new-scenes $(PRELOAD_TEST_ARGS); } \
	    || echo "warning: preload: the test of the scenes failed (above) : the final build goes on with $(PRELOAD_DIR) as it is" >&2

ifneq ($(_PRELOAD_TEST),)
$(ASSETS_STAMP): | $(_PRELOAD_TEST)
endif

# Without assets/ when make started (`assets` is not a goal then), the files the test just wrote are compiled here.
preload-release: $(TARGET) $(ASSETS_GOAL) | $(_PRELOAD_TEST)
	@if [ -z "$(ASSETS_GOAL)" ] && [ -n "$(ASSETS_TOOL_SRC)" ] && [ -d "$(PRELOAD_DIR)" ]; then \
	    $(MAKE) --no-print-directory BUILD_TYPE=release "$(ASSETS_TOOL)" && ./$(ASSETS_TOOL) "$(ASSETS_DIR)" "$(ASSETS_OUT)" --preload-only --quiet; fi
	@./$(TARGET) --check-preload || echo "warning: preload: $(TARGET) --check-preload failed" >&2

# run-debug / run-dev / run-release: build the requested variant if needed, then run it.
# BUILD_TYPE is set at parse time via the findstring block above, so $(TARGET) already
# points to the correct binary (bin/debug/main or bin/release/<name>).
# ARGS (run too): options given to the program, e.g. `make run ARGS="--api opengl"`.
run-debug run-dev: $(TARGET) $(GAME_MODULE)
	@./$(TARGET) $(ARGS)

run-release: $(TARGET)
	@./$(TARGET) $(ARGS)

# run: launch the most recently compiled binary (debug or release).
# Recompiles it if sources are out-of-date. Builds debug from scratch if nothing exists.
run:
	@set -e; \
	DBG="$(_DBG_BIN)"; REL="$(_REL_BIN)"; \
	if [ -f "$$REL" ] && { [ ! -f "$$DBG" ] || [ "$$REL" -nt "$$DBG" ]; }; then \
	    $(MAKE) release; \
	    printf "Running [release] $$REL\n"; \
	    "./$$REL" $(ARGS); \
	else \
	    $(MAKE) debug; \
	    printf "Running [debug]   $$DBG\n"; \
	    "./$$DBG" $(ARGS); \
	fi

# ── Link ──────────────────────────────────────────────────────────────────────
$(TARGET): $(ALL_OBJS) $(ENGINE_LIBS) $(ENGINE_ADDON_DEPS) | $(BIN_DIR) copy_res $(COPY_EXTRA)
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(ALL_OBJS) \
	    $(ENGINE_ADDON_LIBS) $(ENGINE_LINK_LIBS) $(ENGINE_LDFLAGS) $(GAME_LDFLAGS) $(if $(GAME_MODULE),$(call engine_host_ldflags,$@)) -o $@
	$(ors_end)
	@echo "Compiled: $@"

# Bibliothèque de jeu (développement). Sous Windows, elle se lie à la bibliothèque d'import de l'exécutable : elle vient après lui.
# GAME-06 : `make game` ne reconstruit QUE la bibliothèque. Sous Windows, avec ce but, l'exécutable (peut-être en cours
# d'exécution, donc verrouillé) n'est pas refait dès que sa bibliothèque d'import existe.
# Avec d'autres buts, l'exécutable reste un prérequis : sinon `make -j` lierait les deux en même temps.
_GAME_ONLY_LINK = $(if $(filter-out game,$(MAKECMDGOALS)),,$(and $(filter game,$(MAKECMDGOALS)),$(wildcard $(call engine_host_implib,$(TARGET)))))
_GAME_HOST_DEP  = $(if $(filter Windows,$(ENGINE_OS)),$(if $(_GAME_ONLY_LINK),,$(TARGET)))
.PHONY: game
game: $(GAME_MODULE)
	@$(if $(GAME_MODULE),:,echo "make game: no reloadable game library (it needs src/game/*.cpp and a debug or dev build)" >&2; exit 1)

_GAME_STATIC_CHECK_TOOL := $(if $(shell command -v python3 2>/dev/null),$(wildcard $(ENGINE_DIR)/tools/check_game_static.py))
$(GAME_MODULE): $(GAME_MODULE_OBJS) $(_GAME_HOST_DEP) | $(BIN_DIR)
	$(call ors_link,LD game)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(GAME_MODULE_OBJS) $(call engine_module_ldflags,$(TARGET)) $(GAME_LDFLAGS) -o $@
	$(ors_end)
	$(if $(_GAME_STATIC_CHECK_TOOL),@python3 "$(_GAME_STATIC_CHECK_TOOL)" --quiet $(if $(filter Windows,$(ENGINE_OS)),$(GAME_MODULE_OBJS),$@) || { rm -f $@; exit 1; })
	@echo "Compiled: $@"

$(OBJ_DIR)/gamelib/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) $(GAME_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)

# Vues .cui de la bibliothèque de jeu (UI-08) : `make game` relance cui sur le .cui modifié, puis compile et relie.
$(OBJ_DIR)/gamelib/gen/%.o: $(ENGINE_GEN_DIR)/%.gen.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX [gen])
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)
$(GAME_MODULE_OBJS): | $(GEN_CPP_SOURCES) $(GEN_REDIRECT_SOURCES)

# ── Compilation rules ─────────────────────────────────────────────────────────
$(OBJ_DIR)/src/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(GAME_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)

$(OBJ_DIR)/src/%.o: $(SRC_DIR)/%.c
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CC)
	$(ORS_Q)$(CCACHE) $(CC) $(ENGINE_CXXFLAGS) $(GAME_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)

$(OBJ_DIR)/gen/%.o: $(ENGINE_GEN_DIR)/%.gen.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX [gen])
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)

ifneq ($(CUI_STAMP),)
$(OBJS_CPP) $(OBJS_C) $(GAME_MODULE_OBJS): $(CUI_STAMP)
$(CUI_STAMP):
	@mkdir -p "$(dir $@)"
	@rm -f $(OBJ_DIR)/cui-in-game-*.stamp
	@touch $@
endif

# Ensure CUI files are generated before any object is compiled
$(ALL_OBJS): | $(GEN_CPP_SOURCES) $(GEN_REDIRECT_SOURCES)

# Windows icon resource
$(OBJ_DIR)/src/icon.o: $(BIN_DIR)/icon.rc
	@mkdir -p "$(dir $@)"
	$(RC) -i $< -o $@

$(BIN_DIR)/icon.rc: $(ICON_NAME) | $(BIN_DIR)
	@printf '1 ICON "%s"\n' "$(ICON_NAME)" > "$@"

# ── Tests ─────────────────────────────────────────────────────────────────────
.PHONY: test
TEST_ARGS ?=
test: $(TEST_TARGET) $(TEST_MODULE) $(TEST_GAMES) $(TEST_SCENES) $(TEST_VIEW_LIBS) $(TEST_GAME_STATIC)
	@./$(TEST_TARGET) $(TEST_ARGS)
	$(if $(TEST_GAME_STATIC),@./$(TEST_GAME_STATIC))

# L'exécutable des tests exporte le moteur (engine_host_ldflags) : la bibliothèque de test s'y relie au chargement. Nombre de
# symboles exportés affiché : un exécutable PE (Windows) en exporte au plus 65 535.
$(TEST_TARGET): $(TEST_OBJS) $(ENGINE_LIBS) $(ENGINE_ADDON_DEPS) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(TEST_OBJS) $(ENGINE_ADDON_LIBS) $(ENGINE_LINK_LIBS) $(ENGINE_LDFLAGS) $(call engine_host_ldflags,$@) -o $@
	$(ors_end)
	$(if $(engine_count_exports),@echo "  exported symbols in $@: $$($(call engine_count_exports,$@)) (PE limit 65535)")

# Sous Windows, la bibliothèque se lie à la bibliothèque d'import de l'exécutable des tests : elle vient après lui.
$(TEST_MODULE): $(TEST_MODULE_OBJS) $(if $(filter Windows,$(ENGINE_OS)),$(TEST_TARGET)) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(TEST_MODULE_OBJS) $(call engine_module_ldflags,$(TEST_TARGET)) -o $@
	$(ors_end)
	@# Linux : aucune fonction ni donnée du moteur définie dans la bibliothèque (seules des instanciations de modèles, faibles).
	@# Sous ELF, une copie serait masquée à l'exécution par les symboles de l'hôte : ce contrôle la voit, le test non.
	$(if $(filter Linux,$(ENGINE_OS)),@! nm -DC --defined-only $@ | grep -E ' [TDBR] orosmo::' \
	    || { echo "$@ : le moteur est copié dans la bibliothèque (symboles orosmo:: définis ci-dessus)"; exit 1; })

$(TEST_MODULE_OBJS): $(OBJ_DIR)/tests/%.o: $(TEST_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

# Bibliothèques de jeu de test (A79 L5) : liées comme la bibliothèque de test ci-dessus (sans le moteur), puis contrôlées : aucune
# copie du moteur (Linux) et aucun état modifiable du jeu (.data/.bss/TLS, règle 13). Sous Windows, le contrôle porte sur le
# fichier objet du jeu (le démarrage C de MinGW ajoute ses propres données à la DLL).
$(TEST_GAMES): bin/tests/test_game_%$(ENGINE_MODULE_EXT): $(OBJ_DIR)/tests/app/game_module/game_%.o $(if $(filter Windows,$(ENGINE_OS)),$(TEST_TARGET)) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $< $(call engine_module_ldflags,$(TEST_TARGET)) -o $@
	$(ors_end)
	$(if $(filter Linux,$(ENGINE_OS)),@syms=$$(nm -DC --defined-only $@) || { rm -f $@; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E ' [TDBR] orosmo::' \
	    || { echo "$@ : le moteur est copié dans la bibliothèque (symboles orosmo:: définis ci-dessus)"; rm -f $@; exit 1; })
	$(if $(_GAME_STATIC_CHECK),@python3 "$(_GAME_STATIC_CHECK)" --quiet $(if $(filter Windows,$(ENGINE_OS)),$<,$@) || { rm -f $@; exit 1; })

$(TEST_GAMELIB_OBJS): $(OBJ_DIR)/tests/app/game_module/game_%.o: $(TEST_GAME_DIR)/game.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -DOROSMO_TEST_GAME_VARIANT_$* -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

# API-29 : les bibliothèques de scènes de test, liées et contrôlées comme celles du jeu ci-dessus.
$(TEST_SCENES): bin/tests/test_scenes_%$(ENGINE_MODULE_EXT): $(OBJ_DIR)/tests/app/scene_module/scenes_%.o $(if $(filter Windows,$(ENGINE_OS)),$(TEST_TARGET)) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $< $(call engine_module_ldflags,$(TEST_TARGET)) -o $@
	$(ors_end)
	$(if $(filter Linux,$(ENGINE_OS)),@syms=$$(nm -DC --defined-only $@) || { rm -f $@; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E ' [TDBR] orosmo::' \
	    || { echo "$@ : le moteur est copié dans la bibliothèque (symboles orosmo:: définis ci-dessus)"; rm -f $@; exit 1; })
	$(if $(_GAME_STATIC_CHECK),@python3 "$(_GAME_STATIC_CHECK)" --quiet $(if $(filter Windows,$(ENGINE_OS)),$<,$@) || { rm -f $@; exit 1; })

$(TEST_SCENES_OBJS): $(OBJ_DIR)/tests/app/scene_module/scenes_%.o: $(TEST_SCENES_DIR)/scenes.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -DOROSMO_TEST_SCENES_$* -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

# UI-08 : bibliothèques de test avec une vue .cui, contrôlées comme celles du jeu (moteur non copié, aucun état : le C++ généré
# des vues respecte la règle 13).
$(TEST_VIEW_LIBS): bin/tests/test_view_%$(ENGINE_MODULE_EXT): $(OBJ_DIR)/tests/app/view_module/%/HotView.o $(TEST_VIEW_GAME_OBJ) $(if $(filter Windows,$(ENGINE_OS)),$(TEST_TARGET)) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $< $(TEST_VIEW_GAME_OBJ) $(call engine_module_ldflags,$(TEST_TARGET)) -o $@
	$(ors_end)
	$(if $(filter Linux,$(ENGINE_OS)),@syms=$$(nm -DC --defined-only $@) || { rm -f $@; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E ' [TDBR] orosmo::' \
	    || { echo "$@ : le moteur est copié dans la bibliothèque (symboles orosmo:: définis ci-dessus)"; rm -f $@; exit 1; })
	$(if $(_GAME_STATIC_CHECK),@python3 "$(_GAME_STATIC_CHECK)" --quiet $(if $(filter Windows,$(ENGINE_OS)),$< $(TEST_VIEW_GAME_OBJ),$@) || { rm -f $@; exit 1; })

$(TEST_VIEW_OBJS): $(OBJ_DIR)/tests/app/view_module/%/HotView.o: $(ENGINE_GEN_DIR)/tests/app/view_module/%/HotView.gen.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX [gen])
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

$(TEST_VIEW_GAME_OBJ): $(OBJ_DIR)/tests/%.o: $(TEST_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) $(ENGINE_MODULE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

# Version finale (GAME-07) : le jeu lié dans l'exécutable, sans code de rechargement (vérifié par nm après l'édition de liens).
$(OBJ_DIR)/tests/app/game_module/static_game.o: $(TEST_GAME_DIR)/game.cpp
$(OBJ_DIR)/tests/app/game_module/static_main.o: $(TEST_GAME_DIR)/static_main.cpp | $(TEST_VIEW_GEN)
$(OBJ_DIR)/tests/app/game_module/static_view.o: $(ENGINE_GEN_DIR)/tests/app/view_module/v1/HotView.gen.cpp
$(TEST_GAME_STATIC_OBJS):
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) -DOROSMO_GAME_STATIC -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

$(TEST_GAME_STATIC): $(TEST_GAME_STATIC_OBJS) $(ENGINE_LIBS) | bin/tests
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(TEST_GAME_STATIC_OBJS) $(ENGINE_LINK_LIBS) $(ENGINE_LDFLAGS) -o $@
	$(ors_end)
	@# Échec de nm (outil absent, binaire illisible) = échec du contrôle ; exécutable refusé = effacé.
	@syms=$$(nm -C $@) || { echo "$@ : nm a échoué, contrôle GAME-07 impossible"; rm -f $@; exit 1; }; \
	    ! printf '%s\n' "$$syms" | grep -E 'orosmo::platform::DynamicLibrary|GameModule::load\(|DynamicReloader|ViewHost::mountFromLibrary|DevReloader|runCommand' \
	    || { echo "$@ : code de rechargement lié dans la version statique (symboles ci-dessus)"; rm -f $@; exit 1; }

# Les tests incluent aussi les vues générées de la démo (ui/views/*.gen.h) : elles doivent exister avant leur compilation.
$(OBJ_DIR)/tests/%.o: $(TEST_DIR)/%.cpp | $(TEST_GEN_CPP) $(TEST_VIEW_GEN) $(GEN_CPP_SOURCES) $(GEN_REDIRECT_SOURCES)
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

$(ENGINE_GEN_DIR)/tests/%.gen.cpp: $(TEST_DIR)/%.cui $(_ENG_CUI_TOOL)
	@mkdir -p "$(dir $@)"
	$(ORS_Q)$(_ENG_CUI_TOOL) run --output "$(dir $@)" $<

# Règle statique : prioritaire sur $(OBJ_DIR)/gen/%.o (sans -I$(TEST_DIR)) quel que soit make ; GNU make 3.81 (macOS) prend
# la première règle implicite qui correspond, pas la plus précise.
$(TEST_GEN_OBJS): $(OBJ_DIR)/gen/tests/%.o: $(ENGINE_GEN_DIR)/tests/%.gen.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) -MMD -MP $(ENGINE_INCLUDES) -I$(TEST_DIR) -c $< -o $@
	$(ors_end)

# ── Benchmark ─────────────────────────────────────────────────────────────────
.PHONY: benchmark
benchmark: $(BENCH_TARGET)
	@./$(BENCH_TARGET)

$(BENCH_TARGET): $(BENCH_OBJS) $(ENGINE_LIBS) | bin/benchmark
	$(call ors_link,LD)
	$(ORS_Q)$(CXX) $(ENGINE_CXXFLAGS) $(BENCH_OBJS) $(ENGINE_LINK_LIBS) $(ENGINE_LDFLAGS) -o $@
	$(ors_end)

$(OBJ_DIR)/benchmark/%.o: $(BENCH_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX)
	$(ORS_Q)$(CCACHE) $(CXX) $(ENGINE_CXXFLAGS) -MMD -MP -I$(BENCH_DIR) $(ENGINE_INCLUDES) -c $< -o $@
	$(ors_end)

# ── Resources & libraries ─────────────────────────────────────────────────────
.PHONY: copy_res copy_libs

copy_res: | $(BIN_DIR)
	@$(call engine_clean_addons,$(BIN_DIR)/res)
ifeq ($(ENGINE_OS),Windows)
	@if [ -d "$(RES_DIR)" ]; then mkdir -p "$(BIN_DIR)/res"; powershell -NoProfile -Command "Copy-Item -Path '$(RES_DIR)/*' -Destination '$(BIN_DIR)/res' -Recurse -Force"; fi
	@if [ -n "$(SHADER_DIR)" ] && [ -d "$(SHADER_DIR)" ]; then mkdir -p "$(BIN_DIR)/res/shader"; powershell -NoProfile -Command "Copy-Item -Path '$(SHADER_DIR)/*' -Destination '$(BIN_DIR)/res/shader' -Recurse -Force"; fi
else
	@# The engine (OROSMO_HOME/engines/<v>) may be read-only and cp keeps the source modes: the copies are made writable,
	@# or the next build could not overwrite them.
	@if [ -d "$(RES_DIR)" ]; then mkdir -p "$(BIN_DIR)/res" && cp -r "$(RES_DIR)/." "$(BIN_DIR)/res/" && chmod -R u+w "$(BIN_DIR)/res"; fi
	@if [ -n "$(SHADER_DIR)" ] && [ -d "$(SHADER_DIR)" ]; then mkdir -p "$(BIN_DIR)/res/shader" && cp -r "$(SHADER_DIR)/." "$(BIN_DIR)/res/shader/" && chmod -R u+w "$(BIN_DIR)/res/shader"; fi
endif
	@$(call engine_copy_addons,$(BIN_DIR)/res)

copy_libs: | $(BIN_DIR)
	@$(if $(ENGINE_DEPS_DIR),set -- "$(ENGINE_DEPS_DIR)/bin"/*.dll; \
	 if [ -e "$$1" ]; then cp -f "$$@" "$(BIN_DIR)/" 2>/dev/null || :; fi,:)
	@set -- "$(_GAME_VCPKG_DIR)/bin"/*.dll; \
	 if [ -e "$$1" ]; then cp -f "$$@" "$(BIN_DIR)/" 2>/dev/null || :; fi

# ── Directories ───────────────────────────────────────────────────────────────
$(BIN_DIR) bin/tests bin/benchmark:
	@mkdir -p "$@"

# ── vcpkg dependency management (game only, optional) ─────────────────────────
# The engine's libraries are NOT installed here: they come prebuilt in ENGINE_DIR/deps.
# install:   no args → install the project's vcpkg.json deps (incremental, skips installed; nothing without vcpkg.json)
#            with args → add packages, install them, auto-detect linker flags
# add-dep:   same as install with args: make add-dep DEP="fmt nlohmann-json"
# search:    search the vcpkg catalog
#
# Usage:
#   make add-dep DEP=fmt
#   make install fmt nlohmann-json
#   make install fmt LIBS="-lfmt"   # rare: manual linker flag override
#   make search json

# Capture positional args: 'make install <pkg>...' / 'make search <kw>'
ifeq ($(firstword $(MAKECMDGOALS)),install)
  _INSTALL_ARGS := $(wordlist 2,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS))
  ifneq ($(_INSTALL_ARGS),)
    $(foreach _d,$(_INSTALL_ARGS),$(eval $(_d):;@true))
  endif
endif
ifeq ($(firstword $(MAKECMDGOALS)),add-dep)
  _INSTALL_ARGS := $(DEP)
endif
ifeq ($(firstword $(MAKECMDGOALS)),search)
  _Q_ARGS := $(wordlist 2,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS))
  ifneq ($(_Q_ARGS),)
    Q ?= $(_Q_ARGS)
    $(foreach _q,$(_Q_ARGS),$(eval $(_q):;@true))
  endif
endif

# One package, `name` or `name[feature,feature]`, into vcpkg.json: a new entry, or the missing features into the entry already there
# (a string or an object). With jq, else Python. n, f: name and features of an entry; $n, $w: those asked for.
_DEP_JQ = def n: if type=="string" then . else .name end; \
  def f: if type=="string" then [] else [.features[]? | n] end; \
  ($$d|sub("\\[.*";"")) as $$n | \
  (if ($$d|contains("[")) then ($$d|sub("^[^\\[]*\\[";"")|sub("\\]$$";"")|split(",")) else [] end) as $$w |
_DEP_JQ_ADD = if any(.dependencies[]?; n==$$n) \
  then .dependencies |= map(if n==$$n and ($$w - f)!=[] \
    then ($$w - f) as $$m | (if type=="string" then {name: .} else . end) | .features = ((.features // []) + $$m) else . end) \
  else .dependencies += [if $$w==[] then $$n else {name: $$n, features: $$w} end] end
_DEP_PY = import json,os; d=json.load(open('vcpkg.json')); deps=d.setdefault('dependencies',[]); \
  name,_,w=os.environ['DEP'].rstrip(']').partition('['); w=[x for x in w.split(',') if x]; \
  n=lambda e: e if isinstance(e,str) else e.get('name',''); f=lambda e: [] if isinstance(e,str) else e.get('features',[]); \
  add=lambda e: [x for x in w if x not in map(n,f(e))]; \
  new=[dict({} if isinstance(e,str) else e,name=name,features=f(e)+add(e)) if n(e)==name and add(e) else e for e in deps]; \
  d['dependencies']=new if any(n(e)==name for e in deps) else deps+[{'name':name,'features':w} if w else name]; \
  open('vcpkg.json','w').write(json.dumps(d,indent=2))

.PHONY: i install install-deps add-dep search search-dep

install install-deps add-dep:
	@if [ "$@" = add-dep ] && [ -z "$(_INSTALL_ARGS)" ]; then printf "Usage: make add-dep DEP=<vcpkg package>\n"; exit 1; fi
	@if [ -z "$(_INSTALL_ARGS)" ]; then \
	    if [ -f vcpkg.json ]; then \
	        $(VCPKG) install \
	            --triplet=$(ENGINE_VCPKG_TRIPLET) \
	            --x-manifest-root=. \
	            --x-install-root=$(_ADD_DEP_VCPKG_ROOT) \
	            --no-print-usage; \
	    fi; \
	else \
	    [ -f vcpkg.json ] || printf '{\n  "name": "game",\n  "version": "0.1.0",\n  "dependencies": []\n}\n' > vcpkg.json; \
	    LIBDIR="$(_ADD_DEP_VCPKG_LIBDIR)"; \
	    for dep in $(foreach d,$(_INSTALL_ARGS),'$(d)'); do \
	        if command -v jq >/dev/null 2>&1; then \
	            if jq --arg d "$$dep" -e '$(_DEP_JQ) any(.dependencies[]?; n==$$n and ($$w - f)==[])' vcpkg.json >/dev/null 2>&1; then \
	                printf "  [vcpkg.json] %s already listed\n" "$$dep"; \
	            else \
	                tmp=$$(mktemp); jq --arg d "$$dep" '$(_DEP_JQ) $(_DEP_JQ_ADD)' vcpkg.json > "$$tmp" && mv "$$tmp" vcpkg.json; \
	                printf "  [vcpkg.json] Added %s\n" "$$dep"; \
	            fi; \
	        elif command -v python3 >/dev/null 2>&1; then \
	            DEP="$$dep" python3 -c "$(_DEP_PY)"; \
	            printf "  [vcpkg.json] Updated (%s)\n" "$$dep"; \
	        else \
	            printf "Error: jq or python3 required to edit vcpkg.json\n"; exit 1; \
	        fi; \
	        b=$$(mktemp); a=$$(mktemp); \
	        ls "$$LIBDIR/"*.a 2>/dev/null | sort > "$$b" || :; \
	        $(VCPKG) install \
	            --triplet=$(ENGINE_VCPKG_TRIPLET) \
	            --x-manifest-root=. \
	            --x-install-root=$(_ADD_DEP_VCPKG_ROOT) \
	            --no-print-usage \
	            || { rm -f "$$b" "$$a"; printf "Error: vcpkg could not install the manifest (vcpkg.json, with %s)\n" "$$dep"; exit 1; }; \
	        ls "$$LIBDIR/"*.a 2>/dev/null | sort > "$$a" || :; \
	        if [ -n "$(LIBS)" ]; then \
	            NEW="$(LIBS)"; \
	        else \
	            NEW=$$(comm -13 "$$b" "$$a" \
	                | sed 's|.*/lib\([^.]*\)\.a|-l\1|' \
	                | tr '\n' ' ' | sed 's/[[:space:]]*$$//'); \
	        fi; \
	        rm -f "$$b" "$$a"; \
	        if [ -z "$$NEW" ]; then \
	            printf "  [config.mk] %s is header-only — no linker flags needed\n" "$$dep"; \
	        else \
	            printf "  Detected: %s\n" "$$NEW"; \
	            EXISTING=$$(grep '^EXTRA_LDLIBS' config.mk 2>/dev/null \
	                | sed 's/^EXTRA_LDLIBS[^=]*=[[:space:]]*//' \
	                | tr -s ' ' | sed 's/^[[:space:]]*//;s/[[:space:]]*$$//'); \
	            ALL=$$(printf '%s %s' "$$EXISTING" "$$NEW" \
	                | tr -s ' ' | sed 's/^[[:space:]]*//;s/[[:space:]]*$$//'); \
	            tmp=$$(mktemp); found=0; \
	            while IFS= read -r line; do \
	                case "$$line" in \
	                    EXTRA_LDLIBS*) printf 'EXTRA_LDLIBS ?= %s\n' "$$ALL" >> "$$tmp"; found=1;; \
	                    *) printf '%s\n' "$$line" >> "$$tmp";; \
	                esac; \
	            done < config.mk; \
	            [ "$$found" -eq 1 ] || printf '\nEXTRA_LDLIBS ?= %s\n' "$$ALL" >> "$$tmp"; \
	            mv "$$tmp" config.mk; \
	            printf "  [config.mk] EXTRA_LDLIBS = %s\n" "$$ALL"; \
	        fi; \
	    done; \
	fi

search search-dep:
	@[ -n "$(Q)" ] || { printf "Usage: make search <keyword>\n"; exit 1; }
	$(VCPKG) search "$(Q)"

# ── Clean ─────────────────────────────────────────────────────────────────────
.PHONY: clean fclean re re-debug re-dev re-release

clean:
	@rm -rf obj/ $(ENGINE_GEN_DIR)
	@echo "Cleaned"

fclean: clean
	@rm -rf bin/
	@echo "Full clean done"

re:         fclean all
re-debug:   fclean debug
re-dev:     fclean dev
re-release: fclean release

# ── Code quality ──────────────────────────────────────────────────────────────
.PHONY: check check-syntax check-format format lint

check: check-syntax check-format lint

check-syntax:
	@echo "Checking syntax..."
	@if [ -n "$(strip $(SRCS_CPP))" ]; then \
	    $(CXX) $(ENGINE_CXXFLAGS) $(GAME_CXXFLAGS) $(ENGINE_INCLUDES) -fsyntax-only $(SRCS_CPP); fi

check-format:
	@command -v $(CLANG_FORMAT) >/dev/null 2>&1 || { echo "clang-format not found"; exit 1; }
	@if [ -n "$(strip $(STYLE_SRCS))" ]; then \
	    $(CLANG_FORMAT) --dry-run --Werror $(STYLE_SRCS); fi

format:
	@command -v $(CLANG_FORMAT) >/dev/null 2>&1 || { echo "clang-format not found"; exit 1; }
ifeq ($(ENGINE_OS),Windows)
	@powershell -NoProfile -Command "& '..\tools\format_sources.ps1' '$(CLANG_FORMAT)'"
else
	@if [ -n "$(strip $(STYLE_SRCS))" ]; then $(CLANG_FORMAT) -i $(STYLE_SRCS); fi
endif

lint:
	@command -v $(CLANG_TIDY) >/dev/null 2>&1 || { echo "clang-tidy not found"; exit 1; }
	@if [ -n "$(strip $(SRCS_CPP))" ]; then \
	    $(CLANG_TIDY) $(SRCS_CPP) -- $(LINT_FLAGS) $(ENGINE_INCLUDES); fi

# ── Info ──────────────────────────────────────────────────────────────────────
.PHONY: info compile-commands

compile-commands:
	@if [ -f "$(ENGINE_DIR)/tools/gen_compile_commands.py" ]; then \
	    python3 "$(ENGINE_DIR)/tools/gen_compile_commands.py" --mode project --engine-dir "$(ENGINE_DIR)" --gen-dir "$(ENGINE_GEN_DIR)" --build-type "$(BUILD_TYPE)" --cxx "$(CXX)" --cc "$(CC)"; \
	else \
	    echo "gen_compile_commands.py not found in $(ENGINE_DIR)/tools/ (update SDK)"; exit 1; \
	fi

info:
	@echo "Project:      $(PROJECT_NAME)"
	@echo "Engine:       $(or $(ENGINE_DIR),not found)$(if $(OROSMO_VERSION), (OROSMO_VERSION $(OROSMO_VERSION)))"
	@echo "Build type:   $(BUILD_TYPE)"
	@echo "Platform:     $(ENGINE_OS)"
	@echo "Target:       $(TARGET)"
	@echo "Game sources: $(words $(SRCS_CPP)) C++ / $(words $(SRCS_C)) C"
	@echo "CUI views:    $(words $(GEN_CPP_SOURCES)) generated"
	@echo "Engine libs:  $(notdir $(ENGINE_LIBS))"
	@echo "Compiler:     $(CXX)"
	@echo ""
	@echo "Required tools:"
	@if command -v $(CXX) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(CXX)"; \
	    else printf "  [!!] %-24s -- scoop install mingw / brew install gcc / apt install g++\n" "$(CXX)"; fi
	@if command -v $(AR) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(AR)"; \
	    else printf "  [!!] %-24s -- scoop install mingw / brew install binutils / apt install binutils\n" "$(AR)"; fi
	@if command -v $(VCPKG) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(VCPKG)"; \
	    else printf "  [--] %-24s -- optional (make add-dep): https://vcpkg.io/en/getting-started\n" "$(VCPKG)"; fi

# ── Dependency files ──────────────────────────────────────────────────────────
-include $(wildcard $(ALL_OBJS:.o=.d))
-include $(wildcard $(TEST_OBJS:.o=.d))
-include $(wildcard $(TEST_MODULE_OBJS:.o=.d))
-include $(wildcard $(GAME_MODULE_OBJS:.o=.d))
-include $(wildcard $(TEST_GAMELIB_OBJS:.o=.d) $(TEST_SCENES_OBJS:.o=.d) $(TEST_GAME_STATIC_OBJS:.o=.d) $(TEST_VIEW_OBJS:.o=.d) $(TEST_VIEW_GAME_OBJ:.o=.d))
-include $(wildcard $(BENCH_OBJS:.o=.d))

# ── Installer (packaging) ─────────────────────────────────────────────────────
.PHONY: installer create_windows_installer create_linux_installer

BUILD_ARTIFACTS_DIR := build
TMP_DEB_DIR         := /tmp/$(PACKAGE)_deb

ifeq ($(ENGINE_OS),Windows)
    INSTALLER_FILE := $(PROJECT_NAME)-$(VERSION)-x64-setup.exe
    NSIS_COMPILER  := makensis
    installer: create_windows_installer
else ifeq ($(ENGINE_OS),Linux)
    INSTALLER_FILE := $(PROJECT_NAME)_$(VERSION)_amd64.deb
    installer: create_linux_installer
else
    installer:
	    @echo "No installer target for this platform"
endif

create_windows_installer: | $(BUILD_ARTIFACTS_DIR)
	$(NSIS_COMPILER) \
	    -DPRODUCT_NAME="$(PROJECT_NAME)" \
	    -DVERSION="$(VERSION)" \
	    -DARCH="x64" \
	    -DICON_NAME="$(ICON_NAME)" \
	    -DOUTPUT_FILE="$(INSTALLER_FILE)" \
	    installers/windows/installer.nsi
	@mv -f "installers/windows/$(INSTALLER_FILE)" "$(BUILD_ARTIFACTS_DIR)/"
	@echo "Installer: $(BUILD_ARTIFACTS_DIR)/$(INSTALLER_FILE)"

create_linux_installer: | $(BUILD_ARTIFACTS_DIR)
	@rm -rf "$(TMP_DEB_DIR)"
	@mkdir -p "$(TMP_DEB_DIR)/usr/bin" "$(TMP_DEB_DIR)/usr/share/$(PROJECT_NAME)" "$(TMP_DEB_DIR)/DEBIAN"
	@printf 'Package: %s\nVersion: %s\nArchitecture: amd64\nMaintainer: %s\nDescription: %s\n' \
	    "$(PROJECT_NAME)" "$(VERSION)" "$(MAINTAINER)" "$(PROJECT_DESCRIPTION)" \
	    > "$(TMP_DEB_DIR)/DEBIAN/control"
	@cp -f "$(TARGET)" "$(TMP_DEB_DIR)/usr/bin/$(PROJECT_NAME)"
	@cp -R "$(RES_DIR)/." "$(TMP_DEB_DIR)/usr/share/$(PROJECT_NAME)/"
	@if [ -n "$(SHADER_DIR)" ] && [ -d "$(SHADER_DIR)" ]; then mkdir -p "$(TMP_DEB_DIR)/usr/share/$(PROJECT_NAME)/shader" && cp -R "$(SHADER_DIR)/." "$(TMP_DEB_DIR)/usr/share/$(PROJECT_NAME)/shader/"; fi
	@dpkg-deb --build "$(TMP_DEB_DIR)" "$(BUILD_ARTIFACTS_DIR)/$(INSTALLER_FILE)"
	@rm -rf "$(TMP_DEB_DIR)"
	@echo "Package: $(BUILD_ARTIFACTS_DIR)/$(INSTALLER_FILE)"

$(BUILD_ARTIFACTS_DIR):
	@mkdir -p "$@"

endif # _ORS_WRAP
