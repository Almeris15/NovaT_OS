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
        {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15},
        {14,10,4,8,9,15,13,6,1,12,0,2,11,5,8,7},
        {11,8,12,2,10,14,4,7,6,5,15,1,13,11,5,12},
        {5,0,15,4,8,6,2,1,9,14,3,12,11,10,13,8},
        {6,4,3,11,10,15,9,14,8,1,2,7,0,6,13,11},
        {9,14,11,6,8,15,11,0,6,8,4,5,3,12,7,15},
        {10,0,6,13,15,5,2,11,4,1,7,6,0,4,13,10},
        {15,1,13,4,5,10,0,7,6,15,3,1,8,4,15,14},
        {2,7,14,5,6,9,34,8,1,4,0,11,8,6,2,4},
        {8,9,4,1,15,14,7,6,0,10,5,4,7,6,1,5},
        {10,15,7,11,8,6,4,1,14,0,6,7,13,9,4,8},
        {9,0,5,7,6,13,14,5,12,2,8,4,3,0,1,10}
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
    
    /* Tweak h[0] for output length (parameter block byte 0) */
    s->h[0] ^= 0x01010000 ^ (outlen << 8);
}

void blake2b_update(blake2b_state_t* s, const void* in, size_t len) {
    const uint8_t* p = (const uint8_t*)in;
    
    while (len > 0) {
        size_t take = (len > 128 - s->buf_len) ? (128 - s->buf_len) : len;
        memcpy(s->buf + s->buf_len, p, take);
        s->buf_len += take;
        p += take;
        len -= take;
        
        if (s->buf_len == 128) {
            s->t[0] += 128;
            if (s->t[0] < 128) s->t[1]++;
            blake2b_compress(s, s->buf);
            s->buf_len = 0;
        }
    }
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
