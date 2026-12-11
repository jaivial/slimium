/* Minimal QR decoder for on-screen codes. bits: w*h pixels, row-major, 1 = dark, packed MSB first.
 * Writes the decoded text (NUL-terminated) and returns its length, or -1. */
#ifndef SLIM_QR_H
#define SLIM_QR_H
#include <stddef.h>
int qr_decode(const unsigned char *bits, int w, int h, char *out, size_t outn);
#endif
