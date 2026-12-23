#ifndef Q_COMMON_H
#define Q_COMMON_H

#include <stdint.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define popen _popen
#define pclose _pclose
#define strdup _strdup
#define strncasecmp _strnicmp
#define q_close_sock closesocket
typedef SOCKET q_sock_t;
#define Q_BAD_SOCK INVALID_SOCKET
typedef CRITICAL_SECTION q_mutex_t;
typedef CONDITION_VARIABLE q_cond_t;
static inline void q_mutex_init(q_mutex_t *m) { InitializeCriticalSection(m); }
static inline void q_mutex_lock(q_mutex_t *m) { EnterCriticalSection(m); }
static inline void q_mutex_unlock(q_mutex_t *m) { LeaveCriticalSection(m); }
static inline void q_mutex_destroy(q_mutex_t *m) { DeleteCriticalSection(m); }
static inline void q_cond_init(q_cond_t *c) { InitializeConditionVariable(c); }
static inline void q_cond_wait(q_cond_t *c, q_mutex_t *m) { SleepConditionVariableCS(c, m, INFINITE); }
static inline int q_cond_timedwait(q_cond_t *c, q_mutex_t *m, int64_t ms) {
    if (ms < 0) { SleepConditionVariableCS(c, m, INFINITE); return 1; }
    return SleepConditionVariableCS(c, m, (DWORD)ms) ? 1 : 0;
}
static inline void q_cond_signal(q_cond_t *c) { WakeConditionVariable(c); }
static inline void q_cond_broadcast(q_cond_t *c) { WakeAllConditionVariable(c); }
static inline void q_cond_destroy(q_cond_t *c) { (void)c; }
#else
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <dirent.h>
#include <sys/stat.h>
#include <pthread.h>
#include <dlfcn.h>
#define q_close_sock close
typedef int q_sock_t;
#define Q_BAD_SOCK (-1)
typedef pthread_mutex_t q_mutex_t;
typedef pthread_cond_t q_cond_t;
static inline void q_mutex_init(q_mutex_t *m) { pthread_mutex_init(m, NULL); }
static inline void q_mutex_lock(q_mutex_t *m) { pthread_mutex_lock(m); }
static inline void q_mutex_unlock(q_mutex_t *m) { pthread_mutex_unlock(m); }
static inline void q_mutex_destroy(q_mutex_t *m) { pthread_mutex_destroy(m); }
static inline void q_cond_init(q_cond_t *c) { pthread_cond_init(c, NULL); }
static inline void q_cond_wait(q_cond_t *c, q_mutex_t *m) { pthread_cond_wait(c, m); }
static inline int q_cond_timedwait(q_cond_t *c, q_mutex_t *m, int64_t ms) {
    if (ms < 0) { pthread_cond_wait(c, m); return 1; }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += (time_t)(ms / 1000);
    ts.tv_nsec += (long)((ms % 1000) * 1000000LL);
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(c, m, &ts) == 0 ? 1 : 0;
}
static inline void q_cond_signal(q_cond_t *c) { pthread_cond_signal(c); }
static inline void q_cond_broadcast(q_cond_t *c) { pthread_cond_broadcast(c); }
static inline void q_cond_destroy(q_cond_t *c) { pthread_cond_destroy(c); }
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <time.h>
#include <setjmp.h>
#include <errno.h>

#define QOTRO_VERSION "1.4.0"

/* ===== VALUE REPRESENTATION (16-BYTE TAGGED QVal) ===== */

typedef enum {
    QVAL_INT   = 0,  /* 0 so ARM64 ORR fast-path checks both ints in 2 insns */
    QVAL_FLOAT = 1,
    QVAL_BOOL  = 2,
    QVAL_NIL   = 3,
    QVAL_OBJ   = 4
} QValTag;

typedef struct QObj QObj;
typedef struct QVM QVM;

typedef struct {
    uint64_t tag;
    union {
        int64_t  i;
        double   f;
        int64_t  b;
        QObj    *o;
        uint64_t u;
    } as;
} QVal;

