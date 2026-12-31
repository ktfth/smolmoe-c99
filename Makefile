# smolmoe build. Linux, macOS and Windows (MSYS2/MinGW-w64 GCC or Clang), also
# from PowerShell or cmd. `make help` lists the common targets in Portuguese.
#   make                 optimized binaries -> build/smolmoe[.exe], build/smolmoe-quantize[.exe]
#   make test            kernel unit tests + bun integration suite
#   make sanitize        ASan/UBSan build and tests (Linux/macOS)
#   make release         stripped, statically linked where supported (release-gui: the same for the window)
#   make qwen, qwen-q5, qwen-1.5b, gemma, phi, dolphin, stories (and -gui variants), all-models
#                        dist/: one executable per model, runtime or window + weights
#   make wasi            build/wasi/*.wasm: WebAssembly (WASI) runtime and kernel tests, for bun (needs zig)
#   make web             build/web: the browser page (needs zig and bun)
#   make gui             build/smolmoe-gui[.exe]: the desktop window (C++17; GLFW on Linux/macOS)
#   make inventario      build/smolmoe-inventario and its tests: the read-only defensive inventory (collects on Linux and Windows)

# PowerShell and cmd: the recipes need a POSIX shell, and native Windows make
# (winget's, mingw32-make) falls back to cmd.exe when PATH has none. Use the
# one that ships with the compiler, in its folder (w64devkit) or in
# <MSYS2>/usr/bin, and put that folder on PATH for echo, mkdir and the rest.
ifeq ($(OS),Windows_NT)
  ifeq ($(notdir $(SHELL)),sh.exe)
    ifeq ($(wildcard $(SHELL)),)
      POSIX_CC := $(subst \,/,$(firstword $(shell where $(firstword $(CC)) 2>nul)))
      POSIX_SH := $(firstword $(wildcard $(dir $(POSIX_CC))sh.exe $(dir $(POSIX_CC))../../usr/bin/sh.exe))
      ifeq ($(POSIX_SH),)
        $(error no POSIX shell next to the compiler ($(or $(POSIX_CC),$(firstword $(CC)) not on PATH)): install MSYS2 UCRT64 and put <msys2>\ucrt64\bin on PATH, or build from the MSYS2 shell)
      endif
      POSIX_DIR := $(abspath $(dir $(POSIX_SH)))
      SHELL := $(POSIX_DIR)/sh.exe
      # The compiler's folder goes first: a folder earlier on PATH can hold an
      # incompatible DLL of the same name, and gcc then fails without a message.
      export PATH := $(subst /,\,$(abspath $(dir $(POSIX_CC))));$(PATH);$(subst /,\,$(POSIX_DIR))
    endif
  endif
endif

CC      ?= cc
OPT     ?= -O3
STD     := -std=c99 -Wall -Wextra -Wpedantic -Werror -Wshadow -Wstrict-prototypes -Wconversion
# Determinism contract: never allow FMA contraction or reassociation.
FPFLAGS := -ffp-contract=off -fno-fast-math
CFLAGS  ?=
LDFLAGS ?=
ASM_DOT ?= 0
ifeq ($(ASM_DOT),1)
  BUILD ?= build/asm
  DOT_FLAGS := -DSM_ASM_DOT
  DOT_OBJ = $(BUILD)/obj/dot_x86_64.o
else
  BUILD ?= build
endif

SOURCES := util platform process threadpool kernels kernels_x86 kernels_neon vecmath config tokenizer tokenizer_qwen modelfile container bundle model sampler json_state json_schema json_mask output mdterm textfold calendar calc tools shell cmdcheck cmdcheck_sh book tldr recipes manual sha256 prefixcache papel regex risco logtext engine chatlog chat main
LIB     := $(filter-out main,$(SOURCES))

ifeq ($(OS),Windows_NT)
  EXE        := .exe
  SYSLIBS    := -lshell32 -lpsapi
  PLATFORM   := -D_WIN32_WINNT=0x0601 -D__USE_MINGW_ANSI_STDIO=1
  STATIC     := -static
  # Test helper that types into a real console (tests/shell.test.ts)
  CONSOLE_INPUT := $(BUILD)/console-input.exe
else
  EXE        :=
  SYSLIBS    := -lpthread
  PLATFORM   := -pthread
  STATIC     :=
endif

ALLFLAGS = $(OPT) $(STD) $(FPFLAGS) $(PLATFORM) $(CFLAGS) -MMD -MP
LDLIBS   = -lm $(SYSLIBS)

BIN        := $(BUILD)/smolmoe$(EXE)
BIN_SCALAR := $(BUILD)/smolmoe-scalar$(EXE)
TEST_KERN  := $(BUILD)/test-kernels$(EXE)
TEST_TOOLS := $(BUILD)/test-tools$(EXE)
TEST_TOK   := $(BUILD)/test-tokenizer$(EXE)
TEST_CALC  := $(BUILD)/test-calc$(EXE)
TEST_SHELL := $(BUILD)/test-shell$(EXE)
TEST_RECIPES := $(BUILD)/test-recipes$(EXE)
TEST_MANUAL := $(BUILD)/test-manual$(EXE)
TEST_GUI_SESSION := $(BUILD)/test-gui-session$(EXE)
TEST_CMDCHECK := $(BUILD)/test-cmdcheck$(EXE)
TEST_BOOK  := $(BUILD)/test-book$(EXE)
TEST_TLDR := $(BUILD)/test-tldr$(EXE)
TEST_DESKTOP := $(BUILD)/test-desktop$(EXE)
TEST_ERR   := $(BUILD)/test-errors$(EXE)
TEST_PAPEL := $(BUILD)/test-papel$(EXE)
TEST_REGEX := $(BUILD)/test-regex$(EXE)
TEST_JSON  := $(BUILD)/test-json$(EXE)
TEST_RISCO := $(BUILD)/test-risco$(EXE)
TEST_LOG   := $(BUILD)/test-logtext$(EXE)
TEST_INV   := $(BUILD)/test-inventory$(EXE)
INVENTARIO := $(BUILD)/smolmoe-inventario$(EXE)
OBJ_INV    := $(BUILD)/obj/inventory.o $(BUILD)/obj/sha256.o
# On Windows the collection uses native APIs, in its own files and libraries.
ifeq ($(OS),Windows_NT)
  OBJ_INV  += $(addprefix $(BUILD)/obj/inventory_win,.o _text.o _path.o _sign.o _svc.o _task.o _wmi.o _net.o _out.o)
  LIBS_INV := -ltaskschd -lwbemuuid -lxmllite -lwintrust -lcrypt32 -lshlwapi -lshell32 -lole32 -loleaut32 -luuid \
	-lnetapi32 -liphlpapi -lws2_32 -ladvapi32 -luser32
  TEST_INV_WIN := $(BUILD)/test-inventory-win$(EXE)
