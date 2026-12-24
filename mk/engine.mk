# mk/engine.mk — Builds the engine subsystem archives.
#
# ── Standalone usage (from project root) ─────────────────────────────────────
#   make -f mk/engine.mk debug
#   make -f mk/engine.mk release
#   make -f mk/engine.mk BUILD_TYPE=debug lib/debug/libui.a   # single archive
#   make -f mk/engine.mk dist                                  # package for distribution
#
# ── Variables passed by the root game Makefile ───────────────────────────────
#   BUILD_TYPE, CXX, CC, AR, CXXFLAGS, CFLAGS, DEPFLAGS, INCLUDES,
#   VCPKG_INSTALLED_ROOT, VCPKG_TRIPLET
#
# ── Output ────────────────────────────────────────────────────────────────────
#   lib/<build>/libui.a  lib/<build>/libcore.a  lib/<build>/libplatform.a
#   lib/<build>/librhi.a  lib/<build>/librenderer.a  lib/<build>/libassets.a  lib/<build>/libanim.a  lib/<build>/libscene.a  lib/<build>/libsim.a  lib/<build>/libaudio.a  lib/<build>/libapp.a  lib/<build>/libthirdparty.a
#
# ── Distribution (make dist) ─────────────────────────────────────────────────
#   dist/pkg-<platform>/          — staging, zipped into dist/orosmo-pkg-<platform>.zip
#     (downloaded by `orosmo install`, never embedded in the orosmo[.exe] tool)
#       includes/   — public headers
#       lib/        — debug + release archives
#       deps/       — third-party libraries of the engine, prebuilt and static (include/, lib/, licenses/): tools/package-deps.sh
#       make/       — engine.mk
#       tools/      — CUI precompiler
#       VERSION     — engine version (x.y.z)
#       LICENSE     — Apache-2.0 (the engine's licence; third-party licences are in deps/licenses/)
#       THIRD_PARTY_NOTICES.md — notices of third-party code ported into the engine (AMD FSR1, MIT)
#
# ── orosmo tool (make engine-tool) ───────────────────────────────────────────
#   dist/orosmo-<platform>[.exe]  — scaffolding tool (orosmo init/update)

SHELL := sh

# ── Affichage de la compilation ───────────────────────────────────────────────
# Sous `tools/build_progress.py` (ORS_PROGRESS=1, lancé par `make` dans un terminal) : chaque étape annonce son début et sa fin
# (`@@ors begin <cible absolue> <affiché> <étiquette>` / `@@ors end <cible>`) et la commande n'est plus affichée (V=1 la montre). Sans
# ORS_PROGRESS (CI, redirection) : commande complète et étiquette `  CXX fichier`, comme avant.
ORS_Q := $(if $(ORS_PROGRESS),$(if $(filter 1,$(V)),,@))
# Apostrophes des valeurs (chemin du dépôt, noms de fichiers) protégées : le texte reste entre apostrophes dans le printf.
_ors_sq = $(subst ','\'',$(1))
ors_compile = @printf '%s\n' '$(call _ors_sq,$(if $(ORS_PROGRESS),@@ors begin $(abspath $@) $< $(1),  $(1) $<))'
ors_link = @printf '%s\n' '$(call _ors_sq,$(if $(ORS_PROGRESS),@@ors begin $(abspath $@) $@ $(1),  $(1) $@))'
ors_end = $(if $(ORS_PROGRESS),@printf '%s\n' '$(call _ors_sq,@@ors end $(abspath $@))')

# ── Engine identity (single source of truth) ──────────────────────────────────
# Path relative to wherever make is invoked (always from project root).
_MK_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
-include $(_MK_DIR)config.mk

# ── Overridable by the root Makefile ─────────────────────────────────────────
BUILD_TYPE ?= release
CXX        ?= g++
CC         ?= gcc
AR         ?= ar
CARGO      ?= cargo
VCPKG      ?= vcpkg

ifneq ($(filter debug,$(MAKECMDGOALS)),)
    BUILD_TYPE := debug
else ifneq ($(filter dev,$(MAKECMDGOALS)),)
    BUILD_TYPE := dev
else ifneq ($(filter release,$(MAKECMDGOALS)),)
    BUILD_TYPE := release
endif

# ── Platform detection ────────────────────────────────────────────────────────
UNAME_S := $(shell uname -s 2>/dev/null || echo Unknown)
ifeq ($(OS),Windows_NT)
    DETECTED_OS := Windows
else ifneq ($(filter Linux,$(UNAME_S)),)
    DETECTED_OS := Linux
else ifneq ($(filter Darwin,$(UNAME_S)),)
    DETECTED_OS := Darwin
else ifneq ($(filter MSYS% MINGW% CYGWIN%,$(UNAME_S)),)
    DETECTED_OS := Windows
else
    DETECTED_OS := Unknown
endif

ifeq ($(DETECTED_OS),Windows)
    VCPKG_TRIPLET    ?= x64-mingw-static
    ARCH_FLAG        ?= -m64
    PLATFORM_DEFINES ?= -DNOMINMAX -DWIN32_LEAN_AND_MEAN
    ENGINE_PLATFORM  := windows-x64

else ifeq ($(DETECTED_OS),Darwin)
    _ARCH := $(shell uname -m)
    ifeq ($(_ARCH),arm64)
        VCPKG_TRIPLET   ?= arm64-osx
        ARCH_FLAG       ?=
        ENGINE_PLATFORM := macos-arm64
    else
        VCPKG_TRIPLET   ?= x64-osx
        ARCH_FLAG       ?= -m64
        ENGINE_PLATFORM := macos-x64
    endif
    PLATFORM_DEFINES ?=

else
    _ARCH := $(shell uname -m 2>/dev/null)
    ifeq ($(_ARCH),aarch64)
        VCPKG_TRIPLET   ?= arm64-linux
        ARCH_FLAG       ?=
        ENGINE_PLATFORM := linux-arm64
    else
        VCPKG_TRIPLET   ?= x64-linux
        ARCH_FLAG       ?= -m64
        ENGINE_PLATFORM := linux-x64
    endif
    PLATFORM_DEFINES ?=