_Static_assert(sizeof(QVal) == 16, "QVal must be 16 bytes");
_Static_assert(offsetof(QVal, tag) == 0, "QVal.tag offset must be 0");
_Static_assert(offsetof(QVal, as) == 8, "QVal.as offset must be 8");

#define Q_INT(v)   ((QVal){ .tag = QVAL_INT,   .as = { .i = (int64_t)(v) } })
#define Q_FLOAT(v) ((QVal){ .tag = QVAL_FLOAT, .as = { .f = (double)(v) } })
#define Q_BOOL(v)  ((QVal){ .tag = QVAL_BOOL,  .as = { .b = (v) ? 1 : 0 } })
#define Q_NIL      ((QVal){ .tag = QVAL_NIL,   .as = { .u = 0 } })
#define Q_OBJ(p)   ((QVal){ .tag = QVAL_OBJ,   .as = { .o = (QObj *)(p) } })

#define Q_IS_INT(v)   ((v).tag == QVAL_INT)
#define Q_IS_FLOAT(v) ((v).tag == QVAL_FLOAT)
#define Q_IS_BOOL(v)  ((v).tag == QVAL_BOOL)
#define Q_IS_NIL(v)   ((v).tag == QVAL_NIL)
#define Q_IS_OBJ(v)   ((v).tag == QVAL_OBJ && (v).as.o != NULL)
#define Q_IS_NUM(v)   ((v).tag == QVAL_INT || (v).tag == QVAL_FLOAT)

static inline double q_as_double(QVal v) {
    return v.tag == QVAL_FLOAT ? v.as.f : (double)v.as.i;
}

/* ===== HEAP OBJECTS ===== */

typedef enum {
    QOBJ_STR = 1,
    QOBJ_ARR,
    QOBJ_TUPLE,
    QOBJ_MAP,
    QOBJ_RANGE,
    QOBJ_FORM_DEF,
    QOBJ_INSTANCE,
    QOBJ_PROTO,
    QOBJ_UPVAL,
    QOBJ_CLOSURE,
    QOBJ_BUILTIN,
    QOBJ_COMPOSED,
    QOBJ_BOUND_METHOD,
    QOBJ_CHAN,
    QOBJ_THREAD,
    QOBJ_BYTES,
    QOBJ_FFI_LIB,
    QOBJ_FFI_FN,
    QOBJ_TENSOR
} QObjType;

struct QObj {
    QObjType type;
    uint8_t  marked;
    QObj    *next;
};

/* Thread-safe wire values for cross-VM channel & thread return messaging */
typedef enum {
    QW_NIL = 0,
    QW_INT,
    QW_FLOAT,
    QW_BOOL,
    QW_STR,
    QW_ARR,
    QW_TUPLE,
    QW_MAP,
    QW_RANGE,
    QW_CHAN,
    QW_BYTES
} QWireKind;

typedef struct QSharedChan QSharedChan;
typedef struct QSharedThread QSharedThread;

typedef struct QWireVal QWireVal;
struct QWireVal {
    QWireKind kind;
    int64_t   i;
    double    f;
    int64_t   i2;
    int       incl;
    char     *s;
    size_t    slen;
    QWireVal *items;
    QWireVal *vals; /* map values parallel to items (keys) */
    int64_t   len;
    QSharedChan *chan;
};

typedef struct QSelectWaiter QSelectWaiter;
struct QSelectWaiter {
    q_mutex_t     *mu;
    q_cond_t      *cv;
    int           *notified;
    QSelectWaiter *next;
};

struct QSharedChan {
    q_mutex_t      mu;
    q_cond_t       cv;
    int            refcount;
    int            closed;
    QWireVal      *buf;
    int64_t        head;
    int64_t        tail;
    int64_t        len;
    int64_t        cap;
    QSelectWaiter *waiters;
};

struct QSharedThread {
    q_mutex_t mu;
    int       refcount;
    volatile int done;
    int       joined;
    int       has_err;
    char     *err_msg;
    QWireVal  result;
#ifdef _WIN32
    HANDLE    th;
#else
    pthread_t th;
#endif
};

