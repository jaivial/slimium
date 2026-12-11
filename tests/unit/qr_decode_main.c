#include "qr.h"
#include <stdio.h>
#include <stdlib.h>
int main(void) {   /* stdin: "w h\n" then w*h chars '0'/'1' per test, repeated; prints decoded or FAIL */
    int w, h;
    while (scanf("%d %d", &w, &h) == 2) {
        unsigned char *b = calloc((size_t)w * h / 8 + 1, 1); char c; size_t i = 0;
        while (i < (size_t)w * h && scanf(" %c", &c) == 1) { if (c == '1') b[i / 8] |= (unsigned char)(0x80 >> (i % 8)); i++; }
        char out[4096]; int r = qr_decode(b, w, h, out, sizeof out);
        printf("%s\n", r > 0 ? out : "<<FAIL>>"); free(b);
    }
    return 0;
}
