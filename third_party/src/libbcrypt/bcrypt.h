/*
 * GalaxyFramework portable bcrypt public header.
 *
 * This header is project-authored. It declares the public API surface that
 * the GalaxyFramework account module consumes. The implementations of
 * bcrypt_gensalt() and bcrypt() live in bcrypt.c (extracted verbatim from the
 * OpenBSD source tree, lib/libc/crypt/bcrypt.c). The portable compatibility
 * shim (arc4random_buf backed by OpenSSL RAND_bytes) lives in
 * portable_wrapper.c.
 *
 * Licensed under the same terms as the OpenBSD bcrypt implementation
 * (ISC-style license, compatible with closed-source commercial use). See the
 * license block at the top of bcrypt.c for details.
 */
#ifndef GALAXY_BCRYPT_H
#define GALAXY_BCRYPT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Maximum output lengths. bcrypt() and bcrypt_gensalt() both return pointers
 * into static buffers, so callers must copy the result out before the next
 * call. Buffers sized BCRYPT_HASHSIZE / BCRYPT_GENSALT_SIZE are sufficient.
 */
#define BCRYPT_HASHSIZE     64
#define BCRYPT_GENSALT_SIZE 32

/*
 * Generate a salt string for use with bcrypt(). The cost parameter controls
 * the work factor (2^cost iterations); values from 4 to 31 are accepted.
 * GalaxyFramework uses cost=12 by default (see security.bcrypt_cost in the
 * server configuration).
 *
 * Returns a pointer to a NUL-terminated salt string in a static buffer on
 * success, or NULL on failure (invalid cost). The buffer is overwritten on
 * the next call, so callers must copy the result out immediately.
 */
char *bcrypt_gensalt(unsigned char cost);

/*
 * Hash a password with the given salt. The salt string must have been
 * produced by bcrypt_gensalt() or follow the "$2b$cost$salt" format.
 *
 * Returns a pointer to a NUL-terminated hash string in a static buffer on
 * success, or NULL on failure. The buffer is overwritten on the next call,
 * so callers must copy the result out immediately.
 */
char *bcrypt(const char *pass, const char *salt);

/*
 * High-level convenience wrappers. bcrypt_newhash() generates a random salt
 * and hashes the password; bcrypt_checkpass() verifies a password against an
 * existing hash. These are the preferred entry points for the GalaxyFramework
 * account module.
 *
 * bcrypt_newhash: returns 0 on success (hash filled), -1 on failure.
 * bcrypt_checkpass: returns 0 on match, -1 on mismatch or failure (errno
 *                   set to EACCES on mismatch).
 */
int bcrypt_newhash(const char *pass, int log_rounds, char *hash, size_t hashlen);
int bcrypt_checkpass(const char *pass, const char *goodhash);

#ifdef __cplusplus
}
#endif

#endif /* GALAXY_BCRYPT_H */
