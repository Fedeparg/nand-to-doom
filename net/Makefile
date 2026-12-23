# n2net, our TCP/IP stack. The library is built by whoever embeds it (the kernel
# compiles SRCS itself); here are the host tests.
#   all        libn2net.a for the host, the test programs and the TAP host
#   check      quick suite + short random and fuzz runs, with ASan and UBSan (< 2 min)
#   test       full suite, long random and fuzz runs
#   bench      transfer times against loss and round trip, for before/after tables
#   check-tap  the Linux kernel's stack as judge, in a container with NET_ADMIN and
#              no other network (tools/dk cannot grant that); part of test
# Long runs are the caller's to wrap in tools/heavy.
TOP := ..
OUT ?= $(TOP)/build/net
CC := $(if $(filter default,$(origin CC)),gcc,$(CC))
WARN := -std=c99 -pedantic -Wall -Wextra -Werror
CFLAGS ?= -O2 -g
SAN := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
SRCS := core.c arp.c ip.c udp.c tcp.c sock.c dhcp.c dns.c
HDRS := n2net.h n2net_port.h n2net_int.h
.PHONY: all check test bench check-tap clean

all: $(OUT)/libn2net.a $(OUT)/test $(OUT)/fuzz $(OUT)/tap

$(OUT):
	mkdir -p $@
$(OUT)/%.o: %.c $(HDRS) | $(OUT)
	$(CC) $(WARN) $(CFLAGS) -c $< -o $@
$(OUT)/libn2net.a: $(SRCS:%.c=$(OUT)/%.o)
	rm -f $@
	ar rcs $@ $^
$(OUT)/san_%.o: %.c $(HDRS) | $(OUT)
	$(CC) $(WARN) $(SAN) -c $< -o $@
$(OUT)/san_%.o: test/%.c test/sim.h $(HDRS) | $(OUT)
	$(CC) $(WARN) $(SAN) -c $< -o $@
SANLIB := $(SRCS:%.c=$(OUT)/san_%.o)
$(OUT)/test $(OUT)/fuzz: $(OUT)/%: $(OUT)/san_%.o $(OUT)/san_sim.o $(SANLIB)
	$(CC) $(SAN) $^ -o $@
$(OUT)/tap: $(OUT)/san_tap.o $(SANLIB)
	$(CC) $(SAN) $^ -o $@
.SECONDARY:

check: all
	$(OUT)/test quick
	$(OUT)/test random 1 100
	$(OUT)/fuzz 1 200000
	python3 -I test/child.py
test: all
	$(OUT)/test
	$(OUT)/test random 2 2000
	$(OUT)/fuzz 2 5000000
	python3 -I test/child.py
	$(MAKE) check-tap
bench: $(OUT)/test
	$(OUT)/test bench
# Built inside the image, whose libc and sanitizer libraries differ from the host's.
check-tap:
	$(TOP)/tools/dk make -C $(CURDIR) OUT=$(abspath $(OUT))/image $(abspath $(OUT))/image/tap
	test/tap_docker python3 $(CURDIR)/test/interop.py $(abspath $(OUT))/image/tap
clean:
	rm -rf $(OUT)