endif
QUANTIZE   := $(BUILD)/smolmoe-quantize$(EXE)
BUNDLE     := $(BUILD)/smolmoe-bundle$(EXE)
# Defined here, before run-gui: make expands prerequisites as it reads each rule.
GUI        := $(BUILD)/smolmoe-gui$(EXE)
Q8PACK    := tools/q8pack$(EXE)

OBJ        := $(SOURCES:%=$(BUILD)/obj/%.o) $(DOT_OBJ)
OBJ_SCALAR := $(SOURCES:%=$(BUILD)/scalar/%.o)
OBJ_LIB    := $(LIB:%=$(BUILD)/obj/%.o) $(DOT_OBJ)

.PHONY: all scalar tools test test-unit test-integration sanitize release release-gui clean bench models qwen-pt wasi web gui \
	qwen qwen-gui qwen-q5 qwen-q5-gui qwen-1.5b qwen-1.5b-gui qwen-1.5b-weights gemma gemma-gui gemma-weights phi phi-gui dolphin dolphin-gui dolphin-q5 dolphin-weights deepseek deepseek-gui deepseek-weights granite granite-gui granite-weights kimi-k3 kimi-k3-q5 kimi-k3-gui kimi-k3-q5-gui kimi-k3-weights stories all-models phi-weights \
	chat run-gui run-web help inventario fuzz fuzz-run bench-kernels bateria manuais manuais-todos manuais-pt-br manuais-rfc manuais-rfc-textos

all: $(BIN) $(QUANTIZE) $(BUNDLE)
scalar: $(BIN_SCALAR)
tools: $(Q8PACK)

$(BUILD)/obj/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALLFLAGS) $(DOT_FLAGS) -c $< -o $@

ifeq ($(ASM_DOT),1)
$(DOT_OBJ): src/dot_x86_64.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

.PHONY: test-asm
test-asm: $(BUILD)/test-asm
	$< $(ASM_ARGS)

$(BUILD)/test-asm: $(BUILD)/tests/test_asm.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

-include $(BUILD)/tests/test_asm.d
endif

$(BUILD)/scalar/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALLFLAGS) -DSM_NO_SIMD -c $< -o $@

$(BUILD)/tests/%.o: tests/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALLFLAGS) $(DOT_FLAGS) -Isrc -c $< -o $@

$(BIN): $(OBJ)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BIN_SCALAR): $(OBJ_SCALAR)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(QUANTIZE): $(BUILD)/obj/quantize_main.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUNDLE): $(BUILD)/obj/bundle_main.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# Read-only defensive inventory; depends on nothing else in the runtime, so it stays out
# of `all` and `test-unit`: `make inventario` builds it and runs its tests (CI does).
inventario: $(INVENTARIO) $(TEST_INV) $(TEST_INV_WIN)
	$(TEST_INV)
	$(TEST_INV_WIN)

$(INVENTARIO): $(BUILD)/obj/inventory_main.o $(OBJ_INV)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LIBS_INV)

$(TEST_INV): $(BUILD)/tests/test_inventory.o $(OBJ_INV)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LIBS_INV)

ifneq ($(TEST_INV_WIN),)
$(TEST_INV_WIN): $(BUILD)/tests/test_inventory_win.o $(OBJ_INV)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LIBS_INV)
endif

$(TEST_TOOLS): $(BUILD)/tests/test_tools.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_KERN): $(BUILD)/tests/test_kernels.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_TOK): $(BUILD)/tests/test_tokenizer.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_CALC): $(BUILD)/tests/test_calc.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_SHELL): $(BUILD)/tests/test_shell.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_RECIPES): $(BUILD)/tests/test_recipes.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_MANUAL): $(BUILD)/tests/test_manual.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_CMDCHECK): $(BUILD)/tests/test_cmdcheck.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_TLDR): $(BUILD)/tests/test_tldr.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_BOOK): $(BUILD)/tests/test_book.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_DESKTOP): $(BUILD)/tests/test_desktop.o $(BUILD)/obj/desktop.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_ERR): $(BUILD)/tests/test_errors.o $(BUILD)/obj/desktop.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# Reads SMOLMOE_ENV as the chat does; tests/papel.test.ts runs it for every case of ambiente-casos.json.
$(TEST_PAPEL): $(BUILD)/tests/papel_main.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# The --json recognizer and mask; tests/json.test.ts compares them with JSON.parse.
$(TEST_JSON): $(BUILD)/tests/json_main.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# The C regex matcher; tests/regex.test.ts compares it with JavaScript's RegExp on the change list.
$(TEST_REGEX): $(BUILD)/tests/regex_main.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_RISCO): $(BUILD)/tests/test_risco.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(TEST_LOG): $(BUILD)/tests/test_logtext.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/console-input.exe: tests/support/console_input.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(STD) $(PLATFORM) $< -o $@

# Q8 row converter of the old Python Qwen importer; kept as the reference for tests/goldens/convert-q8.json (POSIX only).
$(Q8PACK): tools/q8pack.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -std=c99 -Wall -Wextra -Werror $(FPFLAGS) $< -o $@ -lm

test-unit: $(TEST_LOG) $(TEST_KERN) $(TEST_TOOLS) $(TEST_TOK) $(TEST_CALC) $(TEST_SHELL) $(TEST_RECIPES) $(TEST_MANUAL) $(TEST_GUI_SESSION) $(TEST_CMDCHECK) $(TEST_BOOK) $(TEST_TLDR) $(TEST_DESKTOP) $(TEST_ERR) $(TEST_RISCO)
	$(TEST_KERN)
	$(TEST_TOOLS)
	$(TEST_TOK)
	$(TEST_CALC)
	$(TEST_SHELL)
	$(TEST_RECIPES)
	$(TEST_MANUAL)
	$(TEST_GUI_SESSION)
	$(TEST_CMDCHECK)
	$(TEST_BOOK)
	$(TEST_TLDR) tests/fixtures/manuais/mini.smman
	$(TEST_DESKTOP)
	$(TEST_ERR)
	$(TEST_RISCO)
	$(TEST_LOG)

# Per-test limit; bun ignores a timeout set in bunfig.toml. SLOW_TEST_MS covers the real-model tests.
TEST_TIMEOUT_MS ?= 30000
SLOW_TEST_MS ?= 180000

test-integration: $(BUILD)/kimi-pt-br$(EXE) $(BIN) $(BIN_SCALAR) $(QUANTIZE) $(BUNDLE) $(CONSOLE_INPUT) $(TEST_DESKTOP) $(TEST_GUI_SESSION) $(TEST_PAPEL) $(TEST_REGEX) $(TEST_JSON)
	SMOLMOE_BUILD=$(BUILD) SMOLMOE_SLOW_MS=$(SLOW_TEST_MS) bun test --timeout $(TEST_TIMEOUT_MS)

test: test-unit test-integration

sanitize:
	$(MAKE) BUILD=build/asan OPT="-O1 -g -fno-omit-frame-pointer" \
		CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=all" \
		LDFLAGS="-fsanitize=address,undefined" SLOW_TEST_MS=600000 test inventario

