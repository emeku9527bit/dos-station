/* Types used by upstream debug-only helpers, omitted from the native link. */
#include <stddef.h>
typedef struct Dav1dFile FILE;
extern FILE *stdout, *stderr;
FILE *fopen(const char *, const char *);
size_t fwrite(const void *, size_t, size_t, FILE *);
int fclose(FILE *);
int printf(const char *, ...);
int fprintf(FILE *, const char *, ...);
int fputs(const char *, FILE *);
int fputc(int, FILE *);
