#include<stdlib.h>
#include<stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "container.h"

#define MAX_SIZE ((size_t)-1)


#if ENABLE_THREADS
#define LOCK(a)   pthread_mutex_lock(&(a)->lock)
#define UNLOCK(a) pthread_mutex_unlock(&(a)->lock)
#else
#define LOCK(a)   ((void)0)
#define UNLOCK(a) ((void)0)
#endif





/*Error handling*/
static FILE* g_log_file = NULL;

#if ENABLE_THREADS
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
#endif

int error_log_open(const char* path){
    FILE* f;
    if (path == NULL) return -1;
    f = fopen(path, "a");
    if (f == NULL) return -1;
#if ENABLE_THREADS
    pthread_mutex_lock(&g_log_lock);
#endif
if (g_log_file != NULL) fclose(g_log_file);
    g_log_file = f;
#if ENABLE_THREADS
    pthread_mutex_unlock(&g_log_lock);
#endif
    return 0;
}

void error_log_close(void)
{
#if ENABLE_THREADS
    pthread_mutex_lock(&g_log_lock);
#endif
    if (g_log_file != NULL) {
        fclose(g_log_file);
        g_log_file = NULL;
    }
#if ENABLE_THREADS
    pthread_mutex_unlock(&g_log_lock);
#endif
}

void error_log_write(LogLevel level, const char* file, int line,
                     const char* fmt, ...)
{
    va_list ap;
    time_t now;
    struct tm* lt;
    char ts[32];
    FILE* out;
    const char* lvl;

    now = time(NULL);
    lt  = localtime(&now);
    if (lt != NULL) {
        strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", lt);
    } else {
        strcpy(ts, "0000-00-00 00:00:00");
    }

    switch (level) {
        case CLOG_INFO:  lvl = "INFO";  break;
        case CLOG_WARN:  lvl = "WARN";  break;
        default:         lvl = "ERROR"; break;
    }

#if ENABLE_THREADS
    pthread_mutex_lock(&g_log_lock);
#endif
    out = (g_log_file != NULL) ? g_log_file : stderr;
    fprintf(out, "[%s] [%-5s] %s:%d: ", ts, lvl, file, line);
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
    fputc('\n', out);
    fflush(out);
#if ENABLE_THREADS
    pthread_mutex_unlock(&g_log_lock);
#endif
}



static size_t mem_live_bytes  = 0;
static long   mem_live_blocks = 0;

#if ENABLE_THREADS
static pthread_mutex_t mem_lock = PTHREAD_MUTEX_INITIALIZER;
#endif



/*Memory management*/

void* mem_alloc(size_t size){
    size_t* p;
    if(size > MAX_SIZE -sizeof(size_t))
    {
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "mem_alloc: size %lu would overflow header",
                        (unsigned long)size);
        return NULL;
    }

    p = (size_t*) malloc(sizeof(size_t) + size);
    if(p == NULL)
    {
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "mem_alloc: out of memory requesting %lu bytes",
                        (unsigned long)size);
        return NULL;
    }
    p[0] = size;

    #if ENABLE_THREADS
        pthread_mutex_lock(&mem_lock);
    #endif
        mem_live_bytes += size;
        mem_live_blocks++;
    #if ENABLE_THREADS
        pthread_mutex_unlock(&mem_lock);
    #endif
        return (void*)(p+1);
}


void mem_free(void* ptr){
    size_t* p;
    if(ptr == NULL)
    {
        return ;
    }
    p = (size_t*)ptr-1;
     #if ENABLE_THREADS
        pthread_mutex_lock(&mem_lock);
    #endif
        mem_live_bytes -= p[0];
        mem_live_blocks--;
    #if ENABLE_THREADS
        pthread_mutex_unlock(&mem_lock);
    #endif
    free(p);
}

void* mem_realloc(void* ptr, size_t new_size){
    size_t* p;
    size_t* np;
    size_t old;

    if(ptr == NULL)
    {
        return mem_alloc(new_size);
    }
    if (new_size == 0)  
    {
        mem_free(ptr);
        return NULL;
    }
    if(new_size > MAX_SIZE - sizeof(size_t))
    {
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "mem_realloc: size %lu would overflow header",
                        (unsigned long)new_size);
        return NULL;
    }
    p = (size_t*)ptr-1;
    old = p[0];
    np = (size_t*)realloc(p,sizeof(size_t)+new_size);
    if(np == NULL)
    {
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "mem_realloc: out of memory requesting %lu bytes",
                        (unsigned long)new_size);
        return NULL;
    }
    np[0] = new_size;

    #if ENABLE_THREADS
    pthread_mutex_lock(&mem_lock);
    #endif
        mem_live_bytes += new_size - old;         /* modular arithmetic is correct */
    #if ENABLE_THREADS
        pthread_mutex_unlock(&mem_lock);
