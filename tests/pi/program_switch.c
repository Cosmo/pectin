// How long switches between programs take: two of them wake each other through pipes, over and over.
// xcrun clang -O2 -Wall -Wextra -Werror program_switch.c -o program_switch && ./program_switch
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

enum { TURNS = 20000, ROUNDS = 7 };

static int compare(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(void) {
    int there[2], back[2];
    char c = 0;
    if (pipe(there) || pipe(back)) return perror("pipe"), 1;
    const pid_t other = fork();
    if (other < 0) return perror("fork"), 1;
    if (!other) {
        close(there[1]);
        while (read(there[0], &c, 1) == 1)
            if (write(back[1], &c, 1) != 1) _exit(1);
        _exit(0);
    }
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    double us[ROUNDS];
    for (int r = 0; r < ROUNDS; r++) {
        const uint64_t start = mach_absolute_time();
        for (int i = 0; i < TURNS; i++)
            if (write(there[1], &c, 1) != 1 || read(back[0], &c, 1) != 1) return puts("FAIL: the other program is gone"), 1;
        us[r] = (double)(mach_absolute_time() - start) * base.numer / base.denom / 1e3 / TURNS;
    }
    close(there[1]);
    waitpid(other, NULL, 0);
    qsort(us, ROUNDS, sizeof us[0], compare);
    printf("there and back: %.1f us (%.1f to %.1f in %d rounds)\n", us[ROUNDS / 2], us[0], us[ROUNDS - 1], ROUNDS);
    return 0;
}
