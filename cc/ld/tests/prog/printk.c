#include "rt.h"

void printk(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            sys_write(1, fmt, 1);
            continue;
        }
        switch (*++fmt) {
        case 'd': print_dec(va_arg(ap, int)); break;
        case 'x': print_hex(va_arg(ap, uint32_t)); break;
        case 's': print(va_arg(ap, const char *)); break;
        case 'l': {
            uint64_t v = va_arg(ap, uint64_t);
            print_hex((uint32_t)(v >> 32));
            print_hex((uint32_t)v);
            break;
        }
        default: print("?"); break;
        }
    }
    va_end(ap);
}
