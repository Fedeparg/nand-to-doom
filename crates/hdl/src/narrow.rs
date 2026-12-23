//! First step of the fast simulator's compiler: rewrites the word-level graph so that every value fits
//! in 64 bits, and turns `match`-like multiplexer chains into table lookups.
//!
//! Two kinds of node may stay wide, and are then only used through `Slice`: memory reads and full products.

use crate::ir::{Graph, Node, Op};

/// All operands of `n` that are nodes.
pub fn children(g: &Graph, n: Node) -> Vec<Node> {
    let mut v = vec![];
    g.op(n).children(|c| v.push(c));
    v
}

/// Marks everything reachable from `roots`. Operands always have smaller indices than their users.
pub fn reachable(g: &Graph, roots: impl IntoIterator<Item = Node>) -> Vec<bool> {
    let mut live = vec![false; g.len()];
    for r in roots {
        live[r as usize] = true;
    }
    for n in (0..g.len()).rev() {
        if live[n] {
            g.op(n as Node).children(|c| live[c as usize] = true);
        }
    }
    live
}

/// Bits `lo..lo+w` (w ≤ 64) of a value given as 64-bit limbs.
fn range(g: &mut Graph, limbs: &[Node], lo: u32, w: u32) -> Node {
    let mut parts = vec![];
    let (mut at, end) = (lo, lo + w);
    while at < end {
        let (l, o) = ((at / 64) as usize, at % 64);
        let n = (64 - o).min(end - at);
        parts.push(g.slice(limbs[l], o, n));
        at += n;
    }
    g.concat(&parts)
}

/// Returns the new graph and the limbs of every live node of `src`.
pub fn narrow(src: &Graph, live: &[bool]) -> (Graph, Vec<Vec<Node>>) {
    let mut g = Graph::default();
    let mut m: Vec<Vec<Node>> = vec![vec![]; src.len()];
    for n in 0..src.len() {
        if !live[n] {
            continue;
        }
        let w = src.width(n as Node);
        let op = src.op(n as Node);
        let widths: Vec<u32> = (0..w).step_by(64).map(|lo| (w - lo).min(64)).collect();
        let wide_args = children(src, n as Node).iter().any(|&c| src.width(c) > 64);
        let limbs = if w <= 64 && !wide_args {
            vec![g.copy(src, n as Node, |x| m[x as usize][0])]
        } else {
            let a = |i: Node| m[i as usize].clone();
            // Applies `f` to corresponding limbs.
            let zip = |g: &mut Graph, x: Node, y: Node, f: fn(&mut Graph, Node, Node) -> Node| -> Vec<Node> {
                m[x as usize].iter().zip(&m[y as usize]).map(|(&p, &q)| f(g, p, q)).collect()
            };
            match op {
                Op::Const(c) => {
                    let b = &src.consts[*c as usize];
                    widths.iter().enumerate().map(|(i, &k)| g.constant(b.slice(i as u32 * 64, k))).collect()
                }
                Op::MemRead(..) | Op::UMul(..) | Op::SMul(..) => {
                    let wide = g.copy(src, n as Node, |x| m[x as usize][0]);
                    widths.iter().enumerate().map(|(i, &k)| g.slice(wide, i as u32 * 64, k)).collect()
                }
                Op::Not(x) => a(*x).into_iter().map(|x| g.not(x)).collect(),
                Op::And(x, y) => zip(&mut g, *x, *y, Graph::and),
                Op::Or(x, y) => zip(&mut g, *x, *y, Graph::or),
                Op::Xor(x, y) => zip(&mut g, *x, *y, Graph::xor),
                Op::Eq(x, y) => {
                    let one = g.lit(1, 1);
                    let v = zip(&mut g, *x, *y, Graph::eq);
                    vec![v.into_iter().fold(one, |p, q| g.and(p, q))]
                }
                Op::Mux(c, x, y) => {
                    let c = m[*c as usize][0];
                    m[*x as usize].iter().zip(&m[*y as usize]).map(|(&p, &q)| g.mux(c, p, q)).collect()
                }
                Op::Slice(x, lo) => {
                    let x = a(*x);
                    widths.iter().enumerate().map(|(i, &k)| range(&mut g, &x, lo + i as u32 * 64, k)).collect()
                }
                Op::Concat(parts) => {
                    // Cut the parts at limb boundaries.
                    let (mut out, mut cur, mut room) = (vec![], vec![], 64);
                    for &p in parts.iter() {
                        let (mut lo, pw) = (0, src.width(p));
                        while lo < pw {
                            let k = room.min(pw - lo);
                            cur.push(range(&mut g, &m[p as usize], lo, k));
                            lo += k;
                            room -= k;
                            if room == 0 {
                                out.push(g.concat(&cur));
                                cur.clear();
                                room = 64;
                            }
                        }
                    }
                    if !cur.is_empty() {
                        out.push(g.concat(&cur));
                    }
                    out
                }
                Op::Sext(x) => {
                    let mut v = a(*x);
                    let last = v.pop().unwrap_or(0);
                    let sign = g.slice(last, g.width(last) - 1, 1);
                    v.push(last);
                    widths
                        .iter()
                        .enumerate()
                        .map(|(i, &k)| match v.get(i) {
                            Some(&l) => g.sext(l, k),
                            None => g.sext(sign, k),
                        })
                        .collect()
                }
                Op::Parity(x) => {
                    let mut acc = g.lit(64, 0);
                    for l in a(*x) {
                        let l = g.zext(l, 64);
                        acc = g.xor(acc, l);
                    }
                    vec![g.parity(acc)]
                }
                Op::Select(i, e) => {
                    let i = m[*i as usize][0];
                    (0..widths.len())
                        .map(|l| {
                            let v: Vec<_> = e.iter().map(|x| m[*x as usize][l]).collect();
                            g.select(i, &v)
                        })
                        .collect()
                }
                _ => unreachable!("arithmetic is limited to 64 bits"),
            }
        };
        debug_assert_eq!(limbs.len(), widths.len().max(1));
        m[n] = limbs;
    }
    (g, m)
}