typedef struct {
    QObj         obj;
    QSharedChan *ch;
} QObjChan;

typedef struct {
    QObj           obj;
    QSharedThread *th;
} QObjThread;

#define Q_OBJ_TYPE(v)      ((v).as.o->type)
#define Q_IS_OBJ_TYPE(v,t) (Q_IS_OBJ(v) && (v).as.o->type == (t))

typedef struct {
    QObj     obj;
    int64_t  len;
    uint64_t hash;
    char    *data;
} QObjStr;

typedef struct {
    QObj     obj;
    uint8_t *data;
    int64_t  len;
    int64_t  cap;
    int      external;
} QObjBytes;

typedef struct {
    QObj     obj;
    int      ndim;
    int64_t  shape[8];
    int64_t  size;
    double  *data;
} QObjTensor;

typedef struct {
    QObj     obj;
    void    *handle;
    QObjStr *path;
    int      closed;
    int      is_self;
} QObjFfiLib;

typedef struct {
    QObj        obj;
    QObjFfiLib *lib;
    QObjStr    *name;
    void       *sym;
    char        ret_type;
    int         argc;
    char        arg_types[8];
} QObjFfiFn;

typedef struct {
    QObj    obj;
    int64_t len;
    int64_t cap;
    QVal   *data;
} QObjArr;

typedef struct {
    QObj    obj;
    int64_t len;
    QVal   *items;
} QObjTuple;

typedef struct {
    QObjStr *key;
    QVal     val;
    uint8_t  used;
    uint8_t  tomb;
} QMapOrderEntry;

_Static_assert(sizeof(QMapOrderEntry) == 32, "QMapOrderEntry must be 32 bytes");
_Static_assert(offsetof(QMapOrderEntry, val) == 8, "QMapOrderEntry.val offset must be 8");

typedef struct {
    QObj            obj;
    int64_t         len;
    int64_t         cap;       /* capacity of entries array */
    QMapOrderEntry *entries;   /* insertion-ordered entries */
    int64_t         bcap;      /* power-of-2 bucket table size (0 when empty) */
    int64_t        *buckets;   /* -1 empty, -2 tombstone, >=0 index into entries */
    uint64_t        version;   /* bumped on entries realloc/compact/delete for global IC */
} QObjMap;

typedef struct {
    QObj    obj;
    int64_t start;
    int64_t end;
    int     inclusive;
} QObjRange;

typedef enum {
    QTYPE_ANY = 0,
    QTYPE_INT,
    QTYPE_FLOAT,
    QTYPE_BOOL,
    QTYPE_STR,
    QTYPE_ARR,
    QTYPE_TUPLE,
    QTYPE_MAP,
    QTYPE_RANGE,
    QTYPE_FN,
    QTYPE_NIL,
    QTYPE_BYTES,
    QTYPE_FORM
} QTypeTag;

typedef struct {
    QTypeTag tag;
    QObjStr *form_name; /* non-NULL when tag == QTYPE_FORM */
} QTypeSpec;

typedef struct {
    QObjStr  *name;
    QTypeSpec type;
    int       has_default;
    QVal      default_val;
} QFieldSpec;

typedef struct {
    QObj        obj;
    QObjStr    *name;
    int         fcount;
    QFieldSpec *fields;
    QObjMap    *methods; /* method name -> QObjClosure */
} QObjFormDef;

typedef struct {
    QObj         obj;
    QObjFormDef *def;
    QVal        *fields;
} QObjInstance;

typedef struct {
    int line;
    int col;
    int file_id;
} QLoc;

/* Function attribute bitmask */
#define QATTR_MEMO  (1u << 0)
#define QATTR_PURE  (1u << 1)
#define QATTR_TRACE (1u << 2)
#define QATTR_ONCE  (1u << 3)
#define QATTR_RETRY (1u << 4)
#define QATTR_STATE (1u << 5)

typedef struct {
    uint8_t is_local;
    uint16_t index;
} QUpvalDesc;