#endif
    return (void*)(np+1);
}

void mem_report(void){
    printf("Live bytes: %zu\n", mem_live_bytes);
    printf("Live blocks: %ld\n", mem_live_blocks);
  if (mem_live_blocks != 0) {
        printf("   <- possible leak\n");
    } else {
        printf("   <- no leaks\n");
    }
}


/*Memory pool*/
struct Pool{
    unsigned char* slab;
    void* free_list;
    size_t block_size;
    size_t free_count;
#if ENABLE_THREADS
    pthread_mutex_t lock;
#endif
};

Pool* pool_create(size_t block_size, size_t block_count){
    Pool*  pool;
    size_t i, total;
    unsigned char* b;

    if (block_count ==0) return NULL;
    if (block_size < sizeof(void*)) block_size = sizeof(void*);
    if (block_size > MAX_SIZE / block_count) return NULL;
    total = block_size * block_count;

    pool = (Pool*)mem_alloc(sizeof(Pool));
    if(pool == NULL) return NULL;
    pool->slab = (unsigned char*)mem_alloc(total);
    if(pool->slab == NULL){
        mem_free(pool);
        return NULL;
    }
    pool->block_size = block_size;
    pool->free_count = block_count;
    pool->free_list = NULL;
    #if ENABLE_THREADS
        pthread_mutex_init(&pool->lock, NULL);
    #endif

    for(i=0;i<block_count;i++){
        b = pool->slab + i*block_size;
        *(void**)b = pool->free_list;
        pool->free_list = (void*)b;
    }
    return pool;
}

void* pool_alloc(Pool* pool){
    void* block;
    if (pool == NULL) return NULL;
    #if ENABLE_THREADS
        pthread_mutex_lock(&pool->lock);
    #endif
    block = pool->free_list;
    if(block != NULL){
        pool->free_list = *(void**)block;
        pool->free_count--;
    }
    #if ENABLE_THREADS
        pthread_mutex_unlock(&pool->lock);
    #endif
    return block;
}

void pool_free(Pool* pool, void* block){
    if(pool ==NULL || block == NULL) return;
    #if ENABLE_THREADS
        pthread_mutex_lock(&pool->lock);
    #endif
    *(void**)block = pool->free_list;
    pool->free_list = block;
    pool->free_count++;
    #if ENABLE_THREADS
        pthread_mutex_unlock(&pool->lock);
    #endif
}

size_t pool_available(Pool* pool)
{
    return (pool != NULL) ? pool->free_count : 0;
}

void pool_destroy(Pool* pool)
{
    if (pool == NULL) return;
#if ENABLE_THREADS
    pthread_mutex_destroy(&pool->lock);
#endif
    mem_free(pool->slab);
    mem_free(pool);
}

/*Implementation of dynamic array*/
void initArray(CustomArray* array, size_t initial_capacity){
    if(array == NULL) return;
    if(initial_capacity == 0) initial_capacity = 1;

    #if ENABLE_THREADS
        pthread_mutex_init(&array->lock, NULL);
    #endif
    array->data = NULL;
    array->size = 0;
    array->capacity = 0;
    array->prof_reads = 0;
    array->prof_writes = 0;
    array->prof_seq = 0;
    array->prof_rand = 0;
    array->prof_last_plus1 = 0;
    array->gc_threshold = 0;
    array->gc_pending = 0;

    if (initial_capacity > MAX_SIZE /sizeof(int)){
       error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "initArray: capacity %lu too large",
                        (unsigned long)initial_capacity);
        return;
    }
    array->data = (int*)mem_alloc(initial_capacity * sizeof(int));
    if (array->data == NULL){
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "initArray: out of memory");

        return;
    }
    array->capacity = initial_capacity;
}

void insertElement(CustomArray* array, int element){
    if(array == NULL) return;
    LOCK(array);
    if (array->size >= array->capacity){
        size_t new_capacity;
        int* new_data;

        if (array->capacity == 0){
            new_capacity = 1;
        }else if (array->capacity > MAX_SIZE / 2){
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                            "insertElement: capacity overflow");
            UNLOCK(array);
            return;
        }else{
            new_capacity = array->capacity * 2;
        }
        if(new_capacity > MAX_SIZE / sizeof(int)){
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                            "insertElement: allocation too large");
            UNLOCK(array); 
            return;
        }
        new_data = (int*)mem_realloc(array->data, new_capacity * sizeof(int));
        if (new_data == NULL){
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                            "insertElement: out of memory");
            UNLOCK(array); 
            return;
        }
        array->data = new_data;
        array->capacity = new_capacity;
    }
    array->data[array->size] = element;
    array->size++;
    array->prof_writes++;
    UNLOCK(array);
}

