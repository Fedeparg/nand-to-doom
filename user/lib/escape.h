/* Backslash escapes and the printf/echo utilities, shared by the shell
 * builtins and the programs of the same name. */
#ifndef U_ESCAPE_H
#define U_ESCAPE_H

#include <stdio.h>

int do_echo(int argc, char **argv);
int do_printf(int argc, char **argv);
int do_test(int argc, char **argv);     /* argv[0] is "test" or "[" */
/* *p points after a backslash; returns the character, -1 for \c (stop), or -2
 * if it is not an escape (the backslash is literal). zero_form: \0NNN. */
int parse_escape(const char **p, int zero_form);

#endif
