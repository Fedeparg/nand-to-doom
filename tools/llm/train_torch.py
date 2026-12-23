#!/usr/bin/env python3
"""GPU trainer of the language model (docs/LLM.md §4b): the model of tools/llm/train.c
and tools/llm/model.h written again with PyTorch tensors, for the NAS GPU (DECISIONS.md
#21). PyTorch is only a training tool here, like GCC is a crutch: the C trainer stays
the reference, and `--fixture` writes a batch with PyTorch's loss and gradient that
`train -fixture` (C, float64) must reproduce (tests/llm/run).

  train_torch.py --run DIR --data train.tok --valid valid.tok --vocab vocab.bin \\
      [--V 2048 --d 128 --L 6 --H 4 --F 384 --T 256] [--B 64 --steps N --warmup N \\
      --lr X --wd X --seed N] [--hours H]
      trains (or resumes from DIR/ckpt.pt), logs DIR/log.csv, writes DIR/model.f16
  train_torch.py --export DIR --vocab vocab.bin      DIR/ckpt.pt -> DIR/model.f16
  train_torch.py --fixture OUT                       float64 reference batch (CPU)

Model (no biases): x = emb[tok] + pos[t]; per layer x += Wo·attn(RMSNorm(x)·g1),
x += W2·(silu(W1·n) * (W3·n)) with n = RMSNorm(x)·g2; logits = emb·(RMSNorm(x)·gf).
RMSNorm(x) = x / sqrt(mean(x²) + 1e-5). Causal softmax attention, scale 1/sqrt(d/H).
Same AdamW (β 0.9/0.95, ε 1e-8, decoupled decay on matrices and the embedding),
clipping (norm 1), warmup + cosine schedule (to 10 %) and story-aligned batches as
the C trainer. Matrix products in bfloat16 under autocast, parameters and optimiser
in float32; deterministic algorithms on."""
import argparse
import csv
import math
import os
import struct
import sys
import time

import numpy as np
import torch
import torch.nn.functional as F

EOT = 256


def layout(V, d, L, H, F_, T):
    """(name, shape) of every parameter, in the order of model.h."""
    out = [("emb", (V, d)), ("pos", (T, d))]
    for l in range(L):
        out += [(f"g1.{l}", (d,)), (f"wq.{l}", (d, d)), (f"wk.{l}", (d, d)), (f"wv.{l}", (d, d)),
                (f"wo.{l}", (d, d)), (f"g2.{l}", (d,)), (f"w1.{l}", (F_, d)), (f"w3.{l}", (F_, d)),
                (f"w2.{l}", (d, F_))]
    return out + [("gf", (d,))]


def init_params(cfg, gen, std=0.02, dtype=torch.float32):
    P = {}
    for name, shape in layout(*cfg):
        if name[:2] in ("g1", "g2", "gf"):
            P[name] = torch.ones(shape, dtype=dtype)
        else:
            w = torch.randn(shape, generator=gen, dtype=dtype) * std
            if name[:2] in ("wo", "w2"):
                w /= math.sqrt(2 * cfg[2])
            P[name] = w
    return P


def rmsnorm(x, g):
    return x * torch.rsqrt((x * x).mean(-1, keepdim=True) + 1e-5) * g


def forward(P, cfg, idx):
    V, d, L, H, F_, T = cfg
    B, t = idx.shape
    hd = d // H
    x = P["emb"][idx] + P["pos"][:t]
    for l in range(L):
        n = rmsnorm(x, P[f"g1.{l}"])
        q = (n @ P[f"wq.{l}"].t()).view(B, t, H, hd).transpose(1, 2)
        k = (n @ P[f"wk.{l}"].t()).view(B, t, H, hd).transpose(1, 2)
        v = (n @ P[f"wv.{l}"].t()).view(B, t, H, hd).transpose(1, 2)
        a = F.scaled_dot_product_attention(q, k, v, is_causal=True)  # scale 1/sqrt(hd)
        x = x + a.transpose(1, 2).reshape(B, t, d) @ P[f"wo.{l}"].t()
        n = rmsnorm(x, P[f"g2.{l}"])
        x = x + (F.silu(n @ P[f"w1.{l}"].t()) * (n @ P[f"w3.{l}"].t())) @ P[f"w2.{l}"].t()
    return rmsnorm(x, P["gf"]) @ P["emb"].t()


def loss_of(P, cfg, seqs):
    logits = forward(P, cfg, seqs[:, :-1])
    if logits.dtype != torch.float64:
        logits = logits.float()
    return F.cross_entropy(logits.reshape(-1, cfg[0]), seqs[:, 1:].reshape(-1))


# ---------------------------------------------------------------- files

