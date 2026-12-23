/* files [DIRECTORY]: the file manager. */
#include "../lib/ui.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

struct entry { char *name; int dir, exec; long size; time_t when; };

static struct window *win;
static struct list *list;
static struct field *where;
static struct button *up_button;
static struct label *info;
static struct entry *entry;
static int count, cap;
static char here[512];

static const char *path_of(const char *name)
{
    static char p[2][800];
    static int turn;
    turn = !turn;
    snprintf(p[turn], sizeof p[turn], "%s%s%.255s", here, strcmp(here, "/") ? "/" : "", name);
    return p[turn];
}

static void say(const char *what, const char *why)
{
    char t[400];
    snprintf(t, sizeof t, "%.200s%s%s", what, *why ? ": " : "", why);
    label_set(info, t);
}

/* ---- the list ---- */

static int by_name(const void *a, const void *b)
{
    const struct entry *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcmp(x->name, y->name);
}

static void read_directory(const char *select)
{
    DIR *d = opendir(here);
    struct dirent *e;
    int i, at = 0;
    char t[80];

    while (count) free(entry[--count].name);
    field_set(where, here);
    where->mark = where->at;
    if (!d) {
        say(here, strerror(errno));
        list_update(list, 0);
        return;
    }
    while ((e = readdir(d)) != NULL) {
        struct stat st;
        struct entry *n;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (count == cap) {
            struct entry *p = realloc(entry, (size_t)(cap = cap * 2 + 64) * sizeof *p);
            if (!p) exit(1);
            entry = p;
        }
        n = &entry[count];
        memset(n, 0, sizeof *n);
        n->name = malloc(strlen(e->d_name) + 1);
        if (!n->name) exit(1);
        strcpy(n->name, e->d_name);
        if (stat(path_of(e->d_name), &st) == 0) {
            n->dir = S_ISDIR(st.st_mode);
            n->exec = S_ISREG(st.st_mode) && (st.st_mode & 0111);
            n->size = (long)st.st_size;
            n->when = st.st_mtime;
        }
        count++;
    }
    closedir(d);
    if (count) qsort(entry, (size_t)count, sizeof *entry, by_name);
    for (i = 0; select && i < count; i++) if (!strcmp(entry[i].name, select)) at = i;
    list->selected = -1;
    list->top = 0;
    list_update(list, count);
    list_select(list, at);
    snprintf(t, sizeof t, "%d %s", count, count == 1 ? "entry" : "entries");
    say(t, "");
    button_enable(up_button, strcmp(here, "/") != 0);
}

