/* Big blocks (64 KB and up: a texture's levels, a background's pack read,
 * a sound's file, the renderer's upload staging) from the kernel's pages
 * (4 KB each) instead of newlib's heap, each given back whole when freed.
 * xsdk's sbrk returns only the heap's top, so a 10 MB block freed between
 * smaller live ones stayed the heap's: a console session's heap held 139 MB
 * with 97 in use (each shop's 10 MB backdrop took more), and the GPU's
 * memory ran out (a texture made again and again after a save and quit).
 * From 1 MB up only, the small textures and sounds read by the hundred at a
 * warm-up still left the heap 44 MB over what it used, and act 3's shops ran
 * out again (rp108). The blocks are found by their address in a table hashed
 * on it (a free of any pointer looks there).
 *
 * The link wraps malloc, free, realloc, calloc, memalign, newlib's _free_r
 * and _realloc_r, and sbrk (CMakeLists.txt). A block this file did not make
 * goes to newlib's free. Without the kernel's pages a big block comes from
 * the heap as before (counted: spire_big_fallbacks).
 *
 * rp118 (the first run to reach act 3's boss): newlib's heap held 177 MB
 * with 82 in use when the Queen's textures found no memory, and big blocks
 * never passed 21 MB the whole session. xsdk's sbrk reserved all the free
 * memory at the first malloc (~360 MB of the title's 767 MB of address
 * space), the logic's linear memory 384 MB, and the kernel's pages had ~21
 * MB of address space left: past it every big block (sounds, pack reads)
 * fell back to newlib's heap and left its hole when freed. And vulkan4xenon
 * makes cached memory (the upload staging: 8 MB, and a texture over 2 MB its
 * own) with memalign, which went to newlib's heap whatever its size. Now the
 * heap's address space is capped (SBRK_MAX), memalign's big blocks take
 * pages, and a newlib block realloc grows past 64 KB moves into pages (the
 * logic's pipes and held log lines grow so). The same as isaac360's copy of
 * this file (its console boot 43: the same address space gone). */
#include <errno.h>
#include <malloc.h>
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <xsdk/kernel.h>
#include <xsdk/log.h>
#include <xsdk/thread.h>

void* __real_malloc(size_t n);
void __real_free(void* p);
void* __real_realloc(void* p, size_t n);
void* __real_calloc(size_t n, size_t size);
void* __real_memalign(size_t align, size_t n);
void __real__free_r(struct _reent* r, void* p);
void* __real__realloc_r(struct _reent* r, void* p, size_t n);

/* SLOTS a power of two, at most half of them used: a probe ends at an
 * empty slot, and a freed block's slot is filled from the ones after it
 * that probed past it, so the probes stay short (no tombstones) */
enum { BIG = 64 * 1024, SLOTS = 8192, MAX_BIG = SLOTS / 2 };

static struct {
    void* p;
    size_t n;
} g_big[SLOTS];
static unsigned g_live;
static volatile int g_lock;
/* the span of every big block made so far (never shrinks): a pointer out of
 * it, or off a 64 KB boundary (the kernel's regions start on one), is
 * newlib's, without the lock */
static volatile uintptr_t g_lo = UINTPTR_MAX, g_hi = 0;
static volatile size_t g_bytes;

/* A spin that waits long sleeps 1 ms, so a holder of any priority runs: in
 * isaac360 a pure spin froze the console (a holder preempted on its hardware
 * thread by a higher-priority thread that then spun for it never ran again,
 * nor anything waiting on what it held). */
static void lock(void) {
    unsigned spins = 0;
    while (__sync_lock_test_and_set(&g_lock, 1))
        while (g_lock)
            if (++spins >= 256) {
                spins = 0;
                xsdk_thread_sleep(1);
            }
}

static void unlock(void) { __sync_lock_release(&g_lock); }

/* the slot a block's address starts its probe at (regions are 64 KB apart) */
static unsigned home(const void* p) { return (unsigned)(((uintptr_t)p >> 16) * 2654435761u) & (SLOTS - 1); }

static void* pages(size_t n) {
    void* p = NULL;
    uint32_t size = (uint32_t)n;
    if (n > 0x7FFFFFFFu || !NT_SUCCESS(NtAllocateVirtualMemory(&p, &size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, 0)))
        return NULL;
    lock();
    if (g_live >= MAX_BIG) {
        unlock();
        uint32_t none = 0;
        NtFreeVirtualMemory(&p, &none, MEM_RELEASE, 0);
        return NULL;
    }
    unsigned i = home(p);
    while (g_big[i].p) i = (i + 1) & (SLOTS - 1);
    g_big[i].p = p;
    g_big[i].n = n;
    ++g_live;
    g_bytes += n;
    if ((uintptr_t)p < g_lo) g_lo = (uintptr_t)p;
    if ((uintptr_t)p + n > g_hi) g_hi = (uintptr_t)p + n;
    unlock();
    return p;
}

