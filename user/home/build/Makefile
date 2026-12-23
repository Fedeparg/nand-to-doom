# A tiny build with make: `make`, then `make clean`.
PARTS := head body tail
TXT := $(PARTS:%=%.txt)

.PHONY: all clean
all: page
	@cat page

%.txt: %.in
	sed 's/^/| /' $< > $@

page: $(TXT)
	cat $^ > $@

clean:
	rm -f head.txt body.txt tail.txt page