endif

VCPKG_INSTALLED_ROOT ?= ./vcpkg_installed
VCPKG_INSTALLED_DIR  := $(VCPKG_INSTALLED_ROOT)/$(VCPKG_TRIPLET)

# ── Compiler flags (root Makefile overrides all) ──────────────────────────────
DEPFLAGS ?= -MMD -MP

# Warnings are errors for the repository's own code (third-party headers use -isystem).
#   make WERROR=0 ...            warnings stay warnings
#   make SANITIZE=address,undefined ...   ASan/UBSan (start from a clean tree: fclean)
WERROR     ?= 1
WARNFLAGS  ?= -Wall -Wextra -Wpedantic $(if $(filter 1,$(WERROR)),-Werror)
SANFLAGS   := $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-omit-frame-pointer)
# Déterminisme (TEST-03) : pas de fusion a*b+c en FMA (Clang la fait par défaut sur arm64 ; GCC en mode ISO non) : la génération
# procédurale donne les mêmes octets sur tous les systèmes.
FPFLAGS    := -ffp-contract=off

ifeq ($(BUILD_TYPE),debug)
    CFLAGS   ?= $(WARNFLAGS) $(SANFLAGS) $(FPFLAGS) $(ARCH_FLAG) -O1 -g -DDEBUG $(PLATFORM_DEFINES) -DGLM_ENABLE_EXPERIMENTAL
    CXXFLAGS ?= -std=c++23 $(CFLAGS)
else ifeq ($(BUILD_TYPE),dev)
    CFLAGS   ?= $(WARNFLAGS) $(SANFLAGS) $(FPFLAGS) $(ARCH_FLAG) -g3 -O0 -DDEBUG $(PLATFORM_DEFINES) -DGLM_ENABLE_EXPERIMENTAL
    CXXFLAGS ?= -std=c++23 $(CFLAGS)
else
    CFLAGS   ?= $(WARNFLAGS) $(SANFLAGS) $(FPFLAGS) $(ARCH_FLAG) -O3 -DNDEBUG $(PLATFORM_DEFINES) -DGLM_ENABLE_EXPERIMENTAL
    CXXFLAGS ?= -std=c++23 $(CFLAGS)
endif

# ── Paths ─────────────────────────────────────────────────────────────────────
LIBRARIES_SRC_DIR := src
INCLUDES_BASE     := include
OBJ_DIR           := obj
LIB_DIR           := lib

OBJ_DIR_TYPE := $(OBJ_DIR)/$(BUILD_TYPE)