# RELEASE_DIR and RELEASE_LDFLAGS let the release workflow build a static musl
# binary (-static) or one slice of the macOS universal binary (-arch arm64).
RELEASE_DIR ?= build/release
RELEASE_LDFLAGS ?=
release:
	$(MAKE) BUILD=$(RELEASE_DIR) OPT="-O3" LDFLAGS="-s $(STATIC) $(RELEASE_LDFLAGS)" all
release-gui: release
	$(MAKE) BUILD=$(RELEASE_DIR) OPT="-O3" LDFLAGS="-s $(STATIC) $(RELEASE_LDFLAGS)" gui

# Converted weights from the GitHub release, SHA-256 verified (docs/MODELS.md).
models:
	bun scripts/fetch-models.ts

# One alias per model (docs/CAMINHOS.md): the release runtime or window plus
# the weights in one executable under dist/. `make help` lists them. Missing
# Qwen and TinyStories weights are downloaded and checked; the Q5 file is made
# from the Q8 one; Phi-4-mini is converted only on request (make phi-weights).
DIST        := dist
QWEN        := models/qwen2.5-0.5b-instruct
QWEN15      := models/qwen2.5-1.5b-instruct
GEMMA       := models/gemma-3-1b-it
PHI         := models/phi-4-mini-instruct
DOLPHIN     := models/dolphin3.0-llama3.2-1b
DEEPSEEK    := models/deepseek-r1-distill-qwen-1.5b
KIMI_K3     := models/kimi-k3-0.40b
GRANITE     := models/granite-3.1-1b-a400m-instruct
STORIES     := models/tinystories-15m
REL_CLI     := $(RELEASE_DIR)/smolmoe$(EXE)
REL_GUI     := $(RELEASE_DIR)/smolmoe-gui$(EXE)
REL_BUNDLE  := $(RELEASE_DIR)/smolmoe-bundle$(EXE)
MODEL_ALIASES := qwen qwen-gui qwen-q5 qwen-q5-gui qwen-1.5b qwen-1.5b-gui gemma gemma-gui phi phi-gui dolphin dolphin-gui dolphin-q5 stories

# Windows will not launch a PE image of 4 GiB or more (the size does not fit in
# 32 bits). The estimate adds the config, the tokenizer, alignment, the trailer
# and 1 MiB, so it never undershoots: a model that would still fit is emitted as
# two files, which the runtime runs the same way.
WIN_EXE_LIMIT := 4294967296

# $(call bundle,OUT,MODEL,MODEL_DIR,TOKENIZER,RUNTIME): DIST/OUT[.exe]
# On Windows, a result that would reach WIN_EXE_LIMIT is the runtime plus
# DIST/OUT.smoe beside it (the ".exe" suffix is not part of the stem).
define bundle
	@mkdir -p $(DIST)
	@set -e; \
	model='$(2)'; config='$(3)/config.ini'; tok='$(3)/$(4)'; runtime='$(5)'; \
	out='$(DIST)/$(1)$(EXE)'; side='$(DIST)/$(1).smoe'; \
	ms=$$(wc -c < "$$model" | tr -d '[:space:]'); \
	rs=$$(wc -c < "$$runtime" | tr -d '[:space:]'); \
	cs=$$(wc -c < "$$config" | tr -d '[:space:]'); \
	ts=$$(wc -c < "$$tok" | tr -d '[:space:]'); \
	need=$$(awk -v m="$$ms" -v r="$$rs" -v c="$$cs" -v t="$$ts" 'BEGIN{printf "%.0f", m+r+c+t+65536+32+1048576}'); \
	if [ '$(OS)' = Windows_NT ] && awk -v n="$$need" -v lim='$(WIN_EXE_LIMIT)' 'BEGIN{exit !(n+0 >= lim+0)}'; then \
	  printf '%s\n' "smolmoe: $$out passaria de 4 GiB ($$need bytes estimados). O Windows não executa um programa desse tamanho; gravando $$side ao lado de uma cópia do runtime."; \
	  cp "$$runtime" "$$out"; \
	  $(REL_BUNDLE) --model "$$model" --config "$$config" --tokenizer "$$tok" --out "$$side"; \
	else \
	  $(REL_BUNDLE) --model "$$model" --config "$$config" --tokenizer "$$tok" --exe "$$runtime" --out "$$out"; \
	fi
endef

MODEL ?= qwen
ifneq ($(filter chat run-gui,$(firstword $(MAKECMDGOALS))),)
  CHAT_MODEL_ARG := $(word 2,$(MAKECMDGOALS))
  ifneq ($(CHAT_MODEL_ARG),)
    MODEL := $(CHAT_MODEL_ARG)
    $(eval $(CHAT_MODEL_ARG): ; @:)
  endif
endif

ifeq ($(CHAT_MODEL_ARG),)
qwen qwen-pt: release $(QWEN)/model.smoe $(QWEN)/tokenizer.qbp
	$(call bundle,qwen-pt,$(QWEN)/model.smoe,$(QWEN),tokenizer.qbp,$(REL_CLI))
qwen-gui: release-gui $(QWEN)/model.smoe $(QWEN)/tokenizer.qbp
	$(call bundle,qwen-pt-gui,$(QWEN)/model.smoe,$(QWEN),tokenizer.qbp,$(REL_GUI))
qwen-q5: release $(QWEN)/model-q5.smoe $(QWEN)/tokenizer.qbp
	$(call bundle,qwen-pt-q5,$(QWEN)/model-q5.smoe,$(QWEN),tokenizer.qbp,$(REL_CLI))
qwen-q5-gui: release-gui $(QWEN)/model-q5.smoe $(QWEN)/tokenizer.qbp
	$(call bundle,qwen-pt-q5-gui,$(QWEN)/model-q5.smoe,$(QWEN),tokenizer.qbp,$(REL_GUI))
qwen-1.5b: release $(QWEN15)/model.smoe
	$(call bundle,qwen-1.5b,$(QWEN15)/model.smoe,$(QWEN15),tokenizer.qbp,$(REL_CLI))
qwen-1.5b-gui: release-gui $(QWEN15)/model.smoe
	$(call bundle,qwen-1.5b-gui,$(QWEN15)/model.smoe,$(QWEN15),tokenizer.qbp,$(REL_GUI))
gemma: release $(GEMMA)/model.smoe
	$(call bundle,gemma-3-1b,$(GEMMA)/model.smoe,$(GEMMA),tokenizer.qbp,$(REL_CLI))
gemma-gui: release-gui $(GEMMA)/model.smoe
	$(call bundle,gemma-3-1b-gui,$(GEMMA)/model.smoe,$(GEMMA),tokenizer.qbp,$(REL_GUI))
phi: release $(PHI)/model.smoe
	$(call bundle,phi-4-mini,$(PHI)/model.smoe,$(PHI),tokenizer.qbp,$(REL_CLI))
phi-gui: release-gui $(PHI)/model.smoe
	$(call bundle,phi-4-mini-gui,$(PHI)/model.smoe,$(PHI),tokenizer.qbp,$(REL_GUI))
