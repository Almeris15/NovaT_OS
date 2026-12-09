#ifndef _TPM_H
#define _TPM_H

#include <stdint.h>

#ifndef TPM_TEST
#define TPM_TEST 0
#endif

int tpm_init(void);
int tpm_is_ready(void);
int tpm_pcr_read(uint32_t pcr, uint8_t digest[32]);
int tpm_pcr_extend(uint32_t pcr, const uint8_t digest[32]);
int tpm_get_random(uint8_t* buffer, uint16_t requested, uint16_t* received);

#if TPM_TEST
int tpm_selftest(void);
#endif

#endif
