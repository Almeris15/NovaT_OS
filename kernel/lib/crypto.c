#include <lib/crypto.h>
#include <lib/string.h>

/* BLAKE2B IV constants */
static const uint64_t blake2b_iv[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
    0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

/* Rotate right */
static inline uint64_t rotr64(uint64_t x, int n) {
    return (x >> n) | (x << (64 - n));
}

/* BLAKE2B mixing function */
static inline void blake2b_mix(uint64_t* v, int a, int b, int c, int d, uint64_t x, uint64_t y) {
    v[a] = v[a] + v[b] + x;
    v[d] = rotr64(v[d] ^ v[a], 32);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 24);
    v[a] = v[a] + v[b] + y;
    v[d] = rotr64(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 63);
}

/* BLAKE2B permutation */
static void blake2b_compress(blake2b_state_t* s, const uint8_t* block) {
    uint64_t v[16];
    uint64_t m[16];
    
    /* Copy state to v[0..7] */
    for (int i = 0; i < 8; i++) {
        v[i] = s->h[i];
    }
    
    /* Copy IV to v[8..15] */
    memcpy(v + 8, blake2b_iv, 64);
    
    /* XOR counter into v[12..13] */
    v[12] ^= s->t[0];
    v[13] ^= s->t[1];
    
    /* XOR finalization into v[14] if last block */
    v[14] ^= s->f[0];
    v[15] ^= s->f[1];
    
    /* Load message block (little-endian) */
    for (int i = 0; i < 16; i++) {
        m[i] = *(uint64_t*)(block + i * 8);
    }
    
    /* Perform 12 rounds */
    static const uint8_t sigma[12][16] = {
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15},
        {14,10, 4, 8, 9,15,13, 6, 1,12, 0, 2,11, 7, 5, 3},
        {11, 8,12, 0, 5, 2,15,13,10,14, 3, 6, 7, 1, 9, 4},
        { 7, 9, 3, 1,13,12,11,14, 2, 6, 5,10, 4, 0,15, 8},
        { 9, 0, 5, 7, 2, 4,10,15,14, 1,11,12, 6, 8, 3,13},
        { 2,12, 6,10, 0,11, 8, 3, 4,13, 7, 5,15,14, 1, 9},
        {12, 5, 1,15,14,13, 4,10, 0, 7, 6, 3, 9, 2, 8,11},
        {13,11, 7,14,12, 1, 3, 9, 5, 0,15, 4, 8, 6, 2,10},
        { 6,15,14, 9,11, 3, 0, 8,12, 2,13, 7, 1, 4,10, 5},
        {10, 2, 8, 4, 7, 6, 1, 5,15,11, 9,14, 3,12,13, 0},
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15},
        {14,10, 4, 8, 9,15,13, 6, 1,12, 0, 2,11, 7, 5, 3}
    };
    
    for (int r = 0; r < 12; r++) {
        /* Column step */
        blake2b_mix(v, 0, 4, 8, 12, m[sigma[r][0]], m[sigma[r][1]]);
        blake2b_mix(v, 1, 5, 9, 13, m[sigma[r][2]], m[sigma[r][3]]);
        blake2b_mix(v, 2, 6, 10, 14, m[sigma[r][4]], m[sigma[r][5]]);
        blake2b_mix(v, 3, 7, 11, 15, m[sigma[r][6]], m[sigma[r][7]]);
        /* Diagonal step */
        blake2b_mix(v, 0, 5, 10, 15, m[sigma[r][8]], m[sigma[r][9]]);
        blake2b_mix(v, 1, 6, 11, 12, m[sigma[r][10]], m[sigma[r][11]]);
        blake2b_mix(v, 2, 7, 8, 13, m[sigma[r][12]], m[sigma[r][13]]);
        blake2b_mix(v, 3, 4, 9, 14, m[sigma[r][14]], m[sigma[r][15]]);
    }
    
    /* XOR v back into state */
    for (int i = 0; i < 8; i++) {
        s->h[i] ^= v[i] ^ v[i + 8];
    }
}

void blake2b_init(blake2b_state_t* s, size_t outlen) {
    memset(s, 0, sizeof(*s));
    memcpy(s->h, blake2b_iv, 64);
    
    /* Parameter block: digest_length (byte 0), key_length = 0, fanout = 1,
     * depth = 1, all little-endian. */
    s->h[0] ^= 0x01010000ULL ^ (uint64_t)(outlen & 0xFF);
}

void blake2b_update(blake2b_state_t* s, const void* in, size_t len) {
    const uint8_t* p = (const uint8_t*)in;

    /* Compress only while more input follows: a block that ends exactly on the
     * 128-byte boundary must stay buffered so blake2b_final() can flag it as
     * the last block. */
    if (s->buf_len + len > 128) {
        size_t fill = 128 - s->buf_len;
        memcpy(s->buf + s->buf_len, p, fill);
        s->t[0] += 128;
        if (s->t[0] < 128) s->t[1]++;
        blake2b_compress(s, s->buf);
        s->buf_len = 0;
        p += fill;
        len -= fill;

        while (len > 128) {
            s->t[0] += 128;
            if (s->t[0] < 128) s->t[1]++;
            blake2b_compress(s, p);
            p += 128;
            len -= 128;
        }
    }

    memcpy(s->buf + s->buf_len, p, len);
    s->buf_len += len;
}

void blake2b_final(blake2b_state_t* s, void* out, size_t outlen) {
    /* Pad buffer with zeros */
    memset(s->buf + s->buf_len, 0, 128 - s->buf_len);
    
    /* Update counter for final block */
    s->t[0] += s->buf_len;
    if (s->t[0] < (uint64_t)s->buf_len) s->t[1]++;
    
    /* Set finalization flag */
    s->f[0] = ~0ULL;
    
    /* Process final block */
    blake2b_compress(s, s->buf);
    
    /* Output hash (little-endian) */
    for (size_t i = 0; i < outlen; i++) {
        ((uint8_t*)out)[i] = (s->h[i >> 3] >> (8 * (i & 7))) & 0xFF;
    }
}

void blake2b(void* out, size_t outlen, const void* in, size_t len) {
    blake2b_state_t s;
    blake2b_init(&s, outlen);
    blake2b_update(&s, in, len);
    blake2b_final(&s, out, outlen);
}