INCLUDES_SUBDIRS := $(notdir $(wildcard $(INCLUDES_BASE)/*))
INCLUDES ?= \
    -I$(INCLUDES_BASE) \
    $(foreach d,$(INCLUDES_SUBDIRS),-I$(INCLUDES_BASE)/$(d)) \
    -isystem $(VCPKG_INSTALLED_DIR)/include

# ── Subsystem archives ────────────────────────────────────────────────────────
LIB_UI         := $(LIB_DIR)/$(BUILD_TYPE)/libui.a
LIB_CORE       := $(LIB_DIR)/$(BUILD_TYPE)/libcore.a
LIB_PLATFORM   := $(LIB_DIR)/$(BUILD_TYPE)/libplatform.a
LIB_RHI        := $(LIB_DIR)/$(BUILD_TYPE)/librhi.a
LIB_RENDERER   := $(LIB_DIR)/$(BUILD_TYPE)/librenderer.a
LIB_ASSETS     := $(LIB_DIR)/$(BUILD_TYPE)/libassets.a
LIB_ANIM       := $(LIB_DIR)/$(BUILD_TYPE)/libanim.a
LIB_SCENE      := $(LIB_DIR)/$(BUILD_TYPE)/libscene.a
LIB_SIM        := $(LIB_DIR)/$(BUILD_TYPE)/libsim.a
LIB_APP        := $(LIB_DIR)/$(BUILD_TYPE)/libapp.a
LIB_AUDIO      := $(LIB_DIR)/$(BUILD_TYPE)/libaudio.a
LIB_THIRDPARTY := $(LIB_DIR)/$(BUILD_TYPE)/libthirdparty.a

ENGINE_LIB_NAMES := libui.a libcore.a libplatform.a librhi.a librenderer.a libassets.a libanim.a libscene.a libsim.a libaudio.a libapp.a libthirdparty.a

ENGINE_LIBS := $(LIB_UI) $(LIB_CORE) $(LIB_PLATFORM) $(LIB_RHI) $(LIB_RENDERER) $(LIB_ASSETS) $(LIB_ANIM) $(LIB_SCENE) $(LIB_SIM) $(LIB_AUDIO) $(LIB_APP) $(LIB_THIRDPARTY)

# ── Per-subsystem sources ─────────────────────────────────────────────────────
UI_SRCS         := $(shell find $(LIBRARIES_SRC_DIR)/ui         -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Core_SRCS       := $(shell find $(LIBRARIES_SRC_DIR)/core       -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Platform_SRCS   := $(shell find $(LIBRARIES_SRC_DIR)/platform   -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Rhi_SRCS        := $(shell find $(LIBRARIES_SRC_DIR)/rhi        -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Renderer_SRCS   := $(shell find $(LIBRARIES_SRC_DIR)/renderer   -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Assets_SRCS     := $(shell find $(LIBRARIES_SRC_DIR)/assets     -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Anim_SRCS       := $(shell find $(LIBRARIES_SRC_DIR)/anim       -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Scene_SRCS      := $(shell find $(LIBRARIES_SRC_DIR)/scene      -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Sim_SRCS        := $(shell find $(LIBRARIES_SRC_DIR)/sim        -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
App_SRCS        := $(shell find $(LIBRARIES_SRC_DIR)/app        -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
Audio_SRCS      := $(shell find $(LIBRARIES_SRC_DIR)/audio      -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)
ThirdParty_SRCS := $(shell find $(LIBRARIES_SRC_DIR)/third_party -type f \( -name "*.cpp" -o -name "*.c" \) 2>/dev/null)

obj_from_src = \
    $(patsubst $(LIBRARIES_SRC_DIR)/%.cpp,$(OBJ_DIR_TYPE)/Libraries/%.o,$(filter %.cpp,$(1))) \
    $(patsubst $(LIBRARIES_SRC_DIR)/%.c,$(OBJ_DIR_TYPE)/Libraries/%.o,$(filter %.c,$(1)))

UI_OBJS         := $(call obj_from_src,$(UI_SRCS))
Core_OBJS       := $(call obj_from_src,$(Core_SRCS))
Platform_OBJS   := $(call obj_from_src,$(Platform_SRCS))
Rhi_OBJS        := $(call obj_from_src,$(Rhi_SRCS))
Renderer_OBJS   := $(call obj_from_src,$(Renderer_SRCS))
Assets_OBJS     := $(call obj_from_src,$(Assets_SRCS))
Anim_OBJS       := $(call obj_from_src,$(Anim_SRCS))
Scene_OBJS      := $(call obj_from_src,$(Scene_SRCS))
Sim_OBJS        := $(call obj_from_src,$(Sim_SRCS))
App_OBJS        := $(call obj_from_src,$(App_SRCS))
Audio_OBJS      := $(call obj_from_src,$(Audio_SRCS))
ThirdParty_OBJS := $(call obj_from_src,$(ThirdParty_SRCS))

ALL_ENGINE_OBJS := $(UI_OBJS) $(Core_OBJS) $(Platform_OBJS) $(Rhi_OBJS) $(Renderer_OBJS) $(Assets_OBJS) $(Anim_OBJS) $(Scene_OBJS) $(Sim_OBJS) $(Audio_OBJS) $(App_OBJS) $(ThirdParty_OBJS)

# ── Git remote detection ──────────────────────────────────────────────────────
# Reads the 'origin' remote and extracts the host and owner/repo slug.
# Supports HTTPS (https://[user[:token]@]host/owner/repo[.git]) and SSH (git@host:owner/repo[.git]).
# Credentials in the URL (user:token@) are dropped: REPO_HOST is compiled into the engine binary.
# The sed script uses one -e per command: the BSD sed of macOS reads 't; s...' as a label name.
# Override REPO_HOST or REPO_SLUG on the command line if needed.
_GIT_REMOTE_URL := $(shell git remote get-url origin 2>/dev/null)
_GIT_REPO_HOST  := $(shell printf '%s' "$(_GIT_REMOTE_URL)" | \
    sed -E -e 's|https://([^/@]+@)?([^/]+)/.*|\2|' -e t -e 's|git@([^:]+):.*|\1|' 2>/dev/null)
_GIT_REPO_SLUG  := $(shell printf '%s' "$(_GIT_REMOTE_URL)" | \
    sed -E 's|https://([^/@]+@)?[^/]+/||; s|git@[^:]+:||; s|\.git$$||' 2>/dev/null)
REPO_HOST ?= $(_GIT_REPO_HOST)
REPO_SLUG ?= $(_GIT_REPO_SLUG)

# ── Rust tools workspace — variables only, rules come after main targets ───────
TOOLS_WORKSPACE   := tools/Cargo.toml
TOOLS_BUILD_RS    := $(wildcard tools/cui-rs/build.rs tools/engine-init-rs/build.rs)
# Manifests and lock file: a dependency change (e.g. ureq) must rerun Cargo too.
TOOLS_MANIFESTS   := $(wildcard tools/Cargo.lock tools/*/Cargo.toml)
TOOLS_RS_SRCS     := $(shell find tools/cui-rs/src tools/engine-init-rs/src -type f -name "*.rs" 2>/dev/null) $(TOOLS_BUILD_RS)
# Project templates (`orosmo init`, `orosmo init --simple`) embedded in the orosmo tool by its build.rs: a change must rebuild it.
TOOLS_TEMPLATE    := $(wildcard apps/demo/Makefile apps/demo/config.mk apps/demo/.gitignore) \
                     $(shell find tools/engine-sdk/template/src tools/engine-sdk/template-simple/src tools/engine-sdk/template-minimal/src -type f 2>/dev/null)
CARGO_TARGET_DIR  ?= build/cargo-tools

ifeq ($(DETECTED_OS),Windows)
    CUI_EXE         := $(CARGO_TARGET_DIR)/release/cui.exe
    ENGINE_INIT_EXE := $(CARGO_TARGET_DIR)/release/orosmo.exe
else
    CUI_EXE         := $(CARGO_TARGET_DIR)/release/cui
    ENGINE_INIT_EXE := $(CARGO_TARGET_DIR)/release/orosmo
endif

_CUI_INSTALLED := tools/$(notdir $(CUI_EXE))

# ── Distribution paths ─────────────────────────────────────────────────────────
# Layout (GitHub release artifacts):
#   dist/orosmo-<platform>[.exe]      — standalone orosmo tool binary
#   dist/orosmo-pkg-<platform>.zip    — engine package (headers, libs, tools)
#
# Staging directory (build-time only, not uploaded):
#   dist/pkg-<platform>/              — package contents before zipping
_DIST_STAGING    := dist/pkg-$(ENGINE_PLATFORM)
DIST_PKG_DIR     := $(_DIST_STAGING)
ENGINE_PKG_ZIP   := dist/orosmo-pkg-$(ENGINE_PLATFORM).zip

ifeq ($(DETECTED_OS),Windows)
    ENGINE_TOOL_EXE := dist/orosmo-$(ENGINE_PLATFORM).exe
else
    ENGINE_TOOL_EXE := dist/orosmo-$(ENGINE_PLATFORM)
endif

# ── Main targets ──────────────────────────────────────────────────────────────
.PHONY: all debug release dev engine dist engine-tool install-demo clean fclean info sync-demo

# ── Tool check helper ─────────────────────────────────────────────────────────
# Usage: $(call _chk,binary,install hint)
.PHONY: info
info:
	@echo ""
	@echo "Engine build -- required tools"
	@echo "=============================="
	@if command -v $(CXX) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(CXX)"; \
	    else printf "  [!!] %-24s -- scoop install mingw / brew install gcc / apt install g++\n" "$(CXX)"; fi
	@if command -v $(AR) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(AR)"; \
	    else printf "  [!!] %-24s -- scoop install mingw / brew install binutils / apt install binutils\n" "$(AR)"; fi
	@if command -v $(VCPKG) >/dev/null 2>&1; then printf "  [ok] %s\n" "$(VCPKG)"; \
	    else printf "  [!!] %-24s -- https://vcpkg.io/en/getting-started\n" "$(VCPKG)"; fi
	@echo ""
	@echo "  make dist -- needs one of: zip / 7z / python3"
	@if command -v zip >/dev/null 2>&1; then \
	    printf "  [ok] zip\n"; \
	elif command -v 7z >/dev/null 2>&1; then \
	    printf "  [ok] 7z  (zip fallback)\n"; \
	elif command -v python3 >/dev/null 2>&1; then \
	    printf "  [ok] python3  (zip fallback)\n"; \
	else \
	    printf "  [!!] none found  -- scoop install zip / scoop install 7zip\n"; \
	fi
	@echo ""
	@echo "  make engine-tool -- optional"
	@if command -v cargo >/dev/null 2>&1; then printf "  [ok] cargo\n"; \
	    else printf "  [!!] %-24s -- https://rustup.rs\n" "cargo"; fi
	@echo ""

all debug release dev: $(ENGINE_LIBS) $(_CUI_INSTALLED)
	@echo "Engine [$(BUILD_TYPE)] — all archives up to date"

engine: install-demo
	@echo "Engine fully prepared in apps/demo/orosmo/"

# ── Archive rules ─────────────────────────────────────────────────────────────
# Archive recréée (rm) : `ar rcs` garderait les objets des fichiers supprimés (ancienne interface src/ui/legacy/).
$(LIB_UI): $(UI_OBJS)
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $^
	$(ors_end)

$(LIB_CORE): $(Core_OBJS)
	@mkdir -p "$(dir $@)"
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $^
	$(ors_end)

$(LIB_PLATFORM): $(Platform_OBJS)
	@mkdir -p "$(dir $@)"
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $^
	$(ors_end)

$(LIB_RHI): $(Rhi_OBJS)
	@mkdir -p "$(dir $@)"
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $^
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets de fichiers supprimés.
$(LIB_RENDERER): $(Renderer_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Renderer_OBJS)
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets de fichiers supprimés.
$(LIB_ASSETS): $(Assets_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Assets_OBJS)
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets de fichiers supprimés.
$(LIB_ANIM): $(Anim_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Anim_OBJS)
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets de fichiers supprimés.
$(LIB_SCENE): $(Scene_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Scene_OBJS)
	$(ors_end)

$(LIB_SIM): $(Sim_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Sim_OBJS)
	$(ors_end)

# A79 L5 : game_reloader.o (bibliothèque dynamique, FileWatcher) reste un objet à part : une version finale statique ne le lie pas.
$(LIB_APP): $(App_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(App_OBJS)
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets de fichiers supprimés.
$(LIB_AUDIO): $(Audio_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(Audio_OBJS)
	$(ors_end)

# Archive recréée (rm) : `ar rcs` garderait les objets renommés (Cgltf.o, StbImage.o avant src/third_party/).
$(LIB_THIRDPARTY): $(ThirdParty_OBJS) mk/engine.mk
	@mkdir -p "$(dir $@)"
	$(ORS_Q)rm -f $@
	$(call ors_link,AR [$(BUILD_TYPE)])
	$(ORS_Q)$(AR) rcs $@ $(ThirdParty_OBJS)
	$(ors_end)

# ── Compilation rules ─────────────────────────────────────────────────────────
$(OBJ_DIR_TYPE)/Libraries/%.o: $(LIBRARIES_SRC_DIR)/%.cpp
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CXX [$(BUILD_TYPE)])
	$(ORS_Q)$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(INCLUDES) -c $< -o $@
	$(ors_end)

$(OBJ_DIR_TYPE)/Libraries/%.o: $(LIBRARIES_SRC_DIR)/%.c
	@mkdir -p "$(dir $@)"
	$(call ors_compile,CC [$(BUILD_TYPE)])
	$(ORS_Q)$(CC) $(CFLAGS) $(DEPFLAGS) $(INCLUDES) -c $< -o $@
	$(ors_end)

# ── Rust workspace build rules ────────────────────────────────────────────────
# cui is built as part of the normal engine build (engine-tool is separate to
# avoid circular deps: engine-tool embeds the dist zip which requires dist).

$(CUI_EXE): $(TOOLS_WORKSPACE) $(TOOLS_MANIFESTS) $(TOOLS_RS_SRCS)
	CARGO_TARGET_DIR="$(abspath $(CARGO_TARGET_DIR))" \
	    $(CARGO) build --release --manifest-path $(TOOLS_WORKSPACE) --bin cui
	@touch -c "$@"

$(_CUI_INSTALLED): $(CUI_EXE)
ifeq ($(DETECTED_OS),Windows)
	@powershell -NoProfile -Command "Copy-Item -Path '$(CUI_EXE)' -Destination '$@' -Force"
else
	cp "$(CUI_EXE)" "$@"
endif
	@echo "Installed CUI precompiler: $@"

.PHONY: cui-tool
cui-tool: $(_CUI_INSTALLED)

# ── Distribution package ──────────────────────────────────────────────────────
# Builds debug+release archives, packages headers, engine.mk, CUI, and vcpkg.json
# into $(DIST_PKG_DIR)/ then zips it as $(ENGINE_PKG_ZIP).

# DIST_TYPES : the archives packaged (debug and release ; `make exemple` asks for one only, which is not a complete package).
DIST_TYPES ?= debug release
dist: $(_CUI_INSTALLED)
	@for t in $(DIST_TYPES); do $(MAKE) -f mk/engine.mk BUILD_TYPE=$$t $$t || exit 1; done
ifeq ($(DETECTED_OS),Windows)
	@powershell -NoProfile -Command "if (Test-Path '$(_DIST_STAGING)') { Remove-Item -Path '$(_DIST_STAGING)' -Recurse -Force }"  # comme Unix : pas de fichier d'un paquet précédent
	@mkdir -p "$(DIST_PKG_DIR)/includes" "$(DIST_PKG_DIR)/lib/debug" "$(DIST_PKG_DIR)/lib/release" \
	          "$(DIST_PKG_DIR)/make" "$(DIST_PKG_DIR)/cmake" "$(DIST_PKG_DIR)/tools"
	@powershell -NoProfile -Command "Copy-Item -Path '$(INCLUDES_BASE)/orosmo' -Destination '$(DIST_PKG_DIR)/includes' -Recurse -Force"
	@for f in $(ENGINE_LIB_NAMES); do for t in $(DIST_TYPES); do \
	    powershell -NoProfile -Command "Copy-Item -Path 'lib/$$t/$$f' -Destination '$(DIST_PKG_DIR)/lib/$$t' -Force"; \
	done; done
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/engine.mk' -Destination '$(DIST_PKG_DIR)/make' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/cmake/OrosmoConfig.cmake' -Destination '$(DIST_PKG_DIR)/cmake' -Force"
	@powershell -NoProfile -Command "(Get-Content 'tools/engine-sdk/cmake/OrosmoConfigVersion.cmake.in') -replace '@ENGINE_VERSION@','$(ENGINE_VERSION)' | Set-Content '$(DIST_PKG_DIR)/cmake/OrosmoConfigVersion.cmake'"
	@powershell -NoProfile -Command "Copy-Item -Path '$(_CUI_INSTALLED)' -Destination '$(DIST_PKG_DIR)/tools' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/build_progress.py' -Destination '$(DIST_PKG_DIR)/tools' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/check_game_static.py' -Destination '$(DIST_PKG_DIR)/tools' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/gen_compile_commands.py' -Destination '$(DIST_PKG_DIR)/tools' -Force"
	@mkdir -p "$(DIST_PKG_DIR)/tools/assets" && powershell -NoProfile -Command "Copy-Item -Path 'tools/assets/orosmo_assets.cpp' -Destination '$(DIST_PKG_DIR)/tools/assets' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'vcpkg.json' -Destination '$(DIST_PKG_DIR)' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/dist.gitignore' -Destination '$(DIST_PKG_DIR)/.gitignore' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/dist-README.md' -Destination '$(DIST_PKG_DIR)/README.md' -Force"
	@mkdir -p "$(DIST_PKG_DIR)/res" "$(DIST_PKG_DIR)/examples/minimal"
	@powershell -NoProfile -Command "Copy-Item -Path 'shaders' -Destination '$(DIST_PKG_DIR)/shaders' -Recurse -Force"
	@if [ -d modules ]; then powershell -NoProfile -Command "Copy-Item -Path 'modules' -Destination '$(DIST_PKG_DIR)/modules' -Recurse -Force"; fi
	@powershell -NoProfile -Command "Copy-Item -Path 'res/fonts','res/themes' -Destination '$(DIST_PKG_DIR)/res' -Recurse -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/examples/minimal/main.cpp','tools/engine-sdk/examples/minimal/Makefile' -Destination '$(DIST_PKG_DIR)/examples/minimal' -Force"
	@powershell -NoProfile -Command "Remove-Item -Recurse -Force -ErrorAction SilentlyContinue '$(DIST_PKG_DIR)/examples/complet'; Copy-Item -Path 'tools/engine-sdk/examples/complet' -Destination '$(DIST_PKG_DIR)/examples' -Recurse -Force"
	@powershell -NoProfile -Command "Remove-Item -Recurse -Force -ErrorAction SilentlyContinue '$(DIST_PKG_DIR)/examples/render-addon'; Copy-Item -Path 'tools/engine-sdk/examples/render-addon' -Destination '$(DIST_PKG_DIR)/examples' -Recurse -Force"
else
	@rm -rf "$(_DIST_STAGING)"
	@mkdir -p "$(DIST_PKG_DIR)/includes" "$(DIST_PKG_DIR)/lib/debug" "$(DIST_PKG_DIR)/lib/release" \
	          "$(DIST_PKG_DIR)/make" "$(DIST_PKG_DIR)/cmake" "$(DIST_PKG_DIR)/tools"
	@cp -r $(INCLUDES_BASE)/orosmo "$(DIST_PKG_DIR)/includes/"
	@for f in $(ENGINE_LIB_NAMES); do for t in $(DIST_TYPES); do \
	    cp "lib/$$t/$$f" "$(DIST_PKG_DIR)/lib/$$t/"; \
	done; done
	@cp tools/engine-sdk/engine.mk      "$(DIST_PKG_DIR)/make/"
	@cp tools/engine-sdk/cmake/OrosmoConfig.cmake "$(DIST_PKG_DIR)/cmake/"
	@sed 's/@ENGINE_VERSION@/$(ENGINE_VERSION)/g' tools/engine-sdk/cmake/OrosmoConfigVersion.cmake.in > "$(DIST_PKG_DIR)/cmake/OrosmoConfigVersion.cmake"
	@cp "$(_CUI_INSTALLED)"       "$(DIST_PKG_DIR)/tools/"
	@cp tools/build_progress.py   "$(DIST_PKG_DIR)/tools/"   # barre de progression des projets (Makefile du modèle)
	@cp tools/check_game_static.py "$(DIST_PKG_DIR)/tools/"  # règle 13 sur la bibliothèque de jeu (A79 L5, Makefile du modèle)
	@cp tools/gen_compile_commands.py "$(DIST_PKG_DIR)/tools/"
	@mkdir -p "$(DIST_PKG_DIR)/tools/assets" && cp tools/assets/orosmo_assets.cpp "$(DIST_PKG_DIR)/tools/assets/"   # outil `orosmo-assets` (API-21), construit par le Makefile du projet
	@cp vcpkg.json      "$(DIST_PKG_DIR)/vcpkg.json"
	@cp tools/engine-sdk/dist.gitignore "$(DIST_PKG_DIR)/.gitignore"
	@cp tools/engine-sdk/dist-README.md "$(DIST_PKG_DIR)/README.md"
	@# Shaders du RHI, police et thèmes ; exemple minimal compilable depuis le paquet (BLD-02).
	@cp -r shaders "$(DIST_PKG_DIR)/shaders"
	@# Modules livrés avec le moteur (M11 L5, MOD-02) : `orosmo addon add <nom>` les prend ici.
	@if [ -d modules ]; then cp -r modules "$(DIST_PKG_DIR)/modules"; fi
	@mkdir -p "$(DIST_PKG_DIR)/res" "$(DIST_PKG_DIR)/examples/minimal"
	@cp -r res/fonts res/themes "$(DIST_PKG_DIR)/res/"
	@cp tools/engine-sdk/examples/minimal/main.cpp tools/engine-sdk/examples/minimal/Makefile "$(DIST_PKG_DIR)/examples/minimal/"
	@rm -rf "$(DIST_PKG_DIR)/examples/complet" && cp -r tools/engine-sdk/examples/complet "$(DIST_PKG_DIR)/examples/complet"
	@rm -rf "$(DIST_PKG_DIR)/examples/render-addon" && cp -r tools/engine-sdk/examples/render-addon "$(DIST_PKG_DIR)/examples/render-addon"
endif
	@# deps/ : bibliothèques tierces du moteur (celles de ce build), statiques, sans chargeur Vulkan ni OpenGL (contrat A76).
	@sh tools/package-deps.sh "$(VCPKG_INSTALLED_DIR)" "$(DIST_PKG_DIR)/deps"
	@printf '%s\n' "$(ENGINE_VERSION)" > "$(DIST_PKG_DIR)/VERSION"
	@cp LICENSE "$(DIST_PKG_DIR)/LICENSE"   # Apache-2.0 du moteur, à la racine du paquet
	@cp THIRD_PARTY_NOTICES.md "$(DIST_PKG_DIR)/THIRD_PARTY_NOTICES.md"   # code tiers porté dans le moteur (FSR1, MIT)
	@echo "Engine package ready: $(DIST_PKG_DIR)/"

# ── zip helper ────────────────────────────────────────────────────────────────
# Zips from the *parent* of _DIST_STAGING so the top-level dir in the archive
# is the staging dir name (e.g. pkg-linux-x64/...).  strip_top_dir() in Rust
# strips that prefix, placing files directly under orosmo/.
_STAGING_PARENT := $(patsubst %/,%,$(dir $(_DIST_STAGING)))
_STAGING_NAME   := $(notdir $(_DIST_STAGING))
# The archive is removed first: `zip -r` updates an existing archive and would keep files deleted from the engine.
define _DO_ZIP
	rm -f "$(abspath $(1))" && \
	cd "$(_STAGING_PARENT)" && \
	if command -v zip >/dev/null 2>&1; then \
	    zip -r "$(abspath $(1))" "$(_STAGING_NAME)/"; \
	elif command -v 7z >/dev/null 2>&1; then \
	    7z a -tzip "$(abspath $(1))" "$(_STAGING_NAME)/" > /dev/null; \
	else \
	    python3 -c "\
import zipfile,os,sys; \
out=sys.argv[1]; top=sys.argv[2]; cwd=os.getcwd(); src=os.path.join(cwd,top); \
z=zipfile.ZipFile(out,'w',zipfile.ZIP_DEFLATED); \
[z.write(os.path.join(d,f),os.path.join(top,os.path.relpath(os.path.join(d,f),src))) \
 for d,_,fs in os.walk(src) for f in fs]; \
z.close()" "$(abspath $(1))" "$(_STAGING_NAME)"; \
	fi
endef

$(ENGINE_PKG_ZIP): dist
	@mkdir -p dist
	$(call _DO_ZIP,$(ENGINE_PKG_ZIP))
	@echo "Zipped: $(ENGINE_PKG_ZIP)"

# ── engine tool binary ────────────────────────────────────────────────────────
# The engine package is NOT embedded in the tool (small binary): `orosmo install` downloads it, `--package <zip>` offline.
# GITHUB_REPO is baked in at compile time so the URL is not hardcoded in source.
# ENGINE_VERSION, the identity and the release host are baked in by build.rs: a change (in mk/config.mk, or on the command
# line: `make ENGINE_VERSION=…`) must rebuild the tool, without depending on `dist`. The stamp file holds the last values and
# is rewritten only when they change, so Make reruns Cargo exactly then.
_TOOL_PARAMS       := $(REPO_HOST)|$(REPO_SLUG)|$(ENGINE_NAME)|$(ENGINE_VERSION)|$(ENGINE_PUBLISHER)|$(ENGINE_AUTHOR)|$(ENGINE_EMAIL)|$(ENGINE_DESCRIPTION)|$(ENGINE_HOMEPAGE)
_TOOL_PARAMS_STAMP := $(CARGO_TARGET_DIR)/orosmo-baked-params.txt
_TOOL_PARAMS_Q     := $(subst ','\'',$(_TOOL_PARAMS))
_TOOL_PARAMS_SYNC  := $(shell mkdir -p "$(CARGO_TARGET_DIR)" && { [ "$$(cat "$(_TOOL_PARAMS_STAMP)" 2>/dev/null)" = '$(_TOOL_PARAMS_Q)' ] || printf '%s\n' '$(_TOOL_PARAMS_Q)' > "$(_TOOL_PARAMS_STAMP)"; })
$(ENGINE_INIT_EXE): $(TOOLS_WORKSPACE) $(TOOLS_MANIFESTS) $(TOOLS_RS_SRCS) $(TOOLS_TEMPLATE) $(wildcard $(_MK_DIR)config.mk) $(_TOOL_PARAMS_STAMP)
	REPO_HOST="$(REPO_HOST)" \
	GITHUB_REPO="$(REPO_SLUG)" \
	ENGINE_NAME="$(ENGINE_NAME)" \
	ENGINE_VERSION="$(ENGINE_VERSION)" \
	ENGINE_PUBLISHER="$(ENGINE_PUBLISHER)" \
	ENGINE_AUTHOR="$(ENGINE_AUTHOR)" \
	ENGINE_EMAIL="$(ENGINE_EMAIL)" \
	ENGINE_DESCRIPTION="$(ENGINE_DESCRIPTION)" \
	ENGINE_HOMEPAGE="$(ENGINE_HOMEPAGE)" \
	CARGO_TARGET_DIR="$(abspath $(CARGO_TARGET_DIR))" \
	    $(CARGO) build --release --manifest-path $(TOOLS_WORKSPACE) --bin orosmo
	@touch -c "$@"
	@echo "Built: $(ENGINE_INIT_EXE)"

$(ENGINE_TOOL_EXE): $(ENGINE_INIT_EXE)
	@mkdir -p dist
ifeq ($(DETECTED_OS),Windows)
	@powershell -NoProfile -Command "Copy-Item -Path '$(ENGINE_INIT_EXE)' -Destination '$@' -Force"
else
	cp "$(ENGINE_INIT_EXE)" "$@"
endif
	@echo "Engine tool: $@"

.PHONY: print-platform
print-platform:
	@echo $(ENGINE_PLATFORM)

.PHONY: engine-tool
engine-tool: $(ENGINE_PKG_ZIP) $(ENGINE_TOOL_EXE)
	@echo "engine-tool done: $(ENGINE_TOOL_EXE)  $(ENGINE_PKG_ZIP)"

# ── Sync demo ─────────────────────────────────────────────────────────────────
# Copies the current BUILD_TYPE artifacts directly into apps/demo/orosmo/.
# Copies keep their dates (cp -p; Copy-Item keeps LastWriteTime on Windows): an unchanged header or archive does not make the
# demo recompile or relink at every sync.
# Faster than install-demo: no dist packaging step required.
# vcpkg_installed/ is linked (not copied) to avoid duplicating hundreds of MB. A deps/ left by install-demo is removed: it would
# take priority over vcpkg_installed/ in engine.mk and could be older than the repository's dependencies.
.PHONY: sync-demo
sync-demo: $(ENGINE_LIBS) $(_CUI_INSTALLED)
	@mkdir -p apps/demo/orosmo/lib/$(BUILD_TYPE) apps/demo/orosmo/make apps/demo/orosmo/tools
	@rm -rf apps/demo/orosmo/deps
ifeq ($(DETECTED_OS),Windows)
	@mkdir -p apps/demo/orosmo/includes
	@powershell -NoProfile -Command "Copy-Item -Path '$(INCLUDES_BASE)/*' -Destination 'apps/demo/orosmo/includes' -Recurse -Force"
else
	@rm -rf apps/demo/orosmo/includes && cp -rp $(INCLUDES_BASE) apps/demo/orosmo/includes
endif
ifeq ($(DETECTED_OS),Windows)
	@for f in $(ENGINE_LIBS); do powershell -NoProfile -Command "Copy-Item -Path '$$f' -Destination 'apps/demo/orosmo/lib/$(BUILD_TYPE)' -Force"; done
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/engine-sdk/engine.mk' -Destination 'apps/demo/orosmo/make' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path '$(_CUI_INSTALLED)' -Destination 'apps/demo/orosmo/tools' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/build_progress.py' -Destination 'apps/demo/orosmo/tools' -Force"
	@powershell -NoProfile -Command "Copy-Item -Path 'tools/check_game_static.py' -Destination 'apps/demo/orosmo/tools' -Force"
	@mkdir -p apps/demo/orosmo/tools/assets && powershell -NoProfile -Command "Copy-Item -Path 'tools/assets/orosmo_assets.cpp' -Destination 'apps/demo/orosmo/tools/assets' -Force"
else
	@cp -p $(ENGINE_LIBS) apps/demo/orosmo/lib/$(BUILD_TYPE)/
	@cp -p tools/engine-sdk/engine.mk apps/demo/orosmo/make/
	@cp -p "$(_CUI_INSTALLED)" apps/demo/orosmo/tools/
	@cp -p tools/build_progress.py apps/demo/orosmo/tools/
	@cp -p tools/check_game_static.py apps/demo/orosmo/tools/
	@mkdir -p apps/demo/orosmo/tools/assets && cp -p tools/assets/orosmo_assets.cpp apps/demo/orosmo/tools/assets/
endif
	@if [ ! -e apps/demo/orosmo/vcpkg_installed ]; then \
	    if [ "$(DETECTED_OS)" = "Windows" ]; then \
	        TARGET=$$(cd "$(VCPKG_INSTALLED_ROOT)" && pwd -W 2>/dev/null || echo "$(VCPKG_INSTALLED_ROOT)"); \
	        MSYS_NO_PATHCONV=1 cmd /c "mklink /J \"apps\\demo\\orosmo\\vcpkg_installed\" \"$$TARGET\"" 2>/dev/null \
	            || ln -sfn "../../../$(VCPKG_INSTALLED_ROOT)" apps/demo/orosmo/vcpkg_installed; \
	    else \
	        ln -sfn "../../../$(VCPKG_INSTALLED_ROOT)" apps/demo/orosmo/vcpkg_installed; \
	    fi; \
	fi
	@echo "Synced [$(BUILD_TYPE)] → apps/demo/orosmo/"

# ── Install demo ──────────────────────────────────────────────────────────────
# Full dist-based install: packages headers, both build types, and tools.
install-demo: engine-tool
ifeq ($(DETECTED_OS),Windows)
	@mkdir -p apps/demo/orosmo
	@powershell -NoProfile -Command "Copy-Item -Path '$(DIST_PKG_DIR)/*' -Destination 'apps/demo/orosmo' -Recurse -Force"
else
	@rm -rf apps/demo/orosmo
	@cp -r "$(DIST_PKG_DIR)" apps/demo/orosmo
endif
	@if [ "$(DETECTED_OS)" = "Windows" ]; then \
	    TARGET=$$(cd "$(VCPKG_INSTALLED_ROOT)" && pwd -W 2>/dev/null || echo "$(VCPKG_INSTALLED_ROOT)"); \
	    MSYS_NO_PATHCONV=1 cmd /c "mklink /J \"apps\\demo\\orosmo\\vcpkg_installed\" \"$$TARGET\"" 2>/dev/null \
	        || ln -sfn "../../../$(VCPKG_INSTALLED_ROOT)" apps/demo/orosmo/vcpkg_installed; \
	else \
	    ln -sfn "../../../$(VCPKG_INSTALLED_ROOT)" apps/demo/orosmo/vcpkg_installed; \
	fi
	@echo "Engine installed to apps/demo/orosmo/"

# ── vcpkg dependency management ───────────────────────────────────────────────
# install:   no args → install all vcpkg.json deps (incremental)
#            with args → add packages, install them, print detected linker flags
# search:    search the vcpkg catalog
#
# Usage:
#   make -f mk/engine.mk install
#   make -f mk/engine.mk install fmt
#   make -f mk/engine.mk search json

ifeq ($(firstword $(MAKECMDGOALS)),install)
  _INSTALL_ARGS := $(wordlist 2,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS))
  ifneq ($(_INSTALL_ARGS),)
    $(foreach _d,$(_INSTALL_ARGS),$(eval $(_d):;@true))
  endif
endif
ifeq ($(firstword $(MAKECMDGOALS)),search)
  _Q_ARGS := $(wordlist 2,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS))
  ifneq ($(_Q_ARGS),)
    Q ?= $(_Q_ARGS)
    $(foreach _q,$(_Q_ARGS),$(eval $(_q):;@true))
  endif
