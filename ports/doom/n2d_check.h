/* Frame and game state log, shared by the N2D port and the host reference. */
#ifndef DOOM_N2D_CHECK_H
#define DOOM_N2D_CHECK_H

/* Read -check N (one frame record every N game tics) and -stopat T. */
void check_init(void);

/* Call after every pass of the main loop: writes the records that are due.
 * Returns 1 when the tic given with -stopat has been drawn. */
int check_tic(void);

/* Call at exit: writes the final state. */
void check_end(void);

#endif
