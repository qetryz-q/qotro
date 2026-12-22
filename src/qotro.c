#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#else
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <time.h>
#include <setjmp.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define popen _popen
#define pclose _pclose
#define strncasecmp _strnicmp
#define q_close_sock closesocket
typedef SOCKET q_sock_t;
#define Q_BAD_SOCK INVALID_SOCKET
#else
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <sys/stat.h>
#include <pthread.h>
#define q_close_sock close
typedef int q_sock_t;
#define Q_BAD_SOCK (-1)
#endif

#define QOTRO_VERSION "0.7.0"

/* ===== LEXER ===== */

typedef enum {
    TOK_EOF, TOK_NL, TOK_INT, TOK_FLOAT, TOK_STR, TOK_IDENT,
    TOK_IF, TOK_ELSE, TOK_LOOP, TOK_FOR, TOK_BREAK, TOK_CONT,
    TOK_FN, TOK_RET, TOK_OUT, TOK_IN, TOK_IMPORT,
    TOK_TRUE, TOK_FALSE,
    TOK_AND, TOK_OR, TOK_NOT,
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_MOD,
    TOK_EQ, TOK_EQEQ, TOK_NEQ, TOK_LT, TOK_GT, TOK_LE, TOK_GE,
    TOK_PIPE, TOK_MES,
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACE, TOK_RBRACE,
    TOK_LBRACKET, TOK_RBRACKET, TOK_COMMA, TOK_COLON, TOK_DOT,
    TOK_STRUCT, TOK_TRY, TOK_CATCH, TOK_THROW
} QTokType;

typedef struct {
    QTokType type;
    const char *start;
    int len;
    int val;
    int line;
} Token;

static const char *src;
static Token cur;
static int cur_line = 1;
static int repl_mode = 0;
static jmp_buf repl_jmp;

static void q_fail(void) {
    if (repl_mode) longjmp(repl_jmp, 1);
    exit(1);
}

static int q_str_new(const char *s, int len);
static int q_f2bits(float f) { int b; memcpy(&b, &f, 4); return b; }
static float q_bits2f(int b) { float f; memcpy(&f, &b, 4); return f; }

static void next_tok(void) {
    while (*src == ' ' || *src == '\t' || *src == '\r') src++;
    if (*src == '#') { while (*src && *src != '\n') src++; }
    cur.line = cur_line;
    if (*src == '\0') { cur.type = TOK_EOF; return; }
    if (*src == '\n') {
        while (*src == '\n') { cur_line++; src++; }
        cur.type = TOK_NL;
        return;
    }
    if (*src == '"') {
        int start_line = cur_line;
        src++;
        size_t cap = 256, n = 0;
        char *tmp = malloc(cap);
        if (!tmp) { perror("malloc"); exit(1); }
        while (*src && *src != '"') {
            char ch = *src++;
            if (ch == '\n') cur_line++;
            if (ch == '\\' && *src) {
                char esc = *src++;
                if (esc == 'n') ch = '\n';
                else if (esc == 't') ch = '\t';
                else if (esc == 'r') ch = '\r';
                else if (esc == '"') ch = '"';
                else if (esc == '\\') ch = '\\';
                else ch = esc;
            }
            if (n + 2 > cap) {
                cap *= 2;
                char *nt = realloc(tmp, cap);
                if (!nt) { free(tmp); perror("realloc"); exit(1); }
                tmp = nt;
            }
            tmp[n++] = ch;
        }
        if (*src != '"') {
            free(tmp);
            fprintf(stderr, "[line %d] Syntax error: unterminated string\n", start_line);
            q_fail();
        }
        src++;
        cur.type = TOK_STR;
        cur.val = q_str_new(tmp, (int)n);
        free(tmp);
        return;
    }
    if (isdigit((unsigned char)*src)) {
        const char *num_start = src;
        while (isdigit((unsigned char)*src)) src++;
        if (*src == '.' && isdigit((unsigned char)src[1])) {
            src++;
            while (isdigit((unsigned char)*src)) src++;
            cur.type = TOK_FLOAT;
            cur.val = q_f2bits(strtof(num_start, NULL));
        } else {
            cur.type = TOK_INT;
            cur.val = (int)strtol(num_start, NULL, 10);
        }
        return;
    }
    if (isalpha((unsigned char)*src) || *src == '_') {
        cur.start = src;
        while (isalnum((unsigned char)*src) || *src == '_') src++;
        cur.len = (int)(src - cur.start);
        if (cur.len == 2 && !memcmp(cur.start, "if", 2)) cur.type = TOK_IF;
        else if (cur.len == 4 && !memcmp(cur.start, "else", 4)) cur.type = TOK_ELSE;
        else if (cur.len == 4 && !memcmp(cur.start, "loop", 4)) cur.type = TOK_LOOP;
        else if (cur.len == 3 && !memcmp(cur.start, "for", 3)) cur.type = TOK_FOR;
        else if (cur.len == 5 && !memcmp(cur.start, "break", 5)) cur.type = TOK_BREAK;
        else if (cur.len == 8 && !memcmp(cur.start, "continue", 8)) cur.type = TOK_CONT;
        else if (cur.len == 2 && !memcmp(cur.start, "fn", 2)) cur.type = TOK_FN;
        else if (cur.len == 6 && !memcmp(cur.start, "return", 6)) cur.type = TOK_RET;
        else if (cur.len == 3 && !memcmp(cur.start, "out", 3)) cur.type = TOK_OUT;
        else if (cur.len == 2 && !memcmp(cur.start, "in", 2)) cur.type = TOK_IN;
        else if (cur.len == 6 && !memcmp(cur.start, "import", 6)) cur.type = TOK_IMPORT;
        else if (cur.len == 4 && !memcmp(cur.start, "true", 4)) cur.type = TOK_TRUE;
        else if (cur.len == 5 && !memcmp(cur.start, "false", 5)) cur.type = TOK_FALSE;
        else if (cur.len == 3 && !memcmp(cur.start, "and", 3)) cur.type = TOK_AND;
        else if (cur.len == 2 && !memcmp(cur.start, "or", 2)) cur.type = TOK_OR;
        else if (cur.len == 3 && !memcmp(cur.start, "not", 3)) cur.type = TOK_NOT;
        else if (cur.len == 6 && !memcmp(cur.start, "struct", 6)) cur.type = TOK_STRUCT;
        else if (cur.len == 3 && !memcmp(cur.start, "try", 3)) cur.type = TOK_TRY;
        else if (cur.len == 5 && !memcmp(cur.start, "catch", 5)) cur.type = TOK_CATCH;
        else if (cur.len == 5 && !memcmp(cur.start, "throw", 5)) cur.type = TOK_THROW;
        else cur.type = TOK_IDENT;
        return;
    }
    char c = *src++;
    if (c == '+') cur.type = TOK_PLUS;
    else if (c == '-') cur.type = TOK_MINUS;
    else if (c == '*') cur.type = TOK_STAR;
    else if (c == '/') cur.type = TOK_SLASH;
    else if (c == '%') cur.type = TOK_MOD;
    else if (c == '(') cur.type = TOK_LPAREN;
    else if (c == ')') cur.type = TOK_RPAREN;
    else if (c == '{') cur.type = TOK_LBRACE;
    else if (c == '}') cur.type = TOK_RBRACE;
    else if (c == '[') cur.type = TOK_LBRACKET;
    else if (c == ']') cur.type = TOK_RBRACKET;
    else if (c == ',') cur.type = TOK_COMMA;
    else if (c == ':') cur.type = TOK_COLON;
    else if (c == '.') cur.type = TOK_DOT;
    else if (c == '<') { if (*src == '=') { src++; cur.type = TOK_LE; } else cur.type = TOK_LT; }
    else if (c == '>') { if (*src == '=') { src++; cur.type = TOK_GE; } else cur.type = TOK_GT; }
    else if (c == '=') { if (*src == '=') { src++; cur.type = TOK_EQEQ; } else cur.type = TOK_EQ; }
    else if (c == '!' && *src == '=') { src++; cur.type = TOK_NEQ; }
    else if (c == '|' && *src == '>') { src++; cur.type = TOK_PIPE; }
    else if (c == '~' && *src == '>') { src++; cur.type = TOK_MES; }
    else {
        if ((unsigned char)c >= 0x80) {
            const char *u = src - 1;
            int ulen = 1;
            while (((unsigned char)u[ulen] & 0xC0) == 0x80) ulen++;
            fprintf(stderr, "[line %d] Unknown character: '%.*s'\n", cur_line, ulen, u);
        } else {
            fprintf(stderr, "[line %d] Unknown character: '%c'\n", cur_line, c);
        }
        q_fail();
    }
}

static void skip_nl(void) { while (cur.type == TOK_NL) next_tok(); }

/* ===== BYTECODE & BUILTIN IDS ===== */

typedef enum {
    OP_CONST, OP_LOAD, OP_STORE,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
    OP_EQ, OP_NEQ, OP_LT, OP_GT, OP_LE, OP_GE,
    OP_AND, OP_OR, OP_NOT,
    OP_JMP, OP_JZ, OP_CALL, OP_RET,
    OP_BUILTIN, OP_ARR_GET, OP_ARR_SET,
    OP_DUP, OP_POP,
    OP_OUT, OP_TRY, OP_ENDTRY, OP_THROW, OP_HALT
} Op;

typedef enum {
    BI_IN = 0, BI_ARR, BI_LEN, BI_PUSH,
    BI_TIME_MS, BI_SLEEP, BI_RAND,
    BI_ABS, BI_MIN, BI_MAX, BI_CLAMP, BI_SQRT,
    BI_OUTS, BI_CAT, BI_STR, BI_NUM, BI_SLEN,
    BI_CONTAINS, BI_REPLACE, BI_SPLIT,
    BI_READ_FILE, BI_WRITE_FILE, BI_FILE_EXISTS,
    BI_JSON_GET, BI_JSON_NUM, BI_HTTP_GET, BI_EXEC,
    BI_STREQ, BI_OUT_ARRI, BI_OUT_ARRS, BI_INT_CAT,
    BI_JSON_ESC, BI_HTTP_LISTEN, BI_HTTP_ACCEPT,
    BI_HTTP_METHOD, BI_HTTP_PATH, BI_HTTP_BODY, BI_HTTP_SEND,
    BI_HTTP_SEND_STATUS, BI_HTTP_POST,
    BI_MAP, BI_MSET, BI_MGET, BI_MHAS, BI_MDEL, BI_MLEN, BI_MKEYS, BI_OUT_MAP,
    BI_MEM_MARK, BI_MEM_RESET,
    BI_ARGS, BI_ENV,
    BI_I2F, BI_F2I, BI_FOP, BI_FNEG, BI_FSTR, BI_FNUM, BI_FOUT, BI_FCAT, BI_OUT_ARRF,
    BI_FSQRT, BI_FABS, BI_FMIN, BI_FMAX, BI_FCLAMP, BI_JSON_FLOAT,
    BI_MES, BI_AMES,
    BI_SIN, BI_COS, BI_ATAN2, BI_POW, BI_FLOOR, BI_CEIL, BI_ROUND,
    BI_SUBSTR, BI_INDEX_OF, BI_TRIM, BI_LOWER, BI_UPPER, BI_JOIN,
    BI_POP_ARR, BI_SLICE, BI_SORT_I, BI_SORT_F, BI_SORT_S,
    BI_LIST_DIR, BI_MKDIR, BI_RM, BI_IS_DIR,
    BI_OUT_STRUCT,
    BI_RGB, BI_WIN_OPEN, BI_WIN_POLL, BI_WIN_CLEAR, BI_WIN_COLOR,
    BI_WIN_PIXEL, BI_WIN_RECT, BI_WIN_CIRCLE, BI_WIN_LINE, BI_WIN_TEXT,
    BI_WIN_PRESENT, BI_WIN_SAVE,
    BI_KEY_DOWN, BI_MOUSE_X, BI_MOUSE_Y, BI_MOUSE_DOWN,
    BI_APP_WINDOW,
    BI_KV_OPEN, BI_KV_SET, BI_KV_GET, BI_KV_HAS, BI_KV_DEL, BI_KV_KEYS,
    BI_READ_BYTES, BI_WRITE_BYTES,
    BI_SPAWN, BI_TASK_DONE, BI_TASK_WAIT
} BuiltinId;

/* ===== BUILT-IN RUNTIME (ARRAYS, STRINGS, MAPS, FILES, JSON, HTTP) ===== */

static int g_script_argc = 0;
static char **g_script_argv = NULL;

#define MAX_ARRAYS 16384
typedef struct { int *data; int len; int cap; } QArray;
static QArray q_arrays[MAX_ARRAYS];
static int q_acount = 0;
static int64_t q_start_ms = 0;
static int q_rng_init = 0;

static int64_t raw_time_ms(void) {
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
#endif
}

static int q_arr_new(int n) {
    if (q_acount >= MAX_ARRAYS) { fprintf(stderr, "Runtime error: array limit reached\n"); exit(1); }
    if (n < 0) n = 0;
    int cap = n < 8 ? 8 : n;
    int *d = calloc((size_t)cap, sizeof(int));
    if (!d) { perror("calloc"); exit(1); }
    int id = q_acount++;
    q_arrays[id] = (QArray){ d, n, cap };
    return id;
}

static int q_arr_get(int id, int idx) {
    if (id < 0 || id >= q_acount) return 0;
    if (idx < 0 || idx >= q_arrays[id].len) return 0;
    return q_arrays[id].data[idx];
}

static void q_arr_set(int id, int idx, int val) {
    if (id < 0 || id >= q_acount) return;
    if (idx < 0 || idx >= q_arrays[id].len) return;
    q_arrays[id].data[idx] = val;
}

static int q_arr_push(int id, int val) {
    if (id < 0 || id >= q_acount) return 0;
    QArray *a = &q_arrays[id];
    if (a->len >= a->cap) {
        int ncap = a->cap < 8 ? 8 : a->cap * 2;
        int *nd = realloc(a->data, (size_t)ncap * sizeof(int));
        if (!nd) { perror("realloc"); exit(1); }
        a->data = nd; a->cap = ncap;
    }
    a->data[a->len++] = val;
    return a->len;
}

static int q_isqrt(int n) {
    if (n <= 0) return 0;
    unsigned int x = (unsigned int)n, r = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (int)r;
}

static float q_fsqrt(float x) {
    if (x <= 0.0f) return 0.0f;
    float r = x;
    for (int i = 0; i < 20; i++) r = 0.5f * (r + x / r);
    return r;
}

static int q_fop(int a, int b, int c) {
    int op = c & 0xF, mode = c >> 4;
    float fa = (mode == 1) ? (float)a : q_bits2f(a);
    float fb = (mode == 2) ? (float)b : q_bits2f(b);
    switch (op) {
        case 0: return q_f2bits(fa + fb);
        case 1: return q_f2bits(fa - fb);
        case 2: return q_f2bits(fa * fb);
        case 3: return q_f2bits(fb == 0.0f ? 0.0f : fa / fb);
        case 4: return fa == fb ? 1 : 0;
        case 5: return fa != fb ? 1 : 0;
        case 6: return fa < fb ? 1 : 0;
        case 7: return fa > fb ? 1 : 0;
        case 8: return fa <= fb ? 1 : 0;
        case 9: return fa >= fb ? 1 : 0;
        default: return 0;
    }
}

#define MAX_STRS 65536
typedef struct { char *data; int len; } QStr;
static QStr q_strs[MAX_STRS];
static int q_scount = 0;

static int q_str_new(const char *p, int len) {
    if (q_scount >= MAX_STRS) { fprintf(stderr, "Runtime error: string limit reached (use mem_mark/mem_reset in long loops)\n"); exit(1); }
    if (len < 0) len = 0;
    char *d = malloc((size_t)len + 1);
    if (!d) { perror("malloc"); exit(1); }
    if (len > 0) memcpy(d, p, (size_t)len);
    d[len] = '\0';
    int id = q_scount++;
    q_strs[id] = (QStr){ d, len };
    return id;
}

static const char *q_cstr(int id) {
    return (id >= 0 && id < q_scount) ? q_strs[id].data : "";
}

static int q_slen(int id) {
    return (id >= 0 && id < q_scount) ? q_strs[id].len : 0;
}

static int q_str_cat(int a, int b) {
    int la = q_slen(a), lb = q_slen(b);
    char *buf = malloc((size_t)(la + lb + 1));
    memcpy(buf, q_cstr(a), (size_t)la);
    memcpy(buf + la, q_cstr(b), (size_t)lb);
    buf[la + lb] = '\0';
    int id = q_str_new(buf, la + lb);
    free(buf);
    return id;
}

static int q_str_replace(int sid, int oid, int rid) {
    const char *src_s = q_cstr(sid), *old_s = q_cstr(oid), *rep_s = q_cstr(rid);
    int ol = q_slen(oid), rl = q_slen(rid);
    if (ol == 0) return sid;
    size_t cap = (size_t)q_slen(sid) * 2 + 64, len = 0;
    char *out = malloc(cap);
    const char *p = src_s;
    while (*p) {
        const char *hit = strstr(p, old_s);
        if (!hit) {
            size_t tail = strlen(p);
            if (len + tail + 1 > cap) { cap = (len + tail + 1) * 2; out = realloc(out, cap); }
            memcpy(out + len, p, tail); len += tail;
            break;
        }
        size_t pre = (size_t)(hit - p);
        if (len + pre + (size_t)rl + 1 > cap) { cap = (len + pre + (size_t)rl + 1) * 2; out = realloc(out, cap); }
        memcpy(out + len, p, pre); len += pre;
        memcpy(out + len, rep_s, (size_t)rl); len += (size_t)rl;
        p = hit + ol;
    }
    int id = q_str_new(out, (int)len);
    free(out);
    return id;
}

static int q_str_split(int sid, int sepid) {
    const char *p = q_cstr(sid), *sep = q_cstr(sepid);
    int sl = q_slen(sepid);
    int aid = q_arr_new(0);
    if (sl == 0) { q_arr_push(aid, sid); return aid; }
    while (1) {
        const char *hit = strstr(p, sep);
        if (!hit) { q_arr_push(aid, q_str_new(p, (int)strlen(p))); break; }
        q_arr_push(aid, q_str_new(p, (int)(hit - p)));
        p = hit + sl;
    }
    return aid;
}

/* ===== HASH MAPS ===== */

#define MAX_MAPS 4096
typedef struct { int key; int val; } QMapEntry;
typedef struct { QMapEntry *entries; int len; int cap; } QMap;
static QMap q_maps[MAX_MAPS];
static int q_mcount = 0;

static int q_map_new(void) {
    if (q_mcount >= MAX_MAPS) { fprintf(stderr, "Runtime error: map limit reached\n"); exit(1); }
    int id = q_mcount++;
    q_maps[id] = (QMap){ NULL, 0, 0 };
    return id;
}

static int q_map_find(QMap *m, const char *k) {
    for (int i = 0; i < m->len; i++) {
        if (strcmp(q_cstr(m->entries[i].key), k) == 0) return i;
    }
    return -1;
}

static int q_map_set(int mid, int kid, int vid) {
    if (mid < 0 || mid >= q_mcount) return 0;
    QMap *m = &q_maps[mid];
    int idx = q_map_find(m, q_cstr(kid));
    if (idx >= 0) { m->entries[idx].val = vid; return m->len; }
    if (m->len >= m->cap) {
        int ncap = m->cap < 8 ? 8 : m->cap * 2;
        QMapEntry *ne = realloc(m->entries, (size_t)ncap * sizeof(QMapEntry));
        if (!ne) { perror("realloc"); exit(1); }
        m->entries = ne; m->cap = ncap;
    }
    m->entries[m->len++] = (QMapEntry){ kid, vid };
    return m->len;
}