void insertElementBulk(CustomArray* array, const int* src, size_t n)
{
    size_t required;

    if (array == NULL || src == NULL || n == 0) return;

    LOCK(array);

    if (n > MAX_SIZE - array->size) {
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "insertElementBulk: size overflow");
        UNLOCK(array);
        return;
    }
    required = array->size + n;

    if (required > array->capacity) {
        size_t new_capacity = (array->capacity == 0) ? 1 : array->capacity;
        int*   new_data;
        while (new_capacity < required) {
            if (new_capacity > MAX_SIZE / 2) { new_capacity = required; break; }
            new_capacity *= 2;
        }
        if (new_capacity > MAX_SIZE / sizeof(int)) {
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                            "insertElementBulk: allocation too large");
            UNLOCK(array);
            return;
        }
        new_data = (int*)mem_realloc(array->data, new_capacity * sizeof(int));
        if (new_data == NULL) {
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                            "insertElementBulk: out of memory");
            UNLOCK(array);
            return;
        }
        array->data = new_data;
        array->capacity = new_capacity;
    }

    memcpy(&array->data[array->size], src, n * sizeof(int));
    array->size += n;
    array->prof_writes += n;

    UNLOCK(array);
}
static size_t gc_collect_locked(CustomArray* array)
{
    size_t old_capacity;
    size_t target;
    int*   new_data;

    if (array->data == NULL || array->capacity <= array->size) return 0;

    old_capacity = array->capacity;
    target = (array->size > 0) ? array->size : 1;
    new_data = (int*)mem_realloc(array->data, target * sizeof(int));
    if (new_data == NULL) return 0;       /* keep the larger buffer on failure */

    array->data     = new_data;
    array->capacity = target;
    array->gc_pending = 0;

    error_log_write(CLOG_INFO, __FILE__, __LINE__,
                    "gc_collect: reclaimed %lu bytes (cap %lu -> %lu)",
                    (unsigned long)((old_capacity - target) * sizeof(int)),
                    (unsigned long)old_capacity, (unsigned long)target);
    return (old_capacity - target) * sizeof(int);
}

void deleteElement(CustomArray* array, size_t index)
{
    if (array == NULL) return;
    LOCK(array);
    if (array->size == 0) {
        error_log_write(CLOG_WARN, __FILE__, __LINE__,
                        "deleteElement: array is empty");
    } else if (index >= array->size) {
        error_log_write(CLOG_WARN, __FILE__, __LINE__,
                        "deleteElement: index %lu out of bounds",
                        (unsigned long)index);
    } else {
        size_t moved = array->size - index - 1;    
        if (moved > 0) {
   
            memmove(&array->data[index], &array->data[index + 1],
                    moved * sizeof(int));
        }
        array->prof_writes += moved;               
        array->size--;
        array->gc_pending++;
        if (array->gc_threshold != 0 && array->gc_pending >= array->gc_threshold) {
            (void)gc_collect_locked(array);
        }
    }
    UNLOCK(array);
}

int getElement(CustomArray* array, size_t index){
    int value = -1;
    if (array == NULL) return -1;
    LOCK(array);
    if (array->size == 0){
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "getElement: array is empty");
    } else if (index >= array->size){
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "getElement: index %lu out of bounds", (unsigned long)index);
    } else {
        value = array->data[index];
        array->prof_reads++;
        if (array->prof_last_plus1 != 0 && index == array->prof_last_plus1){
            array->prof_seq++;
        }else{
            array->prof_rand++;
        }
        array->prof_last_plus1 = index + 1;
    }
    UNLOCK(array);
    return value;
}

size_t getElementBulk(CustomArray* array, size_t start, int* dst, size_t n)
{
    size_t avail;
    size_t to_copy;

    if (array == NULL || dst == NULL || n == 0) return 0;

    LOCK(array);

    if (start >= array->size) {
        UNLOCK(array);
        return 0;
    }
    avail   = array->size - start;
    to_copy = (n < avail) ? n : avail;

    memcpy(dst, &array->data[start], to_copy * sizeof(int));
    array->prof_reads += to_copy;
    array->prof_seq += to_copy;   
    array->prof_last_plus1 = start + to_copy;

    UNLOCK(array);
    return to_copy;
}

