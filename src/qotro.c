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
#define q_close_sock close
typedef int q_sock_t;
#define Q_BAD_SOCK (-1)
#endif

#define QOTRO_VERSION "0.6.3"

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
    TOK_LBRACKET, TOK_RBRACKET, TOK_COMMA, TOK_COLON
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
    OP_OUT, OP_HALT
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
    BI_MES, BI_AMES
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
        {"mes", BI_MES}, {"ames", BI_AMES}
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

typedef enum { TY_INT = 0, TY_STR = 1, TY_ARR_INT = 2, TY_ARR_STR = 3, TY_MAP = 4, TY_FLOAT = 5, TY_ARR_FLOAT = 6 } QType;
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
        bid == BI_HTTP_BODY || bid == BI_MGET || bid == BI_ENV)
        return TY_STR;
    if (bid == BI_SPLIT || bid == BI_MKEYS || bid == BI_ARGS) return TY_ARR_STR;
    if (bid == BI_ARR) return TY_ARR_INT;
    if (bid == BI_MAP) return TY_MAP;
    if (bid == BI_I2F || bid == BI_FNUM || bid == BI_JSON_FLOAT ||
        bid == BI_FSQRT || bid == BI_FABS || bid == BI_FMIN || bid == BI_FMAX || bid == BI_FCLAMP ||
        bid == BI_MES || bid == BI_AMES) return TY_FLOAT;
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
                if (bi == BI_MSET && argc == 3 && at == TY_INT) { emit(OP_BUILTIN); emit(BI_STR); emit(1); }
                else if (bi == BI_MSET && argc == 3 && at == TY_FLOAT) { emit(OP_BUILTIN); emit(BI_FSTR); emit(1); }
                else if ((bi == BI_MES || bi == BI_AMES) && at == TY_INT) { emit(OP_BUILTIN); emit(BI_I2F); emit(1); }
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

    while (cur.type == TOK_LBRACKET) {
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
    else { fprintf(stderr, "[line %d] Type error: unknown type '%.*s'\n", cur.line, cur.len, cur.start); q_fail(); }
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
        &&L_OUT, &&L_HALT
    };
    int *stack = malloc(8192 * sizeof(int));
    int sp = 0;
    int *bp = locals;
    int ret_ip[1024], csp = 0;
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
