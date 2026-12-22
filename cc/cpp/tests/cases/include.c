// flags: -Iinc -isystem inc/sys
#include "plain.h"
#include <plain.h>
#include "inc/plain.h"
#include <s.h>
#include "sub.h"
#define H1 "plain.h"
#include H1
#define H2 <s.h>
#include H2
#define H3(x) <x.h>
#include H3(plain)
#define STR(x) #x
#define XSTR(x) STR(x)
#include XSTR(plain.h)
#include "guard.h"
#include "guard.h"
#undef GUARD_H
#include "guard.h"
#include "guard.h"
#include "guard2.h"
#include "guard2.h"
#undef GUARD2_H
#include "guard2.h"
#include "notguard.h"
#include "notguard.h"
#include "notguard2.h"
#include "notguard2.h"
#include "guardelse.h"
#include "guardelse.h"
#include "once.h"
#include "once.h"
#include "empty.h"
#define LEVEL 0
#include "self.h"
#include "tail.h"
(1)
#include "open.h"
2)
end __INCLUDE_LEVEL__x