static int q_map_get(int mid, int kid) {
    if (mid < 0 || mid >= q_mcount) return q_str_new("", 0);
    int idx = q_map_find(&q_maps[mid], q_cstr(kid));
    return idx >= 0 ? q_maps[mid].entries[idx].val : q_str_new("", 0);
}

static int q_map_has(int mid, int kid) {
    if (mid < 0 || mid >= q_mcount) return 0;
    return q_map_find(&q_maps[mid], q_cstr(kid)) >= 0 ? 1 : 0;
}

static int q_map_del(int mid, int kid) {
    if (mid < 0 || mid >= q_mcount) return 0;
    QMap *m = &q_maps[mid];
    int idx = q_map_find(m, q_cstr(kid));
    if (idx < 0) return 0;
    for (int i = idx; i < m->len - 1; i++) m->entries[i] = m->entries[i + 1];
    m->len--;
    return 1;
}

static int q_map_keys(int mid) {
    int aid = q_arr_new(0);
    if (mid < 0 || mid >= q_mcount) return aid;
    QMap *m = &q_maps[mid];
    for (int i = 0; i < m->len; i++) q_arr_push(aid, m->entries[i].key);
    return aid;
}

/* ===== ARENA MARK / RESET (ZERO-LEAK LONG-RUNNING SERVERS) ===== */

#define MAX_MARKS 64
typedef struct { int scount; int acount; int mcount; } QMark;
static QMark q_marks[MAX_MARKS];
static int q_mark_cur = 0;

static int q_mem_mark(void) {
    int id = q_mark_cur;
    q_mark_cur = (q_mark_cur + 1) % MAX_MARKS;
    q_marks[id] = (QMark){ q_scount, q_acount, q_mcount };
    return id;
}

static int q_mem_reset(int id) {
    if (id < 0 || id >= MAX_MARKS) return 0;
    QMark mk = q_marks[id];
    int freed = 0;
    if (mk.scount >= 0 && mk.scount <= q_scount) {
        for (int i = mk.scount; i < q_scount; i++) { free(q_strs[i].data); q_strs[i].data = NULL; freed++; }
        q_scount = mk.scount;
    }
    if (mk.acount >= 0 && mk.acount <= q_acount) {
        for (int i = mk.acount; i < q_acount; i++) { free(q_arrays[i].data); q_arrays[i].data = NULL; freed++; }
        q_acount = mk.acount;
    }
    if (mk.mcount >= 0 && mk.mcount <= q_mcount) {
        for (int i = mk.mcount; i < q_mcount; i++) { free(q_maps[i].entries); q_maps[i].entries = NULL; freed++; }
        q_mcount = mk.mcount;
    }
    return freed;
}

/* ===== FILES, JSON, HTTP, EXEC ===== */

static int q_read_file(int pid) {
    FILE *f = fopen(q_cstr(pid), "rb");
    if (!f) return q_str_new("", 0);
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return q_str_new("", 0); }
    char *buf = malloc((size_t)sz + 1);
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    int id = q_str_new(buf, (int)n);
    free(buf);
    return id;
}

static int q_write_file(int pid, int tid) {
    FILE *f = fopen(q_cstr(pid), "wb");
    if (!f) return -1;
    int len = q_slen(tid);
    size_t n = fwrite(q_cstr(tid), 1, (size_t)len, f);
    fclose(f);
    return (int)n;
}

static int q_json_get(int jid, int kid) {
    const char *cur_p = q_cstr(jid);
    const char *kp = q_cstr(kid);
    while (*kp) {
        const char *dot = strchr(kp, '.');
        int klen = dot ? (int)(dot - kp) : (int)strlen(kp);
        char pat[128];
        if (klen > 120) klen = 120;
        pat[0] = '"'; memcpy(pat + 1, kp, (size_t)klen); pat[klen + 1] = '"'; pat[klen + 2] = '\0';
        const char *found = NULL;
        const char *scan = cur_p;
        while ((scan = strstr(scan, pat)) != NULL) {
            const char *q = scan + klen + 2;
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
            if (*q == ':') { found = q + 1; break; }
            scan += klen + 2;
        }
        if (!found) return q_str_new("", 0);
        while (*found == ' ' || *found == '\t' || *found == '\r' || *found == '\n') found++;
        cur_p = found;
        if (!dot) break;
        kp = dot + 1;
    }
    if (*cur_p == '"') {
        cur_p++;
        size_t cap = 256, len = 0;
        char *out = malloc(cap);
        while (*cur_p && *cur_p != '"') {
            char ch = *cur_p++;
            if (ch == '\\' && *cur_p) {
                char esc = *cur_p++;
                if (esc == 'n') ch = '\n';
                else if (esc == 't') ch = '\t';
                else if (esc == 'r') ch = '\r';
                else ch = esc;
            }
            if (len + 2 > cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = ch;
        }
        int id = q_str_new(out, (int)len);
        free(out);
        return id;
    }
    const char *end = cur_p;
    while (*end && *end != ',' && *end != '}' && *end != ']' && *end != ' ' && *end != '\n' && *end != '\r') end++;
    return q_str_new(cur_p, (int)(end - cur_p));
}

static int q_exec(int cid);

#ifdef _WIN32
static int q_http_get(int uid) {
    const char *url = q_cstr(uid);
    size_t sz = strlen(url) + 64;
    char *cmd = malloc(sz);
    snprintf(cmd, sz, "curl.exe -fsSL --max-time 10 \"%s\"", url);
    int id = q_exec(q_str_new(cmd, (int)strlen(cmd)));
    free(cmd);
    return id;
}

static int q_http_post(int uid, int bid) {
    const char *url = q_cstr(uid);
    const char *body = q_cstr(bid);
    FILE *tf = fopen(".qotro_post_tmp.json", "wb");
    if (tf) { fwrite(body, 1, strlen(body), tf); fclose(tf); }
    size_t sz = strlen(url) + 160;
    char *cmd = malloc(sz);
    snprintf(cmd, sz, "curl.exe -fsSL --max-time 10 -X POST -H \"Content-Type: application/json\" --data-binary @.qotro_post_tmp.json \"%s\"", url);
    int id = q_exec(q_str_new(cmd, (int)strlen(cmd)));
    remove(".qotro_post_tmp.json");
    free(cmd);
    return id;
}
#else
static int q_http_get(int uid) {
    int fd[2];
    if (pipe(fd) != 0) return q_str_new("", 0);
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        dup2(fd[1], STDOUT_FILENO);
        close(fd[1]);
        char *args[] = { "curl", "-fsSL", "--max-time", "10", (char *)q_cstr(uid), NULL };
        execvp("curl", args);
        _exit(127);
    }
    close(fd[1]);
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    char tmp[1024];
    ssize_t n;
    while ((n = read(fd[0], tmp, sizeof(tmp))) > 0) {
        if (len + (size_t)n + 1 > cap) { cap = (len + (size_t)n + 1) * 2; buf = realloc(buf, cap); }
        memcpy(buf + len, tmp, (size_t)n);
        len += (size_t)n;
    }
    close(fd[0]);
    if (pid > 0) waitpid(pid, NULL, 0);
    int id = q_str_new(buf, (int)len);
    free(buf);
    return id;
}

static int q_http_post(int uid, int bid) {
    int fd[2];
    if (pipe(fd) != 0) return q_str_new("", 0);
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        dup2(fd[1], STDOUT_FILENO);
        close(fd[1]);
        char *args[] = {
            "curl", "-fsSL", "--max-time", "10",
            "-X", "POST",
            "-H", "Content-Type: application/json",
            "--data-raw", (char *)q_cstr(bid),
            (char *)q_cstr(uid), NULL
        };
        execvp("curl", args);
        _exit(127);
    }
    close(fd[1]);
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    char tmp[1024];
    ssize_t n;
    while ((n = read(fd[0], tmp, sizeof(tmp))) > 0) {
        if (len + (size_t)n + 1 > cap) { cap = (len + (size_t)n + 1) * 2; buf = realloc(buf, cap); }
        memcpy(buf + len, tmp, (size_t)n);
        len += (size_t)n;
    }
    close(fd[0]);
    if (pid > 0) waitpid(pid, NULL, 0);
    int id = q_str_new(buf, (int)len);
    free(buf);
    return id;
}

#endif

static int q_exec(int cid) {
    FILE *p = popen(q_cstr(cid), "r");
    if (!p) return q_str_new("", 0);
    size_t cap = 1024, len = 0;
    char *buf = malloc(cap);
    char tmp[512];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), p)) > 0) {
        if (len + n + 1 > cap) { cap = (len + n + 1) * 2; buf = realloc(buf, cap); }
        memcpy(buf + len, tmp, n);
        len += n;
    }
    pclose(p);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) len--;
    int id = q_str_new(buf, (int)len);
    free(buf);
    return id;
}

static int q_json_esc(int sid) {
    const char *p = q_cstr(sid);
    size_t cap = (size_t)q_slen(sid) * 2 + 16, len = 0;
    char *out = malloc(cap);
    while (*p) {
        unsigned char c = (unsigned char)*p++;
        if (len + 8 > cap) { cap *= 2; out = realloc(out, cap); }
        if (c == '"') { out[len++] = '\\'; out[len++] = '"'; }
        else if (c == '\\') { out[len++] = '\\'; out[len++] = '\\'; }
        else if (c == '\n') { out[len++] = '\\'; out[len++] = 'n'; }
        else if (c == '\r') { out[len++] = '\\'; out[len++] = 'r'; }
        else if (c == '\t') { out[len++] = '\\'; out[len++] = 't'; }
        else if (c < 0x20) { len += (size_t)snprintf(out + len, 7, "\\u%04x", c); }
        else out[len++] = (char)c;
    }
    int id = q_str_new(out, (int)len);
    free(out);
    return id;
}

#define MAX_SRVS 32
static q_sock_t q_srvs[MAX_SRVS];
static int q_srv_count = 0;

#define MAX_REQS 64
typedef struct { q_sock_t fd; int open; int method; int path; int body; } QReq;
static QReq q_reqs[MAX_REQS];
static int q_req_cur = 0;

static int q_http_listen(int port) {
#ifdef _WIN32
    static int wsa_init = 0;
    if (!wsa_init) { WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa); wsa_init = 1; }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    if (q_srv_count >= MAX_SRVS) return -1;
    q_sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == Q_BAD_SOCK) return -1;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { q_close_sock(fd); return -1; }
    if (listen(fd, 16) < 0) { q_close_sock(fd); return -1; }
    int sid = q_srv_count++;
    q_srvs[sid] = fd;
    return sid;
}

static int q_http_accept(int sid) {
    if (sid < 0 || sid >= q_srv_count) return -1;
    q_sock_t cfd = accept(q_srvs[sid], NULL, NULL);
    if (cfd == Q_BAD_SOCK) return -1;
    size_t cap = 8192, len = 0;
    char *buf = malloc(cap);
    size_t hdr_end = 0;
    long content_len = 0;
    while (1) {
        if (len + 2048 > cap) { cap *= 2; buf = realloc(buf, cap); }
#ifdef _WIN32
        int n = recv(cfd, buf + len, (int)(cap - len - 1), 0);
#else
        ssize_t n = recv(cfd, buf + len, cap - len - 1, 0);
#endif
        if (n <= 0) break;
        len += (size_t)n;
        buf[len] = '\0';
        if (!hdr_end) {
            char *sep = strstr(buf, "\r\n\r\n");
            if (sep) {
                hdr_end = (size_t)(sep - buf) + 4;
                const char *p = buf;
                while (p < sep) {
                    if (!strncasecmp(p, "Content-Length:", 15)) {
                        content_len = atol(p + 15);
                        break;
                    }
                    const char *nl = strstr(p, "\r\n");
                    if (!nl) break;
                    p = nl + 2;
                }
            }
        }
        if (hdr_end && (long)(len - hdr_end) >= content_len) break;
    }
    char m_buf[16] = "GET", p_buf[1024] = "/";
    if (len > 0) sscanf(buf, "%15s %1023s", m_buf, p_buf);
    char *qmark = strchr(p_buf, '?');
    if (qmark) *qmark = '\0';
    int rid = q_req_cur;
    q_req_cur = (q_req_cur + 1) % MAX_REQS;
    q_reqs[rid].fd = cfd;
    q_reqs[rid].open = 1;
    q_reqs[rid].method = q_str_new(m_buf, (int)strlen(m_buf));
    q_reqs[rid].path = q_str_new(p_buf, (int)strlen(p_buf));
    if (hdr_end && len > hdr_end)
        q_reqs[rid].body = q_str_new(buf + hdr_end, (int)(len - hdr_end));
    else
        q_reqs[rid].body = q_str_new("", 0);
    free(buf);
    return rid;
}

static const char *http_status_text(int status) {
    if (status == 200) return "OK";
    if (status == 201) return "Created";
    if (status == 204) return "No Content";
    if (status == 400) return "Bad Request";
    if (status == 401) return "Unauthorized";
    if (status == 403) return "Forbidden";
    if (status == 404) return "Not Found";
    if (status == 405) return "Method Not Allowed";
    if (status == 500) return "Internal Server Error";
    return "OK";
}

static int q_http_send_status(int rid, int status, int ctype_id, int body_id) {
    if (rid < 0 || rid >= MAX_REQS || !q_reqs[rid].open) return -1;
    q_sock_t fd = q_reqs[rid].fd;
    const char *ct = q_cstr(ctype_id);
    const char *body = q_cstr(body_id);
    int blen = q_slen(body_id);
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
        status, http_status_text(status), ct, blen);
    size_t sent = 0;
    while (sent < (size_t)hlen) {
#ifdef _WIN32
        int n = send(fd, hdr + sent, (int)((size_t)hlen - sent), 0);
#else
        ssize_t n = send(fd, hdr + sent, (size_t)hlen - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
    sent = 0;
    while (sent < (size_t)blen) {
#ifdef _WIN32
        int n = send(fd, body + sent, (int)((size_t)blen - sent), 0);
#else
        ssize_t n = send(fd, body + sent, (size_t)blen - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
    q_close_sock(fd);
    q_reqs[rid].open = 0;
    return blen;
}


/* ===== PURE-C MATH (NO -lm) ===== */
static float q_fsin(float x) {
    const float PI = 3.14159265358979323846f;
    const float TWO_PI = 6.28318530717958647692f;
    int k = (int)(x / TWO_PI);
    x -= (float)k * TWO_PI;
    if (x > PI) x -= TWO_PI;
    if (x < -PI) x += TWO_PI;
    if (x > PI * 0.5f) x = PI - x;
    if (x < -PI * 0.5f) x = -PI - x;
    float x2 = x * x;
    return x * (1.0f - x2 * (0.16666667f - x2 * (0.008333331f - x2 * 0.000198409f)));
}

static float q_fcos(float x) {
    return q_fsin(x + 1.5707963267948966f);
}

static float q_fatan_unit(float z) {
    float z2 = z * z;
    return z * (0.9998660f - z2 * (0.3302995f - z2 * (0.1801410f - z2 * (0.0851330f - z2 * 0.0208351f))));
}

static float q_fatan2(float y, float x) {
    const float PI = 3.14159265358979323846f;
    const float HALF_PI = 1.5707963267948966f;
    if (x == 0.0f) {
        if (y > 0.0f) return HALF_PI;
        if (y < 0.0f) return -HALF_PI;
        return 0.0f;
    }
    float ay = y < 0.0f ? -y : y;
    float ax = x < 0.0f ? -x : x;
    float a;
    if (ay <= ax) a = q_fatan_unit(ay / ax);
    else a = HALF_PI - q_fatan_unit(ax / ay);
    if (x < 0.0f) a = PI - a;
    return (y < 0.0f) ? -a : a;
}

static float q_fln(float x) {
    if (x <= 0.0f) return 0.0f;
    int e = 0;
    while (x >= 2.0f) { x *= 0.5f; e++; }
    while (x < 1.0f) { x *= 2.0f; e--; }
    float y = (x - 1.0f) / (x + 1.0f);
    float y2 = y * y;
    float sum = y * (2.0f + y2 * (0.66666667f + y2 * (0.4f + y2 * (0.2857143f + y2 * 0.2222222f))));
    return sum + (float)e * 0.6931471805599453f;
}

static float q_fexp(float x) {
    if (x > 88.0f) x = 88.0f;
    if (x < -88.0f) return 0.0f;
    const float INV_LN2 = 1.4426950408889634f;
    const float LN2 = 0.6931471805599453f;
    int k = (int)(x * INV_LN2 + (x >= 0.0f ? 0.5f : -0.5f));
    float r = x - (float)k * LN2;
    float p = 1.0f + r * (1.0f + r * (0.5f + r * (0.16666667f + r * (0.04166667f + r * 0.00833333f))));
    if (k >= 0) { while (k-- > 0) p *= 2.0f; }
    else { while (k++ < 0) p *= 0.5f; }
    return p;
}

static float q_fpow(float base, float ex) {
    if (ex == 0.0f) return 1.0f;
    int ie = (int)ex;
    if ((float)ie == ex && ie >= -64 && ie <= 64) {
        float res = 1.0f, b = base;
        int n = ie < 0 ? -ie : ie;
        while (n > 0) {
            if (n & 1) res *= b;
            b *= b;
            n >>= 1;
        }
        return ie < 0 ? (res == 0.0f ? 0.0f : 1.0f / res) : res;
    }
    if (base <= 0.0f) return 0.0f;
    return q_fexp(ex * q_fln(base));
}

static int q_ffloor(float x) { int i = (int)x; return (x < (float)i) ? i - 1 : i; }
static int q_fceil(float x)  { int i = (int)x; return (x > (float)i) ? i + 1 : i; }
static int q_fround(float x) { return (int)(x >= 0.0f ? x + 0.5f : x - 0.5f); }

/* ===== EXTRA STRINGS, ARRAYS & FILESYSTEM ===== */
static int q_str_substr(int sid, int start, int length) {
    const char *s = q_cstr(sid);
    int n = (int)strlen(s);
    if (start < 0) start = 0;
    if (start >= n || length <= 0) return q_str_new("", 0);
    if (start + length > n) length = n - start;
    return q_str_new(s + start, length);
}

static int q_str_index_of(int sid, int subid) {
    const char *s = q_cstr(sid), *sub = q_cstr(subid);
    if (!sub[0]) return 0;
    const char *p = strstr(s, sub);
    return p ? (int)(p - s) : -1;
}

static int q_str_trim(int sid) {
    const char *s = q_cstr(sid);
    int n = (int)strlen(s), a = 0, b = n;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
    return q_str_new(s + a, b - a);
}

static int q_str_case(int sid, int up) {
    const char *s = q_cstr(sid);
    int n = (int)strlen(s);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { perror("malloc"); exit(1); }
    for (int i = 0; i < n; i++)
        buf[i] = (char)(up ? toupper((unsigned char)s[i]) : tolower((unsigned char)s[i]));
    buf[n] = '\0';
    int r = q_str_new(buf, n);
    free(buf);
    return r;
}

static int q_str_join(int aid, int sepid) {
    if (aid < 0 || aid >= q_acount) return q_str_new("", 0);
    QArray *a = &q_arrays[aid];
    const char *sep = q_cstr(sepid);
    int seplen = (int)strlen(sep);
    int total = 0;
    for (int i = 0; i < a->len; i++) {
        total += (int)strlen(q_cstr(a->data[i]));
        if (i + 1 < a->len) total += seplen;
    }
    char *buf = malloc((size_t)total + 1);
    if (!buf) { perror("malloc"); exit(1); }
    int pos = 0;
    for (int i = 0; i < a->len; i++) {
        const char *p = q_cstr(a->data[i]);
        int pl = (int)strlen(p);
        memcpy(buf + pos, p, (size_t)pl); pos += pl;
        if (i + 1 < a->len && seplen > 0) { memcpy(buf + pos, sep, (size_t)seplen); pos += seplen; }
    }
    buf[pos] = '\0';
    int r = q_str_new(buf, pos);
    free(buf);
    return r;
}

static int q_arr_pop(int id) {
    if (id < 0 || id >= q_acount || q_arrays[id].len <= 0) return 0;
    return q_arrays[id].data[--q_arrays[id].len];
}

static int q_arr_slice(int id, int start, int end) {
    int out_id = q_arr_new(0);
    if (id < 0 || id >= q_acount) return out_id;
    QArray *a = &q_arrays[id];
    if (start < 0) start = 0;
    if (end > a->len) end = a->len;
    for (int i = start; i < end; i++) q_arr_push(out_id, a->data[i]);
    return out_id;
}

static int q_cmp_int(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}
static int q_cmp_float(const void *a, const void *b) {
    float x = q_bits2f(*(const int *)a), y = q_bits2f(*(const int *)b);
    return (x > y) - (x < y);
}
static int q_cmp_str(const void *a, const void *b) {
    return strcmp(q_cstr(*(const int *)a), q_cstr(*(const int *)b));
}

static int q_arr_sort(int id, int mode) {
    if (id < 0 || id >= q_acount) return id;
    QArray *a = &q_arrays[id];
    if (a->len > 1) {
        if (mode == 0) qsort(a->data, (size_t)a->len, sizeof(int), q_cmp_int);
        else if (mode == 1) qsort(a->data, (size_t)a->len, sizeof(int), q_cmp_float);
        else qsort(a->data, (size_t)a->len, sizeof(int), q_cmp_str);
    }
    return id;
}

static int q_fs_list_dir(int path_id) {
    int aid = q_arr_new(0);
    const char *path = q_cstr(path_id);
    if (!path[0]) path = ".";
#ifdef _WIN32
    char pat[1024];
    snprintf(pat, sizeof(pat), "%s\\*", path);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0)
                q_arr_push(aid, q_str_new(fd.cFileName, (int)strlen(fd.cFileName)));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *dp = opendir(path);
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0)
                q_arr_push(aid, q_str_new(de->d_name, (int)strlen(de->d_name)));
        }
        closedir(dp);
    }
