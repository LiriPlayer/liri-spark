#pragma once
// Liri Spark: replaces densaugeo/base64 (only the one call MeshCore needs)
#include <mbedtls/base64.h>
static inline unsigned int decode_base64(const unsigned char *in, unsigned int len, unsigned char *out) {
    size_t n = 0;
    return mbedtls_base64_decode(out, 32, &n, in, len) == 0 ? (unsigned int)n : 0;
}
