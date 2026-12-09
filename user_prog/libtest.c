/* U1 shared object: exported functions resolved by the kernel dynamic linker
 * for both DT_NEEDED (ld.so) and runtime dlopen/dlsym. Self-contained: it has
 * no DT_NEEDED dependencies, so the interpreter and dlopen paths exercise the
 * same relocation engine without needing a second library. */

int libtest_value(void) {
    return 42;
}

int libtest_add(int a, int b) {
    return a + b;
}