endif

.PHONY: install install-deps search

# An install made before 2026-12-11 has include/glm as a link to apt's glm: vcpkg would write through it (a folder of root), fail,
# and still record glm as installed. The link goes first (G892).
install install-deps:
	@if [ -L "$(VCPKG_INSTALLED_ROOT)/$(VCPKG_TRIPLET)/include/glm" ]; then rm -f "$(VCPKG_INSTALLED_ROOT)/$(VCPKG_TRIPLET)/include/glm"; fi
	@if [ -z "$(_INSTALL_ARGS)" ]; then \
	    $(VCPKG) install \
	        --triplet=$(VCPKG_TRIPLET) \
	        --x-manifest-root=. \
	        --x-install-root=$(VCPKG_INSTALLED_ROOT) \
	        --no-print-usage || exit 1; \
	    if [ ! -f "$(VCPKG_INSTALLED_ROOT)/$(VCPKG_TRIPLET)/include/glm/glm.hpp" ]; then \
	        echo "glm is recorded as installed but its files are missing: remove $(VCPKG_INSTALLED_ROOT) (generated) and run this again" >&2; \
	        exit 1; \
	    fi; \
	else \
	    [ -f vcpkg.json ] || printf '{\n  "name": "engine",\n  "version": "0.1.0",\n  "dependencies": []\n}\n' > vcpkg.json; \
	    LIBDIR="$(VCPKG_INSTALLED_DIR)/lib"; \
	    for dep in $(_INSTALL_ARGS); do \
	        if command -v jq >/dev/null 2>&1; then \
	            if jq --arg d "$$dep" -e '.dependencies[] | select((type=="string" and .==$$d) or (.name?==$$d))' vcpkg.json >/dev/null 2>&1; then \
	                printf "  [vcpkg.json] %s already listed\n" "$$dep"; \
	            else \
	                tmp=$$(mktemp); jq --arg d "$$dep" '.dependencies += [$$d]' vcpkg.json > "$$tmp" && mv "$$tmp" vcpkg.json; \
	                printf "  [vcpkg.json] Added %s\n" "$$dep"; \
	            fi; \
	        elif command -v python3 >/dev/null 2>&1; then \
	            DEP="$$dep" python3 -c "import json,os; dep=os.environ['DEP']; d=json.load(open('vcpkg.json')); deps=d.setdefault('dependencies',[]); n=[x if isinstance(x,str) else x.get('name','') for x in deps]; deps.append(dep) if dep not in n else None; open('vcpkg.json','w').write(json.dumps(d,indent=2))"; \
	            printf "  [vcpkg.json] Updated (%s)\n" "$$dep"; \
	        else \
	            printf "Error: jq or python3 required to edit vcpkg.json\n"; exit 1; \
	        fi; \
	        b=$$(mktemp); a=$$(mktemp); \
	        ls "$$LIBDIR/"*.a 2>/dev/null | sort > "$$b" || :; \
	        $(VCPKG) install "$$dep" \
	            --triplet=$(VCPKG_TRIPLET) \
	            --x-manifest-root=. \
	            --x-install-root=$(VCPKG_INSTALLED_ROOT) \
	            --no-print-usage; \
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
	            printf "  %s is header-only — no linker flags needed\n" "$$dep"; \
	        else \
	            printf "  Detected: %s\n" "$$NEW"; \
	            printf "  → Add to tools/engine-sdk/engine.mk _ENG_VCPKG_LIBS: %s\n" "$$NEW"; \
	        fi; \
	    done; \
	fi

search:
	@[ -n "$(Q)" ] || { printf "Usage: make -f mk/engine.mk search <keyword>\n"; exit 1; }
	$(VCPKG) search "$(Q)"

# ── Clean ─────────────────────────────────────────────────────────────────────
clean:
	@rm -f $(ALL_ENGINE_OBJS) $(ALL_ENGINE_OBJS:.o=.d)
	@echo "Engine objects cleaned [$(BUILD_TYPE)]"

fclean: clean
	@rm -f $(ENGINE_LIBS)
	@echo "Engine archives removed [$(BUILD_TYPE)]"

# ── Dependency tracking ───────────────────────────────────────────────────────
-include $(wildcard $(ALL_ENGINE_OBJS:.o=.d))
