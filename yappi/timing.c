#include "timing.h"

static clock_type_t g_clock_type = CPU_CLOCK;

int set_timing_clock_type(clock_type_t type)
{
    // validate
    if ((type != WALL_CLOCK) && (type != CPU_CLOCK))
    {
        return 0;
    }

    g_clock_type = type;

    return 1;
}

clock_type_t get_timing_clock_type(void)
{
    return g_clock_type;
}

#if !defined(_WINDOWS)
static long long gettimeofday_usec(void)
{
    struct timeval tv;
    long long rc;
#ifdef GETTIMEOFDAY_NO_TZ
    gettimeofday(&tv);
#else
    gettimeofday(&tv, (struct timezone *)NULL);
#endif
    rc = tv.tv_sec;
    rc = rc * 1000000 + tv.tv_usec;
    return rc;
}
#endif

#if defined(USE_HYBRID_CPU_CLOCK)

#define HYBRID_MAX_FAST_READS 256U

static pthread_once_t g_hybrid_init_once = PTHREAD_ONCE_INIT;
static unsigned long long g_fork_gen = 1;

static void
hybrid_atfork_child(void)
{
    g_fork_gen++;
}

#if defined(_MACH)
static mach_timebase_info_data_t g_mach_tb = {1, 1};

static void
hybrid_global_init(void)
{
    mach_timebase_info(&g_mach_tb);
    if (g_mach_tb.denom == 0) {
        g_mach_tb.numer = 1;
        g_mach_tb.denom = 1;
    }
    pthread_atfork(NULL, NULL, hybrid_atfork_child);
}

static long long
fast_monotonic_ns(void)
{
    uint64_t t;
    pthread_once(&g_hybrid_init_once, hybrid_global_init);
    t = mach_absolute_time();
    if (g_mach_tb.numer == g_mach_tb.denom) {
        return (long long)t;
    }
    return (long long)((t / g_mach_tb.denom) * g_mach_tb.numer +
                       ((t % g_mach_tb.denom) * g_mach_tb.numer) / g_mach_tb.denom);
}
#else
static void
hybrid_global_init(void)
{
    pthread_atfork(NULL, NULL, hybrid_atfork_child);
}

static long long
fast_monotonic_ns(void)
{
    struct timespec tp;
    pthread_once(&g_hybrid_init_once, hybrid_global_init);
    if (clock_gettime(CLOCK_MONOTONIC, &tp) != 0) {
        return -1;
    }
    return (long long)tp.tv_sec * 1000000000LL + tp.tv_nsec;
}
#endif

static long long
real_thread_cpu_ns(void)
{
    struct timespec tp;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &tp) != 0) {
        return -1;
    }
    return (long long)tp.tv_sec * 1000000000LL + tp.tv_nsec;
}

static Y_THREAD_LOCAL unsigned long long tl_fork_gen = 0;
static Y_THREAD_LOCAL long long tl_last_wall_ns = 0;
static Y_THREAD_LOCAL long long tl_last_real_cpu_ns = 0;
static Y_THREAD_LOCAL long long tl_est_cpu_ns = 0;
static Y_THREAD_LOCAL long long tl_virtual_cpu_ns = 0;
static Y_THREAD_LOCAL unsigned int tl_fast_reads = 0;
static Y_THREAD_LOCAL int tl_force_sync = 0;

void
tickcount_mark_sync_needed(void)
{
    tl_force_sync = 1;
}

/*
 * Preemption-guarded hybrid per-thread CPU clock.
 *
 * Within short, uninterrupted execution windows (< max_fast_wall_ns and fewer
 * than HYBRID_MAX_FAST_READS consecutive fast reads), wall-clock delta equals
 * thread CPU delta and avoids a kernel syscall. Any longer gap (sleep, I/O,
 * lock wait, OS preemption), sticky sync request (context switch, callback,
 * direct tickcount()), or periodic anchor resyncs tl_est_cpu_ns unconditionally
 * against CLOCK_THREAD_CPUTIME_ID while keeping tl_virtual_cpu_ns monotonic
 * with bounded drift (at most one fast window).
 */
static long long
hybrid_cpu_tickcount(int force_sync, long long max_fast_wall_ns)
{
    long long w;
    long long rc;

    if (tl_fork_gen != g_fork_gen) {
        pthread_once(&g_hybrid_init_once, hybrid_global_init);
        rc = real_thread_cpu_ns();
        if (rc < 0) {
            return 0;
        }
        tl_fork_gen = g_fork_gen;
        tl_last_real_cpu_ns = rc;
        tl_est_cpu_ns = rc;
        tl_virtual_cpu_ns = rc;
        tl_last_wall_ns = fast_monotonic_ns();
        tl_fast_reads = 0;
        tl_force_sync = 0;
        return tl_virtual_cpu_ns;
    }

    if (!force_sync && !tl_force_sync) {
        w = fast_monotonic_ns();
        if (w >= 0 && tl_last_wall_ns >= 0) {
            long long dw = w - tl_last_wall_ns;
            if (dw >= 0 && dw < max_fast_wall_ns &&
                ++tl_fast_reads < HYBRID_MAX_FAST_READS) {
                tl_last_wall_ns = w;
                tl_est_cpu_ns += dw;
                if (tl_est_cpu_ns > tl_virtual_cpu_ns) {
                    tl_virtual_cpu_ns = tl_est_cpu_ns;
                }
                return tl_virtual_cpu_ns;
            }
        }
    }

    rc = real_thread_cpu_ns();
    if (rc >= 0) {
        tl_est_cpu_ns = rc;
        if (rc < tl_last_real_cpu_ns || rc > tl_virtual_cpu_ns) {
            tl_virtual_cpu_ns = rc;
        }
        tl_last_real_cpu_ns = rc;
    }
    tl_last_wall_ns = fast_monotonic_ns();
    tl_fast_reads = 0;
    tl_force_sync = 0;
    return tl_virtual_cpu_ns;
}

