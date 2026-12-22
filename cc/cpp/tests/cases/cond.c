#define ONE 1
#define ZERO 0
#define DEF
#if ONE
a
#elif 1/0
b
#else
c
#endif
#if ZERO
#error no
#elif defined DEF && defined(ONE) && !defined NOPE
d
#endif
#if 0 && 1/0
e
#else
f
#endif
#if 1 || 1/0
g
#endif
#if 1 ? 2 : 1/0
h
#endif
#if (0 ? 1/0 : 0) == 0 && (1 ? -1 : 0u) > 0
i
#endif
#if -1 > 0u
j
#endif
#if -1 < 0 && !(-1 < 0U) && 0xffffffffffffffff > 0 && 18446744073709551615u == -1
k
#endif
#if 9223372036854775807 + 1 < 0
l
#endif
#if 0x7fffffff * 0x7fffffff > 0x7fffffff && 1 << 62 > 0 && -16 >> 2 == -4
m
#endif
#if -7 / 2 == -3 && -7 % 2 == -1 && 7 / -2 == -3 && 7 % -2 == 1 && -7u / 2 > 100
n
#endif
#if (-9223372036854775807 - 1) / -1 == (-9223372036854775807 - 1) && (-9223372036854775807-1) % -1 == 0
o
#endif
#if 'a' == 97 && '\n' == 10 && '\x41' == 'A' && '\101' == 'A' && '\0' == 0 && '\xff' == 255
p
#endif
#if '\xff' < 0 || 'a' - 98 < 0
signed_char
#else
unsigned_char
#endif
#if 'ab' == 0x6162 && L'a' == 97 && L'\xffffffff' < 0 && L'é' == 233
q
#endif
#if UNKNOWN == 0 && int == 0 && !true && sizeof_ == 0
r
#endif
#if 010 == 8 && 0X1F == 31 && 1UL == 1 && 2LL == 2 && 3ull == 3u && 4lu
s
#endif
#define M(a,b) ((a) > (b) ? (a) : (b))
#if M(2, 3) == 3
t
#endif
#define D defined(ONE)
#if D
u
#endif
#define HAS(x) defined(x)
#if HAS(DEF) && !HAS(NOPE)
v
#endif
#ifdef DEF
w
#ifndef DEF
x
#elif 1
y
#else
z
#endif
#endif
#if 0
  #if garbage ( (
  #endif
  #bogus directive
  'unterminated
  "also
  /* comment with
#endif inside
  */
  #define SHOULD_NOT 1
  #include "nonexistent"
  #elif 0
  #else
  ok_else
#endif
SHOULD_NOT
#if !(1 && 0) && ~0 == -1 && +1 && -(-1) == 1 && (1,0) == 0
A
#endif
#if 1 < 2 == 1 && (2 | 1 ^ 3 & 2) == 3
B
#endif
#if __LINE__ == 133
line133
#endif
__LINE__
#if 0u - 1 > 5
C
#endif
#if (2u >> 1) == 1 && 5 >= 5 && 5 <= 5 && 4 != 5
D
#endif
# if 1
E
# endif /* c */
  #  ifdef  DEF  
F
  #endif
/* c */ # /* d */ define /* e */ AFTER_COMMENT 1
AFTER_COMMENT
#
%:ifdef AFTER_COMMENT
G
%:endif
