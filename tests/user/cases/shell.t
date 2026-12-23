#### echo-words
echo one   two    three
echo
echo -n a; echo b
#### quoting
echo 'a  b' "c;d" e\ f "g'h" 'i"j' \$x "\$x"
printf '%s\n' "a\\b" 'a\\b' "\q" \\ "\""
#### variables
x=hello y="two  words"
echo $x "$y" $y ${x}there $unset- "${unset}"
x=$x$x; echo $x ${#x}
#### default-ops
unset a; b=
echo ${a-1} ${a:-2} ${b-3}. ${b:-4} ${a+5}. ${b+6} ${b:+7}.
echo ${a=set} $a ${b:=filled} $b
#### error-op
(echo ${nope:?is missing}) 2>/dev/null; echo $?
echo after
#### trim-ops
p=/usr/local/lib/file.tar.gz
echo ${p#*/} ${p##*/} ${p%.*} ${p%%.*} ${p#/usr} ${p%/*}
s='a*b*c'; echo "${s#a\*}" "${s%'*'c}"
#### status
true; echo $?
false; echo $?
(exit 7); echo $?
! true; echo $?
! false; echo $?
#### special-params
set -- a 'b c' d
echo $# $1 "$2" $3
for i in "$@"; do echo "<$i>"; done
for i in $@; do echo "[$i]"; done
for i in "$*"; do echo "{$i}"; done
IFS=:; echo "$*"
#### no-params
set --
for i in "$@"; do echo never; done
echo $# "$@" end
for i in "x$@y"; do echo "$i"; done
for i in ""; do echo empty; done
#### shift
set -- 1 2 3 4; shift; echo "$@"; shift 2; echo "$@" $#
#### ifs-splitting
v='  a:b::c  '
IFS=:; set -- $v; echo $#; for i; do echo "<$i>"; done
IFS=' :'; v='x : y:z  w'; set -- $v; echo $#; for i; do echo "<$i>"; done
IFS=; v='a b'; set -- $v; echo $#
#### cmdsubst
echo $(echo a; echo b) "$(echo c; echo d)"
x=$(printf 'trail\n\n\n'); echo "[$x]"
echo `echo back` "`echo \`echo nested\``" $(echo $(echo deep))
y=$(false); echo $?
echo "$(echo ')')" $(case a in a) echo yes;; esac)
#### arithmetic
echo $((1+2*3)) $(( (1+2)*3 )) $((10/3)) $((10%3)) $((-7/2))
x=5; echo $((x+1)) $(($x*x)) $((x>3 && x<10)) $((x==5 ? 100 : 200))
: $((x+=10)); echo $x $((y=x*2)) $y
echo $((1<<10)) $((0xff)) $((010)) $((~0)) $((!5)) $((5^1|8&12))
#### pipelines
printf 'c\nb\na\n' | sort | head -n 2
echo hi | cat | cat | cat
false | true; echo $?
true | false; echo $?
#### and-or
true && echo A || echo B
false && echo C || echo D
false || false && echo E; echo $?
#### if
if true; then echo t; fi
if false; then echo x; elif true; then echo elif; else echo no; fi
if false; then :; else echo else; fi
if false; then :; fi; echo $?
#### while-until
i=0; while [ $i -lt 3 ]; do echo $i; i=$((i+1)); done
until [ $i -eq 0 ]; do i=$((i-1)); done; echo $i
#### break-continue
for i in 1 2 3 4 5; do
  [ $i = 2 ] && continue
  [ $i = 4 ] && break
  echo $i
done
for a in 1 2; do for b in x y z; do [ $b = y ] && continue 2; echo $a$b; done; done
for a in 1 2; do while :; do break 2; done; echo no; done; echo out
#### case
for w in apple banana 42 '' 'a*' .hid; do
  case $w in
    a\*) echo star ;;
    a*|b?nana) echo fruit ;;
    [0-9]*) echo number ;;
    "") echo empty ;;
    *) echo other ;;
  esac