typedef struct {
    uint64_t version;
    int64_t  entry_idx;
} QGlobalIC;

typedef struct {
    QObjFormDef *def;
    int          slot;
    uint8_t      type_tag;
} QFieldIC;

_Static_assert(sizeof(QGlobalIC) == 16, "QGlobalIC must be 16 bytes");

typedef struct QObjProto QObjProto;
struct QObjProto {
    QObj       obj;
    QObjStr   *name;
    QObjStr   *owner_form; /* non-NULL for Form::method */
    int        arity;
    int        min_arity;
    int        max_locals;
    int        state_count;
    int        upval_count;
    uint32_t   attrs;
    int        retry_count;
    QTypeSpec *param_types;
    QTypeSpec  ret_type;
    int        has_ret_type;
    int       *param_has_default;
    int       *default_addrs; /* jump targets inside code[] or -1 */
    QUpvalDesc *upvals;

    int32_t   *code;
    int        code_len;
    int        code_cap;
    QLoc      *locs;
    int        locs_cap;

    QVal      *consts;
    int        const_len;
    int        const_cap;

    QObjProto **children;
    int         child_len;
    int         child_cap;

    /* Inline caches (per bytecode pc, lazily allocated) */
    QGlobalIC *global_ics;
    QFieldIC  *field_ics;

    /* Native JIT cache (ARM64 / x86-64) & profiler counters */
    void      *jit_code;
    size_t     jit_size;
    int        jit_failed;
    int        jit_calls;
    uint8_t    has_loop;
    uint8_t    has_try;
    uint8_t    fast_call;
    uint8_t    fast_param_tags[4];
    uint8_t    fast_ret_tag;
    uint64_t   prof_calls;
    uint64_t   prof_total_ns;
    uint64_t   prof_self_ns;
};

typedef struct QObjUpval QObjUpval;
struct QObjUpval {
    QObj       obj;
    QVal      *location;
    QVal       closed;
    QObjUpval *next_open;
};

typedef struct {
    QObj        obj;
    QObjProto  *proto;
    QObjUpval **upvalues;
    int         upval_count;
    QVal       *state_vals;
    int         state_count;
    QObjMap    *memo_map;
    int         once_done;
    QVal        once_val;
} QObjClosure;

typedef QVal (*QBuiltinFn)(QVM *vm, int argc, QVal *args);

typedef struct {
    QObj       obj;
    QObjStr   *name;
    QBuiltinFn fn;
    int        is_pure; /* 1 if safe inside <pure> */
} QObjBuiltin;

typedef struct {
    QObj obj;
    QVal first;
    QVal second;
} QObjComposed;

typedef struct {
    QObj obj;
    QVal receiver;
    QVal method;
} QObjBoundMethod;

/* ===== OPCODES ===== */

