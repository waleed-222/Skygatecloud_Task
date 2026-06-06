#include <stdio.h>
#include <string.h>
#include "container.h"

static int tests_run    = 0;
static int tests_failed = 0;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        tests_run++;                                                       \
        if (cond) {                                                        \
            printf("  [ ok ] %s\n", (msg));                                \
        } else {                                                           \
            tests_failed++;                                                \
            printf("  [FAIL] %s  (%s:%d)\n", (msg), __FILE__, __LINE__);   \
        }                                                                  \
    } while (0)

static void test_allocator(void)
{
    void *a, *freed, *c;
    printf("== allocator ==\n");

    a = mem_alloc(64);
    CHECK(a != NULL, "mem_alloc(64) returns memory");
    if (a) memset(a, 0xAB, 64);

    a = mem_realloc(a, 256);
    CHECK(a != NULL, "mem_realloc grows the block");

    freed = mem_realloc(a, 0);
    CHECK(freed == NULL, "mem_realloc(ptr, 0) frees and returns NULL");

    c = mem_realloc(NULL, 32);
    CHECK(c != NULL, "mem_realloc(NULL, 32) behaves like mem_alloc");
    mem_free(c);

    mem_free(NULL);
    CHECK(1, "mem_free(NULL) is a safe no-op");
}

static void test_pool(void)
{
    Pool *p;
    void *b0, *b1;
    void *blocks[4];
    int i;
    printf("== memory pool ==\n");

    p = pool_create(sizeof(int), 4);
    CHECK(p != NULL, "pool_create(4 blocks) succeeds");
    if (!p) return;

    CHECK(pool_available(p) == 4, "pool starts with 4 free blocks");

    b0 = pool_alloc(p);
    b1 = pool_alloc(p);
    CHECK(b0 && b1, "pool_alloc returns blocks");
    CHECK(pool_available(p) == 2, "free count drops after 2 allocs");

    if (b0) *(int *)b0 = 111;
    if (b1) *(int *)b1 = 222;
    CHECK(b0 && b1 && *(int *)b0 == 111 && *(int *)b1 == 222,
          "blocks are usable storage");

    pool_free(p, b0);
    pool_free(p, b1);
    CHECK(pool_available(p) == 4, "free count restored after pool_free");

    for (i = 0; i < 4; i++) blocks[i] = pool_alloc(p);
    CHECK(pool_available(p) == 0, "pool drains to 0 free");
    CHECK(pool_alloc(p) == NULL, "pool_alloc on empty pool returns NULL");
    for (i = 0; i < 4; i++) pool_free(p, blocks[i]);

    pool_destroy(p);
    CHECK(1, "pool_destroy completes");
}

static void test_array(void)
{
    CustomArray arr;
    int i;
    printf("== dynamic array ==\n");

    initArray(&arr, 2);
    CHECK(arr.capacity >= 2, "initArray sets capacity");
    CHECK(arr.size == 0,     "fresh array is empty");

    for (i = 0; i < 10; i++) insertElement(&arr, i * 10);
    CHECK(arr.size == 10,            "10 elements inserted");
    CHECK(getElement(&arr, 0) == 0,  "element 0 == 0");
    CHECK(getElement(&arr, 9) == 90, "element 9 == 90");

    CHECK(getElement(&arr, 999) == -1, "out-of-range read returns -1");

    resizeArray(&arr, 64);
    CHECK(arr.capacity == 64,         "resizeArray grows capacity");
    CHECK(arr.size == 10,             "resize preserves size");
    CHECK(getElement(&arr, 5) == 50,  "data preserved across resize");

    freeArray(&arr);
    CHECK(arr.size == 0 && arr.data == NULL, "freeArray clears the array");
}

static void test_bulk(void)
{
    CustomArray arr;
    int src[8];
    int dst[8];
    size_t i, got;
    printf("== bulk insert / read ==\n");

    for (i = 0; i < 8; i++) src[i] = (int)(i * 10);

    initArray(&arr, 1);
    insertElementBulk(&arr, src, 8);
    CHECK(arr.size == 8,             "bulk insert grew size to 8");
    CHECK(arr.capacity >= 8,         "bulk insert grew capacity >= 8");
    CHECK(getElement(&arr, 0) == 0,  "bulk-inserted element 0 == 0");
    CHECK(getElement(&arr, 7) == 70, "bulk-inserted element 7 == 70");

    /* Append again — make sure the grow-once path appends, not replaces. */
    insertElementBulk(&arr, src, 8);
    CHECK(arr.size == 16,            "second bulk insert appended");
    CHECK(getElement(&arr, 15) == 70, "appended tail intact");

    /* Bulk read full range */
    memset(dst, 0xFF, sizeof(dst));
    got = getElementBulk(&arr, 0, dst, 8);
    CHECK(got == 8,                  "bulk read returns 8");
    CHECK(dst[0] == 0 && dst[7] == 70, "bulk-read data matches");

    /* Bulk read clipped at tail */
    got = getElementBulk(&arr, 14, dst, 8);
    CHECK(got == 2, "bulk read clamps to available tail");

    /* Bulk read past end */
    got = getElementBulk(&arr, 100, dst, 8);
    CHECK(got == 0, "bulk read past end returns 0");

    /* NULL / zero-length safety */
    insertElementBulk(&arr, NULL, 4);
    insertElementBulk(&arr, src, 0);
    CHECK(arr.size == 16, "bulk insert with NULL/0 is a no-op");

    freeArray(&arr);
}