done
p='x*'; case xyz in $p) echo pat;; esac; case xyz in "$p") echo no;; *) echo lit;; esac
#### functions
f() { echo "f $1 $#"; return 3; }
f a b; echo $?
g() { local v=in; echo $v; f "$v"; }
v=out; g; echo $v
fact() { if [ $1 -le 1 ]; then echo 1; else echo $(($1 * $(fact $(($1-1))))); fi; }
fact 5
set -- keep; f x; echo $1
#### redirect-basic
echo one > f; echo two >> f; cat f; cat < f | wc -l
echo three >f; cat f
: > f; wc -c < f
#### redirect-fds
ls /nonexistent 2>/dev/null || echo failed
{ echo out; echo err >&2; } > o 2> e; cat o; echo --; cat e
{ echo out; echo err >&2; } > b 2>&1; cat b
echo to-err 2>&1 >&2 | cat
exec 3> three; echo via3 >&3; exec 3>&-; cat three
#### redirect-compound
for i in 1 2; do echo $i; done > loop; cat loop
while read l; do echo "<$l>"; done < loop
if true; then echo in-if; fi > i; cat i
f() { cat; } ; echo piped | f
#### heredoc
x=val
cat <<END
plain $x $(echo sub) $((1+1)) \$x "q"
END
cat <<'END'
quoted $x $(echo sub) \$x
END
cat <<-END
	stripped
		twice
	END