typedef enum {
    QOP_CONST = 0,     /* const_idx */
    QOP_NIL,
    QOP_TRUE,
    QOP_FALSE,
    QOP_LOAD,          /* local_slot */
    QOP_STORE,         /* local_slot (pops top) */
    QOP_STORE_KEEP,    /* local_slot (keeps top) */
    QOP_GET_GLOBAL,    /* name_const_idx */
    QOP_SET_GLOBAL,    /* name_const_idx (pops top) */
    QOP_DEF_GLOBAL,    /* name_const_idx (pops top) */
    QOP_DEF_GLOBAL_CONST, /* name_const_idx (pops top) */
    QOP_GET_UPVAL,     /* uv_idx */
    QOP_SET_UPVAL,     /* uv_idx (pops top) */
    QOP_GET_STATE,     /* state_idx */
    QOP_SET_STATE,     /* state_idx (pops top) */
    QOP_CLOSE_UPVAL,   /* local_slot */

    QOP_ADD, QOP_SUB, QOP_MUL, QOP_DIV, QOP_MOD, QOP_MES,
    QOP_EQ, QOP_NEQ, QOP_LT, QOP_GT, QOP_LE, QOP_GE,
    QOP_NEG, QOP_NOT,

    QOP_JMP,           /* target_ip */
    QOP_JZ,            /* target_ip (pops) */
    QOP_JNZ,           /* target_ip (pops) */
    QOP_JZ_KEEP,       /* target_ip (peeks) */
    QOP_JNZ_KEEP,      /* target_ip (peeks) */

    QOP_CALL,          /* argc */
    QOP_RET,
    QOP_COMPOSE,       /* pops second, first; pushes composed */

    QOP_BUILD_ARR,     /* count */
    QOP_BUILD_TUPLE,   /* count */
    QOP_BUILD_MAP,     /* pair_count */
    QOP_BUILD_RANGE,   /* inclusive (0/1) */
    QOP_INDEX_GET,
    QOP_INDEX_SET,     /* pops val, key, obj */
    QOP_FIELD_GET,     /* name_const_idx */
    QOP_FIELD_SET,     /* name_const_idx (pops val, obj) */
    QOP_GET_METHOD,    /* name_const_idx (binds receiver if method) */
    QOP_CALL_METHOD,   /* name_const_idx, argc */

    QOP_CLOSURE,       /* child_proto_idx, state_init_count (state vals already on stack) */
    QOP_DEF_FORM,      /* form_const_idx (pops default vals for fields with defaults) */
    QOP_SET_FORM_METHOD, /* pops closure, form_name, method_name */

    QOP_ITER_INIT,     /* iter_slot (pops iterable, creates/stores iter state) */
    QOP_ITER_NEXT,     /* iter_slot, idx_slot, val_slot, end_ip */

    QOP_EMIT,          /* attr_count (value below attr k/v pairs on stack) */
    QOP_RECV,          /* attr_count (attr k/v pairs on stack) */

    QOP_TRY,           /* catch_ip */
    QOP_ENDTRY,
    QOP_THROW,

    QOP_DUP,
    QOP_POP,
    QOP_MATCH_CHECK_TUPLE, /* expected_len -> pushes bool (keeps subject) */
    QOP_MATCH_RANGE,       /* pops range, peeks subject -> pushes bool */
    QOP_CHECK_DEFAULT,     /* param_slot, jump_if_present (for argc < arity) */
    QOP_SAFEPOINT,         /* GC safepoint */
    QOP_RANGE_BOUNDS,      /* validate & coerce top 2 stack slots (start, end) to int64 */
    QOP_HALT
} QOp;

/* ===== SOURCE FILES & DIAGNOSTICS ===== */

#define Q_MAX_FILES 128
#define Q_MAX_STACK 65536
#define Q_MAX_FRAMES 1024
#define Q_MAX_TRY 256
#define Q_MAX_TEMP_ROOTS 256
#define Q_MAX_KVS 64

typedef struct {
    char *path;
    char *content;
    size_t len;
} QSourceFile;

/* ===== EMBEDDED QVFS ===== */

typedef struct {
    char *path;
    unsigned char *data;
    size_t len;
} QVfsEntry;

typedef struct {
    QVfsEntry *entries;
    int count;
} QVfs;

/* ===== VM STATE ===== */

typedef struct {
    QObjClosure *closure;
    int32_t     *ip;
    QVal        *locals;
    int          is_jit;
} QFrame;

_Static_assert(sizeof(QFrame) == 32, "QFrame must be 32 bytes");

typedef struct {
    int32_t  *catch_ip;     /* VM bytecode target (when catch_jit == NULL) */
    void     *catch_jit;    /* ARM64 JIT target address (when non-NULL) */
    QVal     *sp;
    int       frame_id;     /* index into vm->frames */
    int       pure_depth;
} QTryHandler;

typedef struct {
    char     path[512];
    QObjMap *map;
    int      active;
} QKVEntry;

