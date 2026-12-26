/* SPDX-License-Identifier: MIT */
/* safe_out: an error of an earlier write is reported at the close, although later writes and
 * the close itself succeed, and the earlier file survives. A signal at any moment leaves no
 * temporary file. The rest: tests/cli_outputs.sh. */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#else
#define _GNU_SOURCE 1
#endif
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "safe_out.h"

static int bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); bad = 1; } } while (0)

static void content(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, size - 1, f) : 0;
    buf[n] = 0;
    if (f) fclose(f);
}

static void on_term(int sig)
{
    safe_out_abort();
    _exit(128 + sig);
}

/* Ends a process that opens and discards outputs in a loop, 200 times at varied moments. */
static void test_abort(const char *dir)
{
    char path[80];
    snprintf(path, sizeof path, "%s/aborted", dir);
    for (unsigned i = 0; i < 200; ++i) {
        int ready[2];
        char byte;
        if (pipe(ready)) { CHECK(!"pipe"); return; }
        pid_t child = fork();
        if (!child) {
            signal(SIGTERM, on_term);
            if (write(ready[1], "x", 1) != 1) _exit(1);
            for (;;) {
                safe_out o;
                if (!safe_out_open(&o, path, "w")) safe_out_close(&o, 0);
            }
        }
        CHECK(child > 0 && read(ready[0], &byte, 1) == 1);
        usleep(200 + i * 37 % 900);
        if (child > 0) { kill(child, SIGTERM); waitpid(child, 0, 0); }
        close(ready[0]);
        close(ready[1]);
    }
    unsigned left = 0;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)); )
        if (strstr(e->d_name, ".tmp")) {
            snprintf(path, sizeof path, "%.30s/%.40s", dir, e->d_name);
            unlink(path);
            ++left;
        }
    if (d) closedir(d);
    if (left) fprintf(stderr, "%u temporary files left\n", left);
    CHECK(!left);
}

int main(void)
{
    char dir[] = "/tmp/z7ps_safe_out.XXXXXX", path[64], buf[64];
    if (!mkdtemp(dir)) return 1;
    test_abort(dir);
    snprintf(path, sizeof path, "%s/report", dir);
    safe_out o;
    CHECK(!safe_out_open(&o, path, "w"));
    if (o.f) fputs("one", o.f);
    CHECK(!safe_out_close(&o, 1));
    content(path, buf, sizeof buf);
    CHECK(!strcmp(buf, "one"));
    CHECK(safe_out_close(&o, 1) == -1);   /* closed already */

    CHECK(!safe_out_open(&o, path, "w"));
    if (o.f) {
        struct rlimit old, none;
        setvbuf(o.f, 0, _IONBF, 0);
        signal(SIGXFSZ, SIG_IGN);
        getrlimit(RLIMIT_FSIZE, &old);
        none = old;
        none.rlim_cur = 0;
        setrlimit(RLIMIT_FSIZE, &none);
        CHECK(fputs("lost", o.f) == EOF);
        setrlimit(RLIMIT_FSIZE, &old);
        fputs("two", o.f);
    }
    CHECK(safe_out_close(&o, 1) == -1);
    content(path, buf, sizeof buf);
    CHECK(!strcmp(buf, "one"));
    CHECK(!unlink(path));
    CHECK(!rmdir(dir));                   /* no temporary file left */
    if (!bad) printf("safe_out: OK\n");
    return bad;
}