static const char *cell(struct list *l, int i, int c)
{
    static char t[4][300];
    const struct entry *e = &entry[i];
    (void)l;
    switch (c) {
    case 0: snprintf(t[0], sizeof t[0], "%.280s%s", e->name, e->dir ? "/" : ""); return t[0];
    case 1:
        if (e->dir) return "";
        if (e->size < 10000) snprintf(t[1], sizeof t[1], "%ld B", e->size);
        else if (e->size < 10000000) snprintf(t[1], sizeof t[1], "%ld KiB", e->size / 1024);
        else snprintf(t[1], sizeof t[1], "%ld MiB", e->size >> 20);
        return t[1];
    case 2: {
        struct tm *tm = gmtime(&e->when);
        if (!e->when || !tm) return "";
        snprintf(t[2], sizeof t[2], "%04d-%02d-%02d %02d:%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min);
        return t[2];
    }
    default: return NULL;
    }
}

static int go(const char *dir, const char *select)
{
    char real[sizeof here];
    struct stat st;
    if (stat(dir, &st) < 0 || (!S_ISDIR(st.st_mode) && (errno = ENOTDIR)) || chdir(dir) < 0 || !getcwd(real, sizeof real)) {
        say(dir, strerror(errno));
        return 0;
    }
    strcpy(here, real);
    read_directory(select);
    return 1;
}

static void up(void *arg)
{
    char *slash = strrchr(here, '/'), from[256];
    (void)arg;
    if (!slash || !slash[1]) return;
    snprintf(from, sizeof from, "%s", slash + 1);
    go("..", from);
}

/* ---- opening ---- */

static int ends(const char *s, const char *with)
{
    size_t a = strlen(s), b = strlen(with);
    return a > b && !strcmp(s + a - b, with);
}

static void open_entry(struct list *l, int i)
{
    const struct entry *e = &entry[i];
    const char *p = path_of(e->name);
    (void)l;
    if (e->dir) go(p, NULL);
    else if (ends(p, ".png") || ends(p, ".bmp") || ends(p, ".gif")) ui_spawn("viewer", p);
    else if (ends(p, ".html") || ends(p, ".htm")) ui_spawn("browser", p);
    else if (e->exec && !ends(p, ".sh")) ui_spawn("terminal", p);
    else ui_spawn("editor", p);
}

/* ---- changing things ---- */

static const char *copy_file(const char *from, const char *to)      /* NULL, or what went wrong */
{
    static char b[16384];
    struct stat st, there;
    int in = open(from, O_RDONLY), out;
    long n;
    const char *bad = NULL;
    if (in < 0 || fstat(in, &st) < 0) {
        bad = strerror(errno);
        if (in >= 0) close(in);
        return bad;
    }
    if (stat(to, &there) == 0) out = -1, errno = EEXIST;
    else out = open(to, O_WRONLY | O_CREAT | O_EXCL, st.st_mode & 0777);
    if (out < 0) {
        bad = strerror(errno);
        close(in);
        return bad;
    }
    while (!bad && (n = (long)read(in, b, sizeof b)) != 0) {
        errno = ENOSPC;                         /* if write says less */
        if (n < 0 || write(out, b, (size_t)n) != n) bad = strerror(errno);
    }
    close(in);
    if (close(out) < 0 && !bad) bad = strerror(errno);
    if (bad) unlink(to);
    return bad;
}

static const char *remove_tree(const char *path)
{
    struct stat st;
    DIR *d;
    struct dirent *e;
    if (lstat(path, &st) < 0) return strerror(errno);
    if (!S_ISDIR(st.st_mode)) return unlink(path) < 0 ? strerror(errno) : NULL;
    d = opendir(path);
    while (d && (e = readdir(d)) != NULL) {
        char *p;
        const char *bad;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        p = malloc(strlen(path) + strlen(e->d_name) + 2);
        if (!p) exit(1);
        sprintf(p, "%s/%s", path, e->d_name);
        bad = remove_tree(p);
        free(p);
        if (bad) {
            closedir(d);
            return bad;
        }
        rewinddir(d);                           /* the directory has changed */
    }
    if (d) closedir(d);
    return rmdir(path) < 0 ? strerror(errno) : NULL;
}

/* What a question is about. The list, and even the directory, may change until the answer comes. */
static struct { char name[256], path[800], next[256]; } subject;

static const struct entry *chosen(void) { return list->selected >= 0 && list->selected < count ? &entry[list->selected] : NULL; }

static void ask_about(const struct entry *e)
{
    snprintf(subject.name, sizeof subject.name, "%s", e->name);
    snprintf(subject.path, sizeof subject.path, "%s", path_of(e->name));
    snprintf(subject.next, sizeof subject.next, "%s", list->selected + 1 < count ? e[1].name : "");
}

static void finished(const char *bad, const char *what, const char *select)
{
    char keep[256];
    snprintf(keep, sizeof keep, "%s", select ? select : "");
    read_directory(select ? keep : NULL);
    if (bad) say(what, bad);
}

static void make_directory(struct window *w, const char *name)
{
    (void)w;
    if (*name) finished(mkdir(path_of(name), 0777) < 0 ? strerror(errno) : NULL, name, name);
}

static const char *target(const char *name)     /* what is typed may be a whole path, or a directory */
{
    static char t[900];
    struct stat st;
    snprintf(t, sizeof t, "%s", *name == '/' ? name : path_of(name));
    if (stat(t, &st) == 0 && S_ISDIR(st.st_mode) && strlen(t) + strlen(subject.name) + 2 < sizeof t) {
        strcat(t, "/");
        strcat(t, subject.name);
    }
    return t;
}

static void rename_to(struct window *w, const char *name)
{
    struct stat st;
    const char *to;
    (void)w;
    if (!*name) return;
    to = target(name);
    if (stat(to, &st) == 0) finished(strerror(EEXIST), name, subject.name);
    else finished(rename(subject.path, to) < 0 ? strerror(errno) : NULL, name, name);
}

static void copy_to(struct window *w, const char *name)
{
    (void)w;
    if (*name) finished(copy_file(subject.path, target(name)), name, name);
}

static void delete_it(struct window *w, int answer)
{
    (void)w;
    if (answer) return;
    finished(remove_tree(subject.path), "Not deleted", subject.next);
}

static const char *const menus[] = {
    "File|Open=Enter|Open in the editor|-|Copy...|Rename...=F2|Delete=Del|-|New directory...|-|Quit=ctrl+Q",
    "Go|Up=Backspace|Home|Root|Reload=F5"
};

static void command(int id, void *arg)
{
    const struct entry *e = chosen();
    char t[330];
    (void)arg;
    switch (id) {
    case 1: if (e) open_entry(list, list->selected); break;
    case 2: if (e && !e->dir) ui_spawn("editor", path_of(e->name)); break;
    case 4:
        if (e && e->dir) say(e->name, "directories cannot be copied");
        else if (e) ask_about(e), ui_prompt(win, "Copy to:", e->name, copy_to);
        break;
    case 5: if (e) ask_about(e), ui_prompt(win, "New name:", e->name, rename_to); break;
    case 6:
        if (!e) break;
        ask_about(e);
        snprintf(t, sizeof t, "Delete %.200s%s?", e->name, e->dir ? " and everything in it" : "");
        ui_ask(win, t, "Delete|Cancel", delete_it);
        break;
    case 8: ui_prompt(win, "Name:", "", make_directory); break;
    case 10: ui_quit(0); break;
    case 101: up(NULL); break;
    case 102: go(getenv("HOME") ? getenv("HOME") : "/home", NULL); break;
    case 103: go("/", NULL); break;
    case 104: finished(NULL, "", e ? e->name : NULL); break;
    default: break;
    }
}

static int key(struct window *w, const struct key *k)
{
    if ((k->mods & MOD_CTRL) && k->ch == 'q') command(10, NULL);
    else if (w->focus != &list->w) return 0;
    else if (k->usage == K_BACKSPACE) up(NULL);
    else if (k->usage == K_DELETE) command(6, NULL);
    else if (k->usage == K_F1 + 1) command(5, NULL);
    else if (k->usage == K_F5) command(104, NULL);
    else return 0;
    return 1;
}

static void entered(struct field *f)
{
    if (go(f->s, NULL)) widget_focus(&list->w);
}

static void (*list_mouse)(struct widget *w, const struct mouse *m);

static void mouse(struct widget *w, const struct mouse *m)      /* the list's own, and a menu */
{
    if (m->kind == M_DOWN && m->button == 1) {
        struct mouse left = *m;
        left.button = 0;
        left.clicks = 1;
        list_mouse(w, &left);
        ui_popup(win, w->r.x + m->x, w->r.y + m->y, strchr(menus[0], '|') + 1, command, NULL);
        return;
    }
    list_mouse(w, m);
}

static void layout(struct window *w)
{
    int top = MENUBAR_H + 34;
    up_button->w.r = rect_make(6, MENUBAR_H + 4, 44, 26);
    where->w.r = rect_make(56, MENUBAR_H + 4, w->w - 62, 26);
    info->w.r = rect_make(8, w->h - 22, w->w - 16, 20);
    list->columns[1] = -(w->w - 180);
    list->columns[2] = w->w - 160;
    list_place(list, rect_make(0, top, w->w, w->h - top - 24));
}

int main(int argc, char **argv)
{
    ui_min_size(360, 200);
    win = ui_window("Files", 600, 440, 0);
    ui_menubar(win, menus, 2, command, NULL);
    up_button = ui_button(win, "Up", up, NULL);
    where = ui_field(win, entered);
    info = ui_label(win, "");
    info->font = font_get(F_SMALL);
    info->fg = UI_DIM;
    list = ui_list(win);
    list->cell = cell;
    list->chosen = open_entry;
    list_mouse = list->w.mouse;
    list->w.mouse = mouse;
    win->layout = layout;
    win->key = key;
    ui_layout(win);
    if (!go(argc > 1 ? argv[1] : ".", NULL)) go("/", NULL);
    widget_focus(&list->w);
    return ui_run();
}