typedef struct {
    QVal (*bin_op)(QVM *vm, int op, QVal a, QVal b);
    QVal (*neg_op)(QVM *vm, QVal a);
    QVal (*not_op)(QVM *vm, QVal a);
    int  (*truthy)(QVal a);
    void (*safepoint)(QVM *vm);
    void (*exec_op)(QVM *vm, QObjClosure *cl, int op, int32_t a1, int32_t a2, int32_t a3, int32_t a4);
    void (*push_try)(QVM *vm, int frame_id, void *catch_jit);
    void (*pop_try)(QVM *vm);
    int  (*jit_unwind)(QVM *vm, int frame_id, void **out_catch_jit, QVal **out_sp);
    void (*set_loc)(QVM *vm, int line, int col, int file_id);
} QJitRT;

struct QVM {
    /* Hot JIT-accessed fields kept at the top (within ARM64 imm12 offsets) */
    QVal        *stack;
    QVal        *sp;
    int          has_err;
    QVal         err_val;
    size_t       gc_bytes;
    size_t       gc_next;
    QJitRT       rt;

    QFrame       frames[Q_MAX_FRAMES];
    int          frame_argc[Q_MAX_FRAMES];
    int          frame_count;
    QTryHandler  try_stack[Q_MAX_TRY];
    int          try_sp;
    QObjUpval   *open_upvalues;

    QObjMap     *globals;
    QObjMap     *global_consts; /* name -> Q_BOOL(1) */
    QObjMap     *forms;         /* name -> QObjFormDef */

    QObjProto  **protos;
    int          proto_count;
    int          proto_cap;

    int          cur_line;
    int          cur_col;
    int          cur_file_id;

    int          pure_depth;
    int          trace_depth;
    int          use_jit;
    int          repl_mode;
    jmp_buf      repl_jmp;
    int          diag_mode;
    jmp_buf      diag_jmp;
    char         diag_err[512];
    int          diag_err_file;
    int          diag_err_line;
    int          diag_err_col;

    int          script_argc;
    char       **script_argv;
    int64_t      start_ms;
    int          rng_init;

    /* GC */
    QObj        *gc_head;
    size_t       gc_collections;
    int          gc_paused;
    QObj        *temp_roots[Q_MAX_TEMP_ROOTS];
    int          temp_top;

    /* Persistent KV DBs (GC-rooted) */
    QKVEntry     kvs[Q_MAX_KVS];
    int          kv_count;

    /* Source registry for error carets */
    QSourceFile  files[Q_MAX_FILES];
    int          file_count;

    /* Embedded virtual FS */
    QVfs        *vfs;

    /* Auto-JIT & profiler state */
    int          jit_eager;
    int          profile_mode;
    uint64_t     prof_child_ns[Q_MAX_FRAMES];
};

_Static_assert(offsetof(QVM, rt) < 2048, "QVM.rt must be within ARM64 imm12");
_Static_assert(offsetof(QVM, err_val) < 2048, "QVM.err_val must be within ARM64 imm12");
_Static_assert(offsetof(QVM, gc_next) < 2048, "QVM.gc_next must be within ARM64 imm12");

/* ===== SHARED HELPERS ===== */

static inline int64_t q_raw_time_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

static inline uint64_t q_raw_time_ns(void) {
#ifdef _WIN32
    static LARGE_INTEGER f = {0};
    LARGE_INTEGER now;
    if (f.QuadPart == 0) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&now);
    return f.QuadPart > 0 ? (uint64_t)((double)now.QuadPart * 1000000000.0 / (double)f.QuadPart) : (uint64_t)GetTickCount64() * 1000000ULL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static int q_register_source(QVM *vm, const char *path, const char *content, size_t len) {
    for (int i = 0; i < vm->file_count; i++) {
        if (strcmp(vm->files[i].path, path) == 0) {
            free(vm->files[i].content);
            vm->files[i].content = malloc(len + 1);
            if (!vm->files[i].content) { perror("malloc"); exit(1); }
            memcpy(vm->files[i].content, content, len);
            vm->files[i].content[len] = '\0';
            vm->files[i].len = len;
            return i;
        }
    }
    if (vm->file_count >= Q_MAX_FILES) return 0;
    int id = vm->file_count++;
    size_t pl = strlen(path);
    vm->files[id].path = malloc(pl + 1);
    memcpy(vm->files[id].path, path, pl + 1);
    vm->files[id].content = malloc(len + 1);
    memcpy(vm->files[id].content, content, len);
    vm->files[id].content[len] = '\0';
    vm->files[id].len = len;
    return id;
}

