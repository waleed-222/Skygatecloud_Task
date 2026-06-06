#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <vector>
#include <chrono>
#include <random>
#include <thread>
#include <atomic>
#include <mutex>

extern "C" {
#include "container.h"
}

using Clock = std::chrono::high_resolution_clock;

static double ms(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}
static void row(const char* label, double custom, double vec) {
    printf("  %-30s %12.3f %12.3f   %6.2fx\n",
           label, custom, vec, vec > 0.0 ? custom / vec : 0.0);
}
static void header(const char* a, const char* b, const char* c) {
    printf("  %-30s %12s %12s   %7s\n", a, b, c, "ratio");
    printf("  %-30s %12s %12s   %7s\n",
           "------------------------------", "----------", "----------", "-------");
}

int main(int argc, char** argv) {
    size_t N = (argc > 1) ? (size_t)strtoull(argv[1], nullptr, 10) : 1000000;

    error_log_open("benchmark.log");

#if ENABLE_THREADS
    const char* mode = "thread-safe (mutex per op)";
#else
    const char* mode = "single-threaded (no mutex)";
#endif
    printf("CustomArray vs std::vector<int>\n");
    printf("N = %zu, build = %s\n\n", N, mode);

    /* =====================================================================
     * Section 1: Per-element API (locks every call when ENABLE_THREADS=1)
     * ===================================================================== */
    printf("[1] Per-element API  (insertElement / getElement)\n");
    header("operation", "custom(ms)", "vector(ms)");

    CustomArray arr;
    initArray(&arr, 1);
    auto t0 = Clock::now();
    for (size_t i = 0; i < N; i++) insertElement(&arr, (int)i);
    auto t1 = Clock::now();

    std::vector<int> vec;
    auto t2 = Clock::now();
    for (size_t i = 0; i < N; i++) vec.push_back((int)i);
    auto t3 = Clock::now();
    row("insert / push_back", ms(t0, t1), ms(t2, t3));

    volatile long long s_custom = 0, s_vec = 0;
    auto t4 = Clock::now();
    for (size_t i = 0; i < N; i++) s_custom += getElement(&arr, i);
    auto t5 = Clock::now();
    auto t6 = Clock::now();
    for (size_t i = 0; i < N; i++) s_vec += vec[i];
    auto t7 = Clock::now();
    row("sequential read", ms(t4, t5), ms(t6, t7));

    std::vector<size_t> idx(N);
    std::mt19937_64 rng(12345);
    for (size_t i = 0; i < N; i++) idx[i] = rng() % N;
    volatile long long r_custom = 0, r_vec = 0;
    auto t8 = Clock::now();
    for (size_t i = 0; i < N; i++) r_custom += getElement(&arr, idx[i]);
    auto t9 = Clock::now();
    auto t10 = Clock::now();
    for (size_t i = 0; i < N; i++) r_vec += vec[idx[i]];
    auto t11 = Clock::now();
    row("random read", ms(t8, t9), ms(t10, t11));

    bool ok = (s_custom == s_vec) && (r_custom == r_vec);
    printf("\n  checksum: %s\n", ok ? "MATCH" : "MISMATCH");

    /* =====================================================================
     * Section 2: Bulk API  (lock once, do many)
     * ===================================================================== */
    printf("\n[2] Bulk API  (insertElementBulk / getElementBulk)\n");
    header("operation", "custom(ms)", "vector(ms)");

    {
        std::vector<int> src(N);
        for (size_t i = 0; i < N; i++) src[i] = (int)i;

        CustomArray a3;
        initArray(&a3, 1);
        auto b0 = Clock::now();
        insertElementBulk(&a3, src.data(), N);
        auto b1 = Clock::now();

        std::vector<int> v3;
        auto b2 = Clock::now();
        v3.insert(v3.end(), src.begin(), src.end());
        auto b3 = Clock::now();
        row("bulk insert / insert(range)", ms(b0, b1), ms(b2, b3));

        std::vector<int> dst(N);
        auto b4 = Clock::now();
        size_t got = getElementBulk(&a3, 0, dst.data(), N);
        auto b5 = Clock::now();
        std::vector<int> vdst(N);
        auto b6 = Clock::now();
        std::copy(v3.begin(), v3.end(), vdst.begin());
        auto b7 = Clock::now();
        row("bulk read / std::copy", ms(b4, b5), ms(b6, b7));
        printf("  (bulk read copied %zu elements)\n", got);

        freeArray(&a3);
    }

    /* =====================================================================
     * Section 3: Profiler snapshot
     * ===================================================================== */
    printf("\n[3] Memory-access profiler  (after section 1's reads)\n  ");
    array_profile_report(&arr);

    /* =====================================================================
     * Section 4: GC reclamation
     * ===================================================================== */
    {
        size_t before = arr.capacity * sizeof(int);
        size_t reclaimed = gc_collect(&arr);
        printf("\n[4] Garbage collector\n");
        printf("  before: %lu B, reclaimed: %lu B, after: %lu B\n",
               (unsigned long)before, (unsigned long)reclaimed,
               (unsigned long)(arr.capacity * sizeof(int)));
    }

    /* =====================================================================
     * Section 5: Delete-from-front (O(n^2) on both sides)
     * ===================================================================== */
    size_t M = (N > 50000) ? 50000 : N;
    {
        CustomArray a2;
        initArray(&a2, 1);
        for (size_t i = 0; i < M; i++) insertElement(&a2, (int)i);
        auto d0 = Clock::now();
        while (a2.size > 0) deleteElement(&a2, 0);
        auto d1 = Clock::now();
        freeArray(&a2);

        std::vector<int> v2;
        for (size_t i = 0; i < M; i++) v2.push_back((int)i);
        auto d2 = Clock::now();
        while (!v2.empty()) v2.erase(v2.begin());
        auto d3 = Clock::now();

        printf("\n[5] Delete-from-front  (M = %zu)\n", M);
        header("operation", "custom(ms)", "vector(ms)");
        row("delete / erase(begin)", ms(d0, d1), ms(d2, d3));
    }

    freeArray(&arr);

    /* =====================================================================
     * Section 6: Memory pool vs malloc/free
     * ===================================================================== */
    {
        size_t P = (N > 200000) ? 200000 : N;
        Pool* pool = pool_create(sizeof(int), P);
        std::vector<void*> got(P, nullptr);
        auto p0 = Clock::now();
        for (size_t i = 0; i < P; i++) got[i] = pool_alloc(pool);
        for (size_t i = 0; i < P; i++) pool_free(pool, got[i]);
        auto p1 = Clock::now();
        auto p2 = Clock::now();
        for (size_t i = 0; i < P; i++) got[i] = malloc(sizeof(int));
        for (size_t i = 0; i < P; i++) free(got[i]);
        auto p3 = Clock::now();
        pool_destroy(pool);
        double pool_t = ms(p0, p1), malloc_t = ms(p2, p3);
        printf("\n[6] Pool vs malloc  (P = %zu allocations)\n", P);
        printf("  %-30s %12s %12s   %7s\n",
               "operation", "pool(ms)", "malloc(ms)", "ratio");
        printf("  %-30s %12.3f %12.3f   %6.2fx\n", "alloc+free cycle",
               pool_t, malloc_t, malloc_t > 0 ? pool_t / malloc_t : 0.0);
    }

    /* =====================================================================
     * Section 7: Multi-threaded contention
     *   - Custom (mutex per op):  T threads each insert N/T items, total = N.
     *   - vector + std::mutex   :  same workload, identical locking pattern.
     *   - Custom (bulk):          T threads each call insertElementBulk once.
     *   This is what threading is *for* - measure under contention, not
     *   just measure single-thread overhead of a lock you don't need.
     * ===================================================================== */
#if ENABLE_THREADS
    {
        unsigned T = std::thread::hardware_concurrency();
        if (T == 0) T = 4;
        size_t per = N / T;
        size_t total = per * T;

        printf("\n[7] Multi-threaded contention  (T = %u threads, total = %zu)\n",
               T, total);
        header("operation", "custom(ms)", "vector(ms)");

        /* --- per-element, locked per call --- */
        CustomArray ac;
        initArray(&ac, total);                  /* pre-sized: isolate lock cost */
        std::vector<std::thread> th;
        auto m0 = Clock::now();
        for (unsigned t = 0; t < T; t++) {
            th.emplace_back([&, t]() {
                int base = (int)(t * per);
                for (size_t i = 0; i < per; i++) insertElement(&ac, base + (int)i);
            });
        }
        for (auto& x : th) x.join();
        auto m1 = Clock::now();
        th.clear();

        std::vector<int> vc;
        vc.reserve(total);
        std::mutex vmtx;
        auto m2 = Clock::now();
        for (unsigned t = 0; t < T; t++) {
            th.emplace_back([&, t]() {
                int base = (int)(t * per);
                for (size_t i = 0; i < per; i++) {
                    std::lock_guard<std::mutex> g(vmtx);
                    vc.push_back(base + (int)i);
                }
            });
        }
        for (auto& x : th) x.join();
        auto m3 = Clock::now();
        th.clear();
        row("threaded insert (per-element)", ms(m0, m1), ms(m2, m3));

        freeArray(&ac);
        vc.clear();
        vc.shrink_to_fit();

        /* --- bulk, lock once per thread --- */
        CustomArray ab;
        initArray(&ab, total);
        std::vector<std::vector<int>> chunks(T);
        for (unsigned t = 0; t < T; t++) {
            chunks[t].resize(per);
            int base = (int)(t * per);
            for (size_t i = 0; i < per; i++) chunks[t][i] = base + (int)i;
        }

        auto m4 = Clock::now();
        for (unsigned t = 0; t < T; t++) {
            th.emplace_back([&, t]() {
                insertElementBulk(&ab, chunks[t].data(), per);
            });
        }
        for (auto& x : th) x.join();
        auto m5 = Clock::now();
        th.clear();

        std::vector<int> vb;
        vb.reserve(total);
        std::mutex vbmtx;
        auto m6 = Clock::now();
        for (unsigned t = 0; t < T; t++) {
            th.emplace_back([&, t]() {
                std::lock_guard<std::mutex> g(vbmtx);
                vb.insert(vb.end(), chunks[t].begin(), chunks[t].end());
            });
        }
        for (auto& x : th) x.join();
        auto m7 = Clock::now();
        th.clear();
        row("threaded insert (bulk)", ms(m4, m5), ms(m6, m7));

        printf("  size check: custom=%zu vector=%zu\n", ab.size, vb.size());

        freeArray(&ab);
    }
#else
    printf("\n[7] Multi-threaded contention  (skipped: ENABLE_THREADS=0)\n");
#endif

    printf("\nmemory report (custom allocator):\n");
    mem_report();
    printf("\n(container diagnostics written to benchmark.log)\n");
    error_log_close();
    return ok ? 0 : 1;
}