def load_tokens(path):
    with open(path, "rb") as f:
        hdr = f.read(12)
    if hdr[:8] != b"N2DTOK01":
        sys.exit(f"{path}: not a token file")
    n = struct.unpack("<I", hdr[8:12])[0]
    return np.fromfile(path, dtype="<u2", offset=12, count=n)


def load_vocab(path):
    raw = open(path, "rb").read()
    if raw[:8] != b"N2DBPE01":
        sys.exit(f"{path}: not a vocabulary")
    n = struct.unpack("<I", raw[8:12])[0]
    return n, raw[12:12 + 4 * n]


def write_f16(path, cfg, vocab_path, P):
    n_merges, merges = load_vocab(vocab_path)
    V, d, L, H, F_, T = cfg
    if n_merges != V - 257:
        sys.exit("the vocabulary does not match the model")
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"N2DLMF16" + struct.pack("<7I", V, d, L, H, F_, T, n_merges) + merges)
        for name, _ in layout(*cfg):
            P[name].detach().float().cpu().numpy().astype("<f2").tofile(f)
    os.replace(tmp, path)


# ---------------------------------------------------------------- fixture

def fixture(out):
    """A small model in float64 on the CPU: params, a batch, loss and gradient."""
    cfg = (300, 32, 2, 2, 48, 16)
    B = 3
    gen = torch.Generator().manual_seed(1234)
    P = init_params(cfg, gen, std=0.3, dtype=torch.float64)
    for name in P:
        if name[:2] in ("g1", "g2", "gf"):
            P[name] = 1 + 0.3 * torch.randn(P[name].shape, generator=gen, dtype=torch.float64)
        P[name].requires_grad_(True)
    seqs = torch.randint(0, cfg[0], (B, cfg[5] + 1), generator=gen)
    loss = loss_of(P, cfg, seqs)
    loss.backward()
    with open(out, "wb") as f:
        f.write(b"N2DFIX01" + struct.pack("<7I", *cfg, B))
        for name, _ in layout(*cfg):
            P[name].detach().numpy().astype("<f8").tofile(f)
        seqs.numpy().astype("<u2").tofile(f)
        f.write(struct.pack("<d", loss.item()))
        for name, _ in layout(*cfg):
            P[name].grad.numpy().astype("<f8").tofile(f)
    print(f"fixture: loss {loss.item():.12f}, written to {out}")


# ---------------------------------------------------------------- training

def lr_at(a, step):
    if step < a.warmup:
        return a.lr * (step + 1) / a.warmup
    frac = min(1.0, (step - a.warmup) / max(1, a.steps - a.warmup))
    return a.lr * (0.1 + 0.9 * 0.5 * (1 + math.cos(math.pi * frac)))


def story_starts(tok, T):
    s = np.nonzero(tok == EOT)[0]
    return s[s + T + 1 <= len(tok)]


def batch(tok, starts, rng, B, T, dev):
    pick = starts[rng.integers(0, len(starts), size=B)]
    idx = pick[:, None] + np.arange(T + 1)[None, :]
    return torch.from_numpy(tok[idx].astype(np.int64)).to(dev, non_blocking=True)


@torch.no_grad()
def evaluate(P, cfg, vtok, vstarts, n, dev):
    T = cfg[5]
    pick = vstarts[np.linspace(0, len(vstarts) - 1, n).astype(np.int64)]
    total = 0.0
    for i in range(0, n, 32):
        p = pick[i:i + 32]
        seqs = torch.from_numpy(vtok[p[:, None] + np.arange(T + 1)[None, :]].astype(np.int64)).to(dev)
        with torch.autocast("cuda", dtype=torch.bfloat16, enabled=dev == "cuda"):
            total += loss_of(P, cfg, seqs).item() * len(p)
    return total / n


