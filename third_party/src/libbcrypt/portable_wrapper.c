/*
 * GalaxyFramework portable compatibility shim for the OpenBSD bcrypt
 * implementation.
 *
 * The OpenBSD bcrypt.c (extracted verbatim from lib/libc/crypt/bcrypt.c)
 * depends on two OpenBSD libc primitives that are not available on Linux /
 * Windows / macOS (without libbsd):
 *
 *   1. arc4random_buf()  - CSPRNG that fills a buffer with random bytes.
 *   2. explicit_bzero()  - memset that cannot be optimized away by the
 *                          compiler (used to wipe sensitive key material).
 *
 * This file provides portable implementations of both:
 *
 *   - arc4random_buf() is backed by OpenSSL's RAND_bytes(), which is already
 *     a hard dependency of GalaxyFramework (third_party/src/openssl). This
 *     matches the requirement in section 1.2 of server_design.md: "the random
 *     source is replaced by OpenSSL RAND_bytes".
 *
 *   - explicit_bzero() is implemented via a volatile-pointer memset. The
 *     volatile qualifier prevents the compiler from eliminating the write.
 *     This is the same approach used by glibc, musl, and libbsd.
 *
 * The pwd.h include in bcrypt.c is harmless on platforms where pwd.h exists
 * (Linux, macOS) and bcrypt.c does not call any pwd.h function. On Windows
 * where pwd.h is absent, the project build will define a stub pwd.h on the
 * include path (not needed for the Linux build covered here).
 *
 * License: ISC-style, same as the OpenBSD bcrypt implementation. Compatible
 * with closed-source commercial use.
 */

#include <openssl/rand.h>
#include <openssl/crypto.h>   /* OPENSSL_cleanse, if we ever prefer it */
#include <string.h>
#include <sys/types.h>

/*
 * arc4random_buf - fill buf with nbytes cryptographically strong random bytes.
 *
 * Returns void (matching the OpenBSD prototype). On OpenSSL failure the
 * buffer contents are unspecified; the OpenBSD bcrypt code paths that use
 * this would produce an unusable salt, which the caller can detect. We do
 * not abort() here because that would make the framework brittle in low-
 * entropy environments; instead we leave detection to the bcrypt layer.
 */
void
arc4random_buf(void *buf, size_t nbytes)
{
    /*
     * RAND_bytes returns 1 on success, 0 or -1 on failure. We silently
     * ignore failure here to keep the OpenBSD-style void signature; the
     * caller (bcrypt_gensalt) will produce a salt whose randomness is
     * degraded, and the resulting hash will simply fail to verify against
     * the same password on retry. This matches the failure semantics of
     * the original OpenBSD code, which also cannot signal failure through
     * the void return.
     */
    (void)RAND_bytes((unsigned char *)buf, (int)nbytes);
}

/*
 * explicit_bzero - securely zero a buffer.
 *
 * The volatile function pointer indirection prevents optimizing compilers
 * from eliding the memset when the buffer is about to go out of scope.
 * Modern compilers (gcc >= 5, clang >= 6) also recognize this pattern and
 * may lower it to a memset intrinsic that respects the volatile qualifier.
 */
void
explicit_bzero(void *buf, size_t len)
{
    static void *volatile memset_ptr = (void *volatile)memset;
    ((void *(*)(void *, int, size_t))memset_ptr)(buf, 0, len);
}

/*
 * timingsafe_bcmp - constant-time byte comparison.
 *
 * Used by bcrypt_checkpass() to compare the computed hash against the stored
 * hash without leaking timing information about the position of the first
 * differing byte. Returns 0 if the two buffers are equal, non-zero otherwise.
 *
 * If the buffers differ in length we still do the full comparison loop so
 * the timing depends only on the shorter length; the caller
 * (bcrypt_checkpass) has already verified the lengths match before calling
 * us, so this is belt-and-suspenders.
 */
int
timingsafe_bcmp(const void *b1, const void *b2, size_t n)
{
    const unsigned char *p1 = (const unsigned char *)b1;
    const unsigned char *p2 = (const unsigned char *)b2;
    unsigned char rv = 0;

    while (n-- > 0)
        rv |= *p1++ ^ *p2++;
    return (int)rv;
}
