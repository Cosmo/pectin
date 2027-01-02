// Force binary standard streams before entering the upstream host converter.
#include <stdio.h>
#include <io.h>
#include <fcntl.h>
extern int run_pectin_converter(void);
int main(void) {
    if (_setmode(_fileno(stdin),_O_BINARY)==-1 || _setmode(_fileno(stdout),_O_BINARY)==-1) return 1;
    return run_pectin_converter();
}
#define main run_pectin_converter