def train(a):
    dev = "cuda" if torch.cuda.is_available() else "cpu"
    os.environ.setdefault("CUBLAS_WORKSPACE_CONFIG", ":4096:8")
    torch.use_deterministic_algorithms(True, warn_only=True)
    os.makedirs(a.run, exist_ok=True)
    ck = os.path.join(a.run, "ckpt.pt")
    cfg = (a.V, a.d, a.L, a.H, a.F, a.T)
    gen = torch.Generator().manual_seed(a.seed)
    P = {k: v.to(dev).requires_grad_(True) for k, v in init_params(cfg, gen).items()}
    decay = [P[n] for n, _ in layout(*cfg) if n == "emb" or n[:1] == "w"]
    other = [P[n] for n, _ in layout(*cfg) if not (n == "emb" or n[:1] == "w")]
    opt = torch.optim.AdamW([{"params": decay, "weight_decay": a.wd}, {"params": other, "weight_decay": 0.0}],
                            lr=a.lr, betas=(0.9, 0.95), eps=1e-8)
    step = 0
    rng = np.random.default_rng(a.seed)
    if os.path.exists(ck):
        s = torch.load(ck, map_location=dev, weights_only=False)
        if tuple(s["cfg"]) != cfg:
            sys.exit(f"{ck} holds another configuration: {s['cfg']}")
        with torch.no_grad():
            for k in P:
                P[k].copy_(s["P"][k])
        opt.load_state_dict(s["opt"])
        step = s["step"]
        rng.bit_generator.state = s["rng"]
        print(f"resuming at step {step}", flush=True)
    nparam = sum(p.numel() for p in P.values())
    print(f"model V={a.V} d={a.d} L={a.L} H={a.H} F={a.F} T={a.T}: {nparam} parameters on {dev}", flush=True)
    tok = load_tokens(a.data)
    starts = story_starts(tok, a.T)
    vtok = load_tokens(a.valid)
    vstarts = story_starts(vtok, a.T)
    print(f"{len(tok)} training tokens, {len(starts)} story starts", flush=True)

    def save():
        torch.save({"cfg": cfg, "P": {k: v.detach() for k, v in P.items()}, "opt": opt.state_dict(),
                    "step": step, "rng": rng.bit_generator.state, "args": vars(a)}, ck + ".tmp")
        os.replace(ck + ".tmp", ck)

    logf = open(os.path.join(a.run, "log.csv"), "a", newline="")
    log = csv.writer(logf)
    t0 = time.time()
    last_save = t0
    tokens_per_step = a.B * a.T
    while step < a.steps:
        if a.hours and time.time() - t0 > a.hours * 3600:
            save()
            print(f"paused at step {step} (time budget)", flush=True)
            return 3
        for g in opt.param_groups:
            g["lr"] = lr_at(a, step)
        seqs = batch(tok, starts, rng, a.B, a.T, dev)
        with torch.autocast("cuda", dtype=torch.bfloat16, enabled=dev == "cuda"):
            loss = loss_of(P, cfg, seqs)
        opt.zero_grad(set_to_none=True)
        loss.backward()
        norm = torch.nn.utils.clip_grad_norm_(list(P.values()), 1.0)
        opt.step()
        step += 1
        if step % 100 == 0 or step == 1:
            vl = evaluate(P, cfg, vtok, vstarts, a.eval_seqs, dev) if step % a.eval_every == 0 else ""
            el = time.time() - t0
            log.writerow([step, step * tokens_per_step, f"{loss.item():.4f}", vl and f"{vl:.4f}",
                          f"{lr_at(a, step - 1):.3e}", f"{norm.item():.3f}", f"{el:.0f}"])
            logf.flush()
            print(f"step {step} loss {loss.item():.4f} {('held-out ' + format(vl, '.4f')) if vl else ''} "
                  f"lr {lr_at(a, step - 1):.2e} {el:.0f}s", flush=True)
        if time.time() - last_save > 600:
            save()
            last_save = time.time()
    save()
    vl = evaluate(P, cfg, vtok, vstarts, 4 * a.eval_seqs, dev)
    log.writerow([step, step * tokens_per_step, "", f"{vl:.4f}", "", "", f"{time.time() - t0:.0f}"])
    logf.close()
    write_f16(os.path.join(a.run, "model.f16"), cfg, a.vocab, P)
    print(f"done: step {step}, held-out loss {vl:.4f}; {a.run}/model.f16 written", flush=True)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--run")
    ap.add_argument("--export")
    ap.add_argument("--fixture")
    ap.add_argument("--data")
    ap.add_argument("--valid")
    ap.add_argument("--vocab")
    for k, v in (("V", 2048), ("d", 128), ("L", 6), ("H", 4), ("F", 384), ("T", 256), ("B", 64),
                 ("steps", 20000), ("warmup", 500), ("seed", 1), ("eval_every", 1000), ("eval_seqs", 256)):
        ap.add_argument("--" + k.replace("_", "-"), dest=k, type=int, default=v)
    ap.add_argument("--lr", type=float, default=2e-3)
    ap.add_argument("--wd", type=float, default=0.1)
    ap.add_argument("--hours", type=float, default=0)
    a = ap.parse_args()
    if a.fixture:
        fixture(a.fixture)
        return 0
    if a.export:
        s = torch.load(os.path.join(a.export, "ckpt.pt"), map_location="cpu", weights_only=False)
        write_f16(os.path.join(a.export, "model.f16"), tuple(s["cfg"]), a.vocab, s["P"])
        return 0
    if not (a.run and a.data and a.valid and a.vocab):
        ap.error("--run, --data, --valid and --vocab are required to train")
    return train(a)


if __name__ == "__main__":
    sys.exit(main())