static void q_print_source_caret(QVM *vm, int file_id, int line, int col) {
    if (!vm || file_id < 0 || file_id >= vm->file_count || line < 1) return;
    const char *p = vm->files[file_id].content;
    if (!p) return;
    int cur = 1;
    while (*p && cur < line) {
        if (*p == '\n') cur++;
        p++;
    }
    if (cur != line) return;
    const char *end = p;
    while (*end && *end != '\n' && *end != '\r') end++;
    int lno_w = fprintf(stderr, "  %d | ", line);
    fprintf(stderr, "%.*s\n", (int)(end - p), p);
    if (col < 1) col = 1;
    fprintf(stderr, "  ");
    for (int i = 0; i < lno_w - 4; i++) fputc(' ', stderr);
    fprintf(stderr, "| ");
    for (int i = 1; i < col; i++) {
        fputc((p + i - 1 < end && p[i - 1] == '\t') ? '\t' : ' ', stderr);
    }
    fprintf(stderr, "^\n");
}

static void q_compile_error(QVM *vm, int file_id, int line, int col, const char *fmt, ...) {
    if (vm && vm->diag_mode) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(vm->diag_err, sizeof(vm->diag_err), fmt, ap);
        va_end(ap);
        vm->diag_err_file = file_id;
        vm->diag_err_line = line;
        vm->diag_err_col = col;
        longjmp(vm->diag_jmp, 1);
    }
    const char *fname = (vm && file_id >= 0 && file_id < vm->file_count) ? vm->files[file_id].path : "<input>";
    fprintf(stderr, "[%s:%d:%d] ", fname, line, col);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    q_print_source_caret(vm, file_id, line, col);
    if (vm && vm->repl_mode) longjmp(vm->repl_jmp, 1);
    exit(1);
}

static inline void q_push_root(QVM *vm, QObj *o) {
    if (!o) return;
    if (vm->temp_top < Q_MAX_TEMP_ROOTS) vm->temp_roots[vm->temp_top++] = o;
}

static inline void q_pop_roots(QVM *vm, int n) {
    vm->temp_top -= n;
    if (vm->temp_top < 0) vm->temp_top = 0;
}

/* ===== FORWARD DECLARATIONS ACROSS MODULES ===== */

/* q_gc.c */
static uint64_t q_hash_bytes(const char *s, size_t len);
static QObjStr *q_str_new(QVM *vm, const char *s, int64_t len);
static QObjStr *q_str_cstr(QVM *vm, const char *s);
static QObjStr *q_str_cat(QVM *vm, QObjStr *a, QObjStr *b);
static QObjBytes *q_bytes_new(QVM *vm, int64_t len);
static QObjBytes *q_bytes_from_data(QVM *vm, const uint8_t *data, int64_t len);
static QObjBytes *q_bytes_from_ptr(QVM *vm, uint8_t *ptr, int64_t len);
static void q_bytes_reserve(QVM *vm, QObjBytes *b, int64_t need);
static void q_bytes_push(QVM *vm, QObjBytes *b, uint8_t byte);
static void q_bytes_append_raw(QVM *vm, QObjBytes *b, const uint8_t *src, int64_t n);
static QObjArr *q_arr_new(QVM *vm, int64_t cap);
static void q_arr_push(QVM *vm, QObjArr *a, QVal v);
static QObjTuple *q_tuple_new(QVM *vm, int64_t len);
static QObjMap *q_map_new(QVM *vm);
static void q_map_set(QVM *vm, QObjMap *m, QObjStr *k, QVal v);
static int q_map_get(QObjMap *m, QObjStr *k, QVal *out);
static int q_map_has(QObjMap *m, QObjStr *k);
static int q_map_del(QObjMap *m, QObjStr *k);
static QObjRange *q_range_new(QVM *vm, int64_t start, int64_t end, int inclusive);
static QObjFormDef *q_form_def_new(QVM *vm, QObjStr *name, int fcount);
static QObjInstance *q_instance_new(QVM *vm, QObjFormDef *def);
static QObjProto *q_proto_new(QVM *vm, QObjStr *name);
static QObjUpval *q_upval_new(QVM *vm, QVal *slot);
static QObjClosure *q_closure_new(QVM *vm, QObjProto *proto);
static QObjBuiltin *q_builtin_new(QVM *vm, const char *name, QBuiltinFn fn, int is_pure);
static QObjComposed *q_composed_new(QVM *vm, QVal first, QVal second);
static QObjBoundMethod *q_bound_method_new(QVM *vm, QVal receiver, QVal method);
static void q_gc_collect(QVM *vm);
static void q_gc_safepoint(QVM *vm);
static int q_val_truthy(QVal v);
static int q_val_equal(QVal a, QVal b);
static const char *q_val_typeof(QVal v);
static QObjStr *q_val_to_str(QVM *vm, QVal v, int quote_nested);
static QObjStr *q_val_key_repr(QVM *vm, QVal v);
static int q_type_matches(QVal v, QTypeSpec spec);

