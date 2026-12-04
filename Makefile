CXX ?= g++
CLANGXX ?= clang++
CLANG_TIDY ?= clang-tidy
SHELLCHECK ?= shellcheck
VERSION ?= 0.1.1
CXXFLAGS ?= -std=c++23 -O2 -Wall -Wextra -Wpedantic
CXXFLAGS += -DMATHCHECK_VERSION='"$(VERSION)"'
STATIC ?= -static
REPRO  ?= -ffile-prefix-map=$(CURDIR)=. -Wl,--build-id=none
LDFLAGS ?= -s
BIN := .build/mathcheck
PROFILE ?= release
PREFIX ?= /usr/local
.DEFAULT_GOAL := all
.PHONY: all build verify refresh gate pins lint test-san test test-formal test-all test-tag doc dev
TEMPLATE_INPUTS := tools/embed_template.sh \
	template/.gitignore template/Makefile template/lefthook.yml \
	App.typ config/lib.typ config/matrix.json template/config/retired.jsonl \
	config/tasks/hello.behavior.json config/inventories/hello.json \
	config/adapters/cases.sh config/adapters/cases.jq config/adapters/cases.probe \
	src/hello/hello.sh src/hello/hello.spec.typ src/hello/hello.test.sh

all: build
	@$(MAKE) --no-print-directory verify PROFILE=local
build: $(BIN)
.build/embedded_template.hpp: $(TEMPLATE_INPUTS)
	@mkdir -p .build
	@bash tools/embed_template.sh $@
$(BIN): src/main.cpp $(wildcard src/*.hpp) .build/embedded_template.hpp third_party/nlohmann/json.hpp Makefile
	@mkdir -p .build
	$(CXX) -isystem third_party -I.build $(CPPFLAGS) $(CXXFLAGS) $(REPRO) $< -o $@ $(LDFLAGS) $(STATIC)
lint: .build/embedded_template.hpp
	$(CLANG_TIDY) src/main.cpp -- -std=c++23 -isystem third_party -I.build -DMATHCHECK_VERSION='"$(VERSION)"'
	$(CXX) -fsyntax-only -I.build -isystem third_party $(CPPFLAGS) $(CXXFLAGS) -Werror src/main.cpp
	@if command -v $(CLANGXX) >/dev/null 2>&1; then $(CLANGXX) -fsyntax-only -I.build -isystem third_party $(CPPFLAGS) $(CXXFLAGS) -Werror src/main.cpp; fi
	$(SHELLCHECK) -x tools/*.sh tests/*.sh config/adapters/*.sh config/adapters/*.probe .agents/hooks/stop.sh src/hello/hello.test.sh
	$(SHELLCHECK) -s sh src/hello/hello.sh
test-san: .build/embedded_template.hpp
	@mkdir -p .build
	$(CXX) -I.build -isystem third_party -std=c++23 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -DMATHCHECK_VERSION='"$(VERSION)"' src/main.cpp -o .build/mathcheck-san
	@.build/mathcheck-san --selftest
verify refresh: build
	@status=0; $(BIN) $@ "$(PROFILE)" || status=$$?; $(BIN) report "$(PROFILE)" "$$status" || exit 2; exit $$status
gate: build
	@$(BIN) gate "$(PROFILE)" $(if $(JSON),--json,)
pins: build
	@$(BIN) pins
test:
	@$(MAKE) build
	@bash tests/regression.sh
	@bash tests/matrix.sh
test-formal: build
	@bash tests/regression.sh --formal
	@bash tests/matrix.sh
test-all test-tag:
	@$(MAKE) verify PROFILE=release
doc: build
	@status=0; $(MAKE) verify PROFILE="$(PROFILE)" || status=$$?; typst compile App.typ .build/specification.pdf || exit 2; exit $$status
dev: all
	@tinymist preview App.typ & preview=$$!; trap 'kill $$preview 2>/dev/null || true' EXIT INT TERM; git ls-files -co --exclude-standard | entr -c $(MAKE) all

.PHONY: trace check approve draft retire require-add selftest install release dist archive clean
trace:
	@$(BIN) trace "$(PROFILE)" "$(ID)"
check: build
	@$(BIN) check $(MODULE) $(if $(STRICT),--strict,) $(if $(JSON),--json,)
approve: build
	@$(BIN) approve $(PROFILE) $(ID)
draft: build
	@$(BIN) draft $(ID)
retire: build
	@$(BIN) retire $(ID)
require-add: build
	@$(BIN) require add "$(ID)" "$(TITLE)" $(TASK)
selftest: build
	@$(BIN) --selftest
install: release
	@install -Dm755 .build/dist/mathcheck-$(VERSION)-$(shell uname -m)-linux $(DESTDIR)$(PREFIX)/bin/mathcheck

release: $(BIN)
	@mkdir -p .build/dist
	@cp $(BIN) .build/dist/mathcheck-$(VERSION)-$(shell uname -m)-linux
	@cd .build/dist && sha256sum mathcheck-$(VERSION)-$(shell uname -m)-linux \
	  > mathcheck-$(VERSION)-$(shell uname -m)-linux.sha256
	@cat .build/dist/mathcheck-$(VERSION)-$(shell uname -m)-linux.sha256

archive: build
	@set -e; $(BIN) report "$(PROFILE)" 0; \
	 d=$$(cat .build/evidence/latest-$(PROFILE)); \
	 rm -rf .build/archive/example-run .build/archive/specification.pdf; \
	 mkdir -p .build/archive; \
	 cp -r .build/evidence/$$d .build/archive/example-run; \
	 cp .build/merged.json .build/archive/specification-data.json; \
	 typst compile App.typ .build/archive/specification.pdf; \
	 echo "archive: .build/archive/"

clean:
	@rm -rf .build

dist: release
	@bash tools/mkdist.sh $(VERSION)
