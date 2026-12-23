#!/bin/sh
# Count the words of the files given, most frequent first.
cat "${@:-/etc/motd}" | tr -cs 'A-Za-z' '\n' | tr 'A-Z' 'a-z' |
    grep . | sort | uniq -c | sort -rn | head -n 10