#endif
    return aid;
}

static int q_fs_mkdir(int path_id) {
    const char *p = q_cstr(path_id);
#ifdef _WIN32
    return CreateDirectoryA(p, NULL) ? 1 : 0;
#else
    return mkdir(p, 0755) == 0 ? 1 : 0;
#endif
}

static int q_fs_rm(int path_id) {
    const char *p = q_cstr(path_id);
#ifdef _WIN32
    if (DeleteFileA(p)) return 1;
    if (RemoveDirectoryA(p)) return 1;
    return 0;
#else
    return remove(p) == 0 ? 1 : 0;
#endif
}

static int q_fs_is_dir(int path_id) {
    const char *p = q_cstr(path_id);
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(p);
    return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
#else
    struct stat st;
    return (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
#endif
}

static void q_out_struct_val(int sid, int aid);


/* ===== 2D GRAPHICS, WINDOW (WIN32 GDI/DIB) & APP_WINDOW ===== */
static uint32_t *q_win_fb = NULL;
static int q_win_w = 0, q_win_h = 0;
static uint32_t q_win_col = 0xFFFFFFu;
static int q_win_is_open = 0;
static unsigned char q_keys[256];
static int q_mx = 0, q_my = 0, q_mdown = 0;

/* Compact 5x7 ASCII bitmap font (chars 32..95, 5 column bytes each) */
static const unsigned char q_font5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* ' ' */ {0x00,0x00,0x5F,0x00,0x00}, /* '!' */
    {0x00,0x07,0x00,0x07,0x00}, /* '"' */ {0x14,0x7F,0x14,0x7F,0x14}, /* '#' */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* '$' */ {0x23,0x13,0x08,0x64,0x62}, /* '%' */
    {0x36,0x49,0x55,0x22,0x50}, /* '&' */ {0x00,0x05,0x03,0x00,0x00}, /* '\'' */
    {0x00,0x1C,0x22,0x41,0x00}, /* '(' */ {0x00,0x41,0x22,0x1C,0x00}, /* ')' */
    {0x14,0x08,0x3E,0x08,0x14}, /* '*' */ {0x08,0x08,0x3E,0x08,0x08}, /* '+' */
    {0x00,0x50,0x30,0x00,0x00}, /* ',' */ {0x08,0x08,0x08,0x08,0x08}, /* '-' */
    {0x00,0x60,0x60,0x00,0x00}, /* '.' */ {0x20,0x10,0x08,0x04,0x02}, /* '/' */
    {0x3E,0x51,0x49,0x45,0x3E}, /* '0' */ {0x00,0x42,0x7F,0x40,0x00}, /* '1' */
    {0x42,0x61,0x51,0x49,0x46}, /* '2' */ {0x21,0x41,0x45,0x4B,0x31}, /* '3' */
    {0x18,0x14,0x12,0x7F,0x10}, /* '4' */ {0x27,0x45,0x45,0x45,0x39}, /* '5' */
    {0x3C,0x4A,0x49,0x49,0x30}, /* '6' */ {0x01,0x71,0x09,0x05,0x03}, /* '7' */
    {0x36,0x49,0x49,0x49,0x36}, /* '8' */ {0x06,0x49,0x49,0x29,0x1E}, /* '9' */
    {0x00,0x36,0x36,0x00,0x00}, /* ':' */ {0x00,0x56,0x36,0x00,0x00}, /* ';' */
    {0x08,0x14,0x22,0x41,0x00}, /* '<' */ {0x14,0x14,0x14,0x14,0x14}, /* '=' */
    {0x00,0x41,0x22,0x14,0x08}, /* '>' */ {0x02,0x01,0x51,0x09,0x06}, /* '?' */
    {0x32,0x49,0x79,0x41,0x3E}, /* '@' */ {0x7E,0x11,0x11,0x11,0x7E}, /* 'A' */
    {0x7F,0x49,0x49,0x49,0x36}, /* 'B' */ {0x3E,0x41,0x41,0x41,0x22}, /* 'C' */
    {0x7F,0x41,0x41,0x22,0x1C}, /* 'D' */ {0x7F,0x49,0x49,0x49,0x41}, /* 'E' */
    {0x7F,0x09,0x09,0x09,0x01}, /* 'F' */ {0x3E,0x41,0x49,0x49,0x7A}, /* 'G' */
    {0x7F,0x08,0x08,0x08,0x7F}, /* 'H' */ {0x00,0x41,0x7F,0x41,0x00}, /* 'I' */
    {0x20,0x40,0x41,0x3F,0x01}, /* 'J' */ {0x7F,0x08,0x14,0x22,0x41}, /* 'K' */
    {0x7F,0x40,0x40,0x40,0x40}, /* 'L' */ {0x7F,0x02,0x0C,0x02,0x7F}, /* 'M' */
    {0x7F,0x04,0x08,0x10,0x7F}, /* 'N' */ {0x3E,0x41,0x41,0x41,0x3E}, /* 'O' */
    {0x7F,0x09,0x09,0x09,0x06}, /* 'P' */ {0x3E,0x41,0x51,0x21,0x5E}, /* 'Q' */
    {0x7F,0x09,0x19,0x29,0x46}, /* 'R' */ {0x46,0x49,0x49,0x49,0x31}, /* 'S' */
    {0x01,0x01,0x7F,0x01,0x01}, /* 'T' */ {0x3F,0x40,0x40,0x40,0x3F}, /* 'U' */
    {0x1F,0x20,0x40,0x20,0x1F}, /* 'V' */ {0x3F,0x40,0x38,0x40,0x3F}, /* 'W' */
    {0x63,0x14,0x08,0x14,0x63}, /* 'X' */ {0x07,0x08,0x70,0x08,0x07}, /* 'Y' */
    {0x61,0x51,0x49,0x45,0x43}, /* 'Z' */ {0x00,0x7F,0x41,0x41,0x00}, /* '[' */
    {0x02,0x04,0x08,0x10,0x20}, /* '\' */ {0x00,0x41,0x41,0x7F,0x00}, /* ']' */
    {0x04,0x02,0x01,0x02,0x04}, /* '^' */ {0x40,0x40,0x40,0x40,0x40}  /* '_' */
};

#ifdef _WIN32
static HWND q_hwnd = NULL;
static int q_win_reg = 0;

static void q_win_blit(HDC hdc) {
    if (!q_win_fb || q_win_w <= 0 || q_win_h <= 0) return;
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = q_win_w;
    bmi.bmiHeader.biHeight = -q_win_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(hdc, 0, 0, q_win_w, q_win_h, 0, 0, q_win_w, q_win_h,
                  q_win_fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
}

static LRESULT CALLBACK q_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            q_win_is_open = 0;
            PostQuitMessage(0);
            return 0;
        case WM_KEYDOWN:
            if (wp < 256) q_keys[wp] = 1;
            if (wp == VK_ESCAPE) { q_win_is_open = 0; DestroyWindow(hwnd); }
            return 0;
        case WM_KEYUP:
            if (wp < 256) q_keys[wp] = 0;
            return 0;
        case WM_MOUSEMOVE:
            q_mx = (int)(short)LOWORD(lp);
            q_my = (int)(short)HIWORD(lp);
            return 0;
        case WM_LBUTTONDOWN: q_mdown = 1; return 0;
        case WM_LBUTTONUP:   q_mdown = 0; return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            q_win_blit(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcA(hwnd, msg, wp, lp);
    }
}
#endif

static int q_win_open(int w, int h, int title_id) {
    if (w < 16) w = 16;
    if (w > 2560) w = 2560;
    if (h < 16) h = 16;
    if (h > 1440) h = 1440;
    free(q_win_fb);
    q_win_fb = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!q_win_fb) { perror("calloc"); exit(1); }
    q_win_w = w; q_win_h = h;
    memset(q_keys, 0, sizeof(q_keys));
    q_mx = 0; q_my = 0; q_mdown = 0;
    q_win_is_open = 1;
#ifdef _WIN32
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (!q_win_reg) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = q_wnd_proc;
        wc.hInstance = hi;
        wc.lpszClassName = "QotroWinClass";
        wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        RegisterClassA(&wc);
        q_win_reg = 1;
    }
    if (q_hwnd) { DestroyWindow(q_hwnd); q_hwnd = NULL; }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, w, h };
    AdjustWindowRect(&rc, style, FALSE);
    q_hwnd = CreateWindowExA(0, "QotroWinClass", q_cstr(title_id), style,
                             CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top,
                             NULL, NULL, hi, NULL);
    if (q_hwnd) { ShowWindow(q_hwnd, SW_SHOW); UpdateWindow(q_hwnd); }
#else
    (void)title_id;
#endif
    return 1;
}

static int q_win_poll(void) {
#ifdef _WIN32
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) q_win_is_open = 0;
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
#endif
    return q_win_is_open;
}

static void q_win_put(int x, int y, uint32_t col) {
    if (!q_win_fb || x < 0 || y < 0 || x >= q_win_w || y >= q_win_h) return;
    q_win_fb[y * q_win_w + x] = col & 0xFFFFFFu;
}

static void q_win_clear(uint32_t col) {
    if (!q_win_fb) return;
    uint32_t c = col & 0xFFFFFFu;
    int total = q_win_w * q_win_h;
    for (int i = 0; i < total; i++) q_win_fb[i] = c;
}

static void q_win_rect(int x, int y, int w, int h) {
    if (!q_win_fb || w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > q_win_w ? q_win_w : x + w;
    int y1 = y + h > q_win_h ? q_win_h : y + h;
    uint32_t c = q_win_col & 0xFFFFFFu;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = q_win_fb + py * q_win_w;
        for (int px = x0; px < x1; px++) row[px] = c;
    }
}

static void q_win_circle(int cx, int cy, int r) {
    if (!q_win_fb || r <= 0) return;
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) q_win_put(cx + dx, cy + dy, q_win_col);
        }
    }
}

static void q_win_line(int x0, int y0, int x1, int y1) {
    if (!q_win_fb) return;
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        q_win_put(x0, y0, q_win_col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void q_win_text(int x, int y, int str_id, int scale) {
    if (!q_win_fb) return;
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;
    const char *s = q_cstr(str_id);
    int cx = x;
    for (; *s; s++) {
        int ch = (unsigned char)*s;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 32 || ch > 95) ch = '?';
        const unsigned char *glyph = q_font5x7[ch - 32];
        for (int col = 0; col < 5; col++) {
            unsigned char bits = glyph[col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1u << row)) q_win_rect(cx + col * scale, y + row * scale, scale, scale);
            }
        }
        cx += 6 * scale;
    }
}

static void q_win_present(void) {
#ifdef _WIN32
    if (q_hwnd) {
        HDC hdc = GetDC(q_hwnd);
        if (hdc) { q_win_blit(hdc); ReleaseDC(q_hwnd, hdc); }
    }
#endif
}

static int q_win_save_bmp(int path_id) {
    if (!q_win_fb || q_win_w <= 0 || q_win_h <= 0) return 0;
    FILE *f = fopen(q_cstr(path_id), "wb");
    if (!f) return 0;
    int row_stride = (q_win_w * 3 + 3) & ~3;
    int img_size = row_stride * q_win_h;
    int file_size = 54 + img_size;
    unsigned char hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (unsigned char)(file_size & 255);
    hdr[3] = (unsigned char)((file_size >> 8) & 255);
    hdr[4] = (unsigned char)((file_size >> 16) & 255);
    hdr[5] = (unsigned char)((file_size >> 24) & 255);
    hdr[10] = 54; hdr[14] = 40;
    hdr[18] = (unsigned char)(q_win_w & 255); hdr[19] = (unsigned char)((q_win_w >> 8) & 255);
    hdr[22] = (unsigned char)(q_win_h & 255); hdr[23] = (unsigned char)((q_win_h >> 8) & 255);
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    unsigned char *row = calloc((size_t)row_stride, 1);
    if (!row) { fclose(f); return 0; }
    for (int y = q_win_h - 1; y >= 0; y--) {
        uint32_t *src_row = q_win_fb + y * q_win_w;
        for (int x = 0; x < q_win_w; x++) {
            uint32_t c = src_row[x];
            row[x * 3 + 0] = (unsigned char)(c & 0xFFu);
            row[x * 3 + 1] = (unsigned char)((c >> 8) & 0xFFu);
            row[x * 3 + 2] = (unsigned char)((c >> 16) & 0xFFu);
        }
        fwrite(row, 1, (size_t)row_stride, f);
    }
    free(row);
    fclose(f);
    return 1;
}

static int q_key_down(int name_id) {
    const char *k = q_cstr(name_id);
    int vk = 0;
    if (!k[0]) return 0;
    if (k[1] == '\0') {
        int ch = toupper((unsigned char)k[0]);
        vk = ch;
    } else if (!strcmp(k, "up")) vk = 0x26;
    else if (!strcmp(k, "down")) vk = 0x28;
    else if (!strcmp(k, "left")) vk = 0x25;
    else if (!strcmp(k, "right")) vk = 0x27;
    else if (!strcmp(k, "space")) vk = 0x20;
    else if (!strcmp(k, "enter")) vk = 0x0D;
    else if (!strcmp(k, "esc")) vk = 0x1B;
    else if (!strcmp(k, "shift")) vk = 0x10;
    else if (!strcmp(k, "ctrl")) vk = 0x11;
    if (vk <= 0 || vk >= 256) return 0;
#ifdef _WIN32
    if (GetAsyncKeyState(vk) & 0x8000) return 1;
#endif
    return q_keys[vk] ? 1 : 0;
}

static int q_app_window(int url_id, int w, int h) {
    const char *url = q_cstr(url_id);
    if (w < 200) w = 960;
    if (h < 200) h = 640;
    char cmd[1024];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd),
             "start \"\" msedge --app=\"%s\" --window-size=%d,%d 2>nul || start \"\" chrome --app=\"%s\" --window-size=%d,%d 2>nul || start \"\" \"%s\"",
             url, w, h, url, w, h, url);
    return system(cmd) == 0 ? 1 : 0;
#else
    snprintf(cmd, sizeof(cmd),
             "(termux-open-url \"%s\" || xdg-open \"%s\") >/dev/null 2>&1 &",
             url, url);
    return system(cmd) == 0 ? 1 : 0;
#endif
}


/* ===== PERSISTENT KV DATABASE (QKV1) ===== */
#define MAX_KVS 64
typedef struct {
    char path[512];
    int map_id;
    int active;
} QKV;
static QKV q_kvs[MAX_KVS];
static int q_kvcount = 0;

static void q_kv_flush(int id) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return;
    int mid = q_kvs[id].map_id;
    if (mid < 0 || mid >= q_mcount) return;
    FILE *f = fopen(q_kvs[id].path, "wb");
    if (!f) return;
    fwrite("QKV1", 1, 4, f);
    QMap *m = &q_maps[mid];
    uint32_t cnt = (uint32_t)m->len;
    fwrite(&cnt, 4, 1, f);
    for (int i = 0; i < m->len; i++) {
        const char *k = q_cstr(m->entries[i].key);
        const char *v = q_cstr(m->entries[i].val);
        uint32_t kl = (uint32_t)strlen(k), vl = (uint32_t)strlen(v);
        fwrite(&kl, 4, 1, f); fwrite(k, 1, kl, f);
        fwrite(&vl, 4, 1, f); fwrite(v, 1, vl, f);
    }
    fclose(f);
}

static int q_kv_open(int path_id) {
    if (q_kvcount >= MAX_KVS) return -1;
    const char *p = q_cstr(path_id);
    int id = q_kvcount++;
    snprintf(q_kvs[id].path, sizeof(q_kvs[id].path), "%s", p);
    q_kvs[id].map_id = q_map_new();
    q_kvs[id].active = 1;
    FILE *f = fopen(p, "rb");
    if (f) {
        char magic[4];
        uint32_t cnt = 0;
        if (fread(magic, 1, 4, f) == 4 && memcmp(magic, "QKV1", 4) == 0 && fread(&cnt, 4, 1, f) == 1) {
            for (uint32_t i = 0; i < cnt && i < 65536; i++) {
                uint32_t kl = 0, vl = 0;
                if (fread(&kl, 4, 1, f) != 1 || kl > 1048576) break;
                char *kb = malloc((size_t)kl + 1);
                if (!kb || fread(kb, 1, kl, f) != kl) { free(kb); break; }
                kb[kl] = '\0';
                if (fread(&vl, 4, 1, f) != 1 || vl > 16777216) { free(kb); break; }
                char *vb = malloc((size_t)vl + 1);
                if (!vb || fread(vb, 1, vl, f) != vl) { free(kb); free(vb); break; }
                vb[vl] = '\0';
                q_map_set(q_kvs[id].map_id, q_str_new(kb, (int)kl), q_str_new(vb, (int)vl));
                free(kb); free(vb);
            }
        }
        fclose(f);
    }
    return id;
}

static int q_kv_set(int id, int kid, int vid) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return 0;
    q_map_set(q_kvs[id].map_id, kid, vid);
    q_kv_flush(id);
    return 1;
}

static int q_kv_get(int id, int kid) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return q_str_new("", 0);
    return q_map_get(q_kvs[id].map_id, kid);
}

static int q_kv_has(int id, int kid) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return 0;
    return q_map_has(q_kvs[id].map_id, kid);
}

static int q_kv_del(int id, int kid) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return 0;
    int r = q_map_del(q_kvs[id].map_id, kid);
    if (r) q_kv_flush(id);
    return r;
}

static int q_kv_keys(int id) {
    if (id < 0 || id >= q_kvcount || !q_kvs[id].active) return q_arr_new(0);
    return q_map_keys(q_kvs[id].map_id);
}

