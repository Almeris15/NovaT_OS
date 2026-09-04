#ifndef _CRYPTO_H
#define _CRYPTO_H

#include <stdint.h>
#include <stddef.h>

/* BLAKE2B hasher state */
typedef struct {
    uint64_t h[8];           /* Hash state */
    uint64_t t[2];           /* Message byte counter */
    uint64_t f[2];           /* Finalization flags */
    uint8_t buf[128];        /* Input buffer */
    size_t buf_len;          /* Bytes in buffer */
} blake2b_state_t;

/* Initialize BLAKE2B with output size (typically 32 for 256-bit) */
void blake2b_init(blake2b_state_t* s, size_t outlen);

/* Update hash with data */
void blake2b_update(blake2b_state_t* s, const void* in, size_t len);

/* Finalize and output hash */
void blake2b_final(blake2b_state_t* s, void* out, size_t outlen);

/* All-in-one: hash data directly */
void blake2b(void* out, size_t outlen, const void* in, size_t len);

#endif