static void test_delete(void)
{
    CustomArray arr;
    int i;
    printf("== deletion / compaction ==\n");

    initArray(&arr, 4);
    for (i = 0; i < 5; i++) insertElement(&arr, i);   /* 0 1 2 3 4 */

    deleteElement(&arr, 0);                            /* 1 2 3 4   */
    CHECK(arr.size == 4 && getElement(&arr, 0) == 1, "delete head shifts left");

    deleteElement(&arr, arr.size - 1);                 /* 1 2 3     */
    CHECK(arr.size == 3 && getElement(&arr, 2) == 3, "delete tail shrinks size");

    deleteElement(&arr, 1);                            /* 1 3       */
    CHECK(arr.size == 2 && getElement(&arr, 1) == 3, "delete middle compacts");

    deleteElement(&arr, 99);
    CHECK(arr.size == 2, "delete out-of-bounds is a no-op");

    freeArray(&arr);
}

static void test_gc(void)
{
    CustomArray arr;
    int i;
    size_t reclaimed;
    printf("== garbage collection ==\n");

    initArray(&arr, 1);
    for (i = 0; i < 100; i++) insertElement(&arr, i);
    CHECK(arr.capacity >= 100 && arr.capacity > arr.size, "slack capacity exists");

    reclaimed = gc_collect(&arr);
    CHECK(reclaimed > 0,           "gc_collect reclaims unused bytes");
    CHECK(arr.capacity == arr.size, "gc_collect shrinks capacity to size");
    CHECK(getElement(&arr, 50) == 50, "data intact after gc_collect");

    gc_set_threshold(&arr, 10);
    for (i = 0; i < 10; i++) deleteElement(&arr, 0);
    CHECK(arr.capacity <= 90, "auto-gc reclaimed memory after threshold deletes");

    freeArray(&arr);
}

static void test_profile(void)
{
    CustomArray arr;
    ArrayProfile p;
    int i;
    printf("== memory-access profiling ==\n");

    initArray(&arr, 16);
    for (i = 0; i < 8; i++) insertElement(&arr, i);
    array_profile_reset(&arr);

    for (i = 0; i < 8; i++) (void)getElement(&arr, (size_t)i);  /* sequential */
    (void)getElement(&arr, 0);                                  /* random jump */

    array_get_profile(&arr, &p);
    CHECK(p.reads == 9,        "profiler counts reads");
    CHECK(p.writes == 0,       "profiler write count unaffected by reads");
    CHECK(p.sequential >= 7,   "profiler detects the sequential run");
    array_profile_report(&arr);

    freeArray(&arr);
}

static void test_logging(void)
{
    printf("== error logging ==\n");
    CHECK(error_log_open("container.log") == 0, "error_log_open creates the log file");
    error_log_write(CLOG_INFO,  __FILE__, __LINE__, "logging framework online");
    error_log_write(CLOG_WARN,  __FILE__, __LINE__, "example warning, code=%d", 7);
    error_log_write(CLOG_ERROR, __FILE__, __LINE__, "example error: %s", "demo");
    error_log_close();
    CHECK(1, "error_log_write + close complete");
    printf("  (see container.log for timestamped entries)\n");
}

#ifdef HAVE_ATOMICS
static void test_lockfree(void)
{
    LockFreeArray lf;
    int all_pushed, out, i;
    printf("== lock-free array ==\n");

    CHECK(lock_init(&lf, 8) == 0, "lf_init succeeds");
    CHECK(lock_size(&lf) == 0,    "lock-free array starts empty");

    all_pushed = 1;
    for (i = 0; i < 8; i++) all_pushed &= (lock_push(&lf, i) == 0);
    CHECK(all_pushed,             "8 pushes within capacity succeed");
    CHECK(lock_size(&lf) == 8,    "size == 8 after 8 pushes");
    CHECK(lock_push(&lf, 99) == -1, "push beyond capacity fails");

    out = -1;
    CHECK(lock_get(&lf, 3, &out) == 0 && out == 3, "lock_get returns stored value");
    CHECK(lock_get(&lf, 8, &out) == -1,            "lock_get at size boundary fails");
    CHECK(lock_get(&lf, 100, &out) == -1,          "lock_get out of range fails");

    lock_free(&lf);
    CHECK(lock_size(&lf) == 0, "lock_free resets size");
}
#endif

int main(void)
{
    printf("container library test driver\n\n");

    test_allocator();
    test_pool();
    test_array();
    test_bulk();
    test_delete();
    test_gc();
    test_profile();
    test_logging();
#ifdef HAVE_ATOMICS
    test_lockfree();
#else
    printf("== lock-free array == (skipped: HAVE_ATOMICS not defined)\n");
#endif

    printf("\nmemory report:\n");
    mem_report();

    printf("\n%d checks run, %d failed\n", tests_run, tests_failed);
    return tests_failed == 0 ? 0 : 1;
}
