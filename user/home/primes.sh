#!/bin/sh
# Print the primes up to the first argument (default 50).
limit=${1:-50}
is_prime() {
    d=2
    while [ $((d * d)) -le "$1" ]; do
        [ $(($1 % d)) -eq 0 ] && return 1
        d=$((d + 1))
    done
    return 0
}
n=2
out=
while [ $n -le $limit ]; do
    if is_prime $n; then out="$out $n"; fi
    n=$((n + 1))
done
echo ${out# }
