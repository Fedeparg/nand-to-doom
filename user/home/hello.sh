#!/bin/sh
# A first script: variables, loops and command substitution.
name=${1:-world}
echo "Hello, $name!"
for f in /etc/*; do
    echo "  $f has $(wc -l < $f) lines"
done
