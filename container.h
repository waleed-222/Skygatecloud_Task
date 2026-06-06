#ifndef D6361BBE_5029_4AE3_9E8D_148D810A1370
#define D6361BBE_5029_4AE3_9E8D_148D810A1370

#include <stddef.h>

#ifndef ENABLE_THREADS
#define ENABLE_THREADS 1
#endif

#if ENABLE_THREADS
#include <pthread.h>
#endif


#if !defined(DISABLE_ATOMICS) && !defined(__cplusplus) \
    && defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L) \
    && !defined(__STDC_NO_ATOMICS__)
#define HAVE_ATOMICS 1
#endif

/*Error handling*/
typedef enum { CLOG_INFO = 0, CLOG_WARN = 1, CLOG_ERROR = 2 } LogLevel;

int error_log_open(const char* path);   /* 0 on success, -1 on failure   */
void error_log_close(void);
void error_log_write(LogLevel level, const char* file, int line, const char* fmt, ...);


/*Custom allocator*/
void *mem_alloc(size_t size);
void *mem_realloc(void *ptr, size_t new_size);
void mem_free(void *ptr);
void   mem_report(void);         


/*Memory pool*/
typedef struct Pool Pool;          
Pool*  pool_create(size_t block_size, size_t block_count);
void*  pool_alloc(Pool* pool);     
void   pool_free(Pool* pool, void* block);
void   pool_destroy(Pool* pool);
size_t pool_available(Pool* pool); 

typedef struct {
    size_t reads;
    size_t writes;
    size_t sequential;
    size_t random;


} ArrayProfile;

/*Dynamic array with mutex*/
typedef struct {
    int*   data;
    size_t size;
    size_t capacity;
    #if ENABLE_THREADS
        pthread_mutex_t lock;
    #endif
    /*Memory access profiling*/
    size_t prof_reads;
    size_t prof_writes;
    size_t prof_seq;
    size_t prof_rand;
    size_t prof_last_plus1; 
    /*Garbage collection*/
    size_t gc_threshold;
    size_t gc_pending;
} CustomArray;

/*Container Functions*/
void initArray(CustomArray* array, size_t initial_capacity);
void insertElement(CustomArray* array, int element);
void deleteElement(CustomArray* array, size_t index);  
int  getElement(CustomArray* array, size_t index);     
void resizeArray(CustomArray* array, size_t new_capacity);
void freeArray(CustomArray* array);
void insertElementBulk(CustomArray* a, const int* src, size_t n);
size_t getElementBulk(CustomArray* a, size_t start, int* dst, size_t n);

/* Memory-access profiling */
void array_get_profile(CustomArray* array, ArrayProfile* out);
void array_profile_report(CustomArray* array);
void array_profile_reset(CustomArray* array);

/* Garbage collection */
size_t gc_collect(CustomArray* array);                
void   gc_set_threshold(CustomArray* array, size_t deletions);

#ifdef HAVE_ATOMICS
#include <stdatomic.h>
typedef struct {
    int*          data;
    size_t        capacity;
    atomic_size_t size;
} LockFreeArray;

int    lock_init(LockFreeArray* a, size_t capacity);
int    lock_push(LockFreeArray* a, int value);            
int    lock_get(LockFreeArray* a, size_t index, int* out);
size_t lock_size(LockFreeArray* a);
void   lock_free(LockFreeArray* a);
#endif
#endif /* D6361BBE_5029_4AE3_9E8D_148D810A1370 */
