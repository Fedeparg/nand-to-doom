# The toolchain: recurses into every cc/ subdirectory that has a Makefile.
# Programs go to build/host/bin.
DIRS := $(patsubst %/Makefile,%,$(wildcard */Makefile))
TOOLS := $(filter-out tests,$(DIRS))

.PHONY: all check test clean $(DIRS)
all: GOAL := all
all: $(TOOLS)
# cc/ncc1 runs cc/tests itself (after building), so "tests" is not visited twice.
check: GOAL := check
check: $(TOOLS)
test: GOAL := test
test: $(TOOLS)
clean: GOAL := clean
clean: $(DIRS)
$(DIRS):
	@$(MAKE) --no-print-directory -C $@ $(GOAL)
# ar and ld rebuild ../as themselves; without this order a parallel make runs as's check while they rewrite its programs.
ar ld: as
