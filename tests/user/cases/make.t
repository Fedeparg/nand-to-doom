#### make-basic
printf 'all: b\n\techo all from $<\nb:\n\techo making b\n.PHONY: all b\n' > Makefile
make -s
make -n
#### make-files
echo source > in
printf 'out: in\n\tcp in out\n\t@echo built $@ from $^\n' > Makefile
make; cat out; make
sleep 1; echo changed > in; make; cat out
#### make-vars
cat > Makefile <<'END'
A = one $(B)
B = two
C := $(A)
B = three
D ?= dflt
E = e
E += more
F := f
F += $(B)
all:
	@echo "$(A)|$(C)|$(D)|$(E)|${F}|$(origin D)|$(flavor C)"
END
make; make D=cli B=x; D=env make; D=env make -e
#### make-pattern
mkdir -p src obj
echo alpha > src/a.txt; echo beta > src/b.txt
cat > Makefile <<'END'
SRC := $(wildcard src/*.txt)
OBJ := $(patsubst src/%.txt,obj/%.up,$(SRC))
all: obj/all
obj/all: $(OBJ) | dirs
	cat $^ > $@
obj/%.up: src/%.txt
	tr a-z A-Z < $< > $@
	@echo stem=$* dir=$(@D) file=$(@F)
dirs:
	@echo order
.PHONY: all dirs
END
make; cat obj/all; make; sleep 1; touch src/a.txt; make
#### make-static-pattern
touch x.in y.in
printf 'T := x.out y.out\nall: $(T)\n$(T): %%.out: %%.in\n\t@echo $< to $@ $*\n\t@touch $@\n' > Makefile
make
#### make-functions
cat > Makefile <<'END'
L := foo.c bar.c baz.h dir/q.s
all:
	@echo $(filter %.c,$(L))
	@echo $(filter-out %.c %.h,$(L))
	@echo $(L:.c=.o)
	@echo $(L:%.c=obj/%.o)
	@echo $(patsubst %.c,%.o,$(L))
	@echo $(subst a,A,$(L))
	@echo $(notdir $(L)) / $(dir $(L))
	@echo $(basename $(L)) / $(suffix $(L))
	@echo $(addprefix x/,$(L)) $(addsuffix .bak,a b)
	@echo $(sort b a c a) $(words $(L)) $(word 2,$(L)) $(firstword $(L)) $(lastword $(L))
	@echo "$(strip   a    b   )" $(findstring ar,$(L))
	@echo $(if ,yes,no) $(if x,yes,no) $(or ,b) $(and a,b)
	@echo $(foreach w,a b c,<$(w)>)
	@echo $(call rev,1,2)
	@echo $(shell echo from shell; echo two)
	@echo $(value rev) $(join a b,1 2)
rev = $(2) $(1)
END
make
#### make-conditionals
cat > Makefile <<'END'
X = 1
ifeq ($(X),1)
A = yes
else
A = no
endif
ifneq "$(X)" "1"
B = yes
else ifeq ($(X),2)
B = two
else
B = other
endif
ifdef UNDEF
C = def
endif
ifndef UNDEF
D = undef
endif
all:
	@echo $(A) $(B) $(C) $(D)
END
make; make X=2; make UNDEF=1
#### make-include-define
printf 'INC = included\n' > inc.mk
cat > Makefile <<'END'
include inc.mk
-include nothing.mk
define two
@echo first $(INC)
@echo second $@
endef
all: ; $(two)
END
make
#### make-recursive
mkdir sub
printf 'all:\n\t@echo sub got $(V) $(W)\n' > sub/Makefile
printf 'export W = exported\nall:\n\t@$(MAKE) -s --no-print-directory -C sub\n' > Makefile
make V=1 -s
make -s -C sub V=2
#### make-errors
printf 'all: a b\na:\n\t@exit 1\nb:\n\t@echo b\n' > Makefile
make 2>/dev/null; echo $?
make -k 2>/dev/null; echo $?
printf 'all:\n\t-@exit 3\n\t@echo went on\n' > Makefile; make 2>/dev/null
make nothing 2>/dev/null; echo $?
#### make-target-vars
printf 'V = g\nall: a b\na: V = local\na:\n\t@echo $(V)\nb:\n\t@echo $(V)\n' > Makefile
make
#### make-chain
echo seed > x.src
printf '%%.mid: %%.src\n\tcp $< $@\n%%.end: %%.mid\n\tcp $< $@\nall: x.end\n\t@cat x.end\n.DEFAULT_GOAL := all\n' > Makefile
make -s
#### make-clean-phony
printf 'clean:\n\trm -f junk\n.PHONY: clean\n' > Makefile
: > junk; : > clean; make clean; ls
#### make-shell-lines
cat > Makefile <<'END'
all:
	@for i in 1 2; do \
	  echo item $$i; \
	done
	@cd /; pwd
	@pwd | sed 's|.*|same shell per line only|'
END
make
#### make-recursive-flags
mkdir sub
printf 'V = sub\nall:\n\t@echo $(V) $(W)\n' > sub/Makefile
printf 'all:\n\t@$(MAKE) --no-print-directory -C sub\n' > Makefile
make --no-print-directory; make --no-print-directory V=cli 'W=two words'
make --no-print-directory -s V=x; MAKEFLAGS= make --no-print-directory
#### make-what-if
echo x > in
printf 'out: in\n\t@echo build; touch out\n' > Makefile
make; make; make -W in; make -n -W in
#### make-pattern-chain
printf 'all: x.c y.c\n\tcat x.c y.c\n%%.b: %%.a\n\t(cat $<; echo b) > $@\n%%.c: %%.b\n\t(cat $<; echo c) > $@\n%%: %%.gen\n\tcp $< $@\n.PRECIOUS: %%.b %%.a\n' > Makefile
echo one > x.a; echo two > y.a; echo three > plain.gen
make; make plain; cat plain
rm x.a x.b x.c
make x.c 2>/dev/null; echo "status $?"
#### make-makefile-list
mkdir mk
echo 'HERE := $(lastword $(MAKEFILE_LIST))' > mk/part.mk
printf 'include mk/part.mk\nall:\n\t@echo $(HERE) $(dir $(HERE)) $(words $(MAKEFILE_LIST)) $(firstword $(MAKEFILE_LIST))\n' > Makefile
make
make -f Makefile
#### make-goals
printf 'ifeq ($(filter b install,$(MAKECMDGOALS)),)\nX := yes\nelse\nX := no\nendif\na b c:\n\t@echo $@ $(X) "[$(MAKECMDGOALS)]"\n' > Makefile
make; make a c; make c V=1 b
#### make-force
printf 'all: out hdr.o\nout: FORCE\n\t@echo build; touch out\nFORCE:\nhdr.o: gone.h\n\t@echo hdr; touch hdr.o\ngone.h:\n' > Makefile; make; make
#### make-force-nested
printf 'all: a\na: b\n\t@echo a; touch a\nb: FORCE\n\t@echo b; touch b\nFORCE: ;\n' > Makefile; make; make
#### make-dep-file
printf 'all: m.o\nm.o: m.c\n\t@echo cc; touch m.o\n-include m.d\n' > Makefile; printf 'm.o: m.c gone.h \\\n here.h\ngone.h:\nhere.h:\n' > m.d; : > m.c; : > here.h; make; make
#### make-e
printf 'B = file\nC := file\nD ?= file\nall:\n\t@echo $(B) $(C) $(D)\n' > Makefile; B=e C=e D=e make; B=e C=e D=e make -e; B=e make -e B=cli
#### make-e-recursive
printf 'B = file\nall:\n\t@$(MAKE) -s -f s.mk\n' > Makefile; printf 'B = sub\nall:\n\t@echo $(B)\n' > s.mk; B=e make -s; B=e make -s -e; make -s B=c
#### make-delete-on-error
printf 'x: in\n\techo half > x; false\n.DELETE_ON_ERROR:\n' > Makefile; echo 1 > in
make 2>/dev/null; echo $?; ls
echo old > x; touch -d @1000 x; printf 'x: in\n\tfalse\n.DELETE_ON_ERROR:\n' > Makefile
make 2>/dev/null; echo $?; cat x
printf 'x: in\n\techo half > x; false\n' > Makefile; make 2>/dev/null; echo $?; cat x
#### make-double-colon
printf 'all:: a ; @echo one $^\na:; @echo a\n' > Makefile; make
#### make-no-recipe-targets
printf 'a b: s\n\t@echo $@ $<\n%%.o: %%.c\n\t@echo cc $< $* $^\ns:\nz.o: h\nh:\nall: z.o a\n.PHONY: all\n' > Makefile; : > z.c; make all; make b
