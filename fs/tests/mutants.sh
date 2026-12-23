#!/bin/sh
# Do the tests notice? Break one safety rule of the library at a time (on a
# copy) and require that the crash, the differential or the unit test fails.
# The unit test comes last: it is directed, so it catches what random workloads meet by luck
# only (an uncommitted image written home needs a commit that finds the log full and also
# touches a block that is not in it) or never (two damaged blocks).
# Three rules are redundant for power cuts and have no mutant of their own: the
# sequence number skipped at mount (extra defence on top of the checksums), the
# descriptor checksum (image checksums also catch a torn descriptor; the fuzzer
# exercises it), and the quarantine of logged blocks (writes to them would be
# journaled anyway), which is broken here together with that second rule.
# usage: mutants.sh <build dir>
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
out=$1/mutants
rm -rf "$out"
mkdir -p "$out"
caught=0
missed=0

mutant() { # name, file, sed expression [, file, sed expression]
    rm -rf "$out/fs"
    mkdir -p "$out/fs/tests"
    cp "$here"/*.c "$here"/*.h "$out/fs"
    cp "$here"/tests/*.c "$here"/tests/*.h "$out/fs/tests"
    sed -i "$3" "$out/fs/$2"
    if cmp -s "$out/fs/$2" "$here/$2"; then
        echo "mutants: '$1' no longer applies"; exit 1
    fi
    [ $# -le 3 ] || sed -i "$5" "$out/fs/$4"
    (cd "$out/fs" &&
     gcc -std=c99 -g -O2 -I"$here/../include" -o ../diff *.c tests/testlib.c tests/model.c tests/driver.c tests/host.c tests/icheck.c tests/test_diff.c &&
     gcc -std=c99 -g -O2 -I"$here/../include" -o ../crash *.c tests/testlib.c tests/model.c tests/driver.c tests/host.c tests/icheck.c tests/test_crash.c &&
     gcc -std=c99 -g -O2 -I"$here/../include" -o ../unit *.c tests/testlib.c tests/model.c tests/driver.c tests/host.c tests/icheck.c tests/test_unit.c)
    by=
    # -t ends a clean run in time, so a failure is a real one (or a hang).
    timeout 100 "$out/crash" -t 35 -s 50 >"$out/log" 2>&1 || by=crash
    [ -n "$by" ] || timeout 100 "$out/diff" -t 15 -n 6000 >"$out/log" 2>&1 || by=diff
    [ -n "$by" ] || timeout 100 "$out/unit" >"$out/log" 2>&1 || by=unit
    if [ -n "$by" ]; then
        caught=$((caught + 1))
        printf 'caught by %-5s  %-42s %s\n' "$by" "$1" "$(head -n 1 "$out/log" | cut -c 1-110)"
    else
        missed=$((missed + 1))
        echo "NOT CAUGHT       $1"
    fi
}

mutant 'no flush between data and commit' cache.c 's/if (fs->unflushed \&\& n2_dev_flush(fs))$/if (0)/'
mutant 'no flush after the commit' cache.c 's/if (write_txn(fs) || n2_dev_flush(fs))/if (write_txn(fs))/'
mutant 'data not written before the commit' cache.c 's/for (i = 0; fs->ndata \&\& i < fs->nbufs; i++)/for (i = 0; fs->ndata \&\& i < 2; i++)/'
mutant 'payload checksums ignored' cache.c 's/if (n2_crc(fs->crc_table, fs->scratch, BSIZE) != get32(p + 36 + 8 \* k))/if (0)/'
mutant 'freed blocks reused before commit' inode.c 's/ \&\& !is_pending(fs, blk)//'
mutant 'logged blocks reused, written in place' inode.c 's/!n2_logged(fs, blk)/1/' cache.c 's/if (n2_logged(fs, b->blk)) .*/if (0)/'
mutant 'logged data block overwritten in place' cache.c 's/if (n2_logged(fs, b->blk)) .*/if (0)/'
mutant 'shrink zeroes the tail in place' inode.c 's/zero_tail(fs, \&in, size, 1)/zero_tail(fs, \&in, size, 0)/'
mutant 'tail not zeroed when extending' inode.c 's/r = zero_tail(fs, \&in, in.size, 0);/r = 0;/'
mutant 'checkpoint: header before the home flush' cache.c '/n2_make_jheader(fs, fs->scratch, fs->next_seq);/,$!{s/^    if (n2_dev_flush(fs))$/    if (0)/}'
mutant 'checkpoint uses uncommitted buffers' cache.c 's/if (b \&\& !(b->flags \& B_TXN)) {/if (b) {/'
mutant 'log index finds the oldest image' cache.c 's/fs->log_next\[pos\] = fs->log_hash\[h\];/{ uint32_t *t = \&fs->log_hash[h]; while (*t) t = \&fs->log_next[*t - 1]; *t = pos + 1; fs->log_next[pos] = 0; return; }/'
mutant 'orphans not recovered at mount' super.c 's/r = n2_orphan_drop(fs, ino);/r = 0;/'
mutant 'indirect block leaked when emptied' inode.c 's/if (!r \&\& !keep) {/if (!r \&\& !keep \&\& level) {/'
mutant 'rename forgets the parent' ops.c 's/src.parent = nd->ino;/;/'
mutant 'lost header: log taken for empty' cache.c 's/^        if (i == 0) {$/        if (0) {/'
mutant 'lost header: numbers start again' cache.c 's/fs->next_seq = max + 1;/fs->next_seq = 1;/'
mutant 'log sequence not checked' cache.c 's/get64(p + 8) != fs->next_seq/0/'
echo "mutants: $caught caught, $missed not caught"
[ "$missed" -eq 0 ]