dolphin: release $(DOLPHIN)/model.smoe
	$(call bundle,dolphin3-llama3.2-1b,$(DOLPHIN)/model.smoe,$(DOLPHIN),tokenizer.qbp,$(REL_CLI))
dolphin-gui: release-gui $(DOLPHIN)/model.smoe
	$(call bundle,dolphin3-llama3.2-1b-gui,$(DOLPHIN)/model.smoe,$(DOLPHIN),tokenizer.qbp,$(REL_GUI))
dolphin-q5: release $(DOLPHIN)/model-q5.smoe
	$(call bundle,dolphin3-llama3.2-1b-q5,$(DOLPHIN)/model-q5.smoe,$(DOLPHIN),tokenizer.qbp,$(REL_CLI))
deepseek: release $(DEEPSEEK)/model.smoe
	$(call bundle,deepseek-r1-1.5b,$(DEEPSEEK)/model.smoe,$(DEEPSEEK),tokenizer.qbp,$(REL_CLI))
deepseek-gui: release-gui $(DEEPSEEK)/model.smoe
	$(call bundle,deepseek-r1-1.5b-gui,$(DEEPSEEK)/model.smoe,$(DEEPSEEK),tokenizer.qbp,$(REL_GUI))
$(BUILD)/kimi-pt-br$(EXE): $(BUILD)/tests/kimi_pt_br.o $(OBJ_LIB)
	$(CC) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

.PHONY: kimi-pt-br kimi-pt-br-q5 kimi-pt-br-q8
kimi-pt-br: $(BUILD)/kimi-pt-br$(EXE) $(KIMI_K3)/model.smoe
	SMOLMOE_BUILD=$(BUILD) bun scripts/kimi-pt-br.ts validar
kimi-pt-br-q5: $(BUILD)/kimi-pt-br$(EXE) $(KIMI_K3)/model-q5.smoe
	SMOLMOE_BUILD=$(BUILD) bun scripts/kimi-pt-br.ts q5
kimi-pt-br-q8: $(BUILD)/kimi-pt-br$(EXE) $(KIMI_K3)/model.smoe
	SMOLMOE_BUILD=$(BUILD) bun scripts/kimi-pt-br.ts q8

kimi-k3: release $(KIMI_K3)/model.smoe
	$(call bundle,kimi-k3-0.40b,$(KIMI_K3)/model.smoe,$(KIMI_K3),tokenizer.qbp,$(REL_CLI))
kimi-k3-q5: release $(KIMI_K3)/model-q5.smoe
	$(call bundle,kimi-k3-0.40b-q5,$(KIMI_K3)/model-q5.smoe,$(KIMI_K3),tokenizer.qbp,$(REL_CLI))
kimi-k3-gui: release-gui $(KIMI_K3)/model.smoe
	$(call bundle,kimi-k3-0.40b-gui,$(KIMI_K3)/model.smoe,$(KIMI_K3),tokenizer.qbp,$(REL_GUI))
kimi-k3-q5-gui: release-gui $(KIMI_K3)/model-q5.smoe
	$(call bundle,kimi-k3-0.40b-q5-gui,$(KIMI_K3)/model-q5.smoe,$(KIMI_K3),tokenizer.qbp,$(REL_GUI))
granite: release $(GRANITE)/model.smoe
	$(call bundle,granite-3.1-1b,$(GRANITE)/model.smoe,$(GRANITE),tokenizer.qbp,$(REL_CLI))
granite-gui: release-gui $(GRANITE)/model.smoe
	$(call bundle,granite-3.1-1b-gui,$(GRANITE)/model.smoe,$(GRANITE),tokenizer.qbp,$(REL_GUI))
stories: release $(STORIES)/model.smoe $(STORIES)/tokenizer.spb
	$(call bundle,tinystories,$(STORIES)/model.smoe,$(STORIES),tokenizer.spb,$(REL_CLI))
endif

# Every alias whose weights can be had without a long conversion; Qwen 1.5B, Gemma, Phi-4-mini and
# Dolphin too once they are in models/.
all-models: qwen qwen-gui qwen-q5 qwen-q5-gui stories $(if $(wildcard $(QWEN15)/model.smoe),qwen-1.5b qwen-1.5b-gui) $(if $(wildcard $(GEMMA)/model.smoe),gemma gemma-gui) $(if $(wildcard $(PHI)/model.smoe),phi phi-gui) $(if $(wildcard $(DOLPHIN)/model.smoe),dolphin dolphin-gui)
	$(if $(wildcard $(QWEN15)/model.smoe),,$(info Qwen2.5-1.5B ficou de fora: os pesos não estão em $(QWEN15) (make qwen-1.5b-weights).))
	$(if $(wildcard $(GEMMA)/model.smoe),,$(info Gemma-3-1B ficou de fora: os pesos não estão em $(GEMMA) (make gemma-weights).))
	$(if $(wildcard $(PHI)/model.smoe),,$(info Phi-4-mini ficou de fora: os pesos não estão em $(PHI) (make phi-weights).))
	$(if $(wildcard $(DOLPHIN)/model.smoe),,$(info Dolphin 3.0 Llama 3.2 1B ficou de fora: os pesos não estão em $(DOLPHIN) (make dolphin-weights).))
	@ls -l $(DIST)

# One download per model, also under make -j: the tokenizer waits for the model's fetch.
$(QWEN)/model.smoe:
	bun scripts/fetch-models.ts $(notdir $(QWEN))
$(QWEN)/tokenizer.qbp: | $(QWEN)/model.smoe
	@test -f $@ || bun scripts/fetch-models.ts $(notdir $(QWEN))
$(STORIES)/model.smoe:
	bun scripts/fetch-models.ts $(notdir $(STORIES))
$(STORIES)/tokenizer.spb: | $(STORIES)/model.smoe
	@test -f $@ || bun scripts/fetch-models.ts $(notdir $(STORIES))
# Q5: 39% smaller, perplexity +1.7% (README).
$(QWEN)/model-q5.smoe: $(QWEN)/model.smoe | release
	$(RELEASE_DIR)/smolmoe-quantize$(EXE) --in $< --out $@
# Qwen2.5-1.5B: 3,1 GB de download, 1,7 GB em Q8.
$(QWEN15)/model.smoe:
	$(info Os pesos do Qwen2.5-1.5B não estão em $(QWEN15); baixando e convertendo automaticamente...)
	$(MAKE) qwen-1.5b-weights
qwen-1.5b-weights:
	bun scripts/convert.ts fetch-qwen2 downloads/qwen2.5-1.5b-instruct --size 1.5b
	bun scripts/convert.ts qwen2 downloads/qwen2.5-1.5b-instruct $(QWEN15)
$(GEMMA)/model.smoe:
	$(info Os pesos do Gemma-3-1B não estão em $(GEMMA); baixando e convertendo automaticamente...)
	$(MAKE) gemma-weights
gemma-weights:
	bun scripts/convert.ts fetch-gemma3 downloads/gemma-3-1b-it
	bun scripts/convert.ts gemma3 downloads/gemma-3-1b-it $(GEMMA)
