#ifndef _CPUID_H
#define _CPUID_H

/* The real CPUID definitions live in kernel/include/arch/x86_64/cpuid.h. This
 * forwarding header exists because the build puts -Ikernel before
 * -Ikernel/include, so <arch/x86_64/cpuid.h> resolves here first. Keep this in
 * sync instead of maintaining a second, stubbed copy. */
#include "../../include/arch/x86_64/cpuid.h"

#endif /* _CPUID_H */