/// If `c` says "x is one of these constants", returns them.
fn as_case(g: &Graph, c: Node, max_w: u32) -> Option<(Node, Vec<u64>)> {
    match *g.op(c) {
        Op::Eq(x, k) => {
            let k = g.as_const(k)?;
            (g.width(x) <= max_w).then(|| (x, vec![k.low()]))
        }
        Op::Or(a, b) => {
            let (x, mut v) = as_case(g, a, max_w)?;
            let (y, w) = as_case(g, b, max_w)?;
            if x != y || v.len() + w.len() > 256 {
                return None;
            }
            v.extend(w);
            Some((x, v))
        }
        _ => None,
    }
}

/// Replaces chains `mux(x==k1, a, mux(x==k2, b, ...))` with `select(x, table)`.
/// Returns the new graph and the image of every node.
pub fn tabulate(src: &Graph, live: &[bool]) -> (Graph, Vec<Node>) {
    const MAX_W: u32 = 8;
    // A mux used only as the tail of a longer chain over the same value needs no table of its own.
    let mut uses = vec![0u32; src.len()];
    let mut tail_uses = vec![0u32; src.len()];
    for n in (0..src.len()).filter(|&n| live[n]) {
        src.op(n as Node).children(|c| uses[c as usize] += 1);
        if let Op::Mux(c, _, f) = *src.op(n as Node) {
            if let (Some((x, _)), Op::Mux(c2, ..)) = (as_case(src, c, MAX_W), src.op(f)) {
                if as_case(src, *c2, MAX_W).is_some_and(|y| y.0 == x) {
                    tail_uses[f as usize] += 1;
                }
            }
        }
    }
    let mut g = Graph::default();
    let mut m = vec![Node::MAX; src.len()];
    for n in 0..src.len() {
        if !live[n] {
            continue;
        }
        if let Op::Mux(c, ..) = *src.op(n as Node) {
            let inner = uses[n] > 0 && uses[n] == tail_uses[n];
            if let (false, Some((x, _))) = (inner, as_case(src, c, MAX_W)) {
                let mut table = vec![Node::MAX; 1 << src.width(x)];
                let (mut len, mut at) = (0, n as Node);
                while let Op::Mux(c, t, f) = *src.op(at) {
                    match as_case(src, c, MAX_W) {
                        Some((y, ks)) if y == x => {
                            for k in ks {
                                let e = &mut table[k as usize];
                                if *e == Node::MAX {
                                    *e = m[t as usize];
                                }
                            }
                        }
                        _ => break,
                    }
                    len += 1;
                    at = f;
                }
                if len >= 3 {
                    for e in &mut table {
                        if *e == Node::MAX {
                            *e = m[at as usize];
                        }
                    }
                    m[n] = g.select(m[x as usize], &table);
                    continue;
                }
            }
        }
        m[n] = g.copy(src, n as Node, |x| m[x as usize]);
    }
    (g, m)
}