$(PHI)/model.smoe:
	$(info Os pesos do Phi-4-mini não estão em $(PHI).)
	$(info Para convertê-los (7,7 GB de download e cerca de 13 GB de disco): make phi-weights)
	$(info Ou use o Phi do Release com o programa: docs/INSTALL.md, seção Phi-4-mini.)
	@exit 1
phi-weights:
	bun scripts/convert.ts fetch-phi3 downloads/phi-4-mini-instruct
	bun scripts/convert.ts phi3 downloads/phi-4-mini-instruct $(PHI)
# Dolphin 3.0 Llama 3.2 1B: 2,5 GB de download, 1,4 GB em Q8 (850 MB em Q5).
$(DOLPHIN)/model.smoe:
	$(info Os pesos do Dolphin 3.0 Llama 3.2 1B não estão em $(DOLPHIN); baixando e convertendo automaticamente...)
	$(MAKE) dolphin-weights
dolphin-weights:
	bun scripts/convert.ts fetch-llama downloads/dolphin3.0-llama3.2-1b
	bun scripts/convert.ts llama downloads/dolphin3.0-llama3.2-1b $(DOLPHIN)
# DeepSeek-R1-Distill-Qwen-1.5B: 3,6 GB de download, 2,0 GB em Q8; pensa antes de responder.
$(DEEPSEEK)/model.smoe:
	$(info Os pesos do DeepSeek-R1-Distill-Qwen-1.5B não estão em $(DEEPSEEK); baixando e convertendo automaticamente...)
	$(MAKE) deepseek-weights
deepseek-weights:
	bun scripts/convert.ts fetch-deepseek downloads/deepseek-r1-distill-qwen-1.5b
	bun scripts/convert.ts deepseek downloads/deepseek-r1-distill-qwen-1.5b $(DEEPSEEK)
# Kimi K3 0.40B
$(KIMI_K3)/model-q5.smoe: $(KIMI_K3)/model.smoe | release
	$(RELEASE_DIR)/smolmoe-quantize$(EXE) --in $< --out $@
$(KIMI_K3)/model.smoe:
	$(MAKE) kimi-k3-weights
kimi-k3-weights:
	bun scripts/convert.ts fetch-kimi-k3 downloads/kimi-k3-0.40b
	bun scripts/convert.ts kimi-k3 downloads/kimi-k3-0.40b $(KIMI_K3)
# Granite 3.1 1B A400M Instruct (mistura de 32 experts, 8 por token): 2,7 GB de download, 1,5 GB em Q8.
$(GRANITE)/model.smoe:
	$(info Os pesos do Granite 3.1 1B A400M não estão em $(GRANITE); baixando e convertendo automaticamente...)
	$(MAKE) granite-weights
granite-weights:
	bun scripts/convert.ts fetch-granite downloads/granite-3.1-1b-a400m-instruct
	bun scripts/convert.ts granite downloads/granite-3.1-1b-a400m-instruct $(GRANITE)
$(DOLPHIN)/model-q5.smoe: $(DOLPHIN)/model.smoe | release
	$(RELEASE_DIR)/smolmoe-quantize$(EXE) --in $< --out $@

