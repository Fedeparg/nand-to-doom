# NHDL language reference (v1)

NHDL is a small synchronous hardware description language. One implicit clock, two-valued logic, no inferred
latches, strict widths. A design is elaborated to a flat word-level netlist, lowered to 2-input NANDs,
D flip-flops and memory macros, and run by two simulators that must agree cycle by cycle.

Contents: [1 Tour](#1-tour) · [2 Lexical](#2-lexical-rules) · [3 Types](#3-types) · [4 Top-level items](#4-top-level-items) ·
[5 Modules](#5-modules) · [6 Logic blocks](#6-logic-blocks) · [7 Memories](#7-memories) · [8 Instances and bundles](#8-instances-and-bundles) ·
[9 Repetition](#9-repetition-and-conditional-hardware) · [10 Expressions](#10-expressions) · [11 match](#11-match) · [12 Functions](#12-functions) ·
[13 Static checks](#13-static-checks) · [14 Execution model](#14-execution-model) · [15 Names](#15-hierarchical-names) · [16 Grammar](#16-grammar) ·
[17 Worked examples](#17-worked-examples) · [18 Limits](#18-limits-and-advice)

## 1. Tour

```nhdl
module Counter<W: nat = 8>(
  in  en:    bit,
  in  load:  bit,
  in  value: bits<W>,
  out count: bits<W>,
  out wrap:  bit,
) {
  reg c: bits<W> = 0;            // "= 0" is the value loaded by reset

  logic {
    if load {
      c <- value;                // "<-" schedules a register's next value
    } else if en {
      c <- c + 1;                // not assigned on some path => the register holds
    }
  }

  count = c;                     // "=" drives a wire or output, combinationally
  wrap  = en && all(c);
}
```

- `=` is combinational, `<-` is clocked. There is nothing else that assigns.
- Reading a signal always gives its **settled value for this cycle**; reading a register always gives its **current** value.
- Widths never change silently. Integer literals take the width they need from context.

## 2. Lexical rules

- Source is UTF-8; identifiers are `[A-Za-z_][A-Za-z0-9_]*`, case-sensitive. White space is insignificant.
- Comments: `// to end of line` and `/* ... */` (not nested).
- Convention (not enforced): `CamelCase` for modules and types, `snake_case` for signals, `UPPER_CASE` for constants and parameters.
- Keywords: `as assert bit bits bundle const else enum file flip fn for if import in inst let logic match mem module nat out port reg rst static_assert struct type var wire`.
  They cannot be used as names (except as field names after `.`, which is also discouraged). The builtin functions of §10.6 are reserved too.
- Integers: `42`, `0x1F`, `0b1010`, with `_` separators anywhere after the first digit.
- **Sized** integers: suffix `u<width>`: `5u3`, `0xFFu8`, `0b101u3`. The value must fit.
- **Patterns** (only in `match` arms): binary and hexadecimal literals may use `?` as a don't-care digit: `0b??1`, `0x8????007`.
- Strings `"..."` appear only in `import`, `file`, `assert`, `static_assert`. Escapes: `\"`, `\\`, `\n`.
- `<-` is always one token; write `a < -b` with a space.

## 3. Types

| Type | Meaning | Width |
|---|---|---|
| `bit` | one bit; exactly the same type as `bits<1>`; also the type of conditions | 1 |
| `bits<N>` | unsigned bit vector, N ≥ 1, bit 0 least significant | N |
| `enum` name | named encodings, a distinct type | as declared |
| `struct` name | packed record, a distinct type | sum of the fields |
| `[T; N]` | array of N elements, N ≥ 1, element 0 in the least significant bits | N · width(T) |
| `nat` | compile-time integer (parameters, constants, loop variables). Never a signal | none |

- There is no signed type; signedness is in the operator (`sext`, `slt`, `sra` as `>>>`, `smul`).
- A **struct** packs its fields in declaration order, **first field in the most significant bits** (same order as `a ++ b ++ c`).
- Two types are equal if they are the same `bits` width, the same named type (with the same parameters), or arrays of equal element and length. `type` aliases are transparent.
- `e as T` reinterprets the bits of `e` as type `T`; widths must be equal. `raw(e)` reinterprets any value as plain `bits<width>`.
- Any data type may be used for signals, ports, registers, memory elements, struct fields and function parameters.

## 4. Top-level items

All files share **one global namespace**; order of declaration does not matter. Defining a name twice is an error.

```nhdl
import "types.nhdl";                       // relative to this file; each file is loaded once

const XLEN: nat = 32;                      // compile-time integer, adapts to any width it fits in
const RESET_PC: bits<32> = 0x1000;         // typed constant: has exactly that width
const PRIMES: [bits<8>; 4] = [2, 3, 5, 7]; // constant table; may be indexed by a signal

type Word = bits<XLEN>;                    // alias

enum State { Idle, Run, Done }             // width = clog2(number of variants), values 0, 1, 2
enum AluOp: bits<4> {                      // explicit width and encodings; no value = previous + 1
  Add = 0, Sub = 8, Sll = 1, Slt, Sltu, Xor, Srl, Sra = 13, Or = 6, And,
}

struct Decoded {
  op:  AluOp,
  rd:  bits<5>,
  imm: Word,
}

struct Pair<T: type, N: nat> { valid: bit, items: [T; N] }   // generic struct
type Pair8 = Pair<bits<8>, 2>;
```

`module`, `bundle` (§8) and `fn` (§12) are the other items. Enum variants are written `State.Idle`. Duplicate encodings are an error.

Parameters (`<...>` on modules, structs and bundles) are `NAME: nat` or `NAME: type`, each optionally with `= default`; a bare `NAME` means `NAME: nat`.
Arguments are positional or named: `Fifo<Word, 4>`, `Fifo<DEPTH: 4, T: Word>`. In a `<...>` argument, `<`, `>`, `<=`, `>=`, `<<` and `>>` must be inside parentheses.

## 5. Modules

```text
module Name<params>( ports ) { items }
```

**Ports**, comma-separated, trailing comma allowed:

| Form | Meaning |
|---|---|
| `in x: T` | input; read-only inside |
| `out y: T` | output; driven with `=` inside; may also be read inside |
| `out reg y: T = reset` | output that is a register; assigned with `<-` |
| `port p: B` / `port p: flip B` | a bundle of ports (§8) |

**Clock and reset are implicit.** Every module has the same single clock. `rst` (type `bit`) is a predefined, readable, global synchronous reset, active high.
It is an input of the top level only, and never appears in port lists.

**Items inside a module:**

```text
wire w: T;                 // a combinational signal, driven elsewhere in the module
wire w: T = expr;          // declared and driven
let  w = expr;             // same, type inferred (let w: T = expr; also allowed)
reg  r: T = const;         // register with a reset value
reg  r: T;                 // register that reset does not touch
mem  m: [T; N];            // memory (§7)
w = expr;                  // combinational drive (signal, field, element or constant slice)
r <- expr;                 // unconditional next-value assignment
logic { ... }              // block with if/match/for (§6)
inst u = Mod<args>(...);   // instance (§8)
a.p <> b.q;                // connect two bundles (§8)
for i in A..B { items }    // generate (§9)
if constant { items } else { items }   // conditional hardware (§9)
assert(cond, "message");   // simulation check, every clock edge while rst = 0
static_assert(cond, "message");        // elaboration-time check
```

Order of items does not matter: a signal may be used before its declaration. (Exception: `let` without a type and compile-time values inside `for`/`if`/`logic` bodies follow the text order.
At module level even an untyped `let` may be used before it is declared, provided its type does not depend on itself.)
A name can be declared only once per module; a `logic`-local, parameter or loop name may not repeat a name visible in the same module, but may hide a top-level item.

**Registers.** On each rising clock edge:

```text
if rst:  r := reset value          (registers with one)
else:    r := the value assigned with <- in this cycle, or its current value if none was
```

A register declared without a reset value ignores `rst` completely: it takes its assigned value even while `rst` is 1.
Reset values must be compile-time constants. Bits not assigned hold their value; `r.field <- x` or `r[7:0] <- x` update only those bits.
**Power-up:** every register is 0 (not its reset value) and every memory word is 0 unless initialised, so a testbench starts with one cycle of `rst = 1`.

## 6. Logic blocks

`logic { ... }` holds statements. The block describes hardware, evaluated as if statements ran top to bottom in zero time:

| Statement | Notes |
|---|---|
| `sig = expr;` | wires, outputs, instance inputs. **Last assignment wins** |
| `reg <- expr;` | registers. Last assignment wins |
| `m[addr] <- expr;` | memory write (§7) |
| `let x = expr;` | block-local name for a value |
| `var x: T = expr;` / `var x: T;` | block-local variable; assigned with `=` |
| `if c { } else if d { } else { }` | `c` must be `bit` |
| `match e { ... }` | §11 |
| `for i in A..B { }` | unrolled; bounds are compile-time |
| `assert(cond, "message");` | checked only on the paths that reach it |

**Signals versus variables.** This is the one rule to remember:

- Reading a **signal** (wire, output, instance port) gives its final settled value, *even inside the block that assigns it and before the assignment*.
  So `x = x + 1` is a combinational loop and is rejected.
- Reading a **variable** gives the most recently assigned value, as in software. Use `var` for running values in loops.

```nhdl
module PriorityEncoder<N: nat = 8>(in req: bits<N>, out index: bits<clog2(N)>, out found: bit) {
  logic {
    var idx: bits<clog2(N)> = 0;
    for i in 0..N {
      if req[N - 1 - i] { idx = N - 1 - i; }     // lowest set bit wins: it is assigned last
    }
    index = idx;
    found = any(req);
  }
}
```

**No latches.** A wire, output or instance input assigned in a block must be assigned on *every* path through it (bit by bit), otherwise elaboration fails and names the path.
The usual style is to write defaults first:

```text
logic {
  mem_valid = 0;  ctl = zero();            // defaults
  match state { State.Fetch => { mem_valid = 1; }  _ => {} }
}
```

**One driver.** Every bit of a signal or register is driven from exactly one place: one module-level assignment, one instance or `<>` connection, or one `logic` block
(which may assign it many times). Different bits, fields or elements of one signal may have different drivers. A memory is written from only one `logic` block.

**Assignable places.** `name`, then any mix of `.field`, `[index]`, `[hi:lo]`, `[base +: W]`. Indices may be signals inside `logic` (the block then owns the whole indexed vector, and the
unselected elements keep the value assigned so far, or hold, for registers). A write with an out-of-range index does nothing; of a part `[base +: W]` that is partly out of range, the bits inside are written. In module-level assignments indices must be compile-time.

## 7. Memories

```text
mem rf:  [bits<32>; 32];
mem ram: [Word; 1 << 20];
mem rom: [bits<32>; 1024] = file("boot.hex");      // path relative to this source file
mem tab: [bits<8>; 4] = [0x10, 0x20, 0x30, 0x40];  // constant initial contents
```

- **Asynchronous read:** `rf[addr]` anywhere in an expression; a combinational function of `addr` and the current contents. Any number of read ports.
- **Synchronous read:** register the result: `q <- ram[addr];`. `q` shows, in the next cycle, the word at this cycle's address. There is no separate construct.
- **Synchronous write:** `ram[addr] <- data;` in a `logic` block, under `if`/`match` as needed. Sub-word writes: `ram[a].field <- x;`, `ram[a][15:8] <- x;` (the part after the address must be compile-time constant).
- **Read during write returns the old contents**, always, for both kinds of read. New data is visible from the next cycle.
- **Several writes in one cycle** take effect in textual order: for the same address and bits, the last one wins.
- **Writes are suppressed while `rst` = 1.** Reset does not clear a memory.
- **Out of range** (N not a power of two, or an address wider than clog2(N) bits): reads give 0, writes do nothing. The address may have any width up to 64.
- `file` format: hexadecimal words separated by white space, `//` comments, `@hex` sets the current word index. Too many words is an error; missing words are 0.
- Memories of **4096 bits or more** become a memory macro in the gate netlist; smaller ones become flip-flops, decoders and multiplexers made of NANDs. Behaviour is identical.
- An array of registers (`reg tlb: [TlbEntry; 16] = zero();`) is always flip-flops, can be reset, and all its elements can be read in the same cycle. Use `mem` for large or address-ported storage.

## 8. Instances and bundles

```text
inst alu = Alu<32>(op: d.op, a: rs1, b: rs2);   // connect inputs by name
wire r: bits<32> = alu.result;                  // outputs are read with a dot
alu.b = other;                                  // inputs left out must be driven elsewhere
```

Each input must be driven exactly once: in the parentheses, by an assignment, or in a `logic` block. Outputs may be ignored. All widths are checked. Recursive instantiation is an error unless it ends through a compile-time `if`.

A **bundle** groups ports that travel together, with directions as seen by the *initiator*:

```nhdl
bundle MemPort<AW: nat = 32> {
  out valid: bit,
  out addr:  bits<AW>,
  out write: bit,
  out wdata: bits<32>,
  in  ready: bit,
  in  rdata: bits<32>,
}
module Master(in go: bit, out got: bits<32>, port bus: MemPort) {
  bus.valid = go;  bus.addr = 0x100;  bus.write = 0;  bus.wdata = 0;
  reg r: bits<32> = 0;
  logic { if bus.valid && bus.ready { r <- bus.rdata; } }
  got = r;
}
module Slave(port bus: flip MemPort) {           // flip reverses every direction
  bus.ready = 1;
  bus.rdata = bus.addr + 4;
}
module Soc(in go: bit, out got: bits<32>) {
  inst m = Master(go: go);
  inst s = Slave();
  m.bus <> s.bus;                                // connects every field
  got = m.got;
}
```

- `x <> y` joins two bundle ends of the same bundle type: two instance ports of opposite orientation, or an instance port and the enclosing module's own port of the same orientation (pass-through).
  Every field must have a source on one side and a sink on the other.
- `inst m = Master(go: go, bus: s.bus);` is shorthand for the same connection.
- Bundle fields are ordinary signals: `m.bus.valid` may be read, and sinks may be driven one by one instead of using `<>`.
- **Arrays of bundles**: `port c: [flip MemPort; 2]` or `port c: flip [MemPort; 2]` (same thing). `c[i]` needs a compile-time `i` (a loop variable is fine).
  To pick a client with a signal, first copy the field to an array: `for i in 0..2 { addrs[i] = c[i].addr; }` and use `addrs[grant]`.
- Bundles contain data fields only (no nested bundles). Use a `struct` for payloads that travel in one direction.

## 9. Repetition and conditional hardware

`for i in A..B { ... }` repeats its body for `i = A .. B-1` (no iterations if `A >= B`; `for i in A..=B` includes B). At module level the body may contain any module item, including
declarations and instances; each iteration has its own copy, invisible outside the loop. Communicate through arrays declared outside:

```nhdl
module FullAdder(in a: bit, in b: bit, in c: bit, out s: bit, out co: bit) {
  s  = a ^ b ^ c;
  co = (a & b) | (c & (a ^ b));
}
module RippleAdder<W: nat = 8>(in a: bits<W>, in b: bits<W>, out s: bits<W>, out carry: bit) {
  wire c: bits<W + 1>;
  c[0] = 0;
  for i in 0..W {
    inst fa = FullAdder(a: a[i], b: b[i], c: c[i]);
    s[i] = fa.s;
    c[i + 1] = fa.co;
  }
  carry = c[W];
}
```

Testbenches and waveforms call the `r` of iteration 3 `r[3]`. If another scope of the module declares a signal or memory that ends up with the same name, that one is called `r[3]'2`, the next `r[3]'3`.

`if` at module level needs a compile-time condition (built from `nat` values only). Names declared inside its branches are local to them. Inside `logic` and expressions, when the condition is compile-time, **only the selected branch is checked and elaborated**,
so `if i > 0 { x = y[i - 1]; }` is fine in a loop. The same holds for a `match` on a `nat`.

## 10. Expressions

### 10.1 Precedence, loosest to tightest

| Operators | Operands | Result |
|---|---|---|
| `\|\|` | `bit` | `bit` |
| `&&` | `bit` | `bit` |
| `==` `!=` `<` `<=` `>` `>=` | equal types; order comparisons are **unsigned** and only on `bits` | `bit` (not chainable) |
| `\|` | same width `bits` | same |
| `^` | same width `bits` | same |
| `&` | same width `bits` | same |
| `++` | any types | concatenation, `bits<sum>`; **left operand is most significant** |
| `<<` `>>` `>>>` | left `bits<N>`, amount any width | `bits<N>` |
| `+` `-` | same width `bits` | same, wraps modulo 2^N |
| `*` `/` `%` | same width `bits` for `*`; `/` and `%` only on `nat` | same, low N bits |
| `as T` | equal widths | `T` |
| `!` `~` `-` (prefix) | `!`: `bit`; `~`, `-`: `bits` | same |
| `x[i]` `x[hi:lo]` `x[b +: W]` `x.f` `f(...)` | | |

A comparison of two `nat` values is a compile-time condition. It can stand for a `bit` value, but not be an index or a shift operand, not even after `!`, `&&` or `||` (error).

All binary operators associate to the left. Note that comparisons bind *looser* than `& | ^` (unlike C): `a & m == v` means `(a & m) == v`.

### 10.2 Width rules

1. Operands of `+ - * & | ^ == < ...` must have the same width. Nothing is extended or truncated implicitly, including in assignments, ports and function arguments.
2. An unsized integer (a literal, a `nat` constant, parameter or loop variable, or arithmetic on them) takes the type required by its context: the other operand, the assigned signal, the port, etc.
   It must fit: `0 ≤ v < 2^N`, or `-2^(N-1) ≤ v < 0` (two's complement). It is an error if there is no context, e.g. `let x = 5;` as hardware needs `5u8`. (Such a `let` is a legal `nat`.)
3. `zext(x)`, `sext(x)`, `trunc(x)`, `zero()`, `ones()` without an explicit width also take it from context: `sum = zext(a) + zext(b);` widens to the width of `sum`; `pc + sext(imm12)` widens to the width of `pc`.
   Context passes inwards through `+ - * & | ^ ~ -`, the left side of shifts, `if`, `match`, struct and array literals and parentheses. It does not pass through `++`, comparisons (which use the other operand), slices or `raw`.
4. In an operand of `++`, a binary literal without suffix has exactly as many bits as digits written: `imm[31:12] ++ 0b000`. Decimal and hexadecimal ones need a suffix there: `0x0u12`.
5. Conditions, `&&`, `||`, `!` need exactly one bit: write `x != 0` or `any(x)`.
6. `nat` arithmetic is signed 128-bit; overflow is an error. `/` truncates towards zero.

### 10.3 Shifts

The amount is an unsigned value of any width. If it is ≥ N, `<<` and `>>` give 0, and `>>>` (arithmetic) gives N copies of the sign bit. RISC-V shifts are `a << b[4:0]`.

### 10.4 Selection

- `x[i]`: bit `i` of a `bits` (type `bit`), element `i` of an array, or word `i` of a memory. `i` may be a signal of any width or a `nat`.
  A compile-time index out of range is an error; a run-time one reads as 0.
- `x[hi:lo]`: compile-time bounds, both inclusive, `hi ≥ lo`, gives `bits<hi-lo+1>`. Only on `bits` (use `raw(s)[..]` for others).
- `x[base +: W]`: W bits starting at bit `base`; W compile-time, `base` may be a signal. Bits beyond the end read as 0.
- `s.f`: struct field.

### 10.5 Literals of structured types

- `Decoded(op: AluOp.Add, rd: 0, imm: 4)`: all fields required, any order. `Decoded(rd: 3, ..old)` takes the rest from `old`. For a generic struct use a `type` alias as the name.
- `[a, b, c]`: array, element 0 first. `[x; N]`: N copies.
- `zero()` is all-zero bits of any type.

### 10.6 Builtin functions

| Function | Result |
|---|---|
| `zext(x, N)`, `sext(x, N)` | extend `bits` to N ≥ width with zeros / copies of the top bit; N omitted: from context |
| `trunc(x, N)` | low N ≤ width bits; N omitted: from context |
| `rep(x, N)` | N copies of x concatenated |
| `raw(x)` | the bits of any value as `bits<width>` |
| `any(x)` `all(x)` `parity(x)` | OR / AND / XOR of all bits, `bit` |
| `slt(a,b)` `sle(a,b)` `sgt(a,b)` `sge(a,b)` | signed comparison, same widths, `bit` |
| `umul(a,b)` `smul(a,b)` | full product, `bits<width(a)+width(b)>`, unsigned / signed; operand widths may differ |
| `reverse(x)` | bit order reversed |
| `zero()` `ones()` | all zeros / ones, type from context |
| `clog2(n)` | `nat`: bits needed to number n things: smallest k ≥ 1 with 2^k ≥ n |
| `min(a,b)` `max(a,b)` | on `nat` |
| `width(x)` | `nat`: width of an expression or a type |

There is no division hardware: write a sequential divider (§17 has a multiplier in that style in `rtl/examples/muldiv.nhdl`).

### 10.7 `if` and blocks as expressions

`if c { a } else { b }` is an expression (`else` mandatory; `else if` allowed). Each branch is a block: optional `let`, `var`, assignments to its own variables, `if`/`match`/`for` statements, then a final expression without `;`:

```text
wire y: bits<32> = if sel { a } else { b };
wire z: bits<32> = if neg { let t = ~x; t + 1 } else { x };
```

At the start of a statement, `if` and `match` are always statements unless they are the last thing in a value block.

## 11. `match`

```text
match insn[6:0] {
  0b0110111            => { ... }          // statement arms are blocks
  0b0010111 | OP_JAL   => { ... }          // alternatives; names must be constants
  0b11000?1            => { ... }          // don't-care bits
  _                    => {}
}
wire t: AluOp = match (funct3, alt) {      // tuple scrutinee, expression arms end with ","
  (0b000, 0) => AluOp.Add,
  (0b000, 1) => AluOp.Sub,
  (0b101, _) => if alt { AluOp.Sra } else { AluOp.Srl },
  _          => AluOp.And,
};
```

- **Patterns**: `_`; an integer, sized integer or `nat` constant that fits; a typed constant of the same type; `Enum.Variant`; `lo..=hi` (unsigned range on `bits`); a literal with `?`; alternatives `p | q`; and, for a tuple scrutinee, `(p, q, ...)` with one pattern per element.
- A pattern with `?` must have exactly the width of the value: one digit per bit in binary; in hexadecimal four bits per digit, rounded up (a leading digit may then only use the bits that exist).
- There are no binding patterns: a plain name must be a constant, otherwise it is an error.
- **First matching arm wins**; overlaps are allowed. An arm that can never match is an error.
- **Must be exhaustive**, in statements too: cover every value or end with `_`. For enums, covering every variant suffices; if the value then holds an encoding with no variant, the **last arm** is taken.
- An arm body is a block `{ ... }` or, in expression matches, an expression. Commas after arms are optional after `}` and required otherwise.

## 12. Functions

```nhdl
fn imm_i(insn: bits<32>) -> bits<32> { sext(insn[31:20]) }

fn onehot_index<N>(x: bits<N>) -> bits<clog2(N)> {
  var r: bits<clog2(N)> = 0;
  for i in 0..N { if x[i] { r = r | i; } }
  r
}
```

Pure combinational helpers, expanded at each call. The body is a value block. They see only their parameters and top-level items. Parameters `<N>`/`<T: type>` are **inferred from argument types** and cannot be given explicitly;
an argument whose type is just being inferred needs a width of its own. Parameters and results may be `nat` (then the argument must be compile-time). Recursion is allowed only if it ends at compile time.

## 13. Static checks

All reported as `file:line:col: error: message`, with a source excerpt and notes; several errors per run.

- Width or type mismatch; literal does not fit; missing width context; bad index, slice or cast.
- Unknown, duplicate or misused names; missing/unknown ports, parameters, fields.
- Undriven wire, output or instance input (any bit); a bit with two drivers; assignment to an input; `=` on a register or `<-` on a wire.
- Incomplete assignment in a `logic` block (would be a latch); reading an unassigned `var`.
- Non-exhaustive `match`; unreachable arm; duplicate enum encodings.
- Combinational loop, over the whole flattened design (through instances, functions and asynchronous memory reads), printing the signals on the cycle.
- Failed `static_assert`.
- Warning: a register that is never assigned.

**Loop granularity.** Dependencies are tracked per separately driven part: fields, constant slices and elements of a signal that are assigned separately are independent (so ripple chains and mixed-direction structs are fine),
but within one word-level operation every result bit depends on every operand bit. Bundle fields are always independent signals.

Checking happens at elaboration, with concrete parameter values: `nhdl check` elaborates the given top, or else every module that has defaults for all its parameters.
A module that is never elaborated is only checked for syntax.

## 14. Execution model

Two-valued (0/1); there is no X or Z. For each clock cycle:

1. Inputs are set. All combinational values settle (a unique result, since there are no loops).
2. Testbenches observe outputs, `assert`s are evaluated (when `rst` = 0).
3. Rising edge: all registers load and all memory writes happen, simultaneously, from the settled values.

## 15. Hierarchical names

Used by testbenches, `nhdl sim` scripts and waveforms. Names are relative to the top module, which has no prefix:

| Thing | Name |
|---|---|
| signal, register, module-level `let` of the top | `pc` |
| inside instances | `core.alu.result` |
| ports of an instance | `core.alu.a` |
| bundle field | `core.bus.valid`; of a bundle array: `arb.c[1].valid` |
| declared inside a module-level `for` | `name[i]`, nested loops `name[i][j]`: `way[2].tag_ram`, `fa[7].s` |
| a name already taken by another scope of the same module (§9) | `name'2`, `name'3` |
| part of a signal | `core.d.rd` (field), `regs[3]` (element or bit), `pc[31:12]` |
| memory / memory word | `core.rf` / `core.rf[5]` |
| the reset input | `rst` |

`logic`-local `let`/`var` and names inside functions are not visible.

## 16. Grammar

```text
file      = { import | const | typedef | enum | struct | bundle | module | fn }
import    = "import" STRING ";"
const     = "const" ID ":" type "=" expr ";"
typedef   = "type" ID "=" type ";"
enum      = "enum" ID [":" type] "{" ID ["=" expr] {"," ID ["=" expr]} [","] "}"
struct    = "struct" ID [params] "{" ID ":" type {"," ...} [","] "}"
bundle    = "bundle" ID [params] "{" ("in"|"out") ID ":" type {"," ...} [","] "}"
module    = "module" ID [params] "(" [port {"," port} [","]] ")" "{" {item} "}"
fn        = "fn" ID [params] "(" [ID ":" type {"," ...}] ")" "->" type valueblock
params    = "<" ID [":" ("nat"|"type")] ["=" arg] {"," ...} ">"
args      = "<" [ID ":"] arg {"," ...} ">"            arg = type | expr without bare comparison/shift
port      = "in" ID ":" type | "out" ["reg"] ID ":" type ["=" expr] | "port" ID ":" ["flip"] btype
btype     = ID [args] | "[" ["flip"] btype ";" expr "]"
type      = "bit" | "bits" "<" expr ">" | "nat" | ID [args] | "[" type ";" expr "]"

item      = "wire" ID ":" type ["=" expr] ";" | "let" ID [":" type] "=" expr ";"
          | "reg" ID ":" type ["=" expr] ";" | "mem" ID ":" type ["=" (expr | "file" "(" STRING ")")] ";"
          | "inst" ID "=" ID [args] "(" [ID ":" expr {"," ...}] ")" ";"
          | place "=" expr ";" | place "<-" expr ";" | place "<>" place ";"
          | "logic" block | "for" ID "in" expr (".."|"..=") expr "{" {item} "}"
          | "if" expr "{" {item} "}" ["else" (ifitem | "{" {item} "}")]
          | ("assert"|"static_assert") "(" expr "," STRING ")" ";"
block     = "{" {stmt} "}"
stmt      = "let" ... | "var" ID ":" type ["=" expr] ";" | place ("="|"<-") expr ";"
          | "if" expr block ["else" (if | block)] | "match" scrut "{" {pat "=>" block [","]} "}"
          | "for" ID "in" expr (".."|"..=") expr block | assert | static_assert
valueblock= "{" {stmt} expr "}"
place     = ID { "." ID | "[" expr "]" | "[" expr ":" expr "]" | "[" expr "+:" expr "]" }
scrut     = expr | "(" expr "," expr {"," expr} ")"
pat       = alt {"|" alt}      alt = "_" | value ["..=" value] | "(" pat {"," pat} ")"
value     = INT | PATTERN | ["-"] INT | ID | ID "." ID
primary   = INT | ID | "rst" | ID "." ID | ID "(" [call-args] ")" | "(" expr ")"
          | "[" expr {"," expr} "]" | "[" expr ";" expr "]"
          | "if" expr valueblock "else" (if | valueblock) | "match" scrut "{" {pat "=>" (expr | valueblock) ","} "}"
```

## 17. Worked examples

These and larger ones are in `rtl/examples/` and run in the test suite.

### 17.1 ALU

```nhdl
enum AluOp: bits<4> { Add = 0, Sll, Slt, Sltu, Xor, Srl, Or, And, Sub, Sra = 13 }

module Alu(in op: AluOp, in a: bits<32>, in b: bits<32>, out y: bits<32>, out is_zero: bit) {
  let sh = b[4:0];
  y = match op {
    AluOp.Add  => a + b,
    AluOp.Sub  => a - b,
    AluOp.Sll  => a << sh,
    AluOp.Slt  => zext(slt(a, b)),
    AluOp.Sltu => zext(a < b),
    AluOp.Xor  => a ^ b,
    AluOp.Srl  => a >> sh,
    AluOp.Sra  => a >>> sh,
    AluOp.Or   => a | b,
    AluOp.And  => a & b,
  };
  is_zero = y == 0;
}
```

### 17.2 Register file: two asynchronous read ports, one synchronous write port

```nhdl
module RegFile(
  in ra1: bits<5>, in ra2: bits<5>, out rd1: bits<32>, out rd2: bits<32>,
  in we: bit, in wa: bits<5>, in wd: bits<32>,
) {
  mem x: [bits<32>; 32];
  rd1 = if ra1 == 0 { 0 } else { x[ra1] };
  rd2 = if ra2 == 0 { 0 } else { x[ra2] };
  logic { if we { x[wa] <- wd; } }
}
```

### 17.3 Finite state machine

```nhdl
enum Light { Red, Green, Yellow }

module TrafficLight(in tick: bit, in car: bit, out light: Light, out walk: bit) {
  reg state: Light = Light.Red;
  reg timer: bits<4> = 0;

  logic {
    walk = 0;                                   // default
    if tick { timer <- timer + 1; }
    match state {
      Light.Red => {
        walk = 1;
        if tick && car && timer >= 5 { state <- Light.Green; timer <- 0; }
      }
      Light.Green  => { if tick && timer == 9 { state <- Light.Yellow; timer <- 0; } }
      Light.Yellow => { if tick && timer == 2 { state <- Light.Red; timer <- 0; } }
    }
  }
  light = state;
}
```

### 17.4 Synchronous RAM with byte enables

```nhdl
module SyncRam<WORDS: nat = 1024>(
  in en: bit, in be: bits<4>, in addr: bits<clog2(WORDS)>, in wdata: bits<32>, out reg rdata: bits<32>,
) {
  mem ram: [bits<32>; WORDS];
  logic {
    if en {
      rdata <- ram[addr];                        // old contents if written in the same cycle
      for i in 0..4 {
        if be[i] { ram[addr][8 * i +: 8] <- wdata[8 * i +: 8]; }
      }
    }
  }
}
```

### 17.5 Valid/ready handshake: a FIFO generic in its payload

```nhdl
bundle Stream<T: type> { out valid: bit, out data: T, in ready: bit }

module Fifo<T: type = bits<8>, DEPTH: nat = 4>(port enq: flip Stream<T>, port deq: Stream<T>) {
  static_assert(1 << clog2(DEPTH) == DEPTH, "DEPTH must be a power of two");
  mem slots: [T; DEPTH];
  reg head: bits<clog2(DEPTH) + 1> = 0;
  reg tail: bits<clog2(DEPTH) + 1> = 0;

  let used = tail - head;
  enq.ready = used != DEPTH;
  deq.valid = used != 0;
  deq.data  = slots[head[clog2(DEPTH) - 1:0]];

  logic {
    if enq.valid && enq.ready { slots[tail[clog2(DEPTH) - 1:0]] <- enq.data; tail <- tail + 1; }
    if deq.valid && deq.ready { head <- head + 1; }
    assert(used <= DEPTH, "FIFO overflow");
  }
}
```

### 17.6 A decoder with don't-care patterns

```nhdl
enum Fmt: bits<3> { R, I, S, B, U, J, Illegal }
struct Dec { fmt: Fmt, imm: bits<32>, writes_rd: bit, is_amo: bit }

fn decode(i: bits<32>) -> Dec {
  var d: Dec = zero();
  d.fmt = Fmt.Illegal;
  match i {
    0b???????_?????_?????_???_?????_0110111 => { d.fmt = Fmt.U; d.writes_rd = 1; d.imm = i[31:12] ++ 0x0u12; }
    0b???????_?????_?????_???_?????_1101111 => {
      d.fmt = Fmt.J; d.writes_rd = 1;
      d.imm = sext(i[31] ++ i[19:12] ++ i[20] ++ i[30:21] ++ 0b0);
    }
    0b???????_?????_?????_000_?????_1100111 |
    0b???????_?????_?????_???_?????_0000011 => { d.fmt = Fmt.I; d.writes_rd = 1; d.imm = sext(i[31:20]); }
    0b00010??_00000_?????_010_?????_0101111 => { d.fmt = Fmt.R; d.writes_rd = 1; d.is_amo = 1; }
    0b???????_?????_?????_0??_?????_0100011 => { d.fmt = Fmt.S; d.imm = sext(i[31:25] ++ i[11:7]); }
    _ => {}
  }
  d
}
module Decoder(in insn: bits<32>, out d: Dec) { d = decode(insn); }
```

## 18. Limits and advice

- Signals, structs and arrays can be up to 65 536 bits wide. **Arithmetic** (`+ - *`, prefix `-`, ordered comparisons, shifts by a signal, bit selection by a signal) works on operands of up to **64 bits**; `umul`/`smul` operands up to 64 bits each (result up to 128).
  Bitwise operators, `==`, `if`/`match`, slices, `++`, reductions and array indexing work at any width. Model cache lines as arrays of words: `line: [bits<32>; 8]`, `line[off]`.
- One clock, no gated clocks, no asynchronous reset, no tri-states, no `inout`.
- Speed in the `fast` simulator is proportional to word-level operations evaluated: prefer `mem` to register arrays, word operations to per-bit loops, and `match` to long `if` chains on the same value.
- Every named signal can be peeked, whether or not it feeds an output.
