CXX ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Ithird_party/treeparsepp/include -MMD -MP
LDLIBS += -lsqlite3
PREFIX ?= $(HOME)/.local
XDG_CONFIG_HOME ?= $(HOME)/.config
CONFIG_DIR ?= $(XDG_CONFIG_HOME)/harnessbar

SRC := src/main.cpp src/bar.cpp src/config.cpp src/git.cpp src/process.cpp src/start.cpp src/state.cpp
OBJ := $(patsubst src/%.cpp,build/%.o,$(SRC))
BIN := build/hb
FULL := build/harnessbar

.DEFAULT_GOAL := help
.PHONY: help all build test demo demo-gif install install-config install-statusline clean

help: ## Show this self-documenting target list
	@awk 'BEGIN {FS = ":.*## "} \
		{ if ($$1 ~ /^[a-zA-Z0-9_-]+$$/ && NF >= 2 && $$2 != "") \
			printf "  %-10s %s\n", $$1, $$2 }' $(MAKEFILE_LIST)

all: build ## Build the hb binary (and harnessbar alias)

build: $(BIN) $(FULL) ## Build build/hb + build/harnessbar

$(BIN): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

$(FULL): $(BIN)
	ln -sf hb $@

build/%.o: src/%.cpp
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

test: $(BIN) ## Run the smoke tests
	BIN=$(CURDIR)/$(BIN) ./tests/smoke.sh

demo: $(BIN) ## Render the bar with the mockup's example state
	HB_STATE_DIR=$(CURDIR)/dev/demo-state HB_OPENCODE_DB=none HB_GOOSE_DB=none \
	HB_HERDR_DISCOVERY=none $(BIN) bar --no-color

demo-gif: ## Regenerate the animated README terminal demo
	python3 scripts/make-demo-gif.py assets/hb-demo.gif

install: $(BIN) $(FULL) ## Install hb and harnessbar into $(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/hb
	ln -sf hb $(DESTDIR)$(PREFIX)/bin/harnessbar

install-config: ## Install examples/config.toml to $(CONFIG_DIR)/config.toml (if absent)
	install -d $(DESTDIR)$(CONFIG_DIR)
	if [ ! -e "$(DESTDIR)$(CONFIG_DIR)/config.toml" ]; then \
		install -m 644 examples/config.toml "$(DESTDIR)$(CONFIG_DIR)/config.toml"; \
	fi

install-statusline: $(BIN) ## Install the hb bar prompt hook into bash and fish
	HB_BIN=$(CURDIR)/$(BIN) ./scripts/install-statusline.sh
	HB_BIN=$(CURDIR)/$(BIN) ./scripts/install-statusline-fish.sh

clean: ## Remove build artifacts
	rm -rf build

-include $(OBJ:.o=.d)