void resizeArray(CustomArray* array, size_t new_capacity){
    int* new_data;
    if (array == NULL) return;
    LOCK(array);

    if (new_capacity == 0){
        mem_free(array->data);
        array->data = NULL;
        array->size = 0;
        array->capacity = 0;
    }else if (new_capacity > MAX_SIZE /sizeof(int)){
        error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                        "resizeArray: capacity %lu too large",
                        (unsigned long)new_capacity);
    }else{
        new_data = (int*)mem_realloc(array->data, new_capacity * sizeof(int));
        if (new_data == NULL){
            error_log_write(CLOG_ERROR, __FILE__, __LINE__,
                                        "resizeArray: out of memory");
        }else{
            array->data = new_data;
            array->capacity = new_capacity;
        }
    }
    UNLOCK(array);
}

void freeArray(CustomArray* array){
    if (array == NULL) return;
    LOCK(array);
    mem_free(array->data);
    array->data = NULL;
    array->size = 0;
    array->capacity = 0;
    UNLOCK(array);
    #if ENABLE_THREADS
        pthread_mutex_destroy(&array->lock);
    #endif
}


/*Memory access profiling*/
void array_get_profile(CustomArray* array, ArrayProfile* out)
{
    if (array == NULL || out == NULL) return;
    LOCK(array);
    out->reads      = array->prof_reads;
    out->writes     = array->prof_writes;
    out->sequential = array->prof_seq;
    out->random     = array->prof_rand;
    UNLOCK(array);
}

void array_profile_reset(CustomArray* array)
{
    if (array == NULL) return;
    LOCK(array);
    array->prof_reads = 0;
    array->prof_writes = 0;
    array->prof_seq = 0;
    array->prof_rand = 0;
    array->prof_last_plus1 = 0;
    UNLOCK(array);
}

void array_profile_report(CustomArray* array)
{
    ArrayProfile p;
    double ratio;
    if (array == NULL) return;
    array_get_profile(array, &p);
    ratio = (p.reads > 0) ? (100.0 * (double)p.sequential / (double)p.reads) : 0.0;
    printf("access profile: reads=%lu writes=%lu sequential=%lu random=%lu "
           "(%.1f%% sequential)\n",
           (unsigned long)p.reads, (unsigned long)p.writes,
           (unsigned long)p.sequential, (unsigned long)p.random, ratio);
    error_log_write(CLOG_INFO, __FILE__, __LINE__,
                    "profile reads=%lu writes=%lu seq=%lu rand=%lu (%.1f%% seq)",
                    (unsigned long)p.reads, (unsigned long)p.writes,
                    (unsigned long)p.sequential, (unsigned long)p.random, ratio);
}

/*Garbage collection*/
size_t gc_collect(CustomArray* array)
{
    size_t reclaimed;
    if (array == NULL) return 0;
    LOCK(array);
    reclaimed = gc_collect_locked(array);
    UNLOCK(array);
    return reclaimed;
}

void gc_set_threshold(CustomArray* array, size_t deletions)
{
    if (array == NULL) return;
    LOCK(array);
    array->gc_threshold = deletions;
    UNLOCK(array);
}

/*Lock-free*/
#ifdef HAVE_ATOMICS

int lock_init(LockFreeArray* a, size_t capacity){
    if (a == NULL) return -1;
    if (capacity == 0) capacity = 1;
    if (capacity > MAX_SIZE / sizeof(int)) return -1;

    a->data = (int*)mem_alloc(capacity * sizeof(int));
    if (a->data == NULL) return -1;
    a->capacity =capacity;
    atomic_init(&a->size, 0);
    return 0;
}

int lock_push(LockFreeArray* a, int value){
    size_t index = atomic_fetch_add(&a->size, (size_t)1);
    if (index >= a->capacity){
        atomic_fetch_sub(&a->size, (size_t)1);
        return -1;
    }
    a->data[index] = value;
    return 0;
}

int  lock_get(LockFreeArray* a, size_t index, int* out){
    size_t n;
    if (a == NULL || out == NULL) return -1;
    n = atomic_load(&a->size);
    if (n > a->capacity) n = a->capacity;
    if (index >= n) return -1;
    *out = a->data[index];
    return 0;
}

size_t lock_size(LockFreeArray* a){
    if (a == NULL) return 0;
    size_t n = atomic_load(&a->size);
    return (n > a->capacity) ? a->capacity : n;
}

void lock_free(LockFreeArray* a){
    if (a == NULL) return;
    mem_free(a->data);
    a->data = NULL;
    a->capacity = 0;
    atomic_store(&a->size, 0);
}
#endif