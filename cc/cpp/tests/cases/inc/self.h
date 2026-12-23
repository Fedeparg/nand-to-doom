#if LEVEL == 0
# undef LEVEL
# define LEVEL 1
# include "self.h"
level_a
#elif LEVEL == 1
# undef LEVEL
# define LEVEL 2
# include "self.h"
level_b
#else
bottom
#endif
