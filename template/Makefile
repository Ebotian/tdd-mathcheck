TDDMATHCHECK ?= $(if $(wildcard ./bin/tddmathcheck),./bin/tddmathcheck,tddmathcheck)
PROFILE      ?= local
.DEFAULT_GOAL := all
.PHONY: all check verify gate scope doc clean

all: check

check:
	@$(TDDMATHCHECK) check $(MODULE) $(if $(STRICT),--strict,) $(if $(JSON),--json,)

verify:
	@$(TDDMATHCHECK) verify $(PROFILE) $(if $(JSON),--json,)

gate:
	@$(TDDMATHCHECK) gate $(PROFILE) $(if $(JSON),--json,)

scope:
	@$(TDDMATHCHECK) scope $(PROFILE) $(if $(JSON),--json,)

doc:
	@status=0; $(TDDMATHCHECK) verify $(PROFILE) || status=$$?; \
	 mkdir -p .build && typst compile App.typ .build/specification.pdf || exit 2; exit $$status

clean:
	@rm -rf .build
