#ifndef YTIMING_H
#define YTIMING_H

#include "config.h"

#if defined(_WINDOWS)
#include <windows.h>

#define USE_CLOCK_TYPE_GETTHREADTIMES

#elif defined(_MACH)

#include <AvailabilityMacros.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_info.h>
#include <pthread.h>
#include <sys/time.h>
#include <time.h>

#if defined(CLOCK_THREAD_CPUTIME_ID) && \
    (!defined(__MAC_OS_X_VERSION_MIN_REQUIRED) || __MAC_OS_X_VERSION_MIN_REQUIRED >= 101200)
#define USE_CLOCK_TYPE_CLOCKGETTIME
#define USE_HYBRID_CPU_CLOCK
#else
#define USE_CLOCK_TYPE_THREADINFO
#endif

#elif defined(_UNIX)

#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/resource.h>

/*
    Policy of clock usage on *nix systems is as follows:

    1)  If clock_gettime() is possible, then use it, it has nanosecond
        resolution. It is available in >Linux 2.6.0.
    2)  If get_rusage() is possible use that. >Linux 2.6.26 and Solaris have that.
*/
#if (defined(_POSIX_THREAD_CPUTIME) && defined(LIB_RT_AVAILABLE))
#define USE_CLOCK_TYPE_CLOCKGETTIME
#if defined(CLOCK_MONOTONIC)
#define USE_HYBRID_CPU_CLOCK
#endif
#elif (defined(RUSAGE_THREAD) || defined(RUSAGE_LWP))
#define USE_CLOCK_TYPE_RUSAGE
    #if defined(RUSAGE_LWP)
        #define RUSAGE_WHO RUSAGE_LWP
    #elif defined(RUSAGE_THREAD)
        #define RUSAGE_WHO RUSAGE_THREAD
    #else
        #error "No OS API found for getting cpu time per thread."
    #endif
#endif
#endif

#if defined(USE_HYBRID_CPU_CLOCK)
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_THREADS__)
#define Y_THREAD_LOCAL _Thread_local
#elif defined(__GNUC__) || defined(__clang__)
#define Y_THREAD_LOCAL __thread
#else
#undef USE_HYBRID_CPU_CLOCK
#endif
#endif

#define HYBRID_CPU_PY_THRESHOLD_NS 20000LL
#define HYBRID_CPU_CRETURN_THRESHOLD_NS 1000LL

typedef enum
{
    WALL_CLOCK = 0x00,
    CPU_CLOCK = 0x01,
}clock_type_t;

long long tickcount(void);
long long tickcount_event(long long max_fast_wall_ns);
void tickcount_mark_sync_needed(void);
double tickfactor(void);
int set_timing_clock_type(clock_type_t type);
clock_type_t get_timing_clock_type(void);

#endif
