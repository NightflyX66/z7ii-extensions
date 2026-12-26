/* SPDX-License-Identifier: MIT */
/* Output files that never damage what is already on disk (desktop tool). */
#ifndef Z7PS_SAFE_OUT_H
#define Z7PS_SAFE_OUT_H

#include <stdio.h>

/* The data goes to a temporary file (z7ps-PID-N.tmp) in the destination's directory and takes
 * its name only when everything was written: a failed or cancelled run leaves an earlier file
 * untouched. Symbolic links are followed, not replaced.
 * Written directly instead, and never removed: anything under /dev, a destination that is not
 * a regular file (pipe), and an existing file whose directory cannot take a new one. */
typedef struct safe_out {
    FILE *f;
    char *path, *tmp;      /* tmp = 0: written directly */
} safe_out;

/* Returns 0, or -1 with errno set. `mode` is an fopen mode for a new file ("w", "wb", "w+b"). */
int safe_out_open(safe_out *o, const char *path, const char *mode);
/* Closes the file. ok != 0 publishes it, ok = 0 discards it. Returns 0 only if ok was nonzero
 * and every write succeeded; else -1. Safe on a zeroed or closed safe_out. */
int safe_out_close(safe_out *o, int ok);

/* Deletes the temporary files that are open and the files given to safe_out_on_abort. For a
 * signal handler that ends the process: async-signal-safe. */
void safe_out_abort(void);
void safe_out_on_abort(const char *path);

/* 1 if both paths name the same file, whether it exists or not (links, "./x" against "x",
 * and letter case on a volume that ignores it). */
int same_file(const char *a, const char *b);

#endif
