#ifndef QURAN_CLOCK_H
#define QURAN_CLOCK_H

#include <time.h>

/* A clock that only goes forward, for delays and timeouts. The console's
   clock_gettime is libkernel's, which takes FreeBSD's clock numbers, while
   the OpenOrbis headers give CLOCK_MONOTONIC Linux's number, 1: FreeBSD's
   CLOCK_VIRTUAL, the process's own CPU time, which hardly moves while it
   waits (a held key never repeated, a timeout never came). FreeBSD's
   CLOCK_MONOTONIC is 4. */
#ifdef QR_PS4
#define QR_CLOCK_MONOTONIC 4
#else
#define QR_CLOCK_MONOTONIC CLOCK_MONOTONIC
#endif

/* Milliseconds since some fixed point. */
static inline long long clock_now_ms(void)
{
    struct timespec ts;
    if(clock_gettime(QR_CLOCK_MONOTONIC, &ts) != 0)
        clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The CPU time the process used, user and system, in milliseconds:
   FreeBSD's CLOCK_PROF (2) on the console. */
#ifdef QR_PS4
#define QR_CLOCK_CPU 2
#else
#define QR_CLOCK_CPU CLOCK_PROCESS_CPUTIME_ID
#endif

static inline long long clock_cpu_ms(void)
{
    struct timespec ts;
    if(clock_gettime(QR_CLOCK_CPU, &ts) != 0)
        return -1;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The CPU time the calling thread used, in microseconds, or -1:
   FreeBSD's CLOCK_THREAD_CPUTIME_ID (14) on the console. */
#ifdef QR_PS4
#define QR_CLOCK_THREAD_CPU 14
#else
#define QR_CLOCK_THREAD_CPU CLOCK_THREAD_CPUTIME_ID
#endif

static inline long long clock_thread_cpu_us(void)
{
    struct timespec ts;
    if(clock_gettime(QR_CLOCK_THREAD_CPU, &ts) != 0)
        return -1;
    return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* The wall-clock time ms from now, for pthread_cond_timedwait(). */
static inline void clock_deadline_in(struct timespec* t, long ms)
{
    clock_gettime(CLOCK_REALTIME, t);
    t->tv_sec += ms / 1000;
    t->tv_nsec += (ms % 1000) * 1000000L;
    if(t->tv_nsec >= 1000000000L)
    {
        t->tv_sec++;
        t->tv_nsec -= 1000000000L;
    }
}

#endif
