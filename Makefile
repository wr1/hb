CXX ?= g++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Ithird_party/treeparsepp/include -MMD -MP
LDLIBS += -lsqlite3
PREFIX ?= $(HOME)/.local
XDG_CONFIG_HOME ?= $(HOME)/.config
CONFIG_DIR ?= $(XDG_CONFIG_HOME)/brn

SRC := src/main.cpp src/bar.cpp src/config.cpp src/git.cpp src/process.cpp src/start.cpp src/state.cpp
OBJ := $(patsubst src/%.cpp,build/%.o,$(SRC))
BIN := build/brn

.DEFAULT_GOAL := help
.PHONY: help all build test demo install install-config clean

help: ## Show this self-documenting target list
	@awk 'BEGIN {FS = ":.*## "} \
		{ if ($$1 ~ /^[a-zA-Z0-9_-]+$$/ && NF >= 2 && $$2 != "") \
			printf "  %-10s %s\n", $$1, $$2 }' $(MAKEFILE_LIST)

all: build ## Build the brn binary

build: $(BIN) ## Build build/brn

$(BIN): $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

build/%.o: src/%.cpp
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

test: $(BIN) ## Run the smoke tests
	BIN=$(CURDIR)/$(BIN) ./tests/smoke.sh

demo: $(BIN) ## Render the bar with the mockup's example state
	BRN_STATE_DIR=$(CURDIR)/dev/demo-state $(BIN) bar --no-color

install: $(BIN) ## Install brn into $(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/brn

install-config: ## Install examples/config.toml to $(CONFIG_DIR)/config.toml (if absent)
	install -d $(DESTDIR)$(CONFIG_DIR)
	if [ ! -e "$(DESTDIR)$(CONFIG_DIR)/config.toml" ]; then \
		install -m 644 examples/config.toml "$(DESTDIR)$(CONFIG_DIR)/config.toml"; \
	fi

clean: ## Remove build artifacts
	rm -rf build

-include $(OBJ:.o=.d)
