/* Longest common subsequence of two sequences of lines (greedy shortest edit
 * script), for diff. */
#ifndef U_LCS_H
#define U_LCS_H

/* a[i], b[j] are line identities: equal lines have equal numbers. On return
 * adel[i] is 1 if line i of a is not common, bins[j] likewise for b. */
void lcs_diff(const int *a, int na, const int *b, int nb, char *adel, char *bins);

#endif
