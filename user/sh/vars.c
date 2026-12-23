/* Shell variables and the environment. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sh.h"

struct var {
    struct var *next;
    char *name, *value;     /* value NULL: exported or declared but unset */
    int exported;
};

static struct var *vars[64];

static unsigned hash(const char *s)
{
    unsigned h = 0;
    while (*s)
        h = h * 31 + (unsigned char)*s++;
    return h % 64;
}

static struct var *find(const char *name, int create)
{
    struct var **slot = &vars[hash(name)], *v;

    for (v = *slot; v; v = v->next)
        if (!strcmp(v->name, name))
            return v;
    if (!create)
        return NULL;
    v = xmalloc(sizeof *v);
    v->name = xstrdup(name);
    v->value = NULL;
    v->exported = 0;
    v->next = *slot;
    *slot = v;
    return v;
}

const char *var_get(const char *name)
{
    struct var *v = find(name, 0);
    return v ? v->value : NULL;
}

void var_set(const char *name, const char *value)
{
    struct var *v = find(name, 1);
    if (value) {
        char *copy = xstrdup(value);
        free(v->value);
        v->value = copy;
    }
}

void var_export(const char *name) { find(name, 1)->exported = 1; }

void var_unset(const char *name)
{
    struct var **p = &vars[hash(name)];
    for (; *p; p = &(*p)->next)
        if (!strcmp((*p)->name, name)) {
            struct var *v = *p;
            *p = v->next;
            free(v->name);
            free(v->value);
            free(v);
            return;
        }
}

void var_import(char **envp)
{
    for (; envp && *envp; envp++) {
        const char *eq = strchr(*envp, '=');
        char *name;
        if (!eq)
            continue;
        name = xstrndup(*envp, (size_t)(eq - *envp));
        if (is_name(name)) {
            var_set(name, eq + 1);
            var_export(name);
        }
        free(name);
    }
}

static void collect(struct vec *out, int exported_only, int with_values)
{
    int i;
    for (i = 0; i < 64; i++) {
        struct var *v;
        for (v = vars[i]; v; v = v->next) {
            struct buf b = { NULL, 0, 0 };
            if ((exported_only && !v->exported) || (with_values && !v->value))
                continue;
            buf_puts(&b, v->name);
            if (v->value) {
                buf_addc(&b, '=');
                buf_puts(&b, v->value);
            }
            vec_add(out, xstrdup(buf_str(&b)));
            buf_free(&b);
        }
    }
    vec_sort(out);
}

char **var_environ(void)
{
    static struct vec env;
    vec_free(&env);
    collect(&env, 1, 1);
    if (!env.n) {
        static char *none[1];
        return none;
    }
    return env.v;
}

/* `set` and `export -p` output, quoted so that it can be read back. */
void var_print(int exported_only)
{
    struct vec all = { NULL, 0, 0 };
    int i;

    collect(&all, exported_only, 0);
    for (i = 0; i < all.n; i++) {
        const char *eq = strchr(all.v[i], '=');
        if (exported_only)
            printf("export ");
        if (!eq) {
            printf("%s\n", all.v[i]);
            continue;
        }
        printf("%.*s='", (int)(eq - all.v[i]), all.v[i]);
        for (eq++; *eq; eq++) {
            if (*eq == '\'')
                fputs("'\\''", stdout);
            else
                putchar((unsigned char)*eq);
        }
        printf("'\n");
    }
    vec_free(&all);
}
