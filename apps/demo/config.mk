# Project configuration — commit this file.

# ── Engine ────────────────────────────────────────────────────────────────────
# Version of the Orosmo engine used by this project: `orosmo install <version>` installs it, the Makefile finds it with
# `orosmo path <version>`. `orosmo update` changes it. ENGINE_DIR=/path/to/engine (command line or config.local.mk) overrides it.
OROSMO_VERSION := {{OROSMO_VERSION}}

# ── Identity ──────────────────────────────────────────────────────────────────
PROJECT_NAME        ?= {{PROJECT_NAME}}
VERSION             ?= 0.1.0
PUBLISHER           ?=
MAINTAINER          ?=
PROJECT_DESCRIPTION ?=
ICON_NAME           ?=

# ── Preload learned by playing (API-33, games of the simple API) ──────────────
# learn : the debug and dev builds note what each scene loads in start and desyncStart, one file per scene in
#         assets/preload/<scene>.preload.json (commit them), refined at each run ; every build then prepares a scene from its
#         file (start waited for, desyncStart in the background), with no `preload` to write. --relearn <scene> : learned again.
# test  : `make release` first plays the scenes never analysed a few seconds (debug build, no window) ; make test-scenes : all.
# Words : learn, test, off (neither). The environment or the command line wins : make release OROSMO_PRELOAD=learn.
OROSMO_PRELOAD ?= learn test

# ── Windows packaging ─────────────────────────────────────────────────────────
ARCHITECTURE_WINDOWS ?= x64

# ── Linux packaging (.deb) ────────────────────────────────────────────────────
PACKAGE            ?= {{PROJECT_NAME_LOWER}}
ARCHITECTURE_LINUX ?= amd64
DEPENDS            ?=
SECTION            ?= utils
PRIORITY           ?= optional

# ── Extra vcpkg dependencies ──────────────────────────────────────────────────
# Added automatically by 'make add-dep DEP=<pkg>' (optional, game libraries only). Do not edit by hand.
EXTRA_LDLIBS   ?=
EXTRA_CXXFLAGS ?=
