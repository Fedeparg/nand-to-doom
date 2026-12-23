# Heavy targets: the caller wraps these in `tools/heavy timeout N make ...`.
.PHONY: all check test
all:
	cargo build --release -p n2d-hdl
check test:
	cargo test --release -p n2d-hdl -q