/* ===== BINARY FILE I/O ===== */
static int q_read_bytes(int path_id) {
    int aid = q_arr_new(0);
    FILE *f = fopen(q_cstr(path_id), "rb");
    if (!f) return aid;
    unsigned char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n; i++) q_arr_push(aid, (int)buf[i]);
    }
    fclose(f);
    return aid;
}

static int q_write_bytes(int path_id, int aid) {
    if (aid < 0 || aid >= q_acount) return 0;
    FILE *f = fopen(q_cstr(path_id), "wb");
    if (!f) return 0;
    QArray *a = &q_arrays[aid];
    unsigned char buf[4096];
    int i = 0;
    while (i < a->len) {
        int chunk = a->len - i;
        if (chunk > 4096) chunk = 4096;
        for (int k = 0; k < chunk; k++) buf[k] = (unsigned char)(a->data[i + k] & 255);
        fwrite(buf, 1, (size_t)chunk, f);
        i += chunk;
    }
    fclose(f);
    return 1;
}

/* ===== ASYNC BACKGROUND TASKS (OS THREADS) ===== */
#define MAX_TASKS 64
typedef struct {
    char cmd[1024];
    char *output;
    int out_len;
    volatile int done;
    int active;
#ifdef _WIN32
    HANDLE th;
#else
    pthread_t th;
#endif
} QTask;
static QTask q_tasks[MAX_TASKS];
static int q_tcount = 0;

static void q_task_exec_body(QTask *t) {
    FILE *p = popen(t->cmd, "r");
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (p && buf) {
        size_t n;
        while ((n = fread(buf + len, 1, cap - len - 1, p)) > 0) {
            len += n;
            if (cap - len - 1 < 1024) {
                cap *= 2;
                char *nb = realloc(buf, cap);
                if (!nb) break;
                buf = nb;
            }
        }
        pclose(p);
    }
    if (buf) {
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) len--;
        buf[len] = '\0';
    }
    t->output = buf;
    t->out_len = (int)len;
    t->done = 1;
}

#ifdef _WIN32
static DWORD WINAPI q_task_win_entry(LPVOID arg) {
    q_task_exec_body((QTask *)arg);
    return 0;
}
#else
static void *q_task_posix_entry(void *arg) {
    q_task_exec_body((QTask *)arg);
    return NULL;
}
#endif

static int q_spawn_task(int cmd_id) {
    if (q_tcount >= MAX_TASKS) return -1;
    int id = q_tcount++;
    QTask *t = &q_tasks[id];
    memset(t, 0, sizeof(*t));
    snprintf(t->cmd, sizeof(t->cmd), "%s", q_cstr(cmd_id));
    t->done = 0;
    t->active = 1;
#ifdef _WIN32
    t->th = CreateThread(NULL, 0, q_task_win_entry, t, 0, NULL);
    if (!t->th) { t->active = 0; t->done = 1; return -1; }
#else
    if (pthread_create(&t->th, NULL, q_task_posix_entry, t) != 0) { t->active = 0; t->done = 1; return -1; }
#endif
    return id;
}

static int q_task_done(int id) {
    if (id < 0 || id >= q_tcount) return 1;
    return q_tasks[id].done ? 1 : 0;
}

static int q_task_wait(int id) {
    if (id < 0 || id >= q_tcount) return q_str_new("", 0);
    QTask *t = &q_tasks[id];
    if (t->active) {
#ifdef _WIN32
        WaitForSingleObject(t->th, INFINITE);
        CloseHandle(t->th);
#else
        pthread_join(t->th, NULL);
#endif
        t->active = 0;
    }
    int sid = t->output ? q_str_new(t->output, t->out_len) : q_str_new("", 0);
    free(t->output);
    t->output = NULL;
    t->out_len = 0;
    return sid;
}

static int q_builtin(int id, int a, int b, int c, int d) {
    switch (id) {
        case BI_IN: { int v = 0; if (scanf("%d", &v) != 1) return 0; return v; }
        case BI_ARR: return q_arr_new(a);
        case BI_LEN: return (a >= 0 && a < q_acount) ? q_arrays[a].len : 0;
        case BI_PUSH: return q_arr_push(a, b);
        case BI_TIME_MS: return (int)(raw_time_ms() - q_start_ms);
        case BI_SLEEP: {
            if (a > 0) {
#ifdef _WIN32
                Sleep((DWORD)a);
#else
                struct timespec ts = { a / 1000, (long)(a % 1000) * 1000000L };
                nanosleep(&ts, NULL);
#endif
            }
            return 0;
        }
        case BI_RAND: {
            if (!q_rng_init) { srand((unsigned int)(time(NULL) ^ raw_time_ms())); q_rng_init = 1; }
            if (b < a) { int t = a; a = b; b = t; }
            if (a == b) return a;
            return a + (rand() % (b - a + 1));
        }
        case BI_ABS: return a < 0 ? -a : a;
        case BI_MIN: return a < b ? a : b;
        case BI_MAX: return a > b ? a : b;
        case BI_CLAMP: return a < b ? b : (a > c ? c : a);
        case BI_SQRT: return q_isqrt(a);
        case BI_OUTS: printf("%s\n", q_cstr(a)); return 0;
        case BI_CAT: return q_str_cat(a, b);
        case BI_STR: { char buf[32]; int n = snprintf(buf, sizeof(buf), "%d", a); return q_str_new(buf, n); }
        case BI_NUM: return atoi(q_cstr(a));
        case BI_SLEN: return q_slen(a);
        case BI_CONTAINS: return strstr(q_cstr(a), q_cstr(b)) != NULL ? 1 : 0;
        case BI_REPLACE: return q_str_replace(a, b, c);
        case BI_SPLIT: return q_str_split(a, b);
        case BI_READ_FILE: return q_read_file(a);
        case BI_WRITE_FILE: return q_write_file(a, b);
        case BI_FILE_EXISTS: { FILE *f = fopen(q_cstr(a), "rb"); if (f) { fclose(f); return 1; } return 0; }
        case BI_JSON_GET: return q_json_get(a, b);
        case BI_JSON_NUM: return atoi(q_cstr(q_json_get(a, b)));
        case BI_HTTP_GET: return q_http_get(a);
        case BI_HTTP_POST: return q_http_post(a, b);
        case BI_EXEC: return q_exec(a);
        case BI_STREQ: return strcmp(q_cstr(a), q_cstr(b)) == 0 ? 1 : 0;
        case BI_JSON_ESC: return q_json_esc(a);
        case BI_HTTP_LISTEN: return q_http_listen(a);
        case BI_HTTP_ACCEPT: return q_http_accept(a);
        case BI_HTTP_METHOD: return (a >= 0 && a < MAX_REQS) ? q_reqs[a].method : q_str_new("", 0);
        case BI_HTTP_PATH: return (a >= 0 && a < MAX_REQS) ? q_reqs[a].path : q_str_new("", 0);
        case BI_HTTP_BODY: return (a >= 0 && a < MAX_REQS) ? q_reqs[a].body : q_str_new("", 0);
        case BI_HTTP_SEND: return q_http_send_status(a, 200, b, c);
        case BI_HTTP_SEND_STATUS: return q_http_send_status(a, b, c, d);
        case BI_MAP: return q_map_new();
        case BI_MSET: return q_map_set(a, b, c);
        case BI_MGET: return q_map_get(a, b);
        case BI_MHAS: return q_map_has(a, b);
        case BI_MDEL: return q_map_del(a, b);
        case BI_MLEN: return (a >= 0 && a < q_mcount) ? q_maps[a].len : 0;
        case BI_MKEYS: return q_map_keys(a);
        case BI_MEM_MARK: return q_mem_mark();
        case BI_MEM_RESET: return q_mem_reset(a);
        case BI_ARGS: {
            int aid = q_arr_new(0);
            for (int k = 0; k < g_script_argc; k++)
                q_arr_push(aid, q_str_new(g_script_argv[k], (int)strlen(g_script_argv[k])));
            return aid;
        }
        case BI_ENV: {
            const char *v = getenv(q_cstr(a));
            return q_str_new(v ? v : "", v ? (int)strlen(v) : 0);
        }
        case BI_INT_CAT: { char buf[32]; int n = snprintf(buf, sizeof(buf), "%d", a); return q_str_cat(q_str_new(buf, n), b); }
        case BI_OUT_ARRI: {
            printf("[");
            if (a >= 0 && a < q_acount) {
                for (int k = 0; k < q_arrays[a].len; k++) printf("%s%d", k ? ", " : "", q_arrays[a].data[k]);
            }
            printf("]\n"); return 0;
        }
        case BI_OUT_ARRS: {
            printf("[");
            if (a >= 0 && a < q_acount) {
                for (int k = 0; k < q_arrays[a].len; k++) printf("%s\"%s\"", k ? ", " : "", q_cstr(q_arrays[a].data[k]));
            }
            printf("]\n"); return 0;
        }
        case BI_OUT_MAP: {
            printf("{");
            if (a >= 0 && a < q_mcount) {
                QMap *m = &q_maps[a];
                for (int k = 0; k < m->len; k++)
                    printf("%s\"%s\": \"%s\"", k ? ", " : "", q_cstr(m->entries[k].key), q_cstr(m->entries[k].val));
            }
            printf("}\n"); return 0;
        }
        case BI_I2F: return q_f2bits((float)a);
        case BI_F2I: return (int)q_bits2f(a);
        case BI_FOP: return q_fop(a, b, c);
        case BI_FNEG: return q_f2bits(-q_bits2f(a));
        case BI_FSTR: { char buf[48]; int n = snprintf(buf, sizeof(buf), "%.6g", (double)q_bits2f(a)); return q_str_new(buf, n); }
        case BI_FNUM: return q_f2bits(strtof(q_cstr(a), NULL));
        case BI_FOUT: printf("%.6g\n", (double)q_bits2f(a)); return 0;
        case BI_FCAT: { char buf[48]; int n = snprintf(buf, sizeof(buf), "%.6g", (double)q_bits2f(a)); return q_str_cat(q_str_new(buf, n), b); }
        case BI_OUT_ARRF: {
            printf("[");
            if (a >= 0 && a < q_acount) {
                for (int k = 0; k < q_arrays[a].len; k++) printf("%s%.6g", k ? ", " : "", (double)q_bits2f(q_arrays[a].data[k]));
            }
            printf("]\n"); return 0;
        }
        case BI_FSQRT: return q_f2bits(q_fsqrt(q_bits2f(a)));
        case BI_FABS: { float fa = q_bits2f(a); return q_f2bits(fa < 0.0f ? -fa : fa); }
        case BI_FMIN: { float fa = q_bits2f(a), fb = q_bits2f(b); return q_f2bits(fa < fb ? fa : fb); }
        case BI_FMAX: { float fa = q_bits2f(a), fb = q_bits2f(b); return q_f2bits(fa > fb ? fa : fb); }
        case BI_FCLAMP: { float fa = q_bits2f(a), fb = q_bits2f(b), fc = q_bits2f(c); return q_f2bits(fa < fb ? fb : (fa > fc ? fc : fa)); }
        case BI_JSON_FLOAT: return q_f2bits(strtof(q_cstr(q_json_get(a, b)), NULL));
        case BI_MES: {
            float fa = q_bits2f(a), fb = q_bits2f(b), ft = q_bits2f(c);
            return q_f2bits(fa + (fb - fa) * ft);
        }
        case BI_AMES: {
            float fa = q_bits2f(a), fb = q_bits2f(b), fx = q_bits2f(c);
            float denom = fb - fa;
            return q_f2bits(denom == 0.0f ? 0.0f : (fx - fa) / denom);
        }
        case BI_SIN: return q_f2bits(q_fsin(q_bits2f(a)));
        case BI_COS: return q_f2bits(q_fcos(q_bits2f(a)));
        case BI_ATAN2: return q_f2bits(q_fatan2(q_bits2f(a), q_bits2f(b)));
        case BI_POW: return q_f2bits(q_fpow(q_bits2f(a), q_bits2f(b)));
        case BI_FLOOR: return q_ffloor(q_bits2f(a));
        case BI_CEIL: return q_fceil(q_bits2f(a));
        case BI_ROUND: return q_fround(q_bits2f(a));
        case BI_SUBSTR: return q_str_substr(a, b, c);
        case BI_INDEX_OF: return q_str_index_of(a, b);
        case BI_TRIM: return q_str_trim(a);
        case BI_LOWER: return q_str_case(a, 0);
        case BI_UPPER: return q_str_case(a, 1);
        case BI_JOIN: return q_str_join(a, b);
        case BI_POP_ARR: return q_arr_pop(a);
        case BI_SLICE: return q_arr_slice(a, b, c);
        case BI_SORT_I: return q_arr_sort(a, 0);
        case BI_SORT_F: return q_arr_sort(a, 1);
        case BI_SORT_S: return q_arr_sort(a, 2);
        case BI_LIST_DIR: return q_fs_list_dir(a);
        case BI_MKDIR: return q_fs_mkdir(a);
        case BI_RM: return q_fs_rm(a);
        case BI_IS_DIR: return q_fs_is_dir(a);
        case BI_OUT_STRUCT: q_out_struct_val(b, a); return 0;
        case BI_RGB: return ((a & 255) << 16) | ((b & 255) << 8) | (c & 255);
        case BI_WIN_OPEN: return q_win_open(a, b, c);
        case BI_WIN_POLL: return q_win_poll();
        case BI_WIN_CLEAR: q_win_clear((uint32_t)a); return 0;
        case BI_WIN_COLOR: q_win_col = (uint32_t)a; return 0;
        case BI_WIN_PIXEL: q_win_put(a, b, q_win_col); return 0;
        case BI_WIN_RECT: q_win_rect(a, b, c, d); return 0;
        case BI_WIN_CIRCLE: q_win_circle(a, b, c); return 0;
        case BI_WIN_LINE: q_win_line(a, b, c, d); return 0;
        case BI_WIN_TEXT: q_win_text(a, b, c, d > 0 ? d : 2); return 0;
        case BI_WIN_PRESENT: q_win_present(); return 0;
        case BI_WIN_SAVE: return q_win_save_bmp(a);
        case BI_KEY_DOWN: return q_key_down(a);
        case BI_MOUSE_X: return q_mx;
        case BI_MOUSE_Y: return q_my;
        case BI_MOUSE_DOWN: return q_mdown;
        case BI_APP_WINDOW: return q_app_window(a, b, c);
        case BI_KV_OPEN: return q_kv_open(a);
        case BI_KV_SET: return q_kv_set(a, b, c);
        case BI_KV_GET: return q_kv_get(a, b);
        case BI_KV_HAS: return q_kv_has(a, b);
        case BI_KV_DEL: return q_kv_del(a, b);
        case BI_KV_KEYS: return q_kv_keys(a);
        case BI_READ_BYTES: return q_read_bytes(a);
        case BI_WRITE_BYTES: return q_write_bytes(a, b);
        case BI_SPAWN: return q_spawn_task(a);
        case BI_TASK_DONE: return q_task_done(a);
        case BI_TASK_WAIT: return q_task_wait(a);
        default: return 0;
    }
}

static int builtin_find(const char *s, int len) {
    struct { const char *name; int id; } tbl[] = {
        {"in", BI_IN}, {"arr", BI_ARR}, {"len", BI_LEN}, {"push", BI_PUSH},
        {"time_ms", BI_TIME_MS}, {"sleep", BI_SLEEP}, {"rand", BI_RAND},
        {"abs", BI_ABS}, {"min", BI_MIN}, {"max", BI_MAX},
        {"clamp", BI_CLAMP}, {"sqrt", BI_SQRT},
        {"outs", BI_OUTS}, {"cat", BI_CAT}, {"str", BI_STR}, {"num", BI_NUM}, {"slen", BI_SLEN},
        {"contains", BI_CONTAINS}, {"replace", BI_REPLACE}, {"split", BI_SPLIT},
        {"read_file", BI_READ_FILE}, {"write_file", BI_WRITE_FILE}, {"file_exists", BI_FILE_EXISTS},
        {"json_get", BI_JSON_GET}, {"json_num", BI_JSON_NUM},
        {"http_get", BI_HTTP_GET}, {"http_post", BI_HTTP_POST}, {"exec", BI_EXEC},
        {"json_esc", BI_JSON_ESC}, {"http_listen", BI_HTTP_LISTEN}, {"http_accept", BI_HTTP_ACCEPT},
        {"http_method", BI_HTTP_METHOD}, {"http_path", BI_HTTP_PATH}, {"http_body", BI_HTTP_BODY},
        {"http_send", BI_HTTP_SEND}, {"http_send_status", BI_HTTP_SEND_STATUS},
        {"map", BI_MAP}, {"mset", BI_MSET}, {"mget", BI_MGET}, {"mhas", BI_MHAS},
        {"mdel", BI_MDEL}, {"mlen", BI_MLEN}, {"mkeys", BI_MKEYS},
        {"mem_mark", BI_MEM_MARK}, {"mem_reset", BI_MEM_RESET},
        {"args", BI_ARGS}, {"env", BI_ENV},
        {"float", BI_I2F}, {"int", BI_F2I}, {"fnum", BI_FNUM}, {"json_float", BI_JSON_FLOAT},
        {"mes", BI_MES}, {"ames", BI_AMES},
        {"sin", BI_SIN}, {"cos", BI_COS}, {"atan2", BI_ATAN2}, {"pow", BI_POW},
        {"floor", BI_FLOOR}, {"ceil", BI_CEIL}, {"round", BI_ROUND},
        {"substr", BI_SUBSTR}, {"index_of", BI_INDEX_OF}, {"trim", BI_TRIM},
        {"lower", BI_LOWER}, {"upper", BI_UPPER}, {"join", BI_JOIN},
        {"pop", BI_POP_ARR}, {"slice", BI_SLICE}, {"sort", BI_SORT_I},
        {"list_dir", BI_LIST_DIR}, {"mkdir", BI_MKDIR}, {"rm", BI_RM}, {"is_dir", BI_IS_DIR},
        {"rgb", BI_RGB}, {"win_open", BI_WIN_OPEN}, {"win_poll", BI_WIN_POLL},
        {"win_clear", BI_WIN_CLEAR}, {"win_color", BI_WIN_COLOR}, {"win_pixel", BI_WIN_PIXEL},
        {"win_rect", BI_WIN_RECT}, {"win_circle", BI_WIN_CIRCLE}, {"win_line", BI_WIN_LINE},
        {"win_text", BI_WIN_TEXT}, {"win_present", BI_WIN_PRESENT}, {"win_save", BI_WIN_SAVE},
        {"key_down", BI_KEY_DOWN}, {"mouse_x", BI_MOUSE_X}, {"mouse_y", BI_MOUSE_Y},
        {"mouse_down", BI_MOUSE_DOWN}, {"app_window", BI_APP_WINDOW},
        {"kv_open", BI_KV_OPEN}, {"kv_set", BI_KV_SET}, {"kv_get", BI_KV_GET},
        {"kv_has", BI_KV_HAS}, {"kv_del", BI_KV_DEL}, {"kv_keys", BI_KV_KEYS},
        {"read_bytes", BI_READ_BYTES}, {"write_bytes", BI_WRITE_BYTES},
        {"spawn", BI_SPAWN}, {"task_done", BI_TASK_DONE}, {"task_wait", BI_TASK_WAIT}
    };
    for (size_t i = 0; i < sizeof(tbl)/sizeof(tbl[0]); i++) {
        if ((int)strlen(tbl[i].name) == len && !memcmp(tbl[i].name, s, (size_t)len))
            return tbl[i].id;
    }
    return -1;
}

/* ===== BYTECODE COMPILER & TYPE CHECKER ===== */

#define MAX_CODE 65536
#define MAX_LOCALS 128
#define MAX_FNS 128

