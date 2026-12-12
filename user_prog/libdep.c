/* U1 dependency fixture: unloading this object must release its reference to
 * libtest.so as well. */
extern int libtest_value(void);

int libdep_value(void) {
    return libtest_value();
}
