MATHCHECK ?= $(if $(wildcard ./bin/mathcheck),./bin/mathcheck,mathcheck)
PROFILE   ?= local
.DEFAULT_GOAL := all
.PHONY: all check verify gate doc clean

all: check

check:
	@$(MATHCHECK) check $(MODULE) $(if $(STRICT),--strict,) $(if $(JSON),--json,)

verify:
	@status=0; $(MATHCHECK) verify $(PROFILE) || status=$$?; \
	 $(MATHCHECK) report $(PROFILE) "$$status" || exit 2; exit $$status

gate:
	@$(MATHCHECK) gate $(PROFILE) $(if $(JSON),--json,)

doc:
	@status=0; $(MATHCHECK) verify $(PROFILE) || status=$$?; \
	 $(MATHCHECK) report $(PROFILE) "$$status" || exit 2; \
	 mkdir -p .build && typst compile App.typ .build/specification.pdf || exit 2; exit $$status

clean:
	@rm -rf .build