typedef enum {
    TY_INT = 0, TY_STR = 1, TY_ARR_INT = 2, TY_ARR_STR = 3,
    TY_MAP = 4, TY_FLOAT = 5, TY_ARR_FLOAT = 6, TY_STRUCT_BASE = 16
} QType;

#define MAX_STRUCTS 64
#define MAX_FIELDS 32
typedef struct {
    char name[32];
    char fields[MAX_FIELDS][32];
    QType ftypes[MAX_FIELDS];
    int fcount;
} StructDef;
static StructDef q_structs[MAX_STRUCTS];
static int q_stcount = 0;
static int has_try_op = 0;

static int qtype_is_struct(QType t) { return (int)t >= (int)TY_STRUCT_BASE; }
static int qtype_struct_id(QType t) { return (int)t - (int)TY_STRUCT_BASE; }

static int struct_find(const char *s, int len) {
    for (int i = 0; i < q_stcount; i++)
        if ((int)strlen(q_structs[i].name) == len && !memcmp(q_structs[i].name, s, (size_t)len)) return i;
    return -1;
}

static int struct_field_find(int sid, const char *s, int len) {
    StructDef *sd = &q_structs[sid];
    for (int i = 0; i < sd->fcount; i++)
        if ((int)strlen(sd->fields[i]) == len && !memcmp(sd->fields[i], s, (size_t)len)) return i;
    return -1;
}

static void q_out_struct_val(int sid, int aid) {
    if (sid < 0 || sid >= q_stcount || aid < 0 || aid >= q_acount) { printf("{}\n"); return; }
    StructDef *sd = &q_structs[sid];
    QArray *a = &q_arrays[aid];
    printf("%s{", sd->name);
    for (int i = 0; i < sd->fcount && i < a->len; i++) {
        printf("%s%s: ", i ? ", " : "", sd->fields[i]);
        QType ft = sd->ftypes[i];
        int v = a->data[i];
        if (ft == TY_STR) printf("\"%s\"", q_cstr(v));
        else if (ft == TY_FLOAT) printf("%.6g", (double)q_bits2f(v));
        else if (qtype_is_struct(ft)) printf("%s{...}", q_structs[qtype_struct_id(ft)].name);
        else printf("%d", v);
    }
    printf("}\n");
}
static int code[MAX_CODE], clen = 0;

typedef struct {
    char names[MAX_LOCALS][32];
    QType types[MAX_LOCALS];
    int count;
} Scope;
static Scope scopes[MAX_FNS + 1];
static int cur_scope = 0;

typedef struct { char name[32]; int addr; int params[8]; int pcount; QType ret_type; } Fn;
static Fn fns[MAX_FNS]; static int fcount = 0;
static int cur_fn = -1;

typedef struct {
    int cont_target;
    int breaks[64]; int bcount;
    int conts[64];  int ccount;
} LoopCtx;
static LoopCtx loop_stack[32];
static int loop_depth = 0;
static int for_uid = 0;

static char imported_files[64][512];
static int imported_count = 0;
static char cur_dir[256] = ".";

static QType builtin_ret_type(int bid) {
    if (bid == BI_CAT || bid == BI_STR || bid == BI_REPLACE ||
        bid == BI_READ_FILE || bid == BI_JSON_GET || bid == BI_HTTP_GET || bid == BI_HTTP_POST ||
        bid == BI_EXEC || bid == BI_JSON_ESC || bid == BI_HTTP_METHOD || bid == BI_HTTP_PATH ||
        bid == BI_HTTP_BODY || bid == BI_MGET || bid == BI_ENV ||
        bid == BI_SUBSTR || bid == BI_TRIM || bid == BI_LOWER || bid == BI_UPPER || bid == BI_JOIN ||
        bid == BI_KV_GET || bid == BI_TASK_WAIT)
        return TY_STR;
    if (bid == BI_SPLIT || bid == BI_MKEYS || bid == BI_ARGS || bid == BI_LIST_DIR || bid == BI_KV_KEYS) return TY_ARR_STR;
    if (bid == BI_ARR || bid == BI_READ_BYTES) return TY_ARR_INT;
    if (bid == BI_MAP) return TY_MAP;
    if (bid == BI_I2F || bid == BI_FNUM || bid == BI_JSON_FLOAT ||
        bid == BI_FSQRT || bid == BI_FABS || bid == BI_FMIN || bid == BI_FMAX || bid == BI_FCLAMP ||
        bid == BI_MES || bid == BI_AMES ||
        bid == BI_SIN || bid == BI_COS || bid == BI_ATAN2 || bid == BI_POW) return TY_FLOAT;
    return TY_INT;
}

static int emit(int x) {
    if (clen >= MAX_CODE) { fprintf(stderr, "[line %d] Error: bytecode limit reached\n", cur.line); q_fail(); }
    code[clen] = x;
    return clen++;
}

static int var_find(const char *s, int len) {
    Scope *sc = &scopes[cur_scope];
    if (len > 31) len = 31;
    for (int i = 0; i < sc->count; i++)
        if ((int)strlen(sc->names[i]) == len && !memcmp(sc->names[i], s, (size_t)len)) return i;
    return -1;
}

static int var_require(const char *s, int len) {
    int id = var_find(s, len);
    if (id < 0) {
        fprintf(stderr, "[line %d] Error: undefined variable '%.*s' (wrap text in quotes \"%.*s\")\n",
                cur.line, len, s, len, s);
        q_fail();
    }
    return id;
}

static int var_id(const char *s, int len) {
    int id = var_find(s, len);
    if (id >= 0) return id;
    Scope *sc = &scopes[cur_scope];
    if (sc->count >= MAX_LOCALS) {
        fprintf(stderr, "[line %d] Error: too many local variables (max %d)\n", cur.line, MAX_LOCALS);
        q_fail();
    }
    if (len > 31) len = 31;
    memcpy(sc->names[sc->count], s, (size_t)len);
    sc->names[sc->count][len] = '\0';
    sc->types[sc->count] = TY_INT;
    return sc->count++;
}

static int fn_find(const char *s, int len) {
    for (int i = 0; i < fcount; i++)
        if ((int)strlen(fns[i].name) == len && !memcmp(fns[i].name, s, (size_t)len)) return i;
    return -1;
}

static void expect(QTokType t, const char *msg) {
    if (cur.type != t) {
        fprintf(stderr, "[line %d] Syntax error: expected %s\n", cur.line, msg);
        q_fail();
    }
    next_tok();
}

static QType parse_expr(void);
static void parse_block(void);
static void parse_stmt(void);

static QType emit_call_by_name(const char *ns, int nl, int extra_argc) {
    int sid = (extra_argc == 0) ? struct_find(ns, nl) : -1;
    if (sid >= 0) {
        StructDef *sd = &q_structs[sid];
        expect(TOK_LPAREN, "'('");
        emit(OP_CONST); emit(sd->fcount);
        emit(OP_BUILTIN); emit(BI_ARR); emit(1);
        int argc = 0;
        if (cur.type != TOK_RPAREN) {
            for (;;) {
                if (argc >= sd->fcount) {
                    fprintf(stderr, "[line %d] Error: struct '%s' expects %d field(s)\n", cur.line, sd->name, sd->fcount);
                    q_fail();
                }
                emit(OP_DUP);
                emit(OP_CONST); emit(argc);
                QType vt = parse_expr();
                if (sd->ftypes[argc] == TY_FLOAT && vt == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
                emit(OP_ARR_SET);
                argc++;
                if (cur.type == TOK_COMMA) { next_tok(); continue; }
                break;
            }
        }
        expect(TOK_RPAREN, "')'");
        if (argc != sd->fcount) {
            fprintf(stderr, "[line %d] Error: struct '%s' expects %d field(s), got %d\n", cur.line, sd->name, sd->fcount, argc);
            q_fail();
        }
        return (QType)(TY_STRUCT_BASE + sid);
    }
    int fi = fn_find(ns, nl);
    int bi = (fi < 0) ? builtin_find(ns, nl) : -1;
    if (fi < 0 && bi < 0) {
        fprintf(stderr, "[line %d] Error: unknown function '%.*s'\n", cur.line, nl, ns);
        q_fail();
    }
    int argc = extra_argc;
    QType arg_t[8];
    for (int k = 0; k < 8; k++) arg_t[k] = TY_INT;
    if (cur.type == TOK_LPAREN) {
        next_tok();
        if (cur.type != TOK_RPAREN) {
            for (;;) {
                QType at = parse_expr();
                if (argc < 8) arg_t[argc] = at;
                argc++;
                if ((bi == BI_MSET || bi == BI_KV_SET) && argc == 3 && at == TY_INT) { emit(OP_BUILTIN); emit(BI_STR); emit(1); }
                else if ((bi == BI_MSET || bi == BI_KV_SET) && argc == 3 && at == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSTR); emit(1); }
                else if ((bi == BI_MES || bi == BI_AMES || bi == BI_SIN || bi == BI_COS ||
                          bi == BI_ATAN2 || bi == BI_POW || bi == BI_FLOOR || bi == BI_CEIL ||
                          bi == BI_ROUND) && at == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
                else if ((bi == BI_WIN_PIXEL || bi == BI_WIN_RECT || bi == BI_WIN_CIRCLE ||
                          bi == BI_WIN_LINE || bi == BI_WIN_TEXT || bi == BI_RGB) && at == TY_FLOAT) {
                    emit(OP_BUILTIN); emit(BI_F2I); emit(1);
                }
                if (cur.type == TOK_COMMA) { next_tok(); continue; }
                break;
            }
        }
        expect(TOK_RPAREN, "')'");
    }
    if (bi == BI_STR && argc == 1) {
        if (arg_t[0] == TY_STR) return TY_STR;
        if (arg_t[0] == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSTR); emit(1); return TY_STR; }
    }
    if (bi == BI_I2F && argc == 1) {
        if (arg_t[0] == TY_FLOAT) return TY_FLOAT;
        if (arg_t[0] == TY_STR) { emit(OP_BUILTIN); emit(BI_FNUM); emit(1); return TY_FLOAT; }
    }
    if (bi == BI_F2I && argc == 1) {
        if (arg_t[0] == TY_INT) return TY_INT;
        if (arg_t[0] == TY_STR) { emit(OP_BUILTIN); emit(BI_NUM); emit(1); return TY_INT; }
    }
    if (bi == BI_ABS && argc == 1 && arg_t[0] == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FABS); emit(1); return TY_FLOAT; }
    if (bi == BI_SQRT && argc == 1 && arg_t[0] == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSQRT); emit(1); return TY_FLOAT; }
    if (bi == BI_MIN && argc == 2 && (arg_t[0] == TY_FLOAT || arg_t[1] == TY_FLOAT)) {
        if (arg_t[1] == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
        if (arg_t[0] == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FMIN); emit(2); return TY_FLOAT; }
    }
    if (bi == BI_MAX && argc == 2 && (arg_t[0] == TY_FLOAT || arg_t[1] == TY_FLOAT)) {
        if (arg_t[1] == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
        if (arg_t[0] == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FMAX); emit(2); return TY_FLOAT; }
    }
    if (bi == BI_CLAMP && argc == 3 && arg_t[0] == TY_FLOAT && arg_t[1] == TY_FLOAT && arg_t[2] == TY_FLOAT) {
        emit(OP_BUILTIN); emit(BI_FCLAMP); emit(3); return TY_FLOAT;
    }
    if (bi == BI_POP_ARR && argc == 1) {
        emit(OP_BUILTIN); emit(BI_POP_ARR); emit(1);
        return (arg_t[0] == TY_ARR_STR) ? TY_STR : (arg_t[0] == TY_ARR_FLOAT ? TY_FLOAT : TY_INT);
    }
    if (bi == BI_SLICE && argc == 3) {
        emit(OP_BUILTIN); emit(BI_SLICE); emit(3);
        return arg_t[0];
    }
    if (bi == BI_SORT_I && argc == 1) {
        int sbi = (arg_t[0] == TY_ARR_STR) ? BI_SORT_S : (arg_t[0] == TY_ARR_FLOAT ? BI_SORT_F : BI_SORT_I);
        emit(OP_BUILTIN); emit(sbi); emit(1);
        return arg_t[0];
    }
    if (fi >= 0) {
        if (argc != fns[fi].pcount) {
            fprintf(stderr, "[line %d] Error: function '%s' expects %d arg(s), got %d\n",
                    cur.line, fns[fi].name, fns[fi].pcount, argc);
            q_fail();
        }
        emit(OP_CALL); emit(fi); emit(argc); return fns[fi].ret_type;
    }
    emit(OP_BUILTIN); emit(bi); emit(argc);
    return builtin_ret_type(bi);
}

static QType parse_primary(void) {
    QType t = TY_INT;
    if (cur.type == TOK_INT) { emit(OP_CONST); emit(cur.val); next_tok(); t = TY_INT; }
    else if (cur.type == TOK_FLOAT) { emit(OP_CONST); emit(cur.val); next_tok(); t = TY_FLOAT; }
    else if (cur.type == TOK_TRUE) { emit(OP_CONST); emit(1); next_tok(); t = TY_INT; }
    else if (cur.type == TOK_FALSE) { emit(OP_CONST); emit(0); next_tok(); t = TY_INT; }
    else if (cur.type == TOK_STR) { emit(OP_CONST); emit(cur.val); next_tok(); t = TY_STR; }
    else if (cur.type == TOK_IN) {
        next_tok();
        if (cur.type == TOK_LPAREN) { next_tok(); expect(TOK_RPAREN, "')'"); }
        emit(OP_BUILTIN); emit(BI_IN); emit(0);
        t = TY_INT;
    }
    else if (cur.type == TOK_LBRACKET) {
        next_tok();
        emit(OP_CONST); emit(0);
        emit(OP_BUILTIN); emit(BI_ARR); emit(1);
        t = TY_ARR_INT;
        if (cur.type != TOK_RBRACKET) {
            for (;;) {
                emit(OP_DUP);
                QType et = parse_expr();
                if (et == TY_STR) t = TY_ARR_STR;
                else if (et == TY_FLOAT) t = TY_ARR_FLOAT;
                emit(OP_BUILTIN); emit(BI_PUSH); emit(2);
                emit(OP_POP);
                if (cur.type == TOK_COMMA) { next_tok(); continue; }
                break;
            }
        }
        expect(TOK_RBRACKET, "']'");
    }
    else if (cur.type == TOK_LPAREN) { next_tok(); t = parse_expr(); expect(TOK_RPAREN, "')'"); }
    else if (cur.type == TOK_IDENT) {
        const char *ns = cur.start; int nl = cur.len; next_tok();
        if (cur.type == TOK_LPAREN) t = emit_call_by_name(ns, nl, 0);
        else { int vid = var_require(ns, nl); emit(OP_LOAD); emit(vid); t = scopes[cur_scope].types[vid]; }
    } else { fprintf(stderr, "[line %d] Syntax error: expected expression\n", cur.line); q_fail(); }

    while (cur.type == TOK_LBRACKET || cur.type == TOK_DOT) {
        if (cur.type == TOK_DOT) {
            next_tok();
            if (!qtype_is_struct(t)) {
                fprintf(stderr, "[line %d] Type error: '.' requires a struct value\n", cur.line);
                q_fail();
            }
            if (cur.type != TOK_IDENT) {
                fprintf(stderr, "[line %d] Syntax error: expected field name after '.'\n", cur.line);
                q_fail();
            }
            int sid = qtype_struct_id(t);
            int fld = struct_field_find(sid, cur.start, cur.len);
            if (fld < 0) {
                fprintf(stderr, "[line %d] Error: struct '%s' has no field '%.*s'\n",
                        cur.line, q_structs[sid].name, cur.len, cur.start);
                q_fail();
            }
            next_tok();
            emit(OP_CONST); emit(fld);
            emit(OP_ARR_GET);
            t = q_structs[sid].ftypes[fld];
        } else {
            next_tok();
            QType kt = parse_expr();
            expect(TOK_RBRACKET, "']'");
            if (t == TY_MAP) {
                if (kt != TY_STR) { fprintf(stderr, "[line %d] Type error: map key must be a string\n", cur.line); q_fail(); }
                emit(OP_BUILTIN); emit(BI_MGET); emit(2);
                t = TY_STR;
            } else {
                emit(OP_ARR_GET);
                t = (t == TY_ARR_STR) ? TY_STR : (t == TY_ARR_FLOAT ? TY_FLOAT : TY_INT);
            }
        }
    }
    return t;
}

static QType parse_unary(void) {
    if (cur.type == TOK_MINUS) {
        next_tok();
        QType ut = parse_unary();
        if (ut == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FNEG); emit(1); return TY_FLOAT; }
        if (ut != TY_INT) { fprintf(stderr, "[line %d] Type error: unary '-' requires a number\n", cur.line); q_fail(); }
        emit(OP_CONST); emit(-1); emit(OP_MUL); return TY_INT;
    }
    if (cur.type == TOK_NOT) { next_tok(); parse_unary(); emit(OP_NOT); return TY_INT; }
    return parse_primary();
}

static QType parse_mul(void) {
    QType lt = parse_unary();
    while (cur.type == TOK_STAR || cur.type == TOK_SLASH || cur.type == TOK_MOD) {
        QTokType op = cur.type; next_tok();
        QType rt = parse_unary();
        if (op != TOK_MOD && (lt == TY_FLOAT || rt == TY_FLOAT) &&
            (lt == TY_FLOAT || lt == TY_INT) && (rt == TY_FLOAT || rt == TY_INT)) {
            int mode = (lt == TY_INT) ? 1 : (rt == TY_INT ? 2 : 0);
            int fop = (op == TOK_STAR) ? 2 : 3;
            emit(OP_CONST); emit((mode << 4) | fop);
            emit(OP_BUILTIN); emit(BI_FOP); emit(3);
            lt = TY_FLOAT;
        } else if (lt == TY_INT && rt == TY_INT) {
            emit(op == TOK_STAR ? OP_MUL : (op == TOK_SLASH ? OP_DIV : OP_MOD));
            lt = TY_INT;
        } else {
            fprintf(stderr, "[line %d] Type error: '*', '/', '%%' require numbers\n", cur.line);
            q_fail();
        }
    }
    return lt;
}

static QType parse_add(void) {
    QType lt = parse_mul();
    while (cur.type == TOK_PLUS || cur.type == TOK_MINUS) {
        QTokType op = cur.type; next_tok();
        QType rt = parse_mul();
        if (op == TOK_PLUS && lt == TY_STR && rt == TY_STR) {
            emit(OP_BUILTIN); emit(BI_CAT); emit(2);
            lt = TY_STR;
        } else if (op == TOK_PLUS && lt == TY_STR && rt == TY_INT) {
            emit(OP_BUILTIN); emit(BI_STR); emit(1);
            emit(OP_BUILTIN); emit(BI_CAT); emit(2);
            lt = TY_STR;
        } else if (op == TOK_PLUS && lt == TY_INT && rt == TY_STR) {
            emit(OP_BUILTIN); emit(BI_INT_CAT); emit(2);
            lt = TY_STR;
        } else if (op == TOK_PLUS && lt == TY_STR && rt == TY_FLOAT) {
            emit(OP_BUILTIN); emit(BI_FSTR); emit(1);
            emit(OP_BUILTIN); emit(BI_CAT); emit(2);
            lt = TY_STR;
        } else if (op == TOK_PLUS && lt == TY_FLOAT && rt == TY_STR) {
            emit(OP_BUILTIN); emit(BI_FCAT); emit(2);
            lt = TY_STR;
        } else if ((lt == TY_FLOAT || rt == TY_FLOAT) &&
                   (lt == TY_FLOAT || lt == TY_INT) && (rt == TY_FLOAT || rt == TY_INT)) {
            int mode = (lt == TY_INT) ? 1 : (rt == TY_INT ? 2 : 0);
            int fop = (op == TOK_PLUS) ? 0 : 1;
            emit(OP_CONST); emit((mode << 4) | fop);
            emit(OP_BUILTIN); emit(BI_FOP); emit(3);
            lt = TY_FLOAT;
        } else if (lt == TY_INT && rt == TY_INT) {
            emit(op == TOK_PLUS ? OP_ADD : OP_SUB);
            lt = TY_INT;
        } else {
            fprintf(stderr, "[line %d] Type error: cannot subtract a string\n", cur.line);
            q_fail();
        }
    }
    return lt;
}

