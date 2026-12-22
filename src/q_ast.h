/* ===== AST DEFINITIONS (Q'otro v1.0) ===== */

#ifndef Q_AST_H
#define Q_AST_H

typedef enum {
    QAST_INT = 1,
    QAST_FLOAT,
    QAST_BOOL,
    QAST_NIL,
    QAST_STR,
    QAST_INTERP,
    QAST_IDENT,
    QAST_ARR,
    QAST_TUPLE,
    QAST_MAP,
    QAST_RANGE,
    QAST_UNARY,
    QAST_BINARY,
    QAST_PIPE,
    QAST_RPIPE,
    QAST_COMPOSE,
    QAST_CALL,
    QAST_INDEX,
    QAST_FIELD,
    QAST_FN_EXPR,
    QAST_MATCH,
    QAST_RECV,

    QAST_BLOCK,
    QAST_DECL,
    QAST_DESTRUCT,
    QAST_ASSIGN,
    QAST_FN_DECL,
    QAST_FORM_DECL,
    QAST_IF,
    QAST_LOOP,
    QAST_STOP,
    QAST_SKIP,
    QAST_RETURN,
    QAST_GUARD_ARM,
    QAST_EMIT,
    QAST_TRY,
    QAST_THROW,
    QAST_LINK,
    QAST_EXPR_STMT
} QAstKind;

typedef struct QAst QAst;

typedef struct {
    QAst **items;
    int    len;
    int    cap;
} QAstList;

typedef struct {
    char *name;
    char *type_name;   /* NULL if unannotated */
    QAst *default_expr;
} QParamAst;

typedef struct {
    char *name;
    QAst *init_expr;
} QStateAst;

typedef struct {
    char *key;
    QAst *val;
} QAttrAst;

typedef struct {
    char *name;
    char *type_name;
    QAst *default_expr;
} QFieldAst;

typedef enum {
    QPAT_WILD = 1,
    QPAT_BIND,
    QPAT_LIT,
    QPAT_RANGE,
    QPAT_TUPLE,
    QPAT_OR
} QPatKind;

typedef struct QPat QPat;
struct QPat {
    QPatKind kind;
    int      line, col, file_id;
    char    *bind_name;
    QAst    *expr;       /* lit or range start */
    QAst    *expr_end;   /* range end */
    int      inclusive;
    QPat   **subs;
    int      sub_len;
};

typedef struct {
    QPat *pat;
    QAst *guard_expr; /* optional `? cond` */
    QAst *body;       /* block or expr */
    int   is_block;
} QMatchArm;

typedef struct {
    QAst *cond;  /* NULL for `_` else guard */
    QAst *body;
    int   is_block;
    int   is_ret; /* explicit `^ expr` */
} QGuardArm;

typedef struct {
    char    *name;
    char    *owner_form; /* non-NULL for Form::method */
    QParamAst *params;
    int      param_len;
    int      has_self;   /* method syntax (self: T :: ...) */
    char    *ret_type;
    uint32_t attrs;
    int      retry_count;
    QStateAst *states;
    int      state_len;
    QAst    *body;       /* block or expr */
    int      is_expr_body;
    int      is_named_tail;
} QFnAst;

struct QAst {
    QAstKind kind;
    int      line;
    int      col;
    int      file_id;
    union {
        int64_t ival;
        double  fval;
        int     bval;
        struct { char *s; int len; } str;
        struct { QAstList parts; } interp;
        struct { char *name; } ident;
        struct { QAstList items; } list;
        struct { QAstList keys; QAstList vals; } map;
        struct { QAst *start; QAst *end; int inclusive; } range;
        struct { QTokType op; QAst *rhs; } unary;
        struct { QTokType op; QAst *lhs; QAst *rhs; } binary;
        struct { QAst *lhs; QAst *rhs; } pair; /* pipe, rpipe, compose */
        struct { QAst *callee; QAstList args; } call;
        struct { QAst *obj; QAst *idx; } index;
        struct { QAst *obj; char *field; } field;
        QFnAst fn;
        struct { QAst *subject; QMatchArm *arms; int arm_len; } match;
        struct { QAttrAst *attrs; int attr_len; } recv;
        struct { QAstList stmts; } block;
        struct { char *name; char *type_name; QAst *init; int is_const; } decl;
        struct { char **names; int nlen; QAst *init; int is_decl; int is_const; } destruct;
        struct { QAst *target; QTokType op; QAst *val; } assign;
        struct { char *name; QFieldAst *fields; int field_len; } form;
        struct { QAstList conds; QAstList branches; QAst *else_branch; } iff;
        struct {
            int   mode; /* 0 infinite, 1 while, 2 iter 1-var, 3 iter 2-var */
            QAst *cond;
            char *var1;
            char *var2;
            QAst *iter_expr;
            QAst *body;
        } loop;
        struct { QAst *expr; } ret;
        QGuardArm guard_arm;
        struct { QAttrAst *attrs; int attr_len; QAst *expr; } emit;
        struct { QAst *try_body; char *err_var; QAst *catch_body; } try_stmt;
        struct { QAst *expr; } throw_stmt;
        struct { char *path; QAstList linked_stmts; } link;
        struct { QAst *expr; } expr_stmt;
    } as;
};

/* Simple arena allocator for AST nodes (freed in one pass after compile) */
typedef struct QArenaChunk {
    struct QArenaChunk *next;
    size_t cap;
    size_t used;
    unsigned char data[];
} QArenaChunk;

typedef struct {
    QArenaChunk *head;
} QArena;

static void qarena_free(QArena *a) {
    QArenaChunk *c = a->head;
    while (c) {
        QArenaChunk *nx = c->next;
        free(c);
        c = nx;
    }
    a->head = NULL;
}

static void *qarena_alloc(QArena *a, size_t size) {
    size = (size + 7u) & ~7u;
    if (!a->head || a->head->used + size > a->head->cap) {
        size_t cap = size > 65536u ? size : 65536u;
        QArenaChunk *c = (QArenaChunk *)malloc(sizeof(QArenaChunk) + cap);
        if (!c) { perror("malloc"); exit(1); }
        c->next = a->head;
        c->cap = cap;
        c->used = 0;
        a->head = c;
    }
    void *p = a->head->data + a->head->used;
    a->head->used += size;
    memset(p, 0, size);
    return p;
}

static char *qarena_strndup(QArena *a, const char *s, size_t n) {
    char *p = (char *)qarena_alloc(a, n + 1);
    if (n > 0 && s) memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static char *qarena_strdup(QArena *a, const char *s) {
    return qarena_strndup(a, s, strlen(s));
}

static QAst *qast_new(QArena *a, QAstKind kind, int file_id, int line, int col) {
    QAst *n = (QAst *)qarena_alloc(a, sizeof(QAst));
    n->kind = kind;
    n->file_id = file_id;
    n->line = line;
    n->col = col;
    return n;
}

static void qast_list_push(QArena *a, QAstList *l, QAst *item) {
    if (l->len >= l->cap) {
        int ncap = l->cap < 8 ? 8 : l->cap * 2;
        QAst **ni = (QAst **)qarena_alloc(a, (size_t)ncap * sizeof(QAst *));
        if (l->items && l->len > 0) memcpy(ni, l->items, (size_t)l->len * sizeof(QAst *));
        l->items = ni;
        l->cap = ncap;
    }
    l->items[l->len++] = item;
}

#endif
