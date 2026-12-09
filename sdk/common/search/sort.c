/* SPDX-License-Identifier: BSD-2-Clause */
#include <bsd/stdlib.h>
#include <stdint.h>

typedef int compare_fn(const void *, const void *);

__attribute__((visibility("hidden")))
void *pico_bsearch_impl(const void *key, const void *base, size_t count, size_t size,
                       compare_fn *compare);

void *bsearch(const void *key, const void *base, size_t count, size_t size,
              compare_fn *compare)
{
    if (count == 0 || size == 0 || count > PTRDIFF_MAX / size)
        return NULL;
    return pico_bsearch_impl(key, base, count, size, compare);
}

static void swap(unsigned char *first, unsigned char *second, size_t size)
{
    for (size_t byte = 0; byte < size; ++byte) {
        unsigned char value = first[byte];
        first[byte] = second[byte];
        second[byte] = value;
    }
}

static void sift_down(unsigned char *base, size_t root, size_t count, size_t size,
                      compare_fn *compare)
{
    while (root < count / 2) {
        size_t child = 2 * root + 1;
        if (child + 1 < count &&
            compare(base + child * size, base + (child + 1) * size) < 0)
            ++child;
        if (compare(base + root * size, base + child * size) >= 0)
            return;
        swap(base + root * size, base + child * size, size);
        root = child;
    }
}

void qsort(void *base, size_t count, size_t size, compare_fn *compare)
{
    if (count < 2 || size == 0 || count > PTRDIFF_MAX / size)
        return;

    unsigned char *bytes = base;
    for (size_t parent = count / 2; parent > 0; --parent)
        sift_down(bytes, parent - 1, count, size, compare);
    for (size_t remaining = count - 1; remaining > 0; --remaining) {
        swap(bytes, bytes + remaining * size, size);
        sift_down(bytes, 0, remaining, size, compare);
    }
}