static QType parse_mes(void) {
    QType lt = parse_add();
    while (cur.type == TOK_MES) {
        next_tok();
        if (lt != TY_INT && lt != TY_FLOAT) {
            fprintf(stderr, "[line %d] Type error: '~>' requires numbers\n", cur.line);
            q_fail();
        }
        if (lt == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
        QType rt = parse_add();
        if (rt != TY_INT && rt != TY_FLOAT) {
            fprintf(stderr, "[line %d] Type error: '~>' requires numbers\n", cur.line);
            q_fail();
        }
        if (rt == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
        emit(OP_CONST); emit(q_f2bits(0.5f));
        emit(OP_BUILTIN); emit(BI_MES); emit(3);
        lt = TY_FLOAT;
    }
    return lt;
}

static QType parse_cmp(void) {
    QType lt = parse_mes();
    while (cur.type == TOK_EQEQ || cur.type == TOK_NEQ ||
           cur.type == TOK_LT || cur.type == TOK_GT ||
           cur.type == TOK_LE || cur.type == TOK_GE) {
        QTokType op = cur.type; next_tok();
        QType rt = parse_mes();
        if (lt == TY_STR && rt == TY_STR && (op == TOK_EQEQ || op == TOK_NEQ)) {
            emit(OP_BUILTIN); emit(BI_STREQ); emit(2);
            if (op == TOK_NEQ) emit(OP_NOT);
        } else if ((lt == TY_FLOAT || rt == TY_FLOAT) &&
                   (lt == TY_FLOAT || lt == TY_INT) && (rt == TY_FLOAT || rt == TY_INT)) {
            int mode = (lt == TY_INT) ? 1 : (rt == TY_INT ? 2 : 0);
            int fop = (op == TOK_EQEQ) ? 4 : (op == TOK_NEQ) ? 5 :
                      (op == TOK_LT) ? 6 : (op == TOK_GT) ? 7 :
                      (op == TOK_LE) ? 8 : 9;
            emit(OP_CONST); emit((mode << 4) | fop);
            emit(OP_BUILTIN); emit(BI_FOP); emit(3);
        } else if (lt == TY_INT && rt == TY_INT) {
            if (op == TOK_EQEQ) emit(OP_EQ);
            else if (op == TOK_NEQ) emit(OP_NEQ);
            else if (op == TOK_LT) emit(OP_LT);
            else if (op == TOK_GT) emit(OP_GT);
            else if (op == TOK_LE) emit(OP_LE);
            else emit(OP_GE);
        } else {
            fprintf(stderr, "[line %d] Type error: cannot compare string and integer\n", cur.line);
            q_fail();
        }
        lt = TY_INT;
    }
    return lt;
}

static QType parse_and(void) {
    QType lt = parse_cmp();
    while (cur.type == TOK_AND) { next_tok(); parse_cmp(); emit(OP_AND); lt = TY_INT; }
    return lt;
}

static QType parse_or(void) {
    QType lt = parse_and();
    while (cur.type == TOK_OR) { next_tok(); parse_and(); emit(OP_OR); lt = TY_INT; }
    return lt;
}

static void emit_out_typed(QType t, int push_zero) {
    if (t == TY_STR) { emit(OP_BUILTIN); emit(BI_OUTS); emit(1); if (!push_zero) emit(OP_POP); }
    else if (t == TY_ARR_INT) { emit(OP_BUILTIN); emit(BI_OUT_ARRI); emit(1); if (!push_zero) emit(OP_POP); }
    else if (t == TY_ARR_STR) { emit(OP_BUILTIN); emit(BI_OUT_ARRS); emit(1); if (!push_zero) emit(OP_POP); }
    else if (t == TY_MAP) { emit(OP_BUILTIN); emit(BI_OUT_MAP); emit(1); if (!push_zero) emit(OP_POP); }
    else if (t == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FOUT); emit(1); if (!push_zero) emit(OP_POP); }
    else if (qtype_is_struct(t)) {
        emit(OP_CONST); emit(qtype_struct_id(t));
        emit(OP_BUILTIN); emit(BI_OUT_STRUCT); emit(2);
        if (!push_zero) emit(OP_POP);
    }
    else if (t == TY_ARR_FLOAT) { emit(OP_BUILTIN); emit(BI_OUT_ARRF); emit(1); if (!push_zero) emit(OP_POP); }
    else { emit(OP_OUT); if (push_zero) { emit(OP_CONST); emit(0); } }
}

static QType parse_pipe_tail(QType t) {
    while (cur.type == TOK_PIPE) {
        next_tok();
        if (cur.type == TOK_OUT) {
            next_tok();
            emit_out_typed(t, 1);
            t = TY_INT;
        } else if (cur.type == TOK_IDENT) {
            const char *ns = cur.start; int nl = cur.len; next_tok();
            t = emit_call_by_name(ns, nl, 1);
        } else {
            fprintf(stderr, "[line %d] Syntax error: expected function name or 'out' after '|>'\n", cur.line);
            q_fail();
        }
    }
    return t;
}

static QType parse_expr(void) {
    return parse_pipe_tail(parse_or());
}

static QType parse_opt_type(void) {
    if (cur.type != TOK_COLON) return TY_INT;
    next_tok();
    if (cur.type != TOK_IDENT) {
        fprintf(stderr, "[line %d] Syntax error: expected type (int, str, arr, map) after ':'\n", cur.line);
        q_fail();
    }
    QType t = TY_INT;
    if (cur.len == 3 && !memcmp(cur.start, "str", 3)) t = TY_STR;
    else if (cur.len == 3 && !memcmp(cur.start, "arr", 3)) t = TY_ARR_INT;
    else if (cur.len == 3 && !memcmp(cur.start, "map", 3)) t = TY_MAP;
    else if (cur.len == 5 && !memcmp(cur.start, "float", 5)) t = TY_FLOAT;
    else if (cur.len == 3 && !memcmp(cur.start, "int", 3)) t = TY_INT;
    else {
        int sid = struct_find(cur.start, cur.len);
        if (sid >= 0) t = (QType)(TY_STRUCT_BASE + sid);
        else { fprintf(stderr, "[line %d] Type error: unknown type '%.*s'\n", cur.line, cur.len, cur.start); q_fail(); }
    }
    next_tok();
    return t;
}

static void parse_import(void) {
    next_tok();
    if (cur.type != TOK_STR) {
        fprintf(stderr, "[line %d] Syntax error: expected file path string after 'import'\n", cur.line);
        q_fail();
    }
    const char *raw = q_cstr(cur.val);
    next_tok();
    char full[512];
    if (raw[0] == '/') snprintf(full, sizeof(full), "%s", raw);
    else snprintf(full, sizeof(full), "%s/%s", cur_dir, raw);

    for (int i = 0; i < imported_count; i++) {
        if (strcmp(imported_files[i], full) == 0) return;
    }
    if (imported_count < 64) {
        snprintf(imported_files[imported_count++], 512, "%s", full);
    }

    FILE *f = fopen(full, "rb");
    if (!f) f = fopen(raw, "rb");
    if (!f) {
        fprintf(stderr, "[line %d] Error: cannot import '%s'\n", cur.line, raw);
        q_fail();
    }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    size_t nr = fread(buf, 1, (size_t)sz, f); buf[nr] = '\0'; fclose(f);

    const char *saved_src = src;
    Token saved_cur = cur;
    int saved_line = cur_line;
    char saved_dir[256];
    memcpy(saved_dir, cur_dir, sizeof(saved_dir));

    const char *slash = strrchr(full, '/');
    if (slash) {
        size_t dl = (size_t)(slash - full);
        if (dl >= sizeof(cur_dir)) dl = sizeof(cur_dir) - 1;
        memcpy(cur_dir, full, dl); cur_dir[dl] = '\0';
    }

    src = buf;
    if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) src += 3;
    cur_line = 1; next_tok();
    while (cur.type != TOK_EOF) parse_stmt();

    src = saved_src; cur = saved_cur; cur_line = saved_line;
    memcpy(cur_dir, saved_dir, sizeof(cur_dir));
    free(buf);
}

static void parse_stmt(void) {
    skip_nl();
    if (cur.type == TOK_EOF || cur.type == TOK_RBRACE) return;
    if (cur.type == TOK_IMPORT) {
        parse_import();
    } else if (cur.type == TOK_STRUCT) {
        next_tok();
        if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected struct name\n", cur.line); q_fail(); }
        if (q_stcount >= MAX_STRUCTS) { fprintf(stderr, "[line %d] Error: too many structs\n", cur.line); q_fail(); }
        StructDef *sd = &q_structs[q_stcount++];
        int nlen = cur.len > 31 ? 31 : cur.len;
        memcpy(sd->name, cur.start, (size_t)nlen); sd->name[nlen] = '\0';
        sd->fcount = 0;
        next_tok(); skip_nl();
        expect(TOK_LBRACE, "'{'");
        skip_nl();
        while (cur.type != TOK_RBRACE && cur.type != TOK_EOF) {
            if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected field name\n", cur.line); q_fail(); }
            if (sd->fcount >= MAX_FIELDS) { fprintf(stderr, "[line %d] Error: too many struct fields\n", cur.line); q_fail(); }
            int flen = cur.len > 31 ? 31 : cur.len;
            memcpy(sd->fields[sd->fcount], cur.start, (size_t)flen);
            sd->fields[sd->fcount][flen] = '\0';
            next_tok();
            sd->ftypes[sd->fcount] = parse_opt_type();
            sd->fcount++;
            if (cur.type == TOK_COMMA) next_tok();
            skip_nl();
        }
        expect(TOK_RBRACE, "'}'");
    } else if (cur.type == TOK_TRY) {
        has_try_op = 1;
        next_tok();
        emit(OP_TRY); int catch_pos = emit(0);
        parse_block();
        emit(OP_ENDTRY);
        emit(OP_JMP); int end_pos = emit(0);
        skip_nl();
        expect(TOK_CATCH, "'catch'");
        if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected error variable after 'catch'\n", cur.line); q_fail(); }
        int eid = var_id(cur.start, cur.len);
        scopes[cur_scope].types[eid] = TY_STR;
        next_tok();
        code[catch_pos] = clen;
        emit(OP_STORE); emit(eid);
        parse_block();
        code[end_pos] = clen;
    } else if (cur.type == TOK_THROW) {
        has_try_op = 1;
        next_tok();
        QType et = parse_expr();
        if (et == TY_INT) { emit(OP_BUILTIN); emit(BI_STR); emit(1); }
        else if (et == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSTR); emit(1); }
        emit(OP_THROW);
    } else if (cur.type == TOK_OUT) {
        next_tok();
        emit_out_typed(parse_expr(), 0);
    } else if (cur.type == TOK_RET) {
        next_tok();
        QType t = parse_expr();
        if (cur_fn >= 0) fns[cur_fn].ret_type = t;
        emit(OP_RET);
    } else if (cur.type == TOK_BREAK) {
        if (loop_depth <= 0) { fprintf(stderr, "[line %d] Syntax error: 'break' outside loop\n", cur.line); q_fail(); }
        next_tok();
        LoopCtx *lc = &loop_stack[loop_depth - 1];
        emit(OP_JMP);
        if (lc->bcount < 64) lc->breaks[lc->bcount++] = emit(0);
        else emit(0);
    } else if (cur.type == TOK_CONT) {
        if (loop_depth <= 0) { fprintf(stderr, "[line %d] Syntax error: 'continue' outside loop\n", cur.line); q_fail(); }
        next_tok();
        LoopCtx *lc = &loop_stack[loop_depth - 1];
        emit(OP_JMP);
        if (lc->cont_target >= 0) emit(lc->cont_target);
        else if (lc->ccount < 64) lc->conts[lc->ccount++] = emit(0);
        else emit(0);
    } else if (cur.type == TOK_IF) {
        next_tok(); parse_expr();
        emit(OP_JZ); int jmp_pos = emit(0);
        parse_block();
        skip_nl();
        if (cur.type == TOK_ELSE) {
            emit(OP_JMP); int end_pos = emit(0);
            code[jmp_pos] = clen;
            next_tok(); skip_nl();
            if (cur.type == TOK_IF) parse_stmt();
            else parse_block();
            code[end_pos] = clen;
        } else {
            code[jmp_pos] = clen;
        }
    } else if (cur.type == TOK_LOOP) {
        next_tok(); int start = clen;
        parse_expr();
        emit(OP_JZ); int exit_pos = emit(0);
        if (loop_depth >= 32) { fprintf(stderr, "[line %d] Error: loop nesting too deep\n", cur.line); q_fail(); }
        LoopCtx *lc = &loop_stack[loop_depth++];
        lc->cont_target = start; lc->bcount = 0; lc->ccount = 0;
        parse_block();
        loop_depth--;
        emit(OP_JMP); emit(start);
        code[exit_pos] = clen;
        for (int k = 0; k < lc->bcount; k++) code[lc->breaks[k]] = clen;
    } else if (cur.type == TOK_FOR) {
        next_tok();
        if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected variable name after 'for'\n", cur.line); q_fail(); }
        const char *vs = cur.start; int vl = cur.len; next_tok();
        expect(TOK_IN, "'in'");
        QType at = parse_expr();
        if (at != TY_ARR_INT && at != TY_ARR_STR && at != TY_ARR_FLOAT) {
            fprintf(stderr, "[line %d] Type error: 'for ... in' requires an array\n", cur.line);
            q_fail();
        }
        int uid = for_uid++;
        char aname[32], iname[32];
        snprintf(aname, sizeof(aname), "__fa%d", uid);
        snprintf(iname, sizeof(iname), "__fi%d", uid);
        int aid = var_id(aname, (int)strlen(aname));
        int iid = var_id(iname, (int)strlen(iname));
        scopes[cur_scope].types[aid] = at;
        scopes[cur_scope].types[iid] = TY_INT;
        emit(OP_STORE); emit(aid);
        emit(OP_CONST); emit(0);
        emit(OP_STORE); emit(iid);

        int xid = var_id(vs, vl);
        scopes[cur_scope].types[xid] = (at == TY_ARR_STR) ? TY_STR : (at == TY_ARR_FLOAT ? TY_FLOAT : TY_INT);

        int start = clen;
        emit(OP_LOAD); emit(iid);
        emit(OP_LOAD); emit(aid);
        emit(OP_BUILTIN); emit(BI_LEN); emit(1);
        emit(OP_LT);
        emit(OP_JZ); int exit_pos = emit(0);

        emit(OP_LOAD); emit(aid);
        emit(OP_LOAD); emit(iid);
        emit(OP_ARR_GET);
        emit(OP_STORE); emit(xid);

        if (loop_depth >= 32) { fprintf(stderr, "[line %d] Error: loop nesting too deep\n", cur.line); q_fail(); }
        LoopCtx *lc = &loop_stack[loop_depth++];
        lc->cont_target = -1; lc->bcount = 0; lc->ccount = 0;
        parse_block();
        loop_depth--;

        int cont_pos = clen;
        for (int k = 0; k < lc->ccount; k++) code[lc->conts[k]] = cont_pos;
        emit(OP_LOAD); emit(iid);
        emit(OP_CONST); emit(1);
        emit(OP_ADD);
        emit(OP_STORE); emit(iid);
        emit(OP_JMP); emit(start);

        code[exit_pos] = clen;
        for (int k = 0; k < lc->bcount; k++) code[lc->breaks[k]] = clen;
    } else if (cur.type == TOK_FN) {
        next_tok();
        if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected function name\n", cur.line); q_fail(); }
        if (fcount >= MAX_FNS) { fprintf(stderr, "[line %d] Error: too many functions (max %d)\n", cur.line, MAX_FNS); q_fail(); }
        emit(OP_JMP); int skip_pos = emit(0);
        int fi = fcount++;
        Fn *f = &fns[fi];
        int len = cur.len > 31 ? 31 : cur.len;
        memcpy(f->name, cur.start, (size_t)len); f->name[len] = '\0';
        f->addr = clen; f->pcount = 0; f->ret_type = TY_INT;

        int prev_scope = cur_scope;
        cur_scope = fi + 1;
        scopes[cur_scope].count = 0;

        next_tok(); expect(TOK_LPAREN, "'('");
        if (cur.type != TOK_RPAREN) {
            int p = var_id(cur.start, cur.len); next_tok();
            scopes[cur_scope].types[p] = parse_opt_type();
            f->params[f->pcount++] = p;
            while (cur.type == TOK_COMMA) {
                next_tok();
                p = var_id(cur.start, cur.len); next_tok();
                scopes[cur_scope].types[p] = parse_opt_type();
                f->params[f->pcount++] = p;
            }
        }
        expect(TOK_RPAREN, "')'");
        int prev_fn = cur_fn; cur_fn = fi;
        parse_block();
        cur_fn = prev_fn;
        cur_scope = prev_scope;
        emit(OP_CONST); emit(0); emit(OP_RET);
        code[skip_pos] = clen;
    } else if (cur.type == TOK_IDENT) {
        const char *ns = cur.start; int nl = cur.len; next_tok();
        if (cur.type == TOK_EQ) {
            next_tok();
            QType t = parse_expr();
            int vid = var_id(ns, nl);
            scopes[cur_scope].types[vid] = t;
            emit(OP_STORE); emit(vid);
        } else if (cur.type == TOK_LBRACKET) {
            int vid = var_require(ns, nl);
            QType cont_t = scopes[cur_scope].types[vid];
            emit(OP_LOAD); emit(vid);
            next_tok();
            QType kt = parse_expr();
            expect(TOK_RBRACKET, "']'");
            expect(TOK_EQ, "'='");
            QType vt = parse_expr();
            if (cont_t == TY_MAP) {
                if (kt != TY_STR) { fprintf(stderr, "[line %d] Type error: map key must be a string\n", cur.line); q_fail(); }
                if (vt == TY_INT) { emit(OP_BUILTIN); emit(BI_STR); emit(1); }
                else if (vt == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSTR); emit(1); }
                emit(OP_BUILTIN); emit(BI_MSET); emit(3);
                emit(OP_POP);
            } else {
                if ((cont_t == TY_ARR_INT && vt == TY_STR) ||
                    (cont_t == TY_ARR_STR && vt != TY_STR)) {
                    fprintf(stderr, "[line %d] Type error: incompatible array element type\n", cur.line);
                    q_fail();
                }
                emit(OP_ARR_SET);
            }
        } else if (cur.type == TOK_DOT) {
            int vid = var_require(ns, nl);
            QType ct = scopes[cur_scope].types[vid];
            emit(OP_LOAD); emit(vid);
            int last_fld = -1;
            QType last_ft = TY_INT;
            while (cur.type == TOK_DOT) {
                next_tok();
                if (!qtype_is_struct(ct)) { fprintf(stderr, "[line %d] Type error: '.' requires a struct\n", cur.line); q_fail(); }
                if (cur.type != TOK_IDENT) { fprintf(stderr, "[line %d] Syntax error: expected field name\n", cur.line); q_fail(); }
                int sid = qtype_struct_id(ct);
                int fld = struct_field_find(sid, cur.start, cur.len);
                if (fld < 0) {
                    fprintf(stderr, "[line %d] Error: struct '%s' has no field '%.*s'\n",
                            cur.line, q_structs[sid].name, cur.len, cur.start);
                    q_fail();
                }
                next_tok();
                if (cur.type == TOK_DOT) {
                    emit(OP_CONST); emit(fld);
                    emit(OP_ARR_GET);
                    ct = q_structs[sid].ftypes[fld];
                } else {
                    last_fld = fld;
                    last_ft = q_structs[sid].ftypes[fld];
                    break;
                }
            }
            expect(TOK_EQ, "'='");
            emit(OP_CONST); emit(last_fld);
            QType vt = parse_expr();
            if (last_ft == TY_FLOAT && vt == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
            emit(OP_ARR_SET);
        } else if (cur.type == TOK_LPAREN) {
            QType t = emit_call_by_name(ns, nl, 0);
            parse_pipe_tail(t);
            emit(OP_POP);
        } else if (cur.type == TOK_PIPE) {
            int vid = var_require(ns, nl);
            emit(OP_LOAD); emit(vid);
            parse_pipe_tail(scopes[cur_scope].types[vid]);
            emit(OP_POP);
        } else { fprintf(stderr, "[line %d] Syntax error: expected '=', '[', '(' or '|>'\n", cur.line); q_fail(); }
    } else {
        parse_expr();
        emit(OP_POP);
    }
    if (cur.type == TOK_NL) next_tok();
}