EMPTY :=
# What can be built, in Portuguese; printed by make itself, which keeps the
# accents that native Windows make would garble on the way to the shell.
help:
	$(info smolmoe: o que dá para compilar. Funciona no PowerShell, no cmd, no Git Bash e nos terminais do Linux e do macOS.)
	$(info )
	$(info $(EMPTY)  make                 programa de terminal: build/smolmoe, smolmoe-bundle, smolmoe-quantize)
	$(info $(EMPTY)  make gui             janela: build/smolmoe-gui)
	$(info $(EMPTY)  make chat            abre o chat no terminal (MODEL=qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin|deepseek|granite))
	$(info $(EMPTY)  make run-gui         abre a janela desktop (MODEL=kimi-k3|kimi-k3-q5|qwen|qwen-q5|qwen-1.5b|gemma|phi|dolphin|deepseek|granite))
	$(info $(EMPTY)  make run-web         abre a interface web em http://localhost:8080)
	$(info $(EMPTY)  make test            testes (em C e com o bun))
	$(info $(EMPTY)  make bench-json      medição de inferência em JSON com uma thread)
	$(info $(EMPTY)  make profile         medição com tempos por operação e camada)
	$(info $(EMPTY)  make bench-lut       experimento escalar de produto Q4 com tabelas)
	$(info $(EMPTY)  make bateria         todos os modelos de models/ nos mesmos casos: tabela modelo x caso)
	$(info $(EMPTY)  make manuais         manuais de comandos (tldr-pages) em manuais/tldr.smman, para --manuais)
	$(info $(EMPTY)  make manuais-pt-br   português do Brasil em manuais/pt-br.smman, sem baixar nada)
	$(info $(EMPTY)  make manuais-biblioteca  textos integrais das RFCs, ECMAScript e TypeScript para a janela)
	$(info $(EMPTY)  make manuais-rfc     resumos das RFCs em manuais/rfc.smman, sem baixar nada)
	$(info $(EMPTY)  make manuais-rfc-textos  inclui também os originais em inglês em manuais/rfc/)
	$(info $(EMPTY)  make manuais-todos   RFCs, português, comandos e bancos de dados em manuais/todos.smman)
	$(info $(EMPTY)  make inventario      inventário defensivo só leitura (coleta no Linux e no Windows) e os testes dele)
	$(info )
	$(info Um executável por modelo, com o programa e os pesos num arquivo só, em $(DIST)/:)
	$(info $(EMPTY)  make qwen            $(DIST)/qwen-pt             chat no terminal, Qwen2.5-0.5B Q8 (560 MB))
	$(info $(EMPTY)  make qwen-gui        $(DIST)/qwen-pt-gui         janela, Qwen Q8)
	$(info $(EMPTY)  make qwen-q5         $(DIST)/qwen-pt-q5          terminal, Qwen Q5: 340 MB, menos memória)
	$(info $(EMPTY)  make qwen-q5-gui     $(DIST)/qwen-pt-q5-gui      janela, Qwen Q5)
	$(info $(EMPTY)  make qwen-1.5b       $(DIST)/qwen-1.5b           terminal, Qwen2.5-1.5B Q8 (1,7 GB; pesos: make qwen-1.5b-weights))
	$(info $(EMPTY)  make qwen-1.5b-gui   $(DIST)/qwen-1.5b-gui       janela, Qwen2.5-1.5B)
	$(info $(EMPTY)  make gemma           $(DIST)/gemma-3-1b          terminal, Gemma 3 1B (pesos: make gemma-weights))
	$(info $(EMPTY)  make gemma-gui       $(DIST)/gemma-3-1b-gui      janela, Gemma 3 1B)
	$(info $(EMPTY)  make phi             $(DIST)/phi-4-mini          terminal, Phi-4-mini 3,8B (pesos: make phi-weights))
	$(info $(EMPTY)  make phi-gui         $(DIST)/phi-4-mini-gui      janela, Phi-4-mini)
	$(info $(EMPTY)  make dolphin         $(DIST)/dolphin3-llama3.2-1b terminal, Dolphin 3.0 Llama 3.2 1B (pesos: make dolphin-weights))
	$(info $(EMPTY)  make dolphin-gui     $(DIST)/dolphin3-llama3.2-1b-gui janela, Dolphin 3.0 Llama 3.2 1B)
	$(info $(EMPTY)  make deepseek        $(DIST)/deepseek-r1-1.5b    terminal, DeepSeek-R1-Distill-Qwen 1,5B Q8 (2,0 GB; pesos: make deepseek-weights))
	$(info $(EMPTY)  make deepseek-gui    $(DIST)/deepseek-r1-1.5b-gui janela, DeepSeek-R1 1,5B)
	$(info $(EMPTY)  make testar-volumes  valida 10 mil consultas entre manuais de TypeScript)
	$(info $(EMPTY)  make testar-perguntas testa 10 mil consultas e 10 mil repetições na sessão do Kimi Q5)
	$(info $(EMPTY)  make kimi-pt-br      valida 10 mil casos de português brasileiro com o tokenizador Kimi)
	$(info $(EMPTY)  make kimi-pt-br-q5   avalia os 10 mil casos no modelo Q5 ou use make kimi-pt-br-q8)
	$(info $(EMPTY)  make kimi-k3-gui     $(DIST)/kimi-k3-0.40b-gui   busca local e continuação experimental em Q8)
	$(info $(EMPTY)  make kimi-k3-q5-gui  $(DIST)/kimi-k3-0.40b-q5-gui busca local e continuação experimental em Q5)
	$(info $(EMPTY)  make kimi-k3         $(DIST)/kimi-k3-0.40b       teste de continuação com --prompt, sem chat)
	$(info $(EMPTY)  make kimi-k3-q5      $(DIST)/kimi-k3-0.40b-q5    o mesmo teste com pesos Q5)
	$(info $(EMPTY)  make granite         $(DIST)/granite-3.1-1b      terminal, Granite 3.1 1B A400M Q8 (1,5 GB; pesos: make granite-weights))
	$(info $(EMPTY)  make granite-gui     $(DIST)/granite-3.1-1b-gui  janela, Granite 3.1 1B A400M)
	$(info $(EMPTY)  make dolphin-q5      $(DIST)/dolphin3-llama3.2-1b-q5 terminal, Dolphin em Q5 (850 MB))
	$(info $(EMPTY)  make stories         $(DIST)/tinystories         historinhas em inglês, para testar)
	$(info $(EMPTY)  make all-models      todos acima; Qwen 1.5B, Gemma, Phi e Dolphin só quando os pesos já estão em models/)
	$(info )
	$(info No Windows, um modelo que passaria de 4 GiB sai como o programa e um .smoe com o mesmo nome, lado a lado.)
	$(info Os pesos do Qwen e do TinyStories são baixados e conferidos na primeira vez.)
	@:

chat: $(BIN) $(if $(filter qwen qwen-pt,$(MODEL)),$(QWEN)/model.smoe $(QWEN)/tokenizer.qbp) $(if $(filter qwen-q5 qwen-pt-q5,$(MODEL)),$(QWEN)/model-q5.smoe $(QWEN)/tokenizer.qbp) $(if $(filter qwen-1.5b,$(MODEL)),$(QWEN15)/model.smoe) $(if $(filter gemma gemma-3 gemma-3-1b,$(MODEL)),$(GEMMA)/model.smoe) $(if $(filter phi phi-4 phi-4-mini,$(MODEL)),$(PHI)/model.smoe) $(if $(filter dolphin dolphin-1b llama,$(MODEL)),$(DOLPHIN)/model.smoe) $(if $(filter dolphin-q5 llama-q5,$(MODEL)),$(DOLPHIN)/model-q5.smoe) $(if $(filter granite granite-1b,$(MODEL)),$(GRANITE)/model.smoe)
	$(BIN) $(MODEL)

run-gui: $(if $(filter kimi-k3,$(MODEL)),$(KIMI_K3)/model.smoe) $(if $(filter kimi-k3-q5,$(MODEL)),$(KIMI_K3)/model-q5.smoe)
run-gui: $(GUI) $(if $(filter qwen qwen-pt,$(MODEL)),$(QWEN)/model.smoe $(QWEN)/tokenizer.qbp) $(if $(filter qwen-q5 qwen-pt-q5,$(MODEL)),$(QWEN)/model-q5.smoe $(QWEN)/tokenizer.qbp) $(if $(filter qwen-1.5b,$(MODEL)),$(QWEN15)/model.smoe) $(if $(filter gemma gemma-3 gemma-3-1b,$(MODEL)),$(GEMMA)/model.smoe) $(if $(filter phi phi-4 phi-4-mini,$(MODEL)),$(PHI)/model.smoe) $(if $(filter dolphin dolphin-1b llama,$(MODEL)),$(DOLPHIN)/model.smoe) $(if $(filter dolphin-q5 llama-q5,$(MODEL)),$(DOLPHIN)/model-q5.smoe) $(if $(filter granite granite-1b,$(MODEL)),$(GRANITE)/model.smoe)
	$(GUI) $(MODEL)

run-web: web $(QWEN)/model.smoe $(BUNDLE)
	bun scripts/serve-web.ts

# WebAssembly (WASI) build that the tests run under bun (tests/support/wasi-run.ts):
# the runtime with SIMD128 kernels, and the kernel tests. Needs zig, whose
# `zig cc` ships the WASI libc. Single-threaded: WASI has no threads.
ZIG        ?= zig
WASI       := build/wasi
WASI_CC     = $(ZIG) cc -target wasm32-wasi
WASI_FLAGS  = -O3 $(STD) $(FPFLAGS) -msimd128 -D_WASI_EMULATED_MMAN -MMD -MP -MT $@ -MF $(@:.o=.d)
WASI_LINK  := -s -lwasi-emulated-mman -Wl,-z,stack-size=8388608
WASI_OBJ   := $(SOURCES:%=$(WASI)/obj/%.o)
WASI_LIB   := $(LIB:%=$(WASI)/obj/%.o)

$(WASI)/obj/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(WASI_CC) $(WASI_FLAGS) -c $< -o $@

$(WASI)/tests/%.o: tests/%.c
	@mkdir -p $(dir $@)
	$(WASI_CC) $(WASI_FLAGS) -Isrc -c $< -o $@

$(WASI)/smolmoe.wasm: $(WASI_OBJ)
	$(WASI_CC) $^ $(WASI_LINK) -o $@

$(WASI)/test-kernels.wasm: $(WASI)/tests/test_kernels.o $(WASI_LIB)
	$(WASI_CC) $^ $(WASI_LINK) -o $@

# The same with threads: shared memory imported from the host, which starts
# worker instances on it (src/threadpool.c). zig 0.13 reads --max-memory as
# hexadecimal (7FFF0000 = 2 GiB - 64 KiB); zig 0.14+ reads decimal (2147418112).
WASI_MAX_MEMORY ?= 7FFF0000
WASI_MT_FLAGS = $(WASI_FLAGS) -mcpu=generic+atomics+bulk_memory+simd128
WASI_MT_LINK := $(WASI_LINK) -Wl,--shared-memory -Wl,--import-memory -Wl,--max-memory=$(WASI_MAX_MEMORY) \
	-Wl,--export=__stack_pointer
WASI_MT_OBJ  := $(SOURCES:%=$(WASI)/mt/%.o)

$(WASI)/mt/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(WASI_CC) $(WASI_MT_FLAGS) -c $< -o $@

$(WASI)/smolmoe-mt.wasm: $(WASI_MT_OBJ)
	$(WASI_CC) -mcpu=generic+atomics+bulk_memory+simd128 $^ $(WASI_MT_LINK) -o $@

wasi: $(WASI)/smolmoe.wasm $(WASI)/smolmoe-mt.wasm $(WASI)/test-kernels.wasm

# The browser page (web/): the threaded objects with src/web.c instead of
# main, as a reactor (exported functions, no _start), plus the page's
# TypeScript bundled by bun. Serve build/web with `bun scripts/serve-web.ts`.
WEB        := build/web
WEB_OBJ    := $(LIB:%=$(WASI)/mt/%.o) $(WASI)/mt/web.o
WEB_TS     := $(wildcard web/*.ts)
# The page's memory goes up to WebAssembly's 4 GiB minus one page, so a 1.5B
# model in Q8 (1.9 GB) fits with its KV cache. Hexadecimal for zig 0.13, as
# above; zig 0.14+ takes 4294901760.
WEB_MAX_MEMORY ?= FFFF0000
WEB_LINK   := $(WASI_LINK) -Wl,--shared-memory -Wl,--import-memory -Wl,--max-memory=$(WEB_MAX_MEMORY) \
	-Wl,--export=__stack_pointer

$(WEB)/smolmoe.wasm: $(WEB_OBJ)
	@mkdir -p $(dir $@)
	$(WASI_CC) -mcpu=generic+atomics+bulk_memory+simd128 -mexec-model=reactor $^ $(WEB_LINK) -o $@

$(WEB)/app.js: $(WEB_TS)
	bun build web/app.ts web/engine-worker.ts web/pool-worker.ts --outdir $(WEB) --target browser --minify

web: $(WEB)/smolmoe.wasm $(WEB)/app.js web/index.html web/vercel.json web/models.json
	cp web/index.html web/vercel.json web/models.json $(WEB)/

# The desktop window (gui/, docs/DESKTOP.md): Dear ImGui (third_party/imgui, MIT)
# on Win32 + Direct3D 11, or on GLFW + OpenGL 3 (the GLFW development package:
# libglfw3-dev, brew install glfw). The runtime objects are the C ones above.
IMGUI      := third_party/imgui
CXXSTD     := -std=c++17
GUI_FLAGS   = $(OPT) $(CXXSTD) -Wall -Wextra -Wpedantic -Werror -Isrc -I$(IMGUI) -I$(IMGUI)/backends $(GUI_CFLAGS) \
	$(PLATFORM) $(CXXFLAGS) -MMD -MP
IMGUI_FLAGS = $(OPT) $(CXXSTD) -I$(IMGUI) $(GUI_CFLAGS) $(PLATFORM) $(CXXFLAGS) -MMD -MP
IMGUI_CORE := imgui imgui_draw imgui_tables imgui_widgets misc/cpp/imgui_stdlib
ifeq ($(OS),Windows_NT)
  GUI_MAIN       := platform_win32
  IMGUI_BACKENDS := backends/imgui_impl_win32 backends/imgui_impl_dx11
  # Static, also in development builds: an older libstdc++ earlier on PATH would
  # stop the window from starting (0xC0000139); the terminal program has no C++.
  GUI_LIBS        = -static -mwindows -ld3d11 -ld3dcompiler -ldxgi -ldwmapi -lgdi32 -lcomdlg32 -ladvapi32
else ifeq ($(shell uname -s),Darwin)
  GUI_MAIN       := platform_glfw
  IMGUI_BACKENDS := backends/imgui_impl_glfw backends/imgui_impl_opengl3
  # Homebrew's GLFW, also without pkg-config.
  GUI_CFLAGS      = $(shell pkg-config --cflags glfw3 2>/dev/null || echo -I$$(brew --prefix)/include)
  GUI_LIBS        = $(shell pkg-config --libs glfw3 2>/dev/null || echo -L$$(brew --prefix)/lib -lglfw) \
	-framework OpenGL -framework Cocoa -framework IOKit
else
  GUI_MAIN       := platform_glfw
  IMGUI_BACKENDS := backends/imgui_impl_glfw backends/imgui_impl_opengl3
  GUI_CFLAGS      = $(shell pkg-config --cflags glfw3)
  GUI_LIBS        = $(shell pkg-config --libs glfw3) -lGL -ldl
endif
GUI_OBJ    := $(addprefix $(BUILD)/gui/,$(GUI_MAIN).o session.o view.o markdown.o args.o library.o answers.o reader.o) \
	$(addprefix $(BUILD)/imgui/,$(addsuffix .o,$(IMGUI_CORE) $(IMGUI_BACKENDS)))

$(BUILD)/gui/%.o: gui/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(GUI_FLAGS) -c $< -o $@

$(BUILD)/imgui/%.o: $(IMGUI)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(IMGUI_FLAGS) -c $< -o $@

$(GUI): $(GUI_OBJ) $(BUILD)/obj/desktop.o $(OBJ_LIB)
	$(CXX) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(GUI_LIBS) $(LDLIBS)

gui: $(GUI)

# The window's session and command line without a window (no Dear ImGui, no GLFW): the Manual mode.
$(BUILD)/tests/test_gui_session.o: tests/test_gui_session.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(GUI_FLAGS) -Igui -c $< -o $@
$(TEST_GUI_SESSION): $(BUILD)/tests/test_gui_session.o $(BUILD)/gui/library.o $(BUILD)/gui/answers.o $(BUILD)/gui/session.o $(BUILD)/gui/args.o $(BUILD)/obj/desktop.o $(OBJ_LIB)
	$(CXX) $(OPT) $(PLATFORM) $(LDFLAGS) $(STATIC) $^ -o $@ $(LDLIBS)

BENCH_ARGS ?=
BENCH_BUILD_INFO = --compiler="$(shell $(CC) --version | head -n 1)" --build-flags="$(ALLFLAGS) $(LDFLAGS)"
.PHONY: bench-json profile validate

bench: $(BIN)
	bun scripts/bench.ts --binary "$(BIN)" $(BENCH_BUILD_INFO) $(BENCH_ARGS)

bench-json: $(BIN)
	@bun scripts/bench.ts --binary "$(BIN)" --threads 1 --context 2048 --no-profile --json $(BENCH_BUILD_INFO) $(BENCH_ARGS)

profile: $(BIN)
	bun scripts/bench.ts --binary "$(BIN)" --threads 1 --context 2048 $(BENCH_BUILD_INFO) $(BENCH_ARGS)

validate: test

# Every chat model in models/ through the same cases: a model x case table (scripts/bateria.ts).
bateria: $(BIN)
	bun scripts/bateria.ts

# Command manuals from tldr-pages (CC BY 4.0) at a pinned commit: manuais/tldr.smman for --manuais.
TLDR_COMMIT ?= 71af1ff7c6c17a5772814ad16de9275c2111805d
TLDR_DIR ?= downloads/tldr
manuais:
	bun scripts/manuais/baixar.ts $(TLDR_DIR) $(TLDR_COMMIT)
	@mkdir -p manuais
	bun scripts/manuais/gen.ts $(TLDR_DIR) manuais/tldr.smman

manuais-rfc:
	bun scripts/manuais/rfc.ts manuais

.PHONY: manuais-biblioteca medir-biblioteca testar-perguntas testar-volumes
testar-volumes: $(TEST_GUI_SESSION) $(KIMI_K3)/model-q5.smoe
	$(TEST_GUI_SESSION) --related $(KIMI_K3)/model-q5.smoe

testar-perguntas: $(TEST_GUI_SESSION) $(KIMI_K3)/model-q5.smoe
	$(TEST_GUI_SESSION) --questions $(KIMI_K3)/model-q5.smoe
	$(TEST_GUI_SESSION) --repeat $(KIMI_K3)/model-q5.smoe

medir-biblioteca: $(TEST_GUI_SESSION)
	SMOLMOE_BUILD=$(BUILD) bun scripts/manuais/medir.ts

manuais-biblioteca: manuais-rfc-textos
	python scripts/manuais/biblioteca.py

manuais-rfc-textos:
	bun scripts/manuais/rfc.ts manuais --textos

manuais-pt-br:
	@mkdir -p manuais
	bun scripts/manuais/portugues.ts manuais/pt-br.smman

# Every manual in one file: tldr-pages (all systems), Microsoft's Windows, PowerShell and Transact-SQL references,
# PostgreSQL's SQL reference and cheat/cheatsheets, at the commits of scripts/manuais/fontes.ts.
FONTES_DIR ?= downloads/manuais
manuais-todos:
	bun scripts/manuais/baixar.ts $(TLDR_DIR) $(TLDR_COMMIT)
	@mkdir -p manuais
	bun scripts/manuais/todos.ts $(TLDR_DIR) $(FONTES_DIR) manuais/todos.smman

# Kernel microbenchmark (no model weights). Prints before/after tok/s-equivalent.
BENCH_MATMUL := $(BUILD)/bench-matmul$(EXE)
$(BENCH_MATMUL): tests/bench_matmul.c $(OBJ_LIB)
	$(CC) $(OPT) $(STD) $(FPFLAGS) $(PLATFORM) -Isrc $< $(OBJ_LIB) -o $@ $(LDLIBS)
bench-kernels: $(BENCH_MATMUL)
	$(BENCH_MATMUL)

# libFuzzer (Clang). `make fuzz` rebuilds the runtime with ASan/UBSan and runs
# each harness for FUZZ_TIME seconds. Not part of `make test`.
FUZZ_TIME ?= 10
FUZZ_CASES := modelfile tokenizer config

# The harness is C. libFuzzer is C++, and the C driver does not search the
# libstdc++ directory, so the link uses the C++ driver.
$(BUILD)/fuzz-obj/%.o: fuzz/fuzz_%.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) $(STD) $(FPFLAGS) $(PLATFORM) $(CFLAGS) -Isrc -Ifuzz -c $< -o $@

$(BUILD)/fuzz-%: $(BUILD)/fuzz-obj/%.o $(OBJ_LIB)
	$(CXX) $(OPT) $(PLATFORM) $(LDFLAGS) $^ -o $@ $(LDLIBS)

fuzz-run: $(FUZZ_CASES:%=$(BUILD)/fuzz-%)
	@set -e; for name in $(FUZZ_CASES); do \
	  printf '%s\n' "libFuzzer: $$name ($(FUZZ_TIME)s)"; \
	  log=$(BUILD)/fuzz-$$name.log; \
	  work=$(BUILD)/corpus-$$name; \
	  rm -rf "$$work"; mkdir -p "$$work"; \
	  ASAN_OPTIONS=halt_on_error=1:log_path=$(BUILD)/asan-$$name \
	  UBSAN_OPTIONS=halt_on_error=1:log_path=$(BUILD)/ubsan-$$name \
	  $(BUILD)/fuzz-$$name -max_total_time=$(FUZZ_TIME) -timeout=5 -rss_limit_mb=1024 \
	    "$$work" fuzz/corpus/$$name > "$$log" 2>&1 || { \
	    printf '%s\n' "libFuzzer falhou: $$name"; \
	    tail -n 80 "$$log"; \
	    cat $(BUILD)/asan-$$name.* $(BUILD)/ubsan-$$name.* 2>/dev/null || true; \
	    exit 1; \
	  }; \
	  tail -n 1 "$$log"; \
	done

fuzz:
	$(MAKE) BUILD=build/fuzz CC=clang CXX=clang++ OPT="-O1 -g" \
	  CFLAGS="-fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all" \
	  LDFLAGS="-fsanitize=fuzzer,address,undefined" fuzz-run

clean:
	rm -rf build dist tools/q8pack tools/q8pack.exe

-include $(OBJ:.o=.d) $(OBJ_SCALAR:.o=.d) $(BUILD)/tests/test_kernels.d $(BUILD)/tests/test_tokenizer.d $(BUILD)/tests/test_calc.d \
	$(BUILD)/tests/kimi_pt_br.d $(BUILD)/tests/test_desktop.d $(BUILD)/tests/test_gui_session.d $(BUILD)/tests/json_main.d $(BUILD)/obj/desktop.d $(GUI_OBJ:.o=.d) \
	$(BUILD)/obj/quantize_main.d $(BUILD)/obj/bundle_main.d $(BUILD)/obj/inventory_main.d $(OBJ_INV:.o=.d) $(BUILD)/tests/test_inventory.d $(BUILD)/tests/test_inventory_win.d $(WASI_OBJ:.o=.d) $(WASI_MT_OBJ:.o=.d) $(WASI)/mt/web.d $(WASI)/tests/test_kernels.d

# Standalone scalar W4/A8 experiment. Keep automatic vectorization off on both compilers.
LUT_FLAGS ?= $(if $(findstring clang,$(shell $(CC) --version)),-fno-vectorize -fno-slp-vectorize,-fno-tree-vectorize)
.PHONY: bench-lut
$(BUILD)/lut-q4$(EXE): bench/lut_q4.c
	@mkdir -p $(dir $@)
	$(CC) $(STD) $(OPT) $(PLATFORM) $(CFLAGS) $(LUT_FLAGS) $(LDFLAGS) $< -o $@

bench-lut: $(BUILD)/lut-q4$(EXE)
	@$(BUILD)/lut-q4$(EXE)