/* slot i emptied: the entries after it that probed past it move back */
static void erase_at(unsigned i) {
    g_big[i].p = NULL;
    for (unsigned j = (i + 1) & (SLOTS - 1); g_big[j].p; j = (j + 1) & (SLOTS - 1)) {
        unsigned h = home(g_big[j].p);
        if (((j - h) & (SLOTS - 1)) >= ((j - i) & (SLOTS - 1))) {
            g_big[i] = g_big[j];
            g_big[j].p = NULL;
            i = j;
        }
    }
}

/* the big block at p (its size in *n), taken out of the table if take */
static int big_block(void* p, size_t* n, int take) {
    if (!p || ((uintptr_t)p & 0xFFFF) || (uintptr_t)p < g_lo || (uintptr_t)p >= g_hi) return 0;
    int found = 0;
    lock();
    for (unsigned i = home(p); g_big[i].p; i = (i + 1) & (SLOTS - 1))
        if (g_big[i].p == p) {
            *n = g_big[i].n;
            if (take) {
                g_bytes -= g_big[i].n;
                --g_live;
                erase_at(i);
            }
            found = 1;
            break;
        }
    unlock();
    return found;
}

static void release(void* p) {
    uint32_t none = 0;
    NtFreeVirtualMemory(&p, &none, MEM_RELEASE, 0);
}

size_t spire_big_bytes(void) { return g_bytes; }

/* big requests the kernel's pages refused (memory, address space or the
 * table short), which newlib's heap took instead: its arena keeps what it
 * grows to (the heap line) */
static volatile size_t g_fallback_bytes, g_fallbacks;
static void fell_back(size_t n) {
    __sync_fetch_and_add(&g_fallbacks, 1);
    __sync_fetch_and_add(&g_fallback_bytes, n);
}

void spire_big_fallbacks(size_t* count, size_t* bytes) {
    *count = g_fallbacks;
    *bytes = g_fallback_bytes;
}

/* An allocation that finds no memory asks the emergency reserve
 * (xsdk/main.cpp) once and tries again; the frame loop's next look makes
 * room and takes the reserve back. The hook allocates nothing. */
int (*spire_alloc_failed)(void) = 0;

static int retry_after_failure(int* tried) {
    if (*tried || !spire_alloc_failed) return 0;
    *tried = 1;
    return spire_alloc_failed();
}

/* An allocation that found no memory, the reserve spent: default.log at
 * once (xsdk's log writes the line itself; spire360.txt's lines are held),
 * the first 16 */
static volatile int g_failures_logged;
static void out_of_memory(const char* what, size_t n) {
    if (__sync_fetch_and_add(&g_failures_logged, 1) >= 16) return;
    struct mallinfo mi = mallinfo();
    MM_QUERY_STATISTICS_RESULT st;
    memset(&st, 0, sizeof(st));
    st.size = sizeof(st);
    unsigned free_kb = NT_SUCCESS(MmQueryStatistics(&st)) ? st.title.available_pages * 4u : 0;
    xsdk_log_write("out of memory: %s of %u bytes found none (%u KB free; newlib's heap %u KB held, %u KB in use; "
                   "big blocks %u KB, %u fell back to the heap)",
                   what, (unsigned)n, free_kb, (unsigned)(mi.arena >> 10), (unsigned)(mi.uordblks >> 10),
                   (unsigned)(g_bytes >> 10), (unsigned)g_fallbacks);
}

void* __wrap_malloc(size_t n) {
    int tried = 0;
    for (;;) {
        if (n >= BIG) {
            void* p = pages(n);
            if (p) return p;
            fell_back(n);
        }
        void* p = __real_malloc(n);
        if (p || !n) return p;
        if (!retry_after_failure(&tried)) {
            out_of_memory("malloc", n);
            return NULL;
        }
    }
}

void __wrap_free(void* p) {
    size_t n;
    if (big_block(p, &n, 1)) release(p);
    else __real_free(p);
}

void* __wrap_calloc(size_t count, size_t size) {
    if (size && count > (size_t)-1 / size) return NULL;
    int tried = 0;
    for (;;) {
        /* the kernel's pages come zeroed */
        if (count * size >= BIG) {
            void* p = pages(count * size);
            if (p) return p;
            fell_back(count * size);
        }
        void* p = __real_calloc(count, size);
        if (p || !count || !size) return p;
        if (!retry_after_failure(&tried)) {
            out_of_memory("calloc", count * size);
            return NULL;
        }
    }
}

/* Aligned blocks (xsdk's posix_memalign calls memalign): vulkan4xenon's
 * cached memory is memalign(128, n), the renderer's upload staging. A big
 * one takes the kernel's pages (64 KB-aligned). */
void* __wrap_memalign(size_t align, size_t n) {
    int tried = 0;
    for (;;) {
        if (n >= BIG && align <= BIG) {
            void* p = pages(n);
            if (p) return p;
            fell_back(n);
        }
        void* p = __real_memalign(align, n);
        if (p || !n) return p;
        if (!retry_after_failure(&tried)) {
            out_of_memory("memalign", n);
            return NULL;
        }
    }
}