static void parse_block(void) {
    skip_nl(); expect(TOK_LBRACE, "'{'");
    while (cur.type != TOK_RBRACE && cur.type != TOK_EOF) parse_stmt();
    expect(TOK_RBRACE, "'}'");
}

/* ===== BYTECODE VM ===== */

static void run_vm_from(int start_ip, int *locals) {
    static const void *dispatch[] = {
        &&L_CONST, &&L_LOAD, &&L_STORE,
        &&L_ADD, &&L_SUB, &&L_MUL, &&L_DIV, &&L_MOD,
        &&L_EQ, &&L_NEQ, &&L_LT, &&L_GT, &&L_LE, &&L_GE,
        &&L_AND, &&L_OR, &&L_NOT,
        &&L_JMP, &&L_JZ, &&L_CALL, &&L_RET,
        &&L_BUILTIN, &&L_ARR_GET, &&L_ARR_SET,
        &&L_DUP, &&L_POP,
        &&L_OUT, &&L_TRY, &&L_ENDTRY, &&L_THROW, &&L_HALT
    };
    int *stack = malloc(8192 * sizeof(int));
    int sp = 0;
    int *bp = locals;
    int ret_ip[1024], csp = 0;
    struct { int catch_ip; int sp; int csp; } try_stk[64];
    int try_sp = 0;
    int *ip = code + start_ip;

    #define DISPATCH() goto *dispatch[*ip++]
    DISPATCH();

L_CONST: stack[sp++] = *ip++; DISPATCH();
L_LOAD: stack[sp++] = bp[*ip++]; DISPATCH();
L_STORE: bp[*ip++] = stack[--sp]; DISPATCH();
L_ADD: { int b = stack[--sp]; stack[sp - 1] += b; DISPATCH(); }
L_SUB: { int b = stack[--sp]; stack[sp - 1] -= b; DISPATCH(); }
L_MUL: { int b = stack[--sp]; stack[sp - 1] *= b; DISPATCH(); }
L_DIV: { int b = stack[--sp]; stack[sp - 1] = b ? stack[sp - 1] / b : 0; DISPATCH(); }
L_MOD: { int b = stack[--sp]; stack[sp - 1] = b ? stack[sp - 1] % b : 0; DISPATCH(); }
L_EQ: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] == b); DISPATCH(); }
L_NEQ: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] != b); DISPATCH(); }
L_LT: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] < b); DISPATCH(); }
L_GT: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] > b); DISPATCH(); }
L_LE: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] <= b); DISPATCH(); }
L_GE: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] >= b); DISPATCH(); }
L_AND: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] && b); DISPATCH(); }
L_OR: { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] || b); DISPATCH(); }
L_NOT: { stack[sp - 1] = !stack[sp - 1]; DISPATCH(); }
L_JMP: ip = code + *ip; DISPATCH();
L_JZ: { int addr = *ip++; if (!stack[--sp]) ip = code + addr; DISPATCH(); }
L_CALL: {
    int fi = *ip++, argc = *ip++;
    if (csp >= 1023) { fprintf(stderr, "Runtime error: stack overflow (max recursion depth 1024)\n"); free(stack); exit(1); }
    Fn *f = &fns[fi];
    ret_ip[csp++] = (int)(ip - code);
    bp += MAX_LOCALS;
    for (int i = argc - 1; i >= 0; i--) bp[f->params[i]] = stack[--sp];
    ip = code + f->addr;
    DISPATCH();
}
L_RET: {
    bp -= MAX_LOCALS;
    ip = code + ret_ip[--csp];
    DISPATCH();
}
L_BUILTIN: {
    int bid = *ip++, argc = *ip++;
    int a = 0, b = 0, c = 0, d = 0;
    if (argc >= 4) d = stack[--sp];
    if (argc >= 3) c = stack[--sp];
    if (argc >= 2) b = stack[--sp];
    if (argc >= 1) a = stack[--sp];
    stack[sp++] = q_builtin(bid, a, b, c, d);
    DISPATCH();
}
L_ARR_GET: { int idx = stack[--sp], id = stack[--sp]; stack[sp++] = q_arr_get(id, idx); DISPATCH(); }
L_ARR_SET: { int val = stack[--sp], idx = stack[--sp], id = stack[--sp]; q_arr_set(id, idx, val); DISPATCH(); }
L_DUP: { int v = stack[sp - 1]; stack[sp++] = v; DISPATCH(); }
L_POP: { sp--; DISPATCH(); }
L_OUT: printf("%d\n", stack[--sp]); DISPATCH();
L_TRY: {
    int caddr = *ip++;
    if (try_sp < 64) {
        try_stk[try_sp].catch_ip = caddr;
        try_stk[try_sp].sp = sp;
        try_stk[try_sp].csp = csp;
        try_sp++;
    }
    DISPATCH();
}
L_ENDTRY: {
    if (try_sp > 0) try_sp--;
    DISPATCH();
}
L_THROW: {
    int msg_id = stack[--sp];
    if (try_sp > 0) {
        try_sp--;
        sp = try_stk[try_sp].sp;
        int target_csp = try_stk[try_sp].csp;
        while (csp > target_csp) { bp -= MAX_LOCALS; csp--; }
        stack[sp++] = msg_id;
        ip = code + try_stk[try_sp].catch_ip;
        DISPATCH();
    }
    fprintf(stderr, "Uncaught error: %s\n", q_cstr(msg_id));
    free(stack);
    exit(1);
}
L_HALT: free(stack); return;
}

static void run_vm(void) {
    int *locals = calloc(1024 * MAX_LOCALS, sizeof(int));
    run_vm_from(0, locals);
    free(locals);
}

/* ===== NATIVE ARM64 JIT COMPILER ===== */

typedef struct {
    void (*print)(int);
    int (*builtin)(int, int, int, int, int);
    int (*arr_get)(int, int);
    void (*arr_set)(int, int, int);
} JitRT;

#if defined(__aarch64__)
static void jit_print(int x) { printf("%d\n", x); }

#define REG_LOCALS 7 /* w22..w28 */
#define MAX_JBUF 131072

static uint32_t jbuf[MAX_JBUF];
static int jlen = 0;
static int bc_to_jit[MAX_CODE + 1];
static uint8_t is_target[MAX_CODE + 1];

static void je(uint32_t insn) {
    if (jlen >= MAX_JBUF) { fprintf(stderr, "Error: JIT buffer limit reached\n"); exit(1); }
    jbuf[jlen++] = insn;
}