cat <<A; cat <<B
first
A
second
B
wc -l <<END
1
2
END
#### heredoc-in-subst
v=$(cat <<END
inside
END
)
echo "$v"
#### glob
mkdir g; cd g; : > a1; : > a2; : > b1; : > .h; mkdir d; : > d/x
echo *; echo a*; echo ?1; echo [ab]1; echo [!a]*; echo */*; echo nomatch*; echo "a*" \*
echo .h*
for f in *; do echo -$f; done
echo d/*
#### glob-noexpand
set -f; : > zz; echo z*; set +f; echo z*
x='*'; : > only; rm zz; echo "$x"; echo $x
#### tilde
HOME=/tmp; echo ~ ~/x "~" a~
v=~/y; echo $v
#### export-env
x=1; sh -c 'echo "[$x]"'; export x; sh -c 'echo "[$x]"'
y=2 sh -c 'echo $y'; echo "[$y]"
export z=3; env | grep '^z='
unset z; env | grep -c '^z='
#### assignment-prefix
v=old; f() { echo $v; }; v=new f; echo $v
#### read
echo 'a b  c d' | { read x y z; echo "$x|$y|$z"; }
printf 'back\\slash\n' | { read x; echo "$x"; }
printf 'back\\slash\n' | { read -r x; echo "$x"; }
echo 'k=v=w' | { IFS== read a b; echo "$a $b"; }
printf '' | { read x; echo $?; }
printf 'one\ntwo\n' | while read l; do echo "line $l"; done
#### test-strings
[ -z "" ] && echo 1; [ -n x ] && echo 2; [ a = a ] && echo 3; [ a != b ] && echo 4
test x; echo $?; test ""; echo $?; [ ]; echo $?
[ ! -z x ] && echo 5; [ 1 = 1 -a 2 = 2 ] && echo 6; [ 1 = 2 -o 2 = 2 ] && echo 7
[ \( a = a \) ] && echo 8; [ = = = ] && echo 9; [ -n = -n ] && echo 10
#### test-numbers
[ 2 -lt 10 ] && echo a; [ 10 -ge 10 ] && echo b; [ -3 -gt 0 ] || echo c; [ 007 -eq 7 ] && echo d
#### test-files
: > empty; echo x > full; mkdir dir
for t in empty full dir nothing; do
  r=
  for op in -e -f -d -s; do
    # the size of a directory depends on the file system
    if [ -d $t ] && [ $op = -s ]; then continue; fi
    if [ $op $t ]; then r="$r$op"; fi; done
  echo "$t $r"
done
#### script-args
cat > s.sh <<'END'
echo "$0 $1 $# $*"
exit 4
END
sh s.sh a b; echo $?
#### shebang
printf '#!/bin/sh\necho shebang "$1"\n' > s2; echo 'sh ./s2 ok'; sh ./s2 ok
#### source
echo 'sv=sourced; return 5; echo no' > lib.sh
. ./lib.sh; echo $? $sv
#### eval
c='echo evaluated $z'; z=1; eval $c; eval "z=2; $c"; echo $z
#### exec
(exec echo replaced; echo no)
exec echo last
echo unreachable
#### exit-trap
trap 'echo trapped $?' EXIT
echo body
exit 3
#### background-wait
sleep 0 & p=$!; wait $p; echo $?
(exit 5) & wait $!; echo $?
for i in 1 2 3; do (echo j$i > j$i) & done; wait; cat j1 j2 j3
#### errexit
set -e
if false; then :; fi
false || echo or
! true
echo still
false
echo never
#### errexit-sub
(set -e; false; echo no); echo $?
set -e; x=$(echo fine); echo $x; y=$(false); echo never
#### nounset
(set -u; echo ${nothing}) 2>/dev/null || echo unset-caught
#### long-pipeline
seq 100 | grep 1 | wc -l
yes | head -n 3
seq 5000 | tail -n 1
#### big-substitution
x=$(seq 3000); echo "$x" | wc -l
#### nested-compound
i=0
while [ $i -lt 2 ]; do
  for j in a b; do
    case $j in
      a) if [ $i = 0 ]; then echo start; fi ;;
      *) { echo $i$j; } ;;
    esac
  done
  i=$((i+1))
done
#### subshell-isolation
x=1; (x=2; cd /; echo $x); echo $x
{ x=3; }; echo $x
#### line-continuation
echo a \
b c
x=1 &&
  echo ok |
  cat
#### comments
echo a # comment
# whole line
echo a#b '#' "#"
#### empty-and-quoted-fields
e=; set -- $e "$e" x$e ""; echo $#
#### alias
alias hi='echo hello'
hi world
unalias hi
#### type-command
type cd | grep -c builtin
command -v echo
command -v sh >/dev/null && echo found
command -v nosuchthing; echo $?
f() { :; }; command -v f
#### not-found
nosuchcmd_zz 2>/dev/null; echo $?
: > plain; ./plain 2>/dev/null; echo $?
#### syntax-error
sh -c 'echo ok; if; then' 2>/dev/null; echo $?
sh -c 'echo "unterminated' 2>/dev/null; echo $?
#### cd-pwd
mkdir sub; cd sub; basename "$(pwd)"; cd ..; cd sub && cd - >/dev/null && echo back
cd /nonexistent 2>/dev/null || echo nocd
#### printf-builtin
printf '%s|%s\n' a b c
printf '%d %5d|%-5d|%05d %x %X %o\n' 42 42 42 42 255 255 8
printf '%c%c\n' xyz pq
printf '[%8.3s][%-8s]\n' abcdef ab
printf '%b|%s\n' 'a\tb' 'a\tb'
printf 'oct \101 %%\n'
#### echo-escapes
printf '%s\n' "$(echo -n x)"
#### kill-self
sh -c 'kill -TERM $$; echo no'; echo $?
#### pipeline-reaping
# the stages end in any order; the status is the last one's
i=0; bad=0
while [ $i -lt 100 ]; do
    false | true || bad=$((bad+1))
    true | false && bad=$((bad+1))
    i=$((i+1))
done
echo $bad
#### assignments-in-order
a=1 b=$a c=$((b+1)); echo $a$b$c; a=2 a=$a$a; echo $a
x=$(exit 3); echo $?; x=1 y=$(false); echo $?; x=$(false) y=2; echo $?
unset x; x=${x-new} y=${x-unset}; echo $x $y; : ${z:=5} ; q=$z; echo $q
v=0; v=1 eval 'echo $v'; echo $v; v=3 sh -c 'echo $v'; echo $v
#### quotes-in-expansion
x='a b'; set -- ${x+"$x" c}; echo $#; set -- ${y:-"p q" r}; echo $#; echo "${y:-"in"}" "${y:-'q'}"
echo "${x%"b"}" "${x#*' '}" ${x%%' '*}; z='*'; echo "${z#\*}" ; echo "${#x}" "${x:=k}"
#### quotes-in-expansion-nested
y='c d'; set -- ${n-"${m-"x} z"}"} ${y+a $y "$y"} "${n-$(echo "}")}" "${n-`echo "}"`}"; for i; do echo "[$i]"; done
set -- ${n-a:b\ c 'd e'}; for i; do echo "[$i]"; done; IFS=:; set -- ${n-a:b\:c}; for i; do echo "[$i]"; done
#### empty-at-braces
f() { echo $#; }; f "${@}"; f "$@"; f x"$@"; f "" "$@"; f "${@}"y; set -- '' ; f "${@}"
#### tilde-in-assignments
HOME=/h; a=~:~/b:/c; echo $a; b=x:~; echo $b; PATH2=~; echo $PATH2; echo a:~
#### exit-trap-subshell
(trap 'echo bye' 0; /bin/true); echo $?
(trap 'echo bye' EXIT; /bin/sh -c 'exit 3'); echo $?
(trap 'echo out' 0; (echo in; /bin/true)); (trap 'echo bye' 0; (/bin/true) >f); cat f
echo x | (trap 'echo pipe' 0; cat)
