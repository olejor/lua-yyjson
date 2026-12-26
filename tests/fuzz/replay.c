/* SPDX-License-Identifier: MIT */
/* Runs a fuzz target over the files named, without libFuzzer. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int main(int argc, char **argv)
{
    static uint8_t data[1 << 20];

    for (int i = 1; i < argc; i++) {
        FILE *file = fopen(argv[i], "rb");
        uint8_t *copy;
        size_t size;

        if (!file) {
            perror(argv[i]);
            return 1;
        }
        size = fread(data, 1, sizeof(data), file);
        fclose(file);
        /* Exactly as long as the input, so that a read past it is seen. */
        copy = malloc(size ? size : 1);
        if (!copy) {
            return 1;
        }
        for (size_t j = 0; j < size; j++) {
            copy[j] = data[j];
        }
        LLVMFuzzerTestOneInput(copy, size);
        free(copy);
    }
    printf("replay: %d inputs\n", argc - 1);
    return argc > 1 ? 0 : 1;
}
