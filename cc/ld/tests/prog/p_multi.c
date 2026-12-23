/* Several units, an archive, weak and common symbols. */
#include "rt.h"
#include "multi.h"

__attribute__((common)) int shared_common[8];
__attribute__((weak)) int weak_value(void) { return 1; }
__attribute__((weak)) int overridden(void) { return 100; }
extern __attribute__((weak)) int missing(void);
extern __attribute__((weak)) int missing_var;
extern char __bss_start[], _end[], _edata[], _etext[];

int main(void)
{
    struct vec v = {1, 2, 3}, w = {4, 5, 6};
    struct vec s = vec_add(v, w);
    printk("%d %d %d dot=%d\n", s.x, s.y, s.z, vec_dot(&v, &w));
    printk("weak=%d over=%d missing=%d,%d\n", weak_value(), overridden(),
           missing ? missing() : -5, &missing_var ? missing_var : -6);
    lib_fill();
    printk("common=%d,%d big=%d\n", shared_common[0], shared_common[7], big_buffer[99999]);
    printk("strings %d %s\n", strcmp(lib_name(), "vec"), lib_name());
    printk("order %d\n", __bss_start >= _edata && _end > __bss_start && _etext <= _edata);
    return (int)(s.x + s.z) % 100;
}