/* q_runtime.c */
static void q_vm_raise(QVM *vm, QVal err);
static void q_vm_raise_str(QVM *vm, const char *fmt, ...);
static int q_check_pure(QVM *vm, const char *what);
static QVal q_json_parse_str(QVM *vm, const char *src, size_t len);
static QObjStr *q_json_stringify_val(QVM *vm, QVal v);
static void q_emit_val(QVM *vm, QVal val, int attr_count, QVal *attrs);
static QVal q_recv_val(QVM *vm, int attr_count, QVal *attrs);
static void q_register_builtins(QVM *vm);
static const unsigned char *q_vfs_lookup(QVfs *vfs, const char *path, size_t *out_len);
static char *q_read_text_disk_or_vfs(QVM *vm, const char *path, size_t *out_len);

/* q_vm.c */
static QVal q_call_val(QVM *vm, QVal callee, int argc, QVal *args);
static QVal q_bin_op(QVM *vm, int op, QVal a, QVal b);
static QVal q_neg_op(QVM *vm, QVal a);
static QVal q_not_op(QVM *vm, QVal a);
static void q_vm_exec_op(QVM *vm, QObjClosure *cl, int op, int32_t a1, int32_t a2, int32_t a3, int32_t a4);
static QVal q_vm_run_closure(QVM *vm, QObjClosure *cl, int argc, QVal *args);
static void q_vm_init(QVM *vm);
static void q_vm_free(QVM *vm);
static void q_print_profile_report(QVM *vm);
static void q_close_upvalues(QVM *vm, QVal *last);

static QObjChan *q_chan_obj_new(QVM *vm, QSharedChan *ch);
static QObjThread *q_thread_obj_new(QVM *vm, QSharedThread *th);
static void q_shared_chan_release(QSharedChan *ch);
static void q_shared_thread_release(QSharedThread *th);

/* q_thread.c */
static void q_register_thread_builtins(QVM *vm);

/* q_ffi.c */
static void q_ffi_lib_free_handle(QObjFfiLib *lib);
static QVal q_ffi_call_fn(QVM *vm, QObjFfiFn *fn, int argc, QVal *args);
static void q_register_ffi_builtins(QVM *vm);

/* q_net.c, q_sys.c, q_zip.c */
static void q_register_net_builtins(QVM *vm);
static void q_register_sys_builtins(QVM *vm);
static void q_register_zip_builtins(QVM *vm);
static void q_register_media_builtins(QVM *vm);
static void q_register_tensor_builtins(QVM *vm);
static void q_register_cv_builtins(QVM *vm);
static QVal qbi_fmt_code(QVM *vm, int argc, QVal *args);

/* q_bundle.c */
static int q_get_self_path(const char *argv0, char *out, size_t cap);

/* q_jit.c */
static int q_jit_exec_closure(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res);
static void q_jit_free_proto(QObjProto *p);

#endif
