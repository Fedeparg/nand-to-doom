#### cat
printf 'a\nb\n' > f; printf 'c\n' > g; cat f g; cat -n f g; echo z | cat f - g
cat nothing 2>/dev/null; echo $?
#### head-tail
seq 20 > n; head n; echo; head -n 3 n; head -3 n; tail -n 3 n; tail -n +18 n; head -c 7 n; echo; tail -c 6 n
seq 3 > m; head -n 1 n m; tail -n 1 n m
printf 'no-newline' | tail -n 1; echo
#### wc
printf 'one two\nthree\n' > f; wc f; wc -l f; wc -w < f; wc -c < f; cp f g; wc f g
printf '' | wc
#### sort-basic
printf 'pear\napple\nfig\napple\nBanana\n' > f
sort f; sort -r f; sort -u f; sort -f f
#### sort-numeric
printf '10\n9\n-1\n 3\n2.5\n2.45\nabc\n-10\n0\n' > n; sort -n n; sort -rn n
#### sort-keys
printf 'bob:30:x\nann:4:y\ncarl:30:a\n' > p
sort -t: -k2,2n p; sort -t: -k2,2nr -k1,1 p; sort -t : -k 3 p
printf 'x  b 2\ny a 10\nz c 1\n' > q; sort -k2 q; sort -k3n q; sort -k 2,2 -s q
sort -o q q; cat q
#### uniq
printf 'a\na\nb\nc\nc\nc\na\n' > f
uniq f; uniq -c f; uniq -d f; uniq -u f
printf '1 x\n2 x\n3 y\n' | uniq -f 1
#### cut
printf 'a:b:c:d\n1:2\nnodelim\n' > f
cut -d: -f2 f; cut -d: -f1,3- f; cut -d : -f -2 f; cut -s -d: -f2 f; cut -c2-4 f; cut -c1,3 f
#### tr
echo 'Hello, World 123' | tr a-z A-Z
echo 'Hello, World 123' | tr '[:upper:]' '[:lower:]'
echo 'aaabbbcccaaa' | tr -s a-c
echo 'hello world' | tr -d lo
echo 'a1b2c3' | tr -cd '0-9\n'
echo 'one  two   three' | tr -s ' ' '\n'
echo abc | tr abc x
#### tee
echo data | tee a b; cat a b; echo more | tee -a a > /dev/null; cat a
#### grep-basic
printf 'alpha\nbeta\ngamma\nDelta\nfoo.bar\nfooxbar\n\n' > f
grep a f; grep -c a f; grep -v a f; grep -n mm f; grep -i delta f; grep '^a' f; grep 'a$' f
grep 'foo.bar' f; grep 'foo\.bar' f; grep -F 'o.b' f; grep -x beta f; grep -c '^$' f
grep nothing f; echo $?; grep -q beta f; echo $?; grep x nofile 2>/dev/null; echo $?
#### grep-ere
printf 'aaa\nab\nabc123\n2024-01-05\nfoo bar\nfoobar\n(x)\n' > f
grep -E 'a+b?' f; grep -E '^(ab|foo) ?bar$' f; grep -E '[0-9]{4}-[0-9]{2}' f; grep -E 'o{2,}b' f
grep -E '\(x\)' f; grep '(x)' f; grep -E '[[:digit:]]+$' f; grep 'a\{3\}' f; grep '\(a\)\1' f
grep -o -E '[0-9]+' f; grep -w foo f; grep -o 'a*b' f
#### grep-multi
printf 'one\ntwo\nthree\n' > f; printf 'two\n' > g
grep -e one -e three f; grep -f g f; grep t f g; grep -l t f g; grep -h t f g; grep -c o f g
mkdir d; cp f g d; grep -r two d | sort
#### grep-backref
printf 'abab\nabcd\nxx\nradar\n' | grep -E '^(.)(.).?\2\1$|(ab)\3'
printf 'hello\nworld\n' | grep '\(.\)\1'
#### sed-subst
echo 'hello world hello' | sed 's/hello/bye/'
echo 'hello world hello' | sed 's/hello/bye/g'
echo 'hello world hello' | sed 's/hello/bye/2'
echo 'aaa' | sed 's/a/b/2g'
echo 'abc' | sed 's/\(a\)\(b\)/\2\1[&]/'
echo 'abc' | sed -E 's/(b|c)/<\1>/g'
echo '/usr/bin' | sed 's|/usr||; s/\//:/g'
echo abc | sed 's/x*/-/g'
echo 'a.b*c' | sed 's/[.*]/\&/g'
echo 'one two' | sed 's/ /\
/'
#### sed-address
seq 10 > n
sed -n '3p' n; sed -n '8,$p' n; sed '2,8d' n; sed -n '/1/p' n; sed -n '/3/,/5/p' n; sed '1d;$d' n
sed -n '$=' n; sed -n '5!p' n; sed '3q' n; sed -n '2{p;p}' n
#### sed-commands
printf 'a\nb\nc\n' > f
sed '2a\
after' f; sed '2i before' f; sed '2c changed' f; sed 'y/abc/xyz/' f
sed -n 'N;s/\n/+/p' f; sed '$!N;P;D' f; sed -n '1h;1!H;${g;s/\n/,/g;p}' f; sed -n '1!G;h;$p' f
sed -e 's/a/1/' -e 's/b/2/' f
sed ':l;s/^\(x*\)a/\1x/;tl' f
#### sed-inplace
printf 'v=1\n' > c; sed -i 's/1/2/' c; cat c
#### find
mkdir -p t/a/b t/c; : > t/a/b/f.c; : > t/a/g.h; : > t/c/h.c; echo x > t/c/data
find t | sort; find t -name '*.c' | sort; find t -type d | sort; find t -type f -name '*.h'
find t -maxdepth 1 | sort; find t -name a -prune -o -type f -print | sort
find t ! -name '*.c' -type f | sort; find t \( -name '*.c' -o -name '*.h' \) | sort
find t -name '*.c' -exec echo found {} \; | sort; find t -type f -empty | sort
find t/c -type f -exec cat {} +
find t -name data -delete; find t/c | sort
#### xargs
echo a b c | xargs echo pre; printf '1\n2\n3\n' | xargs -n 2 echo
printf 'x y\n' | xargs -I{} echo '<{}>'
seq 3 | xargs; printf '' | xargs echo nothing
printf 'a\0b c\0' | xargs -0 -n 1 echo
#### basename-dirname
basename /usr/lib/x.c; basename /usr/lib/x.c .c; basename dir/; basename /
dirname /usr/lib/x.c; dirname x.c; dirname /; dirname a/b/
#### ls-plain
mkdir d; : > d/b; : > d/a; : > d/.c; mkdir d/s; : > d/s/t
ls d; ls -a d; ls -A d; ls -r d; ls -R d; ls -d d; ls d/a
ls nothing 2>/dev/null; echo $?
#### cp-mv-rm
echo one > a; cp a b; cat b; mv b c; ls; mkdir d; cp a c d; ls d
cp -r d e; ls e; mv e f; ls f; rm -r f; ls
rm nothing 2>/dev/null; echo $?; rm -f nothing; echo $?
cp d x 2>/dev/null; echo $?
rm d 2>/dev/null; echo $?; rm -rf d a c; ls
#### mkdir-rmdir
mkdir -p a/b/c; ls a/b; mkdir a 2>/dev/null; echo $?; mkdir -p a; echo $?
rmdir a 2>/dev/null; echo $?; rmdir a/b/c a/b a; ls
#### touch
touch new; ls; cat new; echo x > k; touch k; cat k
#### cmp-diff
printf 'a\nb\nc\nd\n' > x; printf 'a\nB\nc\nd\ne\n' > y
cmp x x; echo $?; cmp x y; echo $?; cmp -s x y; echo $?
diff x x; echo $?; diff x y; echo $?; diff y x; diff -q x y
printf '1\n2\n3\n4\n5\n6\n7\n8\n9\n' > p; sed '2d;8s/8/eight/' p > q; diff p q
diff -u p q | tail -n +3
printf 'z' > n1; printf 'z\n' > n2; diff n1 n2
#### diff-dirs
mkdir a b; echo 1 > a/f; echo 2 > b/f; echo 3 > a/only; diff -r a b
#### seq
seq 3; seq 2 5; seq 1 3 10; seq 5 -2 1; seq -w 8 11; seq -s , 4
#### od
printf 'ABC\n\001\377' > f; od -c f; od -t x1 f; od -An -t u1 f; od -b f
printf '%032d' 0 | od -c
#### hexdump
printf 'Hello, hexdump world!\n' | hexdump -C
#### date
date -u +%Y | grep -c '^20[0-9][0-9]$'
: > f; date -r f +%Y | grep -c '^[0-9]*$'
#### env
env -i A=1 B=2 sh -c 'echo $A$B'; X=5 env | grep '^X='
#### du-stat
echo hello > f; stat -c '%n %s %F' f; mkdir d; stat -c %F d; du -s d | cut -f2
#### dd
printf 'abcdefgh' > f; dd if=f bs=2 count=2 2>/dev/null; echo; dd if=f bs=1 skip=3 count=3 status=none; echo
dd if=f of=g bs=4 status=none; cmp f g && echo same
printf 'XY' | dd of=g bs=1 seek=2 conv=notrunc status=none; cat g; echo
#### which
which sh >/dev/null; echo $?; which nosuchprog; echo $?
#### kill-l
sleep 5 & kill $!; wait $!; echo $?
#### ln
echo one > a
ln a b; echo two >> a; cat b
ln a b 2>/dev/null; echo $?
echo three > c; ln -f c b; cat b; cat a
mkdir d; ln a c d; ls d
ln a; echo $?
ln d e 2>/dev/null; echo $?
cd d && ln ../c && cat c
#### chmod
echo 'echo ran' > s; chmod 644 s; chmod +x s; ./s; stat -c %a s
chmod 600 s; stat -c %a s; test -x s; echo $?
./s 2>/dev/null; echo $?
for m in u+x go=r a-r =rw u=rwx,g=u,o= ug+s o+t a=X +X 0755 g-w,o+w; do chmod $m s; stat -c "$m %a" s; done
mkdir -p t/u; : > t/u/f; chmod -R go-rwx t; stat -c %a t t/u t/u/f
chmod -R a+X t; stat -c %a t t/u t/u/f
chmod u+q s 2>/dev/null; echo $?
chmod 755 nothing 2>/dev/null; echo $?
#### touch-times
: > a; touch -d @1000 a; stat -c %Y a
touch b; test $(stat -c %Y b) -gt 100000; echo $?
touch -r a b; stat -c %Y b
touch -m -d @2000 b; stat -c %Y b
touch -a -d @3000 b; stat -c %Y b
touch -c none; test -e none; echo $?
touch new; wc -c < new
#### cp-preserve
echo x > a; chmod 750 a; touch -d @1000 a
cp -p a b; stat -c '%a %Y' b
mkdir d; cp a d/f; chmod 700 d; touch -d @2000 d
cp -rp d e; stat -c '%a %Y' e; cat e/f
cp a c; test $(stat -c %Y c) -gt 100000; echo $?; stat -c %a c
#### rm-dots
mkdir -p a/b/c; echo keep > a/file; echo keep > a/b/file; cd a/b
for t in ../ ./ .. . ..// c/.. c/../ c/. c/./ ../b/.//; do
    rm -r $t 2>/dev/null; echo "$t $?"; rm -rf $t 2>/dev/null; echo "$t $?"
