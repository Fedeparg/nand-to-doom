struct vec { int x, y, z; };
struct vec vec_add(struct vec a, struct vec b);
int vec_dot(const struct vec *a, const struct vec *b);
void lib_fill(void);
const char *lib_name(void);
extern int shared_common[8];
extern char big_buffer[100000];