/* a big block moved into a new one of n bytes (had: its size) */
static void* big_realloc(void* p, size_t had, size_t n) {
    if (n <= had && n >= BIG) return p;
    void* q = __wrap_malloc(n);
    if (!q) return NULL;
    memcpy(q, p, n < had ? n : had);
    __wrap_free(p);
    return q;
}

void* __wrap_realloc(void* p, size_t n) {
    size_t had;
    if (!p) return __wrap_malloc(n);
    if (big_block(p, &had, 0)) return big_realloc(p, had, n);
    /* newlib's block grown past BIG moves into the kernel's pages: grown
     * in the heap, each step left the last one's hole */
    if (n >= BIG) {
        void* q = pages(n);
        if (q) {
            size_t old = malloc_usable_size(p);
            memcpy(q, p, old < n ? old : n);
            __real_free(p);
            return q;
        }
        fell_back(n);
    }
    /* grown or shrunk where it is (a failed realloc leaves p as it was) */
    int tried = 0;
    for (;;) {
        void* q = __real_realloc(p, n);
        if (q || !n) return q;
        if (!retry_after_failure(&tried)) {
            out_of_memory("realloc", n);
            return NULL;
        }
    }
}

/* newlib's own frees and reallocs, of blocks a caller's malloc may have made
 * (setvbuf's buffer, freed by fclose: isaac360's froze the console) */
void __wrap__free_r(struct _reent* r, void* p) {
    size_t n;
    if (big_block(p, &n, 1)) release(p);
    else __real__free_r(r, p);
}

void* __wrap__realloc_r(struct _reent* r, void* p, size_t n) {
    size_t had;
    if (big_block(p, &had, 0)) return big_realloc(p, had, n);
    return __real__realloc_r(r, p, n);
}

/* newlib's heap with a cap on its address space (the link wraps sbrk, which
 * newlib's _sbrk_r calls): the same sbrk as xsdk's (reserved once, committed
 * in 64 KB steps, the pages past a trimmed top given back), its reservation
 * the memory free at the first malloc but at most SBRK_MAX. rp118's run
 * replayed on PC through newlib's malloc (the console's sound loader and
 * upload staging modelled): with big_alloc's 21 MB the heap held 87 -> 220
 * MB with 78-130 in use (the console: 74 -> 177, 80-100), big blocks flat at
 * 20 MB; with this file newlib held 40 MB at most and the big blocks took
 * 120 MB of the address space at most, none falling back. */
enum { SBRK_MAX = 160u << 20, SBRK_COMMIT = 64 * 1024 };
static uintptr_t s_base, s_end, s_break, s_committed;

size_t spire_sbrk_reserved(void) { return (size_t)(s_end - s_base); }

static int sbrk_reserve(void) {
    MM_QUERY_STATISTICS_RESULT st;
    memset(&st, 0, sizeof(st));
    st.size = sizeof(st);
    if (!NT_SUCCESS(MmQueryStatistics(&st))) return 0;
    uint32_t size = st.title.available_pages * 4096u;
    if (size > SBRK_MAX) size = SBRK_MAX;
    size = (size + SBRK_COMMIT - 1) & ~(uint32_t)(SBRK_COMMIT - 1);
    void* base = NULL;
    if (!NT_SUCCESS(NtAllocateVirtualMemory(&base, &size, MEM_RESERVE, PAGE_READWRITE, 0))) return 0;
    s_base = s_break = s_committed = (uintptr_t)base;
    s_end = s_base + size;
    return 1;
}

void* __wrap_sbrk(ptrdiff_t increment) {
    if (!s_base && !sbrk_reserve()) {
        errno = ENOMEM;
        return (void*)-1;
    }
    if (increment < 0 && 0 - (uintptr_t)increment > s_break - s_base) {
        errno = EINVAL;
        return (void*)-1;
    }
    if (increment > 0 && (uintptr_t)increment > s_end - s_break) {
        errno = ENOMEM;
        return (void*)-1;
    }
    uintptr_t next = s_break + increment;
    if (next > s_committed) {
        void* base = (void*)s_committed;
        uint32_t size = (uint32_t)((next - s_committed + SBRK_COMMIT - 1) & ~(uintptr_t)(SBRK_COMMIT - 1));
        NTSTATUS status = NtAllocateVirtualMemory(&base, &size, MEM_COMMIT, PAGE_READWRITE, 0);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("sbrk: NtAllocateVirtualMemory(commit) failed: 0x%08X", (unsigned)status);
            errno = ENOMEM;
            return (void*)-1;
        }
        s_committed += size;
    }
    /* newlib's trim: the pages past the new top go back */
    uintptr_t kept = (next + SBRK_COMMIT - 1) & ~(uintptr_t)(SBRK_COMMIT - 1);
    if (kept < s_committed) {
        void* base = (void*)kept;
        uint32_t size = (uint32_t)(s_committed - kept);
        if (!NT_SUCCESS(NtFreeVirtualMemory(&base, &size, MEM_DECOMMIT, 0))) {
            errno = ENOMEM;
            return (void*)-1;
        }
        s_committed = kept;
    }
    void* old = (void*)s_break;
    s_break = next;
    return old;
}
