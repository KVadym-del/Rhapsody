CONFIG ?= Debug
TARGET ?=
FILE   ?=
ARGS   ?=

GOALS := configure fresh build rebuild clean compile run clangd pack
.PHONY: $(GOALS)
.DEFAULT_GOAL := build

config := $(if $(filter Debug debug,$(CONFIG)),debug,$(if $(filter Release release,$(CONFIG)),release,$(if $(filter Shipping shipping,$(CONFIG)),shipping)))
ifeq ($(config),)
$(error CONFIG must be Debug, Release or Shipping, got '$(CONFIG)')
endif

ifeq ($(OS),Windows_NT)
host := windows
else ifeq ($(shell uname -s),Darwin)
host := macos
else
host := linux
endif

this_makefile := $(firstword $(MAKEFILE_LIST))

ifeq ($(host)$(VSINSTALLDIR),windows)
SHELL := cmd.exe

$(or $(MAKECMDGOALS),$(.DEFAULT_GOAL)):
	@$(subst /,\,$(dir $(this_makefile)))vsenv.cmd "$(MAKE)" -f $(this_makefile) $@ "CONFIG=$(CONFIG)" "TARGET=$(TARGET)" "FILE=$(FILE)" "ARGS=$(ARGS)"

else
ifeq ($(host),windows)
SHELL  := cmd.exe
preset := x64-$(config)
exe    := .exe
native  = $(subst /,\,$1)
else
preset := $(host)-$(config)
exe    :=
native  = $1
require_vcpkg = $(if $(VCPKG_ROOT),,$(error VCPKG_ROOT is not set: point it at a vcpkg clone, see https://github.com/microsoft/vcpkg))
endif

BUILD_DIR := out/build/$(preset)
CACHE     := $(BUILD_DIR)/CMakeCache.txt

DIR_Rhapsody_Entry := Source/Entry
DIR_Rhapsody_Cook  := Source/Tools/Cook

run_target := $(or $(TARGET),Rhapsody_Entry)
source     := $(abspath $(subst \,/,$(FILE)))

ifneq ($(filter compile,$(MAKECMDGOALS)),)
ifeq ($(FILE),)
$(error compile needs FILE=<source file>)
endif
ifeq ($(filter %.c %.cc %.cpp %.cxx,$(source)),)
$(error only source files can be compiled on their own: $(FILE))
endif
endif

ifneq ($(filter run,$(MAKECMDGOALS)),)
ifndef DIR_$(run_target)
$(error don't know where $(run_target) is built: add DIR_$(run_target) to $(this_makefile))
endif
ifeq ($(config)$(run_target),shippingRhapsody_Cook)
$(error Rhapsody_Cook is not part of the Shipping build: use CONFIG=Release)
endif
endif

ifneq ($(filter pack,$(MAKECMDGOALS)),)
ifeq ($(config),shipping)
$(error the Shipping build has no Rhapsody_Cook: cook the pack with CONFIG=Release)
endif
endif

PACK_FILE    := Data.rhpak
PACK_INPUTS  := Levels/Warehouse.rhlevel
REQUEST_LOG  := Cache/requests.txt

$(CACHE):
	$(require_vcpkg)cmake --preset $(preset)

configure:
	$(require_vcpkg)cmake --preset $(preset)

fresh:
	$(require_vcpkg)cmake --preset $(preset) --fresh

build: | $(CACHE)
	cmake --build $(BUILD_DIR)$(if $(TARGET), --target $(TARGET))

rebuild: | $(CACHE)
	cmake --build $(BUILD_DIR) --clean-first

clean:
	$(if $(wildcard $(CACHE)),cmake --build $(BUILD_DIR) --target clean,@echo $(preset) is not configured, nothing to clean)

compile: | $(CACHE)
	cmake --build $(BUILD_DIR) --target "$(source)^"

run: | $(CACHE)
	cmake --build $(BUILD_DIR) --target $(run_target)
	$(call native,$(BUILD_DIR)/$(DIR_$(run_target))/$(run_target)$(exe)) $(ARGS)

clangd: | $(CACHE)
	cmake -E copy $(BUILD_DIR)/compile_commands.json compile_commands.json
	@echo clangd now uses $(preset)

pack: | $(CACHE)
	cmake --build $(BUILD_DIR) --target Rhapsody_Cook
	$(call native,$(BUILD_DIR)/$(DIR_Rhapsody_Cook)/Rhapsody_Cook$(exe)) --project Game.rhproject --out $(PACK_FILE)$(if $(wildcard $(REQUEST_LOG)), --log $(REQUEST_LOG)) $(PACK_INPUTS) $(ARGS)

endif
