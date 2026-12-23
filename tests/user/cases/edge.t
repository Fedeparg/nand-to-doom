#### odd-names
mkdir w; cd w; : > '-n'; : > 'a b'; : > 'new
line'; : > '*'; : > '?x'; : > '\'; ls | wc -l; ls ./-n; for f in *; do echo "[$f]"; done
cp -- -n ./-m; mv ./-m 'c d'; ls -- -n; find . | sort; mkdir d; mv ./* d 2>/dev/null; ls; ls d | sort; cp -r d 'e f'; ls 'e f' | sort
rm -- d/-n; rm 'e f/*'; ls d 'e f'; rm -r d 'e f'; ls
#### long-args
x=$(printf '%0200d' 7); y=$x$x$x$x$x$x$x$x$x$x; z=$y$y$y$y$y; ls "$z" 2>/dev/null; echo $?; echo "$z" | tr 0 a | cut -c1-5; basename "$z" | wc -c; dirname "/$z/$z" | wc -c; mkdir "$x" ; echo $?; mkdir "$x$x" 2>/dev/null; echo $?; test -d "$x"; echo $?; expr "$z" : '0*' ; cat "$z" 2>/dev/null; echo $?; cp "$z" a 2>/dev/null; echo $?; find . -name "$x" | wc -c
#### sort
printf 'b\na\nC\n10\n9\n 5\n\na\n' > f; sort f; echo; sort -r f; echo; sort -n f; echo; sort -u f; echo; sort -rn f
printf 'a:3\nb:1\nc:2\n' | sort -t: -k2; printf 'a:3\nb:10\nc:2\n' | sort -t: -k2n; printf 'x 1\nx 0\na 1' | sort -k1,1 -s
#### uniq
printf 'a\na\nb\na\n' > f; uniq f; uniq -c f; uniq -d f; uniq -u f; printf 'x' | uniq; printf '' | uniq
#### head-tail
seq 1 20 > f; head -n 3 f; tail -n 3 f; tail -n +18 f; head -c 5 f; tail -c 4 f; head -n 0 f; tail -n 100 f | wc -l; printf 'a\nb' | tail -n 1; printf 'a\nb' | head -n 5; head -n 1 f f
#### cut
printf 'a:b:c\nxyz\n::e\n' > f; cut -d: -f2 f; cut -d: -f1,3 f; cut -d: -f2- f; cut -s -d: -f1 f; cut -c2-3 f; cut -c-1,3- f; cut -b1 f
#### tr
echo hello | tr a-y b-z; echo hello | tr -d l; echo aabbcc | tr -s ab; echo abc | tr -c b X; echo; echo 'a1b2' | tr -cd 0-9; echo; echo abc | tr '[:lower:]' '[:upper:]'; echo abc | tr abc x; printf 'a\tb\n' | tr '\t' ' '; printf 'a\\b\n' | tr '\\' /; echo abc | tr 'a-' 'x_'; echo a-c | tr -d -- -
#### wc
printf 'a b\nc' > f; wc f; wc -l f; wc -w < f; wc -c f f; : > e; wc e
#### grep
printf 'foo\nBar\nfoobar\n\na.c\n' > f; grep foo f; grep -v foo f; grep -i bar f; grep -c foo f; grep -n '^$' f; grep -x foo f; grep -F a.c f; grep -E 'o{2}b|^B' f; grep nope f; echo $?; grep -q foo f; echo $?; grep foo f f; grep -l foo f f; grep -e foo -e Bar f; grep '[[:upper:]]' f; grep -w foo f; grep 'o*b' f; grep '\(o\)\1' f; grep 'a\.c' f; printf 'x' | grep x; grep foo nofile 2>/dev/null; echo $?
#### sed
printf 'one\ntwo\nthree\n' > f; sed s/o/0/ f; sed -n 2p f; sed 2d f; sed '$d' f; sed 's/\(t\)\(.\)/\2\1/' f; sed -e 's/e/E/g' -e 1d f; sed '/two/,$s/^/> /' f; sed 's/x*/-/g' f; sed -n '$=' f; sed 's|/|:|' f; sed 's/o/&&/2' f; sed y/abc/xyz/ f; sed '1!d' f; sed 1q f; sed 'a\
app' f; sed '2i\
ins' f; sed '1c\
chg' f; sed 'N;s/\n/+/' f; sed ':a;N;$!ba;s/\n/,/g' f; echo aaa | sed 's/a/b/3'; echo 'a.b' | sed 's/\./\n/'
#### find
mkdir -p a/b a/c; : > a/b/x.c; : > a/c/y.h; : > a/z.c; find a | sort; find a -name '*.c' | sort; find a -type d | sort; find a -type f ! -name '*.c'; find a/ -name a; find a -name x.c -o -name y.h | sort; find a -maxdepth 1 | sort; find a -exec echo {} \; | sort; find nope 2>/dev/null; echo $?; find a -name '*.h' -print
#### test
[ a = a ]; echo $?; [ -n "" ]; echo $?; [ 1 -lt 2 -a 3 -gt 2 ]; echo $?; [ ! -e x ]; echo $?; [ "(" = "(" ]; echo $?; [ ]; echo $?; [ -f ]; echo $?; [ x -eq 1 ] 2>/dev/null; echo $?; [ 1 = 1 2>/dev/null; echo $?; [ -e / -o a = b ]; echo $?; [ "!" ]; echo $?; [ ! "" ]; echo $?; [ -z ]; echo $?; [ = = = ]; echo $?
#### expr
expr 1 + 2 '*' 3; expr '(' 1 + 2 ')' '*' 3; expr 7 % 3; expr abc : 'a\(.\)c'; expr abc : 'x'; echo $?; expr 0; echo $?; expr a '<' b; expr 10 '<' 9; expr '' '|' z; expr 1 / 0 2>/dev/null; echo $?; expr -5 / 2; expr length = length
#### printf
printf '%5d|%-5s|%05d|%x|%o|%c|%%|%.2s\n' 42 ab 7 255 8 xyz abcdef; printf '%s-' a b c; echo; printf '%d %s\n' 1 a 2; printf '%b\n' 'a\tb\0101'; printf '\101\n'; printf '%d\n' 0x10 "'A"; printf 'no newline'; echo; printf '%s\n'; printf '%5.1s|\n' abc; printf '%+d % d\n' 3 4; printf '%d\n' abc 2>/dev/null; echo $?
#### dd-cmp-diff
printf 'abcdefgh' > f; dd if=f of=g bs=2 skip=1 count=2 2>/dev/null; cat g; echo; cmp f g; echo $?; printf 'a\nb\nc\n' > x; printf 'a\nX\nc\nd' > y; diff x y; echo $?; diff x x; echo $?; diff -u x y | tail -n +3; mkdir p q; : > p/a; : > q/b; echo 1 > p/c; echo 2 > q/c; diff -r p q; echo $?
#### cat-tee-seq
printf 'a\n\nb' | cat -n; echo; echo x | tee a b; cat a b - </dev/null; seq 3; seq 2 2 6; seq 3 1; seq 5 -2 1; echo y | tee -a a >/dev/null; cat a
#### od
printf 'AB\n\0\377' | od -c; printf 'AB\n\0\377' | od -An -tx1; printf '0123456789abcdef0123' | od -A d -t x1
#### touch-ls
: > a; touch -d @86400 a; ls -l a | tr -s ' ' | cut -d' ' -f1,2,5-; mkdir d; ls -d d; ls -F; ls -a d; ls -1 a d; ls nope 2>/dev/null; echo $?; chmod 755 a; ls -l a | cut -c1-10; chmod u-w,go=r a; ls -l a | cut -c1-10; chmod a+x,g-r a; ls -l a | cut -c1-10
#### xargs
printf 'a b\nc "d e"\n' | xargs echo; printf '1\n2\n3\n' | xargs -n 2 echo x; printf '' | xargs echo none; printf 'a\nb\n' | xargs -I{} echo '<{}>'
#### mkdir-rm-err
mkdir a; mkdir a 2>/dev/null; echo $?; mkdir -p a a/b/c; echo $?; rmdir a 2>/dev/null; echo $?; rmdir a/b/c; echo $?; rm a 2>/dev/null; echo $?; rm nope 2>/dev/null; echo $?; rm -f nope; echo $?; rm -f; echo $?; mkdir x/y 2>/dev/null; echo $?; : > f; mkdir -p f/g 2>/dev/null; echo $?; rm f/; echo $?; ls
#### mv-edge
mkdir a b; : > f; mv f a/; mv a b; ls b b/a; : > g; mv b b/a 2>/dev/null; echo $?; : > h; mv g h; ls; mv nope x 2>/dev/null; echo $?; mv h b 2>/dev/null; mv b/h b/a/f; echo $?; ls b/a; mkdir c; mv b/a/f c; mkdir c/b; : > c/b/z; mv b c 2>/dev/null; echo $?
#### binary-lines
i=0; printf '%070000d\n' 5 > f; wc -c f; sort f | wc -c; grep -c 5 f; sed s/5/6/ f | tail -c 3; cut -c70000 f; tail -n 1 f | wc -c; uniq f | wc -c; head -c 70000 f | wc -c; tr 0 1 < f | wc -c; printf 'a\0b\nc\n' | sort | od -c; printf 'a\0b\n' | grep -c a; printf 'a\0b\n' | sed s/a/x/ | od -c; printf 'a\0b\n' | head -n 1 | od -c; printf 'a\0b\n' | tail -n 1 | od -c; printf 'a\0b\n' | cut -c3 | od -c; printf 'z\0\n' | uniq | od -c
#### regex-intervals
for p in 'a\{0\}' 'a\{2,1\}' 'a\{2' 'a\{x\}' '\(a\)\2' 'a**' 'a\{2\}b' 'a\{,2\}b'; do echo 'xa]*aab' | grep -c -e "$p" 2>/dev/null; echo $?; done
for p in 'a{2,1}' 'a{1' 'a{x}' 'a{40000}' 'a{2}b' 'a{,1}b'; do echo 'xaaba{1a{x}' | grep -Eo -e "$p" 2>/dev/null; echo $?; done
#### regex-big
x=$(printf '%05000d' 0); echo "$x" | grep -c "$x"; echo "$x" | sed "s/$x/ok/"; echo "$x" | grep -Eo '(0{50}){100}' | wc -c
echo "$x" | sed 's/\(0*\)\(0*\)$/[\2]/'; echo "$x" | grep -Ec '^(0|00|0*)*$'