static void emit_stp_x_pre(int t1, int t2, int rn, int imm) {
    je(0xA9800000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_stp_x(int t1, int t2, int rn, int imm) {
    je(0xA9000000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_ldp_x(int t1, int t2, int rn, int imm) {
    je(0xA9400000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_ldp_x_post(int t1, int t2, int rn, int imm) {
    je(0xA8C00000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}

static void emit_mov_w(int rd, uint32_t val) {
    je(0x52800000u | ((val & 0xFFFFu) << 5) | (uint32_t)rd);
    if (val >> 16)
        je(0x72A00000u | (((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd);
}

static void emit_push_w(int rt) {
    je(0xB9000280u | (uint32_t)rt);
    je(0x91001294u);
}

static void emit_pop_w(int rt) {
    je(0xD1001294u);
    je(0xB9400280u | (uint32_t)rt);
}

static int load_local_to(int slot, int tmp_reg) {
    if (slot < REG_LOCALS) return 22 + slot;
    je(0xB9400260u | ((uint32_t)slot << 10) | (uint32_t)tmp_reg);
    return tmp_reg;
}

static void emit_add_x_imm(int rd, int rn, int imm12) {
    je(0x91000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static void emit_sub_x_imm(int rd, int rn, int imm12) {
    je(0xD1000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static void emit_rt_call(int rt_off) {
    emit_stp_x_pre(30, 31, 31, -16);
    je(0xF94002A9u | (((uint32_t)(rt_off / 8) & 0xFFFu) << 10));
    je(0xD63F0120u);
    emit_ldp_x_post(30, 31, 31, 16);
}

enum { PATCH_B = 0, PATCH_BL = 1, PATCH_BC = 2 };
typedef struct { int jpos; int target_bc; int kind; int cond; } Patch;
static Patch patches[8192];
static int pcount = 0;

static void mark_targets(void) {
    memset(is_target, 0, sizeof(is_target));
    for (int f = 0; f < fcount; f++) is_target[fns[f].addr] = 1;
    for (int i = 0; i < clen; ) {
        int op = code[i++];
        if (op == OP_CONST || op == OP_LOAD || op == OP_STORE) i++;
        else if (op == OP_JMP || op == OP_JZ) { is_target[code[i++]] = 1; }
        else if (op == OP_CALL || op == OP_BUILTIN) i += 2;
    }
}

static int can_fuse(int from, int to) {
    for (int k = from + 1; k < to; k++) if (is_target[k]) return 0;
    return 1;
}

static void run_jit(void) {
    if (has_try_op) { run_vm(); return; }
    jlen = 0; pcount = 0;
    mark_targets();

    emit_stp_x_pre(19, 20, 31, -96);
    emit_stp_x(21, 22, 31, 16);
    emit_stp_x(23, 24, 31, 32);
    emit_stp_x(25, 26, 31, 48);
    emit_stp_x(27, 28, 31, 64);
    emit_stp_x(30, 31, 31, 80);

    je(0xAA0003F3u); /* mov x19, x0 */
    je(0xAA0103F4u); /* mov x20, x1 */
    je(0xAA0203F5u); /* mov x21, x2 */
    for (int r = 0; r < REG_LOCALS; r++) emit_mov_w(22 + r, 0);

    for (int i = 0; i < clen; ) {
        bc_to_jit[i] = jlen;

        if (i + 3 < clen && code[i] == OP_CONST && code[i + 2] == OP_STORE && can_fuse(i, i + 4)) {
            uint32_t c = (uint32_t)code[i + 1];
            int dst = code[i + 3];
            if (dst < REG_LOCALS) emit_mov_w(22 + dst, c);
            else { emit_mov_w(0, c); je(0xB9000260u | ((uint32_t)dst << 10)); }
            i += 4;
            continue;
        }

        if (i + 6 < clen && code[i] == OP_LOAD && code[i + 2] == OP_LOAD &&
            (code[i + 4] == OP_ADD || code[i + 4] == OP_SUB || code[i + 4] == OP_MUL) &&
            code[i + 5] == OP_STORE && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            int rb = load_local_to(code[i + 3], 1);
            int dst = code[i + 6];
            int rd = (dst < REG_LOCALS) ? (22 + dst) : 0;
            int alu = code[i + 4];
            if (alu == OP_ADD) je(0x0B000000u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            else if (alu == OP_SUB) je(0x4B000000u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            else je(0x1B007C00u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            if (dst >= REG_LOCALS) je(0xB9000260u | ((uint32_t)dst << 10) | (uint32_t)rd);
            i += 7;
            continue;
        }

        if (i + 6 < clen && code[i] == OP_LOAD && code[i + 2] == OP_CONST &&
            (code[i + 4] == OP_ADD || code[i + 4] == OP_SUB) &&
            code[i + 5] == OP_STORE && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            int c = code[i + 3];
            int alu = code[i + 4];
            int dst = code[i + 6];
            int rd = (dst < REG_LOCALS) ? (22 + dst) : 0;
            if (c >= 0 && c <= 4095) {
                uint32_t base = (alu == OP_ADD) ? 0x11000000u : 0x51000000u;
                je(base | (((uint32_t)c & 0xFFFu) << 10) | ((uint32_t)ra << 5) | (uint32_t)rd);
            } else {
                emit_mov_w(1, (uint32_t)c);
                uint32_t base = (alu == OP_ADD) ? 0x0B000000u : 0x4B000000u;
                je(base | (1u << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            }
            if (dst >= REG_LOCALS) je(0xB9000260u | ((uint32_t)dst << 10) | (uint32_t)rd);
            i += 7;
            continue;
        }

        if (i + 6 < clen && code[i] == OP_LOAD &&
            (code[i + 2] == OP_CONST || code[i + 2] == OP_LOAD) &&
            (code[i + 4] >= OP_EQ && code[i + 4] <= OP_GE) &&
            code[i + 5] == OP_JZ && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            if (code[i + 2] == OP_CONST) {
                int c = code[i + 3];
                if (c >= 0 && c <= 4095)
                    je(0x7100001Fu | (((uint32_t)c & 0xFFFu) << 10) | ((uint32_t)ra << 5));
                else {
                    emit_mov_w(1, (uint32_t)c);
                    je(0x6B00001Fu | (1u << 16) | ((uint32_t)ra << 5));
                }
            } else {
                int rb = load_local_to(code[i + 3], 1);
                je(0x6B00001Fu | ((uint32_t)rb << 16) | ((uint32_t)ra << 5));
            }
            int cmp = code[i + 4];
            int cond = (cmp == OP_EQ) ? 1 : (cmp == OP_NEQ) ? 0 :
                       (cmp == OP_LT) ? 10 : (cmp == OP_GT) ? 13 :
                       (cmp == OP_LE) ? 12 : 11;
            patches[pcount++] = (Patch){ jlen, code[i + 6], PATCH_BC, cond };
            je(0x54000000u);
            i += 7;
            continue;
        }

        int op = code[i++];
        switch (op) {
            case OP_CONST:
                emit_mov_w(0, (uint32_t)code[i++]);
                emit_push_w(0);
                break;
            case OP_LOAD: {
                int r = load_local_to(code[i++], 0);
                emit_push_w(r);
                break;
            }
            case OP_STORE: {
                int slot = code[i++];
                if (slot < REG_LOCALS) emit_pop_w(22 + slot);
                else { emit_pop_w(0); je(0xB9000260u | ((uint32_t)slot << 10)); }
                break;
            }
            case OP_ADD:
                emit_pop_w(1); emit_pop_w(0); je(0x0B010000u); emit_push_w(0); break;
            case OP_SUB:
                emit_pop_w(1); emit_pop_w(0); je(0x4B010000u); emit_push_w(0); break;
            case OP_MUL:
                emit_pop_w(1); emit_pop_w(0); je(0x1B017C00u); emit_push_w(0); break;
            case OP_DIV:
                emit_pop_w(1); emit_pop_w(0); je(0x1AC10C00u); emit_push_w(0); break;
            case OP_MOD:
                emit_pop_w(1); emit_pop_w(0);
                je(0x1AC10C02u); /* sdiv w2, w0, w1 */
                je(0x1B018040u); /* msub w0, w2, w1, w0 */
                je(0x7100003Fu); /* cmp w1, #0 */
                je(0x1A8003E0u); /* csel w0, wzr, w0, eq */
                emit_push_w(0); break;
            case OP_EQ:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9F17E0u); emit_push_w(0); break;
            case OP_NEQ:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9F07E0u); emit_push_w(0); break;
            case OP_LT:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9FA7E0u); emit_push_w(0); break;
            case OP_GT:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9FD7E0u); emit_push_w(0); break;
            case OP_LE:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9FC7E0u); emit_push_w(0); break;
            case OP_GE:
                emit_pop_w(1); emit_pop_w(0); je(0x6B01001Fu); je(0x1A9FB7E0u); emit_push_w(0); break;
            case OP_AND:
                emit_pop_w(1); emit_pop_w(0);
                je(0x7100001Fu); je(0x1A9F07E0u);
                je(0x7100003Fu); je(0x1A9F07E1u);
                je(0x0A010000u);
                emit_push_w(0); break;
            case OP_OR:
                emit_pop_w(1); emit_pop_w(0);
                je(0x2A010000u);
                je(0x7100001Fu); je(0x1A9F07E0u);
                emit_push_w(0); break;
            case OP_NOT:
                emit_pop_w(0);
                je(0x7100001Fu); je(0x1A9F17E0u);
                emit_push_w(0); break;
            case OP_JMP:
                patches[pcount++] = (Patch){ jlen, code[i++], PATCH_B, 0 };
                je(0x14000000u); break;
            case OP_JZ:
                emit_pop_w(0); je(0x7100001Fu);
                patches[pcount++] = (Patch){ jlen, code[i++], PATCH_BC, 0 };
                je(0x54000000u); break;
            case OP_CALL: {
                int fi = code[i++], argc = code[i++];
                Fn *f = &fns[fi];
                for (int r = 0; r < REG_LOCALS; r++)
                    je(0xB9000260u | ((uint32_t)r << 10) | (uint32_t)(22 + r));
                emit_add_x_imm(19, 19, MAX_LOCALS * 4);
                for (int r = 0; r < REG_LOCALS; r++) emit_mov_w(22 + r, 0);
                for (int k = argc - 1; k >= 0; k--) {
                    int slot = f->params[k];
                    if (slot < REG_LOCALS) emit_pop_w(22 + slot);
                    else { emit_pop_w(0); je(0xB9000260u | ((uint32_t)slot << 10)); }
                }
                emit_stp_x_pre(30, 31, 31, -16);
                patches[pcount++] = (Patch){ jlen, f->addr, PATCH_BL, 0 };
                je(0x94000000u);
                emit_ldp_x_post(30, 31, 31, 16);
                emit_sub_x_imm(19, 19, MAX_LOCALS * 4);
                for (int r = 0; r < REG_LOCALS; r++)
                    je(0xB9400260u | ((uint32_t)r << 10) | (uint32_t)(22 + r));
                break;
            }
            case OP_RET:
                je(0xD65F03C0u); break;
            case OP_BUILTIN: {
                int bid = code[i++], argc = code[i++];
                emit_mov_w(1, 0); emit_mov_w(2, 0); emit_mov_w(3, 0); emit_mov_w(4, 0);
                for (int k = argc; k >= 1; k--) emit_pop_w(k);
                emit_mov_w(0, (uint32_t)bid);
                emit_rt_call(8);
                emit_push_w(0); break;
            }
            case OP_ARR_GET:
                emit_pop_w(1); emit_pop_w(0);
                emit_rt_call(16);
                emit_push_w(0); break;
            case OP_ARR_SET:
                emit_pop_w(2); emit_pop_w(1); emit_pop_w(0);
                emit_rt_call(24); break;
            case OP_DUP:
                emit_pop_w(0); emit_push_w(0); emit_push_w(0); break;
            case OP_POP:
                je(0xD1001294u); break;
            case OP_OUT:
                emit_pop_w(0);
                emit_rt_call(0); break;
            case OP_HALT:
                goto done_emit;
            default:
                fprintf(stderr, "JIT does not support opcode %d yet — falling back to VM\n", op);
                run_vm();
                return;
        }
    }

done_emit:
    bc_to_jit[clen] = jlen;
    emit_ldp_x(30, 31, 31, 80);
    emit_ldp_x(27, 28, 31, 64);
    emit_ldp_x(25, 26, 31, 48);
    emit_ldp_x(23, 24, 31, 32);
    emit_ldp_x(21, 22, 31, 16);
    emit_ldp_x_post(19, 20, 31, 96);
    je(0xD65F03C0u);

    for (int k = 0; k < pcount; k++) {
        int off = bc_to_jit[patches[k].target_bc] - patches[k].jpos;
        if (patches[k].kind == PATCH_B)
            jbuf[patches[k].jpos] = 0x14000000u | ((uint32_t)off & 0x03FFFFFFu);
        else if (patches[k].kind == PATCH_BL)
            jbuf[patches[k].jpos] = 0x94000000u | ((uint32_t)off & 0x03FFFFFFu);
        else
            jbuf[patches[k].jpos] = 0x54000000u | (((uint32_t)off & 0x7FFFFu) << 5) | (uint32_t)patches[k].cond;
    }

    size_t sz = (size_t)jlen * 4;
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap"); exit(1); }
    memcpy(mem, jbuf, sz);
    __builtin___clear_cache((char *)mem, (char *)mem + sz);

    JitRT rt = { jit_print, q_builtin, q_arr_get, q_arr_set };
    int *locals = calloc(1024 * MAX_LOCALS, sizeof(int));
    int *stack = malloc(8192 * sizeof(int));
    typedef void (*JitFn)(int *, int *, JitRT *);
    ((JitFn)mem)(locals, stack, &rt);
    free(locals);
    free(stack);
    munmap(mem, sz);
}
#else
static void run_jit(void) {
    run_vm();
}
#endif

/* ===== INTERACTIVE REPL ===== */

static int run_repl(void) {
    printf("Q'otro %s REPL (type 'exit' to quit)\n", QOTRO_VERSION);
    int *locals = calloc(1024 * MAX_LOCALS, sizeof(int));
    repl_mode = 1;
    char line[4096];
    char acc[16384];
    int acc_len = 0, depth = 0;
    while (1) {
        printf(depth > 0 ? "...   " : "qotro> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        if (depth == 0 && (strcmp(line, "exit\n") == 0 || strcmp(line, "quit\n") == 0 ||
                           strcmp(line, "exit") == 0 || strcmp(line, "quit") == 0)) break;
        int ll = (int)strlen(line);
        if (acc_len + ll + 2 >= (int)sizeof(acc)) { acc_len = 0; depth = 0; continue; }
        memcpy(acc + acc_len, line, (size_t)ll);
        acc_len += ll;
        acc[acc_len] = '\0';
        int in_str = 0;
        for (int i = 0; i < ll; i++) {
            if (line[i] == '"' && (i == 0 || line[i - 1] != '\\')) in_str = !in_str;
            if (!in_str) {
                if (line[i] == '#') break;
                if (line[i] == '{') depth++;
                else if (line[i] == '}') depth--;
            }
        }
        if (depth > 0) continue;
        if (depth < 0) depth = 0;
        int start_ip = clen;
        int saved_fcount = fcount;
        int saved_vcount = scopes[0].count;
        if (setjmp(repl_jmp) == 0) {
            src = acc; cur_line = 1; next_tok();
            while (cur.type != TOK_EOF) parse_stmt();
            emit(OP_HALT);
            run_vm_from(start_ip, locals);
        } else {
            clen = start_ip;
            fcount = saved_fcount;
            scopes[0].count = saved_vcount;
            cur_scope = 0; cur_fn = -1; loop_depth = 0;
        }
        acc_len = 0;
    }
    free(locals);
    return 0;
}

#ifdef _WIN32
static int run_win_update(const char *local_zip) {
    const char *tmp = getenv("TEMP");
    if (!tmp || !tmp[0]) tmp = ".";
    char ps_path[1024];
    snprintf(ps_path, sizeof(ps_path), "%s\\qotro_update.ps1", tmp);
    FILE *f = fopen(ps_path, "wb");
    if (!f) {
        fprintf(stderr, "error: cannot write updater script\n");
        return 1;
    }
    static const char *ps_script =
        "param([string]$LocalZip = '')\r\n"
        "$ErrorActionPreference = 'Stop'\r\n"
        "$d = \"$env:LOCALAPPDATA\\qotro\"\r\n"
        "New-Item -ItemType Directory -Force -Path $d | Out-Null\r\n"
        "$zip = ''; $cleanup = $false\r\n"
        "if ($LocalZip -ne '' -and (Test-Path $LocalZip)) {\r\n"
        "    $zip = (Resolve-Path $LocalZip).Path\r\n"
        "    Write-Host \"Updating from $zip...\"\r\n"
        "} else {\r\n"
        "    $tmp = \"$env:TEMP\\qotro-latest.zip\"\r\n"
        "    if (Test-Path $tmp) { Remove-Item $tmp -Force }\r\n"
        "    $url = 'https://github.com/qetryz-q/qotro/releases/latest/download/qotro-windows.zip'\r\n"
        "    Write-Host \"Downloading latest Q'otro release...\"\r\n"
        "    $ok = $false\r\n"
        "    try {\r\n"
        "        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12\r\n"
        "        $wc = New-Object System.Net.WebClient\r\n"
        "        $wc.Proxy = [System.Net.WebRequest]::GetSystemWebProxy()\r\n"
        "        $wc.Proxy.Credentials = [System.Net.CredentialCache]::DefaultNetworkCredentials\r\n"
        "        $wc.DownloadFile($url, $tmp)\r\n"
        "        if ((Test-Path $tmp) -and ((Get-Item $tmp).Length -gt 10000)) { $ok = $true }\r\n"
        "    } catch {}\r\n"
        "    if (-not $ok) {\r\n"
        "        try {\r\n"
        "            & curl.exe -kfsSL $url -o $tmp 2>$null\r\n"
        "            if ($LASTEXITCODE -eq 0 -and (Test-Path $tmp) -and ((Get-Item $tmp).Length -gt 10000)) { $ok = $true }\r\n"
        "        } catch {}\r\n"
        "    }\r\n"
        "    if ($ok) {\r\n"
        "        $zip = $tmp; $cleanup = $true\r\n"
        "    } else {\r\n"
        "        Write-Host 'Direct download blocked. Checking Downloads folder...'\r\n"
        "        $dl = Get-ChildItem \"$env:USERPROFILE\\Downloads\\qotro-windows*.zip\" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1\r\n"
        "        if ($dl) {\r\n"
        "            $zip = $dl.FullName\r\n"
        "            Write-Host \"Using $($dl.Name) ($($dl.LastWriteTime.ToString('yyyy-MM-dd HH:mm')))\"\r\n"
        "        } else {\r\n"
        "            Write-Host 'Download qotro-windows.zip in your browser from:'\r\n"
        "            Write-Host 'https://github.com/qetryz-q/qotro/releases/latest'\r\n"
        "            Write-Host 'Then run: qotro update'\r\n"
        "            exit 1\r\n"
        "        }\r\n"
        "    }\r\n"
        "}\r\n"
        "$exe = \"$d\\qotro.exe\"; $old = \"$d\\qotro.exe.old\"\r\n"
        "if (Test-Path $old) { Remove-Item $old -Force -ErrorAction SilentlyContinue }\r\n"
        "if (Test-Path $exe) { Move-Item $exe $old -Force }\r\n"
        "Expand-Archive -Path $zip -DestinationPath $d -Force\r\n"
        "if ($cleanup -and (Test-Path $zip)) { Remove-Item $zip -Force -ErrorAction SilentlyContinue }\r\n"
        "$p = [Environment]::GetEnvironmentVariable('Path', 'User')\r\n"
        "if ($p -notlike \"*$d*\") { [Environment]::SetEnvironmentVariable('Path', \"$p;$d\", 'User') }\r\n"
        "if (Test-Path \"$d\\editors\\vscode\") {\r\n"
        "    $vs = \"$env:USERPROFILE\\.vs\\Extensions\\qotro\"\r\n"
        "    $vc = \"$env:USERPROFILE\\.vscode\\extensions\\qotro\"\r\n"
        "    New-Item -ItemType Directory -Force -Path $vs, $vc | Out-Null\r\n"
        "    Copy-Item -Recurse \"$d\\editors\\vscode\\*\" $vs -Force\r\n"
        "    Copy-Item -Recurse \"$d\\editors\\vscode\\*\" $vc -Force\r\n"
        "    if (Test-Path \"$env:USERPROFILE\\.cursor\") {\r\n"
        "        $cu = \"$env:USERPROFILE\\.cursor\\extensions\\qotro\"\r\n"
        "        New-Item -ItemType Directory -Force -Path $cu | Out-Null\r\n"
        "        Copy-Item -Recurse \"$d\\editors\\vscode\\*\" $cu -Force\r\n"
        "    }\r\n"
        "    if (Test-Path \"$env:USERPROFILE\\.vscode-oss\") {\r\n"
        "        $vo = \"$env:USERPROFILE\\.vscode-oss\\extensions\\qotro\"\r\n"
        "        New-Item -ItemType Directory -Force -Path $vo | Out-Null\r\n"
        "        Copy-Item -Recurse \"$d\\editors\\vscode\\*\" $vo -Force\r\n"
        "    }\r\n"
        "}\r\n"
        "if (Test-Path \"$d\\editors\\notepadpp\\qotro.xml\") {\r\n"
        "    $np = \"$env:APPDATA\\Notepad++\\userDefineLangs\"\r\n"
        "    New-Item -ItemType Directory -Force -Path $np | Out-Null\r\n"
        "    Copy-Item \"$d\\editors\\notepadpp\\qotro.xml\" $np -Force\r\n"
        "}\r\n"
        "if (Test-Path \"$d\\editors\\sublime\\Qotro.sublime-syntax\") {\r\n"
        "    foreach ($st in @(\"$env:APPDATA\\Sublime Text\", \"$env:APPDATA\\Sublime Text 3\")) {\r\n"
        "        if (Test-Path $st) {\r\n"
        "            $su = \"$st\\Packages\\User\"\r\n"
        "            New-Item -ItemType Directory -Force -Path $su | Out-Null\r\n"
        "            Copy-Item \"$d\\editors\\sublime\\Qotro.sublime-syntax\" $su -Force\r\n"
        "        }\r\n"
        "    }\r\n"
        "}\r\n"
        "Write-Host 'Updated editor syntax highlighting (Visual Studio, VS Code, Notepad++, Sublime).'\r\n"
        "& \"$d\\qotro.exe\" --version\r\n";
    fwrite(ps_script, 1, strlen(ps_script), f);
    fclose(f);
    char cmd[2048];
    if (local_zip && local_zip[0]) {
        snprintf(cmd, sizeof(cmd),
            "powershell -NoProfile -ExecutionPolicy Bypass -File \"%s\" \"%s\"",
            ps_path, local_zip);
    } else {
        snprintf(cmd, sizeof(cmd),
            "powershell -NoProfile -ExecutionPolicy Bypass -File \"%s\"",
            ps_path);
    }
    int rc = system(cmd);
    remove(ps_path);
    return rc;
}
#endif


/* ===== STANDALONE SINGLE-BINARY BUNDLER (qotro build) ===== */
static const char Q_APP_MAGIC[8] = {'Q','O','T','R','O','A','P','P'};

static int q_get_self_path(const char *argv0, char *out, size_t cap) {
#ifdef _WIN32
    (void)argv0;
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    return (n > 0 && n < (DWORD)cap) ? 1 : 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n > 0) { out[n] = '\0'; return 1; }
    snprintf(out, cap, "%s", argv0 ? argv0 : "qotro");
    return 1;
#endif
}

static char *q_load_embedded_app(const char *argv0) {
    char self_path[1024];
    if (!q_get_self_path(argv0, self_path, sizeof(self_path))) return NULL;
    FILE *f = fopen(self_path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long fsz = ftell(f);
    if (fsz < 12) { fclose(f); return NULL; }
    fseek(f, fsz - 12, SEEK_SET);
    unsigned char tail[12];
    if (fread(tail, 1, 12, f) != 12) { fclose(f); return NULL; }
    if (memcmp(tail + 4, Q_APP_MAGIC, 8) != 0) { fclose(f); return NULL; }
    uint32_t slen = (uint32_t)tail[0] | ((uint32_t)tail[1] << 8) |
                    ((uint32_t)tail[2] << 16) | ((uint32_t)tail[3] << 24);
    if (slen == 0 || (long)slen > fsz - 12 || slen > 16777216u) { fclose(f); return NULL; }
    char *buf = malloc((size_t)slen + 1);
    if (!buf) { fclose(f); return NULL; }
    fseek(f, fsz - 12 - (long)slen, SEEK_SET);
    if (fread(buf, 1, slen, f) != slen) { free(buf); fclose(f); return NULL; }
    buf[slen] = '\0';
    fclose(f);
    return buf;
}

static int q_cmd_build(const char *argv0, const char *in_path, const char *out_path_arg) {
    FILE *sf = fopen(in_path, "rb");
    if (!sf) { fprintf(stderr, "Error: cannot open '%s'\n", in_path); return 1; }
    fseek(sf, 0, SEEK_END);
    long ssz = ftell(sf);
    fseek(sf, 0, SEEK_SET);
    if (ssz <= 0 || ssz > 16777216L) { fclose(sf); fprintf(stderr, "Error: invalid script size\n"); return 1; }
    char *sbuf = malloc((size_t)ssz + 1);
    if (!sbuf) { fclose(sf); return 1; }
    if ((long)fread(sbuf, 1, (size_t)ssz, sf) != ssz) { free(sbuf); fclose(sf); return 1; }
    sbuf[ssz] = '\0';
    fclose(sf);

    /* Validate syntax and types before bundling */
    src = sbuf;
    if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) src += 3;
    if (src[0] == '#' && src[1] == '!') { while (*src && *src != '\n') src++; }
    cur_line = 1; clen = 0; fcount = 0; q_stcount = 0; cur_scope = 0; scopes[0].count = 0;
    next_tok();
    while (cur.type != TOK_EOF) parse_stmt();
    emit(OP_HALT);

    char out_path[1024];
    if (out_path_arg && out_path_arg[0]) {
        snprintf(out_path, sizeof(out_path), "%s", out_path_arg);
    } else {
        const char *base = in_path;
        const char *sl = strrchr(in_path, '/');
        const char *bs = strrchr(in_path, '\\');
        if (sl && sl + 1 > base) base = sl + 1;
        if (bs && bs + 1 > base) base = bs + 1;
        char stem[512];
        snprintf(stem, sizeof(stem), "%s", base);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = '\0';
#ifdef _WIN32
        snprintf(out_path, sizeof(out_path), "%s.exe", stem);
#else
        snprintf(out_path, sizeof(out_path), "%s", stem);
#endif
    }

    char self_path[1024];
    if (!q_get_self_path(argv0, self_path, sizeof(self_path))) {
        free(sbuf); fprintf(stderr, "Error: cannot locate qotro binary\n"); return 1;
    }
    FILE *ef = fopen(self_path, "rb");
    if (!ef) { free(sbuf); fprintf(stderr, "Error: cannot read qotro binary\n"); return 1; }
    fseek(ef, 0, SEEK_END);
    long esz = ftell(ef);
    fseek(ef, 0, SEEK_SET);
    FILE *of = fopen(out_path, "wb");
    if (!of) { fclose(ef); free(sbuf); fprintf(stderr, "Error: cannot create '%s'\n", out_path); return 1; }

    unsigned char chunk[8192];
    long rem = esz;
    while (rem > 0) {
        size_t want = rem > (long)sizeof(chunk) ? sizeof(chunk) : (size_t)rem;
        size_t got = fread(chunk, 1, want, ef);
        if (got == 0) break;
        fwrite(chunk, 1, got, of);
        rem -= (long)got;
    }
    fclose(ef);

    fwrite(sbuf, 1, (size_t)ssz, of);
    uint32_t ulen = (uint32_t)ssz;
    unsigned char tail[12];
    tail[0] = (unsigned char)(ulen & 255u);
    tail[1] = (unsigned char)((ulen >> 8) & 255u);
    tail[2] = (unsigned char)((ulen >> 16) & 255u);
    tail[3] = (unsigned char)((ulen >> 24) & 255u);
    memcpy(tail + 4, Q_APP_MAGIC, 8);
    fwrite(tail, 1, 12, of);
    fclose(of);
    free(sbuf);
#ifndef _WIN32
    chmod(out_path, 0755);
#endif
    printf("Built standalone executable: %s (%ld bytes)\n", out_path, esz + ssz + 12);
    return 0;
}

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    {
        const char *la = getenv("LOCALAPPDATA");
        if (la && la[0]) {
            char oldp[1024];
            snprintf(oldp, sizeof(oldp), "%s\\qotro\\qotro.exe.old", la);
            remove(oldp);
        }
    }
#endif
    q_start_ms = raw_time_ms();
    {
        char *embedded = q_load_embedded_app(argv[0]);
        if (embedded) {
            g_script_argc = argc - 1;
            g_script_argv = argv + 1;
            src = embedded;
            if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) src += 3;
            if (src[0] == '#' && src[1] == '!') { while (*src && *src != '\n') src++; }
            cur_line = 1;
            next_tok();
            while (cur.type != TOK_EOF) parse_stmt();
            emit(OP_HALT);
            run_jit();
            free(embedded);
            return 0;
        }
    }
    if (argc >= 2 && !strcmp(argv[1], "build")) {
        if (argc < 3) { fprintf(stderr, "Usage: qotro build <app.qo> [-o output]\n"); return 1; }
        const char *out_arg = NULL;
        if (argc >= 5 && !strcmp(argv[3], "-o")) out_arg = argv[4];
        return q_cmd_build(argv[0], argv[2], out_arg);
    }
    if (argc >= 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-v"))) {
#if defined(__aarch64__)
        printf("Q'otro %s (aarch64 JIT)\n", QOTRO_VERSION);
#elif defined(_WIN32)
        printf("Q'otro %s (Windows VM)\n", QOTRO_VERSION);
#else
        printf("Q'otro %s (VM)\n", QOTRO_VERSION);
#endif
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "update")) {
#ifdef _WIN32
        return run_win_update(argc >= 3 ? argv[2] : NULL);
#else
        printf("Updating Q'otro from GitHub...\n");
        return system("curl -fsSL https://raw.githubusercontent.com/qetryz-q/qotro/main/install.sh | sh");
#endif
    }
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--repl"))) {
        return run_repl();
    }
    int use_jit = 1;
    const char *path = NULL;
    int path_idx = -1;
    for (int i = 1; i < argc; i++) {
        if (!path && !strcmp(argv[i], "--jit")) use_jit = 1;
        else if (!path && !strcmp(argv[i], "--vm")) use_jit = 0;
        else if (!path) { path = argv[i]; path_idx = i; }
    }
    if (!path) {
        printf("Usage: %s [--vm|--jit] <file.qo> [args...] | --repl | update | --version\n", argv[0]);
        return 1;
    }
    if (path_idx >= 0 && path_idx + 1 < argc) {
        g_script_argc = argc - (path_idx + 1);
        g_script_argv = &argv[path_idx + 1];
    }
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) {
        size_t dl = (size_t)(slash - path);
        if (dl >= sizeof(cur_dir)) dl = sizeof(cur_dir) - 1;
        memcpy(cur_dir, path, dl); cur_dir[dl] = '\0';
    }
    FILE *f = fopen(path, "rb");
    if (!f) { perror("File not found"); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    size_t nr = fread(buf, 1, (size_t)sz, f); buf[nr] = '\0'; fclose(f);
    src = buf;
    if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF) src += 3;
    cur_line = 1; next_tok();
    while (cur.type != TOK_EOF) parse_stmt();
    emit(OP_HALT);
    if (use_jit) run_jit();
    else run_vm();
    free(buf);
    return 0;
}
