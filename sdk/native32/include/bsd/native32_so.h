/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef BSD_NATIVE32_SO_H
#define BSD_NATIVE32_SO_H

#include <bsd/native32_v2.h>

enum bsd32_so_kind { BSD32_SO_FUNCTION, BSD32_SO_OBJECT };
#define BSD32_SO_MAX_BORROWS 8u

/* Initialize once with {0} at a stable address. The SDK owns the fields.
 * Serialize access to the record across application threads. */
struct bsd32_so {
  uint64_t region;
  uintptr_t base;
  const unsigned char *strings, *symbols;
  size_t string_bytes, symbol_count;
  uint64_t last_token, borrows[BSD32_SO_MAX_BORROWS];
};

struct bsd32_so_symbol {
  const struct bsd32_so *owner;
  uint64_t token;
  uintptr_t address;
  size_t bytes;
};

/* Load the private graph from an ASCII case-insensitive absolute drive-root
 * path on the PAE/NX Native32 v2 profile. Return a Native32 v2 status. */
int bsd32_so_open(struct bsd32_so *module, const char *path);

/* Hold the borrow through every call or access derived from the address. */
int bsd32_so_borrow(struct bsd32_so *, const char *, enum bsd32_so_kind, struct bsd32_so_symbol *);
int bsd32_so_return(struct bsd32_so *, const struct bsd32_so_symbol *);

/* Return ERROR_BUSY while any symbol is borrowed. */
int bsd32_so_close(struct bsd32_so *);

#endif
