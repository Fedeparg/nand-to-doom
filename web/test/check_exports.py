"""check_exports.py MODULE.wasm WASM.md: the module exports every n2d_* function in the contract."""
import re
import sys


def leb(b, i):
    value = shift = 0
    while True:
        value |= (b[i] & 0x7F) << shift
        shift += 7
        i += 1
        if b[i - 1] < 0x80:
            return value, i


def sections(b):
    assert b[:8] == b"\0asm\1\0\0\0", "not a wasm module"
    i = 8
    while i < len(b):
        kind = b[i]
        size, start = leb(b, i + 1)
        yield kind, b[start : start + size]
        i = start + size


def exports(body):
    count, i = leb(body, 0)
    for _ in range(count):
        n, i = leb(body, i)
        name, kind = body[i : i + n].decode(), body[i + n]
        _, i = leb(body, i + n + 1)
        yield name, kind


module, contract = sys.argv[1:]
found = dict(sections(open(module, "rb").read()))
have = {name for name, kind in exports(found[7]) if kind == 0}
want = set(re.findall(r"\bn2d_\w+(?=\()", open(contract).read().split("```")[1]))
missing = sorted(want - have)
imports = leb(found[2], 0)[0] if 2 in found else 0
if missing or imports:
    sys.exit(f"missing exports: {missing}; imports: {imports}")
print(f"wasm: {len(want)} contract functions exported, no imports; extra: {sorted(have - want)}")
