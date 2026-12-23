/* ", ## __VA_ARGS__ ## x" is an ordinary paste: used to read before the output */
#define f(a,...) , ## __VA_ARGS__ ## x
f(1)