done
cd ../..; find a | sort
rm -r a/b/; find a | sort
#### cp-into-itself
# how much GNU cp copies before it notices depends on the order of the directory
mkdir -p top/k top/sub; echo 1 > top/f; echo 2 > top/k/g; cd top
cp -r . sub 2>/dev/null; echo $?; test -e sub/sub/sub; echo $?; cat f k/g; ls
cd ..; rm -r top/sub; mkdir -p top/sub/deep
cp -r top top/sub/deep 2>/dev/null; echo $?; test -e top/sub/deep/top/sub/deep/top/sub; echo $?; cat top/f top/k/g
rm -r top/sub; cp -r ./top/ top/k 2>/dev/null; echo $?; test -e top/k/top/k/top/k; echo $?; cat top/f top/k/g
cp -r top top 2>/dev/null; echo $?; test -e top/top/top/top; echo $?; cat top/f
#### cp-dir-onto-file
mkdir d; echo x > f; cp -r d f 2>/dev/null; echo $?; cat f
#### trailing-slashes
mkdir -p a/b t u; echo x > a/b/f; cp -r a/b/ t; find t | sort
mv a/b// t/ 2>/dev/null; echo $?; mv a/b/ u; echo $?; find a u | sort
cp -r u/. t/..; echo $?; ls
# what GNU cp has copied when it notices depends on the order of the directory
cd u; cp -r .. ../t 2>/dev/null; echo $?; cd ..; test -e t/t/t; echo $?; ls -a; find a u | sort
#### uniq-nul
printf 'a\0b\na\0c\na\0c\n' | uniq | od -c; printf 'A\0b\na\0B\n' | uniq -ic | od -c; printf 'x a\0b\ny a\0b\ny a\0c\n' | uniq -f 1 | od -c
#### find-start-slash
mkdir -p a/b; : > a/b/a; find a/ -name a; find a/b// -name b; find a/ -iname A; find . -name . ; find / -maxdepth 0 -name /
#### sort-nul
printf 'a\0c\na\0b\na\0b\n' | sort | od -c; printf 'a\0c\na\0b\na\0b\n' | sort -u | od -c
