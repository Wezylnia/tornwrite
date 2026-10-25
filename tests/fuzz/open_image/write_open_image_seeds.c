#include <stdio.h>

#include "open_image_run.h"

/* Writes the seed images of the corrupted-image run to the directory that argv[1] names. */
int main(int argc, char **argv)
{
    if (argc != 2) {
        (void)fprintf(stderr, "usage: %s <directory>\n", argv[0]);
        return 2;
    }
    if (open_image_write_seeds(argv[1]) != 0) {
        (void)fprintf(stderr, "cannot write the seed images to %s\n", argv[1]);
        return 1;
    }
    return 0;
}
