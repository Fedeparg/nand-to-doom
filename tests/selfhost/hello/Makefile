# Built by our make, inside the machine.
OPT ?= -O2
all: table
table: main.o libtable.a
	ncc -o $@ main.o libtable.a -L/usr/lib -lm
libtable.a: table.o
	nar rcs $@ $^
%.o: %.c table.h
	ncc $(OPT) -c -o $@ $<