#else

void
tickcount_mark_sync_needed(void)
{
}

#endif /* USE_HYBRID_CPU_CLOCK */

#if defined(_WINDOWS)

long long
tickcount(void)
{
    LARGE_INTEGER li;
    FILETIME ftCreate, ftExit, ftKernel, ftUser;

    if (g_clock_type == CPU_CLOCK) {
        GetThreadTimes(GetCurrentThread(), &ftCreate, &ftExit, &ftKernel, &ftUser);
        li.LowPart = ftKernel.dwLowDateTime+ftUser.dwLowDateTime;
        li.HighPart = ftKernel.dwHighDateTime+ftUser.dwHighDateTime;
    } else if (g_clock_type == WALL_CLOCK) {
        QueryPerformanceCounter(&li);
    }
    return li.QuadPart;
}

long long
tickcount_event(long long max_fast_wall_ns)
{
    (void)max_fast_wall_ns;
    return tickcount();
}

double
tickfactor(void)
{
    LARGE_INTEGER li;

    if (g_clock_type == WALL_CLOCK) {
        if (QueryPerformanceFrequency(&li)) {
            return 1.0 / li.QuadPart;
        } else {
            return 0.000001;
        }
    } else if (g_clock_type == CPU_CLOCK) {
        return 0.0000001;
    }

    return 0.0000001; // for suppressing warning: all paths must return a value
}

#elif defined(_MACH)

long long
tickcount_event(long long max_fast_wall_ns)
{
    long long rc;

    rc = 0;
    if (g_clock_type == CPU_CLOCK) {
#if defined(USE_HYBRID_CPU_CLOCK)
        rc = hybrid_cpu_tickcount(0, max_fast_wall_ns);
#elif defined(USE_CLOCK_TYPE_CLOCKGETTIME)
        struct timespec tp;
        (void)max_fast_wall_ns;
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &tp) == 0) {
            rc = tp.tv_sec;
            rc = rc * 1000000000 + tp.tv_nsec;
        }
#else
        thread_basic_info_t tinfo_b;
        thread_info_data_t tinfo_d;
        mach_msg_type_number_t tinfo_cnt;
        (void)max_fast_wall_ns;

        tinfo_cnt = THREAD_INFO_MAX;
        if (thread_info(pthread_mach_thread_np(pthread_self()), THREAD_BASIC_INFO,
                (thread_info_t)tinfo_d, &tinfo_cnt) == KERN_SUCCESS)
        {
            tinfo_b = (thread_basic_info_t)tinfo_d;

            if (!(tinfo_b->flags & TH_FLAGS_IDLE))
            {
                rc = (tinfo_b->user_time.seconds + tinfo_b->system_time.seconds);
                rc = (rc * 1000000) + (tinfo_b->user_time.microseconds + tinfo_b->system_time.microseconds);
            }
        }
#endif
    } else if (g_clock_type == WALL_CLOCK) {
        rc = gettimeofday_usec();
    }
    return rc;
}

long long
tickcount(void)
{
#if defined(USE_HYBRID_CPU_CLOCK)
    if (g_clock_type == CPU_CLOCK) {
        return hybrid_cpu_tickcount(1, 0);
    }
#endif
    return tickcount_event(0);
}

double
tickfactor(void)
{
    if (g_clock_type == CPU_CLOCK) {
#if defined(USE_CLOCK_TYPE_CLOCKGETTIME)
        return 0.000000001;
#else
        return 0.000001;
#endif
    }
    return 0.000001;
}

#elif defined(_UNIX)

long long
tickcount_event(long long max_fast_wall_ns)
{
    long long rc;

    rc = 0; // suppress "may be uninitialized" warning
    if (g_clock_type == CPU_CLOCK) {
#if defined(USE_HYBRID_CPU_CLOCK)
        rc = hybrid_cpu_tickcount(0, max_fast_wall_ns);
#elif defined(USE_CLOCK_TYPE_CLOCKGETTIME)
        struct timespec tp;
        (void)max_fast_wall_ns;

        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &tp);
        rc = tp.tv_sec;
        rc = rc * 1000000000 + (tp.tv_nsec);
#elif (defined(USE_CLOCK_TYPE_RUSAGE) && defined(RUSAGE_WHO))
        struct rusage usage;
        (void)max_fast_wall_ns;

        getrusage(RUSAGE_WHO, &usage);
        rc = (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec);
        rc = (rc * 1000000) + (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec);
#endif
    } else if (g_clock_type == WALL_CLOCK) {
        rc = gettimeofday_usec();
    }
    return rc;
}

long long
tickcount(void)
{
#if defined(USE_HYBRID_CPU_CLOCK)
    if (g_clock_type == CPU_CLOCK) {
        return hybrid_cpu_tickcount(1, 0);
    }
#endif
    return tickcount_event(0);
}

double
tickfactor(void)
{
    if (g_clock_type == CPU_CLOCK) {
#if defined(USE_CLOCK_TYPE_CLOCKGETTIME)
            return 0.000000001;
#elif defined(USE_CLOCK_TYPE_RUSAGE)
            return 0.000001;
#endif
    } else if (g_clock_type == WALL_CLOCK) {
        return 0.000001;
    }

    return 1.0; // suppress "reached end of non-void function" warning
}

#endif /* *nix */
