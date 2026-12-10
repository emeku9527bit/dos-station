/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef ELF_DOS_AV1_PTHREAD_H
#define ELF_DOS_AV1_PTHREAD_H

#include <errno.h>
#include <stddef.h>

/* VIDEO opens exactly one decoder thread. Only the in-process locking and
 * initialization paths are available on Native32. */
typedef int pthread_t, pthread_attr_t, pthread_mutex_t, pthread_cond_t, pthread_once_t;
#define PTHREAD_ONCE_INIT 0
static inline int pthread_once(pthread_once_t *once, void (*init)(void))
{ if (!*once) { init(); *once = 1; } return 0; }
static inline int pthread_attr_init(pthread_attr_t *attr) { *attr = 0; return 0; }
static inline int pthread_attr_setstacksize(pthread_attr_t *attr, size_t bytes) { (void)attr; (void)bytes; return 0; }
static inline int pthread_attr_destroy(pthread_attr_t *attr) { (void)attr; return 0; }
static inline int pthread_mutex_init(pthread_mutex_t *mutex, const void *attr) { (void)attr; *mutex = 0; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *mutex) { (void)mutex; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *mutex) { if (*mutex) __builtin_trap(); *mutex = 1; return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *mutex) { if (!*mutex) __builtin_trap(); *mutex = 0; return 0; }
static inline int pthread_cond_init(pthread_cond_t *cond, const void *attr) { (void)attr; *cond = 0; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *cond) { (void)cond; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *cond) { (void)cond; return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *cond) { (void)cond; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex)
{ (void)cond; (void)mutex; __builtin_trap(); }
static inline int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*run)(void *), void *arg)
{ (void)thread; (void)attr; (void)run; (void)arg; return ENOSYS; }
static inline int pthread_join(pthread_t thread, void **result)
{ (void)thread; (void)result; __builtin_trap(); }

#endif
