/* ===== 2-PASS BYTECODE COMPILER (Q'otro v1.0) ===== */

typedef struct {
    char *name;
    int   depth;
    int   is_const;
    int   is_captured;
    int   slot;
} QLocalVar;

typedef struct {
    uint8_t is_local;
    uint16_t index;
    uint8_t is_const;
} QUpvalEntry;

typedef struct {
    char *name;
    int   index;
} QStateEntry;

typedef struct {
    int  *breaks;
    int   bcount, bcap;
    int  *skips;
    int   scount, scap;
    int   skip_target; /* -1 until patched */
    int   depth;
} QLoopState;

typedef struct QCompiler {
    struct QCompiler *enclosing;
    QVM       *vm;
    QObjProto *proto;
    int        is_top;
    int        scope_depth;
    int        next_slot;
    int        cur_line, cur_col, cur_file;

    QLocalVar   *locals;
    int          local_count, local_cap;

    QUpvalEntry *upvals;
    int          upval_count, upval_cap;

    QStateEntry *states;
    int          state_count;

    QLoopState  *loops;
    int          loop_count, loop_cap;

    char       **hoisted_globals;
    int          hoisted_len, hoisted_cap;
    int          uid_counter;
} QCompiler;

static void qcomp_init(QCompiler *c, QVM *vm, QCompiler *enclosing, QObjStr *name, int is_top) {
    memset(c, 0, sizeof(*c));
    c->vm = vm;
    c->enclosing = enclosing;
    c->is_top = is_top;
    c->proto = q_proto_new(vm, name);
    q_push_root(vm, (QObj *)c->proto);
    c->uid_counter = enclosing ? enclosing->uid_counter : 0;
}

static void qcomp_free_meta(QCompiler *c) {
    q_pop_roots(c->vm, 1);
    free(c->locals);
    free(c->upvals);
    free(c->states);
    for (int i = 0; i < c->loop_count; i++) {
        free(c->loops[i].breaks);
        free(c->loops[i].skips);
    }
    free(c->loops);
    free(c->hoisted_globals);
}

static int qcomp_emit(QCompiler *c, int32_t word) {
    QObjProto *p = c->proto;
    if (p->code_len >= p->code_cap) {
        int nc = p->code_cap < 64 ? 64 : p->code_cap * 2;
        p->code = (int32_t *)realloc(p->code, (size_t)nc * sizeof(int32_t));
        p->locs = (QLoc *)realloc(p->locs, (size_t)nc * sizeof(QLoc));
        if (!p->code || !p->locs) { perror("realloc"); exit(1); }
        p->code_cap = nc;
        p->locs_cap = nc;
    }
    int pos = p->code_len++;
    p->code[pos] = word;
    p->locs[pos] = (QLoc){ c->cur_line, c->cur_col, c->cur_file };
    return pos;
}

static int qcomp_emit_jmp(QCompiler *c, int op) {
    qcomp_emit(c, op);
    return qcomp_emit(c, 0);
}

static void qcomp_patch(QCompiler *c, int patch_pos, int target) {
    c->proto->code[patch_pos] = target;
}

static int qcomp_add_const(QCompiler *c, QVal v) {
    QObjProto *p = c->proto;
    for (int i = 0; i < p->const_len; i++) {
        if (p->consts[i].tag == v.tag) {
            if (Q_IS_INT(v) && p->consts[i].as.i == v.as.i) return i;
            if (Q_IS_OBJ_TYPE(v, QOBJ_STR) && Q_IS_OBJ_TYPE(p->consts[i], QOBJ_STR) &&
                q_str_eq((QObjStr *)v.as.o, (QObjStr *)p->consts[i].as.o))
                return i;
        }
    }
    if (p->const_len >= p->const_cap) {
        int nc = p->const_cap < 32 ? 32 : p->const_cap * 2;
        p->consts = (QVal *)realloc(p->consts, (size_t)nc * sizeof(QVal));
        if (!p->consts) { perror("realloc"); exit(1); }
        p->const_cap = nc;
    }
    int idx = p->const_len++;
    p->consts[idx] = v;
    return idx;
}

static int qcomp_str_const(QCompiler *c, const char *s) {
    QObjStr *st = q_str_cstr(c->vm, s);
    return qcomp_add_const(c, Q_OBJ(st));
}

static int qcomp_add_local(QCompiler *c, const char *name, int is_const) {
    if (c->local_count >= c->local_cap) {
        int nc = c->local_cap < 32 ? 32 : c->local_cap * 2;
        c->locals = (QLocalVar *)realloc(c->locals, (size_t)nc * sizeof(QLocalVar));
        c->local_cap = nc;
    }
    int slot = c->next_slot++;
    if (c->next_slot > c->proto->max_locals) c->proto->max_locals = c->next_slot;
    c->locals[c->local_count++] = (QLocalVar){ (char *)name, c->scope_depth, is_const, 0, slot };
    return slot;
}

static int qcomp_add_hidden(QCompiler *c) {
    return qcomp_add_local(c, "", 0);
}

static int qcomp_resolve_local(QCompiler *c, const char *name, int *out_const) {
    for (int i = c->local_count - 1; i >= 0; i--) {
        if (c->locals[i].name[0] && strcmp(c->locals[i].name, name) == 0) {
            if (out_const) *out_const = c->locals[i].is_const;
            return c->locals[i].slot;
        }
    }
    return -1;
}

static int qcomp_resolve_state(QCompiler *c, const char *name) {
    for (int i = 0; i < c->state_count; i++) {
        if (strcmp(c->states[i].name, name) == 0) return c->states[i].index;
    }
    return -1;
}

static int qcomp_add_upval(QCompiler *c, uint8_t is_local, uint16_t index, uint8_t is_const) {
    for (int i = 0; i < c->upval_count; i++) {
        if (c->upvals[i].is_local == is_local && c->upvals[i].index == index)
            return i;
    }
    if (c->upval_count >= c->upval_cap) {
        int nc = c->upval_cap < 8 ? 8 : c->upval_cap * 2;
        c->upvals = (QUpvalEntry *)realloc(c->upvals, (size_t)nc * sizeof(QUpvalEntry));
        c->upval_cap = nc;
    }
    int idx = c->upval_count++;
    c->upvals[idx] = (QUpvalEntry){ is_local, index, is_const };
    return idx;
}

static int qcomp_resolve_upval(QCompiler *c, const char *name, int *out_const) {
    if (!c->enclosing) return -1;
    int ic = 0;
    int loc = qcomp_resolve_local(c->enclosing, name, &ic);
    if (loc >= 0) {
        for (int i = c->enclosing->local_count - 1; i >= 0; i--) {
            if (c->enclosing->locals[i].slot == loc) {
                c->enclosing->locals[i].is_captured = 1;
                break;
            }
        }
        if (out_const) *out_const = ic;
        return qcomp_add_upval(c, 1, (uint16_t)loc, (uint8_t)ic);
    }
    int uv = qcomp_resolve_upval(c->enclosing, name, &ic);
    if (uv >= 0) {
        if (out_const) *out_const = ic;
        return qcomp_add_upval(c, 0, (uint16_t)uv, (uint8_t)ic);
    }
    return -1;
}

static QTypeSpec qcomp_parse_typespec(QVM *vm, const char *tname) {
    QTypeSpec s = { QTYPE_ANY, NULL };
    if (!tname) return s;
    if (!strcmp(tname, "any")) s.tag = QTYPE_ANY;
    else if (!strcmp(tname, "int")) s.tag = QTYPE_INT;
    else if (!strcmp(tname, "float")) s.tag = QTYPE_FLOAT;
    else if (!strcmp(tname, "bool")) s.tag = QTYPE_BOOL;
    else if (!strcmp(tname, "str")) s.tag = QTYPE_STR;
    else if (!strcmp(tname, "arr")) s.tag = QTYPE_ARR;
    else if (!strcmp(tname, "tuple")) s.tag = QTYPE_TUPLE;
    else if (!strcmp(tname, "map")) s.tag = QTYPE_MAP;
    else if (!strcmp(tname, "range")) s.tag = QTYPE_RANGE;
    else if (!strcmp(tname, "fn")) s.tag = QTYPE_FN;
    else if (!strcmp(tname, "nil")) s.tag = QTYPE_NIL;
    else if (!strcmp(tname, "bytes")) s.tag = QTYPE_BYTES;
    else { s.tag = QTYPE_FORM; s.form_name = q_str_cstr(vm, tname); }
    return s;
}

static void qcomp_begin_scope(QCompiler *c) { c->scope_depth++; }

static void qcomp_end_scope(QCompiler *c) {
    while (c->local_count > 0 && c->locals[c->local_count - 1].depth == c->scope_depth) {
        QLocalVar *lv = &c->locals[c->local_count - 1];
        if (lv->is_captured) {
            qcomp_emit(c, QOP_CLOSE_UPVAL);
            qcomp_emit(c, lv->slot);
        }
        c->local_count--;
    }
    c->scope_depth--;
}

static void qcomp_emit_loop_pop_scopes(QCompiler *c, int target_depth) {
    for (int i = c->local_count - 1; i >= 0 && c->locals[i].depth > target_depth; i--) {
        if (c->locals[i].is_captured) {
            qcomp_emit(c, QOP_CLOSE_UPVAL);
            qcomp_emit(c, c->locals[i].slot);
        }
    }
}

static void qcomp_set_loc(QCompiler *c, QAst *n) {
    c->cur_line = n->line;
    c->cur_col = n->col;
    c->cur_file = n->file_id;
}

static void qcomp_expr(QCompiler *c, QAst *n);
static void qcomp_stmt(QCompiler *c, QAst *n);

static void qcomp_hoist_list(QCompiler *c, QAstList *stmts) {
    for (int i = 0; i < stmts->len; i++) {
        QAst *s = stmts->items[i];
        if (s->kind == QAST_LINK) {
            qcomp_hoist_list(c, &s->as.link.linked_stmts);
        } else if (s->kind == QAST_FN_DECL && !s->as.fn.owner_form && s->as.fn.name) {
            if (!c->is_top || c->scope_depth > 0) {
                if (qcomp_resolve_local(c, s->as.fn.name, NULL) < 0) {
                    int slot = qcomp_add_local(c, s->as.fn.name, 0);
                    qcomp_emit(c, QOP_NIL);
                    qcomp_emit(c, QOP_STORE);
                    qcomp_emit(c, slot);
                }
            } else {
                int k = qcomp_str_const(c, s->as.fn.name);
                qcomp_emit(c, QOP_NIL);
                qcomp_emit(c, QOP_DEF_GLOBAL);
                qcomp_emit(c, k);
            }
        }
    }
}

static uint8_t q_type_to_fast_tag(QTypeTag tag) {
    switch (tag) {
        case QTYPE_ANY:   return 255;
        case QTYPE_INT:   return (uint8_t)QVAL_INT;
        case QTYPE_FLOAT: return (uint8_t)QVAL_FLOAT;
        case QTYPE_BOOL:  return (uint8_t)QVAL_BOOL;
        default:          return 254;
    }
}

static void q_proto_update_fast_call(QObjProto *p) {
    p->fast_call = 0;
    p->fast_ret_tag = 255;
    for (int i = 0; i < 4; i++) p->fast_param_tags[i] = 255;
    if (p->attrs != 0 || p->has_try || p->arity != p->min_arity || p->arity > 4) return;
    for (int i = 0; i < p->arity; i++) {
        uint8_t t = q_type_to_fast_tag(p->param_types ? p->param_types[i].tag : QTYPE_ANY);
        if (t == 254) return;
        p->fast_param_tags[i] = t;
    }
    if (p->has_ret_type) {
        uint8_t rt = q_type_to_fast_tag(p->ret_type.tag);
        if (rt == 254) return;
        p->fast_ret_tag = rt;
    }
    p->fast_call = 1;
}

static void qcomp_compile_fn(QCompiler *c, QFnAst *fn, int line, int col, int file_id) {
    c->cur_line = line; c->cur_col = col; c->cur_file = file_id;
    QObjStr *fname = q_str_cstr(c->vm, fn->name ? fn->name : "<lambda>");
    QCompiler sub;
    qcomp_init(&sub, c->vm, c, fname, 0);
    sub.cur_line = line; sub.cur_col = col; sub.cur_file = file_id;
    sub.scope_depth = 1;

    QObjProto *sp = sub.proto;
    if (fn->owner_form) sp->owner_form = q_str_cstr(c->vm, fn->owner_form);
    sp->arity = fn->param_len;
    sp->attrs = fn->attrs;
    sp->retry_count = fn->retry_count > 0 ? fn->retry_count : 3;
    if (fn->ret_type) {
        sp->has_ret_type = 1;
        sp->ret_type = qcomp_parse_typespec(c->vm, fn->ret_type);
    }
    if (fn->param_len > 0) {
        sp->param_types = (QTypeSpec *)calloc((size_t)fn->param_len, sizeof(QTypeSpec));
        sp->param_has_default = (int *)calloc((size_t)fn->param_len, sizeof(int));
        sp->default_addrs = (int *)malloc((size_t)fn->param_len * sizeof(int));
    }

    int min_arity = 0;
    for (int i = 0; i < fn->param_len; i++) {
        qcomp_add_local(&sub, fn->params[i].name, 0);
        sp->param_types[i] = qcomp_parse_typespec(c->vm, fn->params[i].type_name);
        if (fn->params[i].default_expr) {
            sp->param_has_default[i] = 1;
        } else {
            min_arity = i + 1;
        }
        sp->default_addrs[i] = -1;
    }
    sp->min_arity = min_arity;

    /* Default parameter prologue: skipped when caller passed >= i+1 args */
    for (int i = 0; i < fn->param_len; i++) {
        if (fn->params[i].default_expr) {
            qcomp_emit(&sub, QOP_CHECK_DEFAULT);
            qcomp_emit(&sub, i);
            int skip = qcomp_emit(&sub, 0);
            qcomp_expr(&sub, fn->params[i].default_expr);
            qcomp_emit(&sub, QOP_STORE);
            qcomp_emit(&sub, i);
            qcomp_patch(&sub, skip, sub.proto->code_len);
        }
    }

    /* Register <state: ...> variables on sub-compiler */
    if (fn->state_len > 0) {
        sp->state_count = fn->state_len;
        sub.state_count = fn->state_len;
        sub.states = (QStateEntry *)malloc((size_t)fn->state_len * sizeof(QStateEntry));
        for (int i = 0; i < fn->state_len; i++) {
            sub.states[i].name = fn->states[i].name;
            sub.states[i].index = i;
        }
    }

    if (fn->is_expr_body) {
        qcomp_expr(&sub, fn->body);
        qcomp_emit(&sub, QOP_RET);
    } else {
        qcomp_hoist_list(&sub, &fn->body->as.block.stmts);
        for (int i = 0; i < fn->body->as.block.stmts.len; i++) {
            qcomp_stmt(&sub, fn->body->as.block.stmts.items[i]);
        }
        qcomp_emit(&sub, QOP_NIL);
        qcomp_emit(&sub, QOP_RET);
    }

    sp->upval_count = sub.upval_count;
    if (sub.upval_count > 0) {
        sp->upvals = (QUpvalDesc *)malloc((size_t)sub.upval_count * sizeof(QUpvalDesc));
        for (int i = 0; i < sub.upval_count; i++) {
            sp->upvals[i].is_local = sub.upvals[i].is_local;
            sp->upvals[i].index = sub.upvals[i].index;
        }
    }
    q_proto_update_fast_call(sp);
    c->uid_counter = sub.uid_counter;

    /* Attach child proto to parent */
    QObjProto *pp = c->proto;
    if (pp->child_len >= pp->child_cap) {
        int nc = pp->child_cap < 8 ? 8 : pp->child_cap * 2;
        pp->children = (QObjProto **)realloc(pp->children, (size_t)nc * sizeof(QObjProto *));
        pp->child_cap = nc;
    }
    int child_idx = pp->child_len++;
    pp->children[child_idx] = sp;

    qcomp_free_meta(&sub);

    /* Evaluate <state: ...> initializers in enclosing scope onto the stack */
    for (int i = 0; i < fn->state_len; i++) {
        qcomp_expr(c, fn->states[i].init_expr);
    }

    qcomp_emit(c, QOP_CLOSURE);
    qcomp_emit(c, child_idx);
    qcomp_emit(c, fn->state_len);
}

typedef struct { int *items; int len; int cap; } QIntVec;
static void qiv_push(QIntVec *v, int x) {
    if (v->len >= v->cap) {
        v->cap = v->cap < 8 ? 8 : v->cap * 2;
        v->items = (int *)realloc(v->items, (size_t)v->cap * sizeof(int));
    }
    v->items[v->len++] = x;
}

static void qcomp_match_pat(QCompiler *c, QPat *pat, int subj_slot, QIntVec *fails) {
    switch (pat->kind) {
        case QPAT_WILD:
            break;
        case QPAT_BIND: {
            int slot = qcomp_add_local(c, pat->bind_name, 0);
            qcomp_emit(c, QOP_LOAD);
            qcomp_emit(c, subj_slot);
            qcomp_emit(c, QOP_STORE);
            qcomp_emit(c, slot);
            break;
        }
        case QPAT_LIT: {
            qcomp_emit(c, QOP_LOAD);
            qcomp_emit(c, subj_slot);
            qcomp_expr(c, pat->expr);
            qcomp_emit(c, QOP_EQ);
            qiv_push(fails, qcomp_emit_jmp(c, QOP_JZ));
            break;
        }
        case QPAT_RANGE: {
            qcomp_emit(c, QOP_LOAD);
            qcomp_emit(c, subj_slot);
            qcomp_expr(c, pat->expr);
            qcomp_expr(c, pat->expr_end);
            qcomp_emit(c, QOP_BUILD_RANGE);
            qcomp_emit(c, pat->inclusive);
            qcomp_emit(c, QOP_MATCH_RANGE);
            qiv_push(fails, qcomp_emit_jmp(c, QOP_JZ));
            break;
        }
        case QPAT_TUPLE: {
            qcomp_emit(c, QOP_LOAD);
            qcomp_emit(c, subj_slot);
            qcomp_emit(c, QOP_MATCH_CHECK_TUPLE);
            qcomp_emit(c, pat->sub_len);
            qiv_push(fails, qcomp_emit_jmp(c, QOP_JZ));
            for (int i = 0; i < pat->sub_len; i++) {
                int tmp = qcomp_add_hidden(c);
                qcomp_emit(c, QOP_LOAD);
                qcomp_emit(c, subj_slot);
                int ki = qcomp_add_const(c, Q_INT(i));
                qcomp_emit(c, QOP_CONST);
                qcomp_emit(c, ki);
                qcomp_emit(c, QOP_INDEX_GET);
                qcomp_emit(c, QOP_STORE);
                qcomp_emit(c, tmp);
                qcomp_match_pat(c, pat->subs[i], tmp, fails);
            }
            break;
        }
        case QPAT_OR: {
            QIntVec oks = { NULL, 0, 0 };
            for (int i = 0; i < pat->sub_len; i++) {
                QIntVec sub_fails = { NULL, 0, 0 };
                qcomp_match_pat(c, pat->subs[i], subj_slot, &sub_fails);
                qiv_push(&oks, qcomp_emit_jmp(c, QOP_JMP));
                for (int k = 0; k < sub_fails.len; k++)
                    qcomp_patch(c, sub_fails.items[k], c->proto->code_len);
                free(sub_fails.items);
            }
            qiv_push(fails, qcomp_emit_jmp(c, QOP_JMP));
            for (int k = 0; k < oks.len; k++)
                qcomp_patch(c, oks.items[k], c->proto->code_len);
            free(oks.items);
            break;
        }
    }
}

static void qcomp_emit_call_pipe(QCompiler *c, QAst *lhs, QAst *rhs) {
    if (rhs->kind == QAST_EMIT) {
        qcomp_expr(c, lhs);
        for (int i = 0; i < rhs->as.emit.attr_len; i++) {
            int kk = qcomp_str_const(c, rhs->as.emit.attrs[i].key);
            qcomp_emit(c, QOP_CONST); qcomp_emit(c, kk);
            qcomp_expr(c, rhs->as.emit.attrs[i].val);
        }
        qcomp_emit(c, QOP_EMIT);
        qcomp_emit(c, rhs->as.emit.attr_len);
        qcomp_emit(c, QOP_NIL);
        return;
    }
    if (rhs->kind == QAST_CALL) {
        qcomp_expr(c, rhs->as.call.callee);
        qcomp_expr(c, lhs);
        for (int i = 0; i < rhs->as.call.args.len; i++)
            qcomp_expr(c, rhs->as.call.args.items[i]);
        qcomp_emit(c, QOP_CALL);
        qcomp_emit(c, rhs->as.call.args.len + 1);
        return;
    }
    qcomp_expr(c, rhs);
    qcomp_expr(c, lhs);
    qcomp_emit(c, QOP_CALL);
    qcomp_emit(c, 1);
}

static int qcomp_try_const(QAst *n, QVal *out) {
    if (!n) return 0;
    if (n->kind == QAST_INT) { *out = Q_INT(n->as.ival); return 1; }
    if (n->kind == QAST_FLOAT) { *out = Q_FLOAT(n->as.fval); return 1; }
    if (n->kind == QAST_UNARY && n->as.unary.op == QTOK_MINUS) {
        QVal r;
        if (!qcomp_try_const(n->as.unary.rhs, &r)) return 0;
        if (Q_IS_INT(r)) {
            if (r.as.i == INT64_MIN) return 0;
            *out = Q_INT(-r.as.i);
            return 1;
        }
        if (Q_IS_FLOAT(r)) { *out = Q_FLOAT(-r.as.f); return 1; }
        return 0;
    }
    if (n->kind == QAST_BINARY) {
        QTokType op = n->as.binary.op;
        if (op != QTOK_PLUS && op != QTOK_MINUS && op != QTOK_STAR) return 0;
        QVal a, b;
        if (!qcomp_try_const(n->as.binary.lhs, &a) || !qcomp_try_const(n->as.binary.rhs, &b)) return 0;
        if (Q_IS_INT(a) && Q_IS_INT(b)) {
            int64_t r = 0;
            if (op == QTOK_PLUS) {
                if (__builtin_add_overflow(a.as.i, b.as.i, &r)) return 0;
            } else if (op == QTOK_MINUS) {
                if (__builtin_sub_overflow(a.as.i, b.as.i, &r)) return 0;
            } else {
                if (__builtin_mul_overflow(a.as.i, b.as.i, &r)) return 0;
            }
            *out = Q_INT(r);
            return 1;
        }
        double da = q_as_double(a), db = q_as_double(b);
        *out = Q_FLOAT(op == QTOK_PLUS ? da + db : (op == QTOK_MINUS ? da - db : da * db));
        return 1;
    }
    return 0;
}

static void qcomp_expr(QCompiler *c, QAst *n) {
    qcomp_set_loc(c, n);
    switch (n->kind) {
        case QAST_INT: {
            int k = qcomp_add_const(c, Q_INT(n->as.ival));
            qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
            break;
        }
        case QAST_FLOAT: {
            int k = qcomp_add_const(c, Q_FLOAT(n->as.fval));
            qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
            break;
        }
        case QAST_BOOL:
            qcomp_emit(c, n->as.bval ? QOP_TRUE : QOP_FALSE);
            break;
        case QAST_NIL:
            qcomp_emit(c, QOP_NIL);
            break;
        case QAST_STR: {
            QObjStr *st = q_str_new(c->vm, n->as.str.s, n->as.str.len);
            int k = qcomp_add_const(c, Q_OBJ(st));
            qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
            break;
        }
        case QAST_INTERP: {
            int cnt = n->as.interp.parts.len;
            if (cnt == 0) {
                int k = qcomp_str_const(c, "");
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
                break;
            }
            int ek = qcomp_str_const(c, "");
            qcomp_emit(c, QOP_CONST); qcomp_emit(c, ek);
            for (int i = 0; i < cnt; i++) {
                qcomp_expr(c, n->as.interp.parts.items[i]);
                qcomp_emit(c, QOP_ADD);
            }
            break;
        }
        case QAST_IDENT: {
            int si = qcomp_resolve_state(c, n->as.ident.name);
            if (si >= 0) { qcomp_emit(c, QOP_GET_STATE); qcomp_emit(c, si); break; }
            int loc = qcomp_resolve_local(c, n->as.ident.name, NULL);
            if (loc >= 0) { qcomp_emit(c, QOP_LOAD); qcomp_emit(c, loc); break; }
            int uv = qcomp_resolve_upval(c, n->as.ident.name, NULL);
            if (uv >= 0) { qcomp_emit(c, QOP_GET_UPVAL); qcomp_emit(c, uv); break; }
            int k = qcomp_str_const(c, n->as.ident.name);
            qcomp_emit(c, QOP_GET_GLOBAL); qcomp_emit(c, k);
            break;
        }
        case QAST_ARR: {
            for (int i = 0; i < n->as.list.items.len; i++)
                qcomp_expr(c, n->as.list.items.items[i]);
            qcomp_emit(c, QOP_BUILD_ARR); qcomp_emit(c, n->as.list.items.len);
            break;
        }
        case QAST_TUPLE: {
            for (int i = 0; i < n->as.list.items.len; i++)
                qcomp_expr(c, n->as.list.items.items[i]);
            qcomp_emit(c, QOP_BUILD_TUPLE); qcomp_emit(c, n->as.list.items.len);
            break;
        }
        case QAST_MAP: {
            for (int i = 0; i < n->as.map.keys.len; i++) {
                qcomp_expr(c, n->as.map.keys.items[i]);
                qcomp_expr(c, n->as.map.vals.items[i]);
            }
            qcomp_emit(c, QOP_BUILD_MAP); qcomp_emit(c, n->as.map.keys.len);
            break;
        }
        case QAST_RANGE: {
            qcomp_expr(c, n->as.range.start);
            qcomp_expr(c, n->as.range.end);
            qcomp_emit(c, QOP_BUILD_RANGE); qcomp_emit(c, n->as.range.inclusive);
            break;
        }
        case QAST_UNARY: {
            QVal cv;
            if (qcomp_try_const(n, &cv)) {
                int k = qcomp_add_const(c, cv);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
                break;
            }
            qcomp_expr(c, n->as.unary.rhs);
            qcomp_emit(c, n->as.unary.op == QTOK_MINUS ? QOP_NEG : QOP_NOT);
            break;
        }
        case QAST_BINARY: {
            QVal cv;
            if (qcomp_try_const(n, &cv)) {
                int k = qcomp_add_const(c, cv);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, k);
                break;
            }
            QTokType op = n->as.binary.op;
            if (op == QTOK_AND) {
                qcomp_expr(c, n->as.binary.lhs);
                int j = qcomp_emit_jmp(c, QOP_JZ_KEEP);
                qcomp_emit(c, QOP_POP);
                qcomp_expr(c, n->as.binary.rhs);
                qcomp_patch(c, j, c->proto->code_len);
                break;
            }
            if (op == QTOK_OR) {
                qcomp_expr(c, n->as.binary.lhs);
                int j = qcomp_emit_jmp(c, QOP_JNZ_KEEP);
                qcomp_emit(c, QOP_POP);
                qcomp_expr(c, n->as.binary.rhs);
                qcomp_patch(c, j, c->proto->code_len);
                break;
            }
            qcomp_expr(c, n->as.binary.lhs);
            qcomp_expr(c, n->as.binary.rhs);
            switch (op) {
                case QTOK_PLUS:  qcomp_emit(c, QOP_ADD); break;
                case QTOK_MINUS: qcomp_emit(c, QOP_SUB); break;
                case QTOK_STAR:  qcomp_emit(c, QOP_MUL); break;
                case QTOK_SLASH: qcomp_emit(c, QOP_DIV); break;
                case QTOK_MOD:   qcomp_emit(c, QOP_MOD); break;
                case QTOK_MES:   qcomp_emit(c, QOP_MES); break;
                case QTOK_EQEQ:  qcomp_emit(c, QOP_EQ);  break;
                case QTOK_NEQ:   qcomp_emit(c, QOP_NEQ); break;
                case QTOK_LT:    qcomp_emit(c, QOP_LT);  break;
                case QTOK_GT:    qcomp_emit(c, QOP_GT);  break;
                case QTOK_LE:    qcomp_emit(c, QOP_LE);  break;
                case QTOK_GE:    qcomp_emit(c, QOP_GE);  break;
                default: break;
            }
            break;
        }
        case QAST_PIPE:
            qcomp_emit_call_pipe(c, n->as.pair.lhs, n->as.pair.rhs);
            break;
        case QAST_RPIPE:
            qcomp_emit_call_pipe(c, n->as.pair.rhs, n->as.pair.lhs);
            break;
        case QAST_COMPOSE:
            qcomp_expr(c, n->as.pair.lhs);
            qcomp_expr(c, n->as.pair.rhs);
            qcomp_emit(c, QOP_COMPOSE);
            break;
        case QAST_CALL: {
            if (n->as.call.callee->kind == QAST_FIELD) {
                QAst *fld = n->as.call.callee;
                qcomp_expr(c, fld->as.field.obj);
                for (int i = 0; i < n->as.call.args.len; i++)
                    qcomp_expr(c, n->as.call.args.items[i]);
                int k = qcomp_str_const(c, fld->as.field.field);
                qcomp_emit(c, QOP_CALL_METHOD);
                qcomp_emit(c, k);
                qcomp_emit(c, n->as.call.args.len);
            } else {
                qcomp_expr(c, n->as.call.callee);
                for (int i = 0; i < n->as.call.args.len; i++)
                    qcomp_expr(c, n->as.call.args.items[i]);
                qcomp_emit(c, QOP_CALL);
                qcomp_emit(c, n->as.call.args.len);
            }
            break;
        }
        case QAST_INDEX:
            qcomp_expr(c, n->as.index.obj);
            qcomp_expr(c, n->as.index.idx);
            qcomp_emit(c, QOP_INDEX_GET);
            break;
        case QAST_FIELD: {
            qcomp_expr(c, n->as.field.obj);
            int k = qcomp_str_const(c, n->as.field.field);
            qcomp_emit(c, QOP_GET_METHOD);
            qcomp_emit(c, k);
            break;
        }
        case QAST_FN_EXPR:
            qcomp_compile_fn(c, &n->as.fn, n->line, n->col, n->file_id);
            break;
        case QAST_RECV: {
            for (int i = 0; i < n->as.recv.attr_len; i++) {
                int kk = qcomp_str_const(c, n->as.recv.attrs[i].key);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, kk);
                qcomp_expr(c, n->as.recv.attrs[i].val);
            }
            qcomp_emit(c, QOP_RECV);
            qcomp_emit(c, n->as.recv.attr_len);
            break;
        }
        case QAST_MATCH: {
            qcomp_begin_scope(c);
            int subj = qcomp_add_hidden(c);
            qcomp_expr(c, n->as.match.subject);
            qcomp_emit(c, QOP_STORE); qcomp_emit(c, subj);

            QIntVec end_jmps = { NULL, 0, 0 };
            for (int i = 0; i < n->as.match.arm_len; i++) {
                QMatchArm *arm = &n->as.match.arms[i];
                qcomp_begin_scope(c);
                QIntVec fails = { NULL, 0, 0 };
                qcomp_match_pat(c, arm->pat, subj, &fails);
                if (arm->guard_expr) {
                    qcomp_expr(c, arm->guard_expr);
                    qiv_push(&fails, qcomp_emit_jmp(c, QOP_JZ));
                }
                if (arm->is_block) {
                    QAstList *sl = &arm->body->as.block.stmts;
                    if (sl->len == 0) {
                        qcomp_emit(c, QOP_NIL);
                    } else {
                        for (int s = 0; s < sl->len; s++) {
                            if (s == sl->len - 1 && sl->items[s]->kind == QAST_EXPR_STMT)
                                qcomp_expr(c, sl->items[s]->as.expr_stmt.expr);
                            else {
                                qcomp_stmt(c, sl->items[s]);
                                if (s == sl->len - 1) qcomp_emit(c, QOP_NIL);
                            }
                        }
                    }
                } else {
                    qcomp_expr(c, arm->body);
                }
                qcomp_end_scope(c);
                qiv_push(&end_jmps, qcomp_emit_jmp(c, QOP_JMP));
                for (int k = 0; k < fails.len; k++)
                    qcomp_patch(c, fails.items[k], c->proto->code_len);
                free(fails.items);
            }
            qcomp_emit(c, QOP_NIL);
            for (int k = 0; k < end_jmps.len; k++)
                qcomp_patch(c, end_jmps.items[k], c->proto->code_len);
            free(end_jmps.items);
            qcomp_end_scope(c);
            break;
        }
        default:
            q_compile_error(c->vm, n->file_id, n->line, n->col, "Internal compiler error: unexpected expr node %d", n->kind);
    }
}

static void qcomp_store_var(QCompiler *c, const char *name, int line, int col, int file_id) {
    int si = qcomp_resolve_state(c, name);
    if (si >= 0) {
        qcomp_emit(c, QOP_SET_STATE); qcomp_emit(c, si);
        return;
    }
    int is_c = 0;
    int loc = qcomp_resolve_local(c, name, &is_c);
    if (loc >= 0) {
        if (is_c) q_compile_error(c->vm, file_id, line, col, "Error: cannot reassign constant '%s'", name);
        qcomp_emit(c, QOP_STORE); qcomp_emit(c, loc);
        return;
    }
    int uv = qcomp_resolve_upval(c, name, &is_c);
    if (uv >= 0) {
        if (is_c) q_compile_error(c->vm, file_id, line, col, "Error: cannot reassign constant '%s'", name);
        qcomp_emit(c, QOP_SET_UPVAL); qcomp_emit(c, uv);
        return;
    }
    int k = qcomp_str_const(c, name);
    qcomp_emit(c, QOP_SET_GLOBAL); qcomp_emit(c, k);
}

static void qcomp_decl_var(QCompiler *c, const char *name, int is_const) {
    if (!c->is_top || c->scope_depth > 0) {
        int slot = qcomp_add_local(c, name, is_const);
        qcomp_emit(c, QOP_STORE); qcomp_emit(c, slot);
    } else {
        int k = qcomp_str_const(c, name);
        qcomp_emit(c, is_const ? QOP_DEF_GLOBAL_CONST : QOP_DEF_GLOBAL);
        qcomp_emit(c, k);
    }
}

static void qcomp_block_stmts(QCompiler *c, QAst *blk, int new_scope) {
    if (new_scope) qcomp_begin_scope(c);
    qcomp_hoist_list(c, &blk->as.block.stmts);
    for (int i = 0; i < blk->as.block.stmts.len; i++)
        qcomp_stmt(c, blk->as.block.stmts.items[i]);
    if (new_scope) qcomp_end_scope(c);
}

static int qcomp_ast_assigns_var(QAst *n, const char *name) {
    if (!n || !name) return 0;
    switch (n->kind) {
        case QAST_ASSIGN:
            if (n->as.assign.target && n->as.assign.target->kind == QAST_IDENT &&
                strcmp(n->as.assign.target->as.ident.name, name) == 0) return 1;
            return qcomp_ast_assigns_var(n->as.assign.target, name) ||
                   qcomp_ast_assigns_var(n->as.assign.val, name);
        case QAST_DESTRUCT:
            if (!n->as.destruct.is_decl) {
                for (int i = 0; i < n->as.destruct.nlen; i++)
                    if (strcmp(n->as.destruct.names[i], name) == 0) return 1;
            }
            return qcomp_ast_assigns_var(n->as.destruct.init, name);
        case QAST_FN_EXPR:
        case QAST_FN_DECL:
            return 1; /* conservative: nested closure may capture/mutate */
        case QAST_BLOCK:
            for (int i = 0; i < n->as.block.stmts.len; i++)
                if (qcomp_ast_assigns_var(n->as.block.stmts.items[i], name)) return 1;
            return 0;
        case QAST_IF:
            for (int i = 0; i < n->as.iff.conds.len; i++) {
                if (qcomp_ast_assigns_var(n->as.iff.conds.items[i], name) ||
                    qcomp_ast_assigns_var(n->as.iff.branches.items[i], name)) return 1;
            }
            return qcomp_ast_assigns_var(n->as.iff.else_branch, name);
        case QAST_LOOP:
            return qcomp_ast_assigns_var(n->as.loop.cond, name) ||
                   qcomp_ast_assigns_var(n->as.loop.iter_expr, name) ||
                   qcomp_ast_assigns_var(n->as.loop.body, name);
        case QAST_TRY:
            return qcomp_ast_assigns_var(n->as.try_stmt.try_body, name) ||
                   qcomp_ast_assigns_var(n->as.try_stmt.catch_body, name);
        case QAST_MATCH:
            if (qcomp_ast_assigns_var(n->as.match.subject, name)) return 1;
            for (int i = 0; i < n->as.match.arm_len; i++) {
                if (qcomp_ast_assigns_var(n->as.match.arms[i].guard_expr, name) ||
                    qcomp_ast_assigns_var(n->as.match.arms[i].body, name)) return 1;
            }
            return 0;
        case QAST_GUARD_ARM:
            return qcomp_ast_assigns_var(n->as.guard_arm.cond, name) ||
                   qcomp_ast_assigns_var(n->as.guard_arm.body, name);
        case QAST_DECL:
            return qcomp_ast_assigns_var(n->as.decl.init, name);
        case QAST_EXPR_STMT:
            return qcomp_ast_assigns_var(n->as.expr_stmt.expr, name);
        case QAST_RETURN:
            return qcomp_ast_assigns_var(n->as.ret.expr, name);
        case QAST_THROW:
            return qcomp_ast_assigns_var(n->as.throw_stmt.expr, name);
        case QAST_EMIT:
            if (qcomp_ast_assigns_var(n->as.emit.expr, name)) return 1;
            for (int i = 0; i < n->as.emit.attr_len; i++)
                if (qcomp_ast_assigns_var(n->as.emit.attrs[i].val, name)) return 1;
            return 0;
        default:
            return 0;
    }
}

static void qcomp_stmt(QCompiler *c, QAst *n) {
    qcomp_set_loc(c, n);
    switch (n->kind) {
        case QAST_LINK:
            for (int i = 0; i < n->as.link.linked_stmts.len; i++)
                qcomp_stmt(c, n->as.link.linked_stmts.items[i]);
            break;
        case QAST_EXPR_STMT:
            qcomp_expr(c, n->as.expr_stmt.expr);
            qcomp_emit(c, QOP_POP);
            break;
        case QAST_DECL: {
            qcomp_expr(c, n->as.decl.init);
            qcomp_decl_var(c, n->as.decl.name, n->as.decl.is_const);
            break;
        }
        case QAST_DESTRUCT: {
            int tmp = qcomp_add_hidden(c);
            qcomp_expr(c, n->as.destruct.init);
            qcomp_emit(c, QOP_STORE); qcomp_emit(c, tmp);
            for (int i = 0; i < n->as.destruct.nlen; i++) {
                const char *nm = n->as.destruct.names[i];
                if (nm[0] == '_' && nm[1] == '\0') continue;
                qcomp_emit(c, QOP_LOAD); qcomp_emit(c, tmp);
                int ki = qcomp_add_const(c, Q_INT(i));
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, ki);
                qcomp_emit(c, QOP_INDEX_GET);
                if (n->as.destruct.is_decl) qcomp_decl_var(c, nm, n->as.destruct.is_const);
                else qcomp_store_var(c, nm, n->line, n->col, n->file_id);
            }
            break;
        }
        case QAST_ASSIGN: {
            QAst *t = n->as.assign.target;
            QTokType op = n->as.assign.op;
            int bop = (op == QTOK_PLUSEQ) ? QOP_ADD : (op == QTOK_MINUSEQ) ? QOP_SUB :
                      (op == QTOK_STAREQ) ? QOP_MUL : (op == QTOK_SLASHEQ) ? QOP_DIV :
                      (op == QTOK_MODEQ)  ? QOP_MOD : -1;
            if (t->kind == QAST_IDENT) {
                if (bop >= 0) {
                    qcomp_expr(c, t);
                    qcomp_expr(c, n->as.assign.val);
                    qcomp_emit(c, bop);
                } else {
                    qcomp_expr(c, n->as.assign.val);
                }
                qcomp_store_var(c, t->as.ident.name, t->line, t->col, t->file_id);
            } else if (t->kind == QAST_INDEX) {
                if (bop >= 0) {
                    int ot = qcomp_add_hidden(c), kt = qcomp_add_hidden(c);
                    qcomp_expr(c, t->as.index.obj); qcomp_emit(c, QOP_STORE); qcomp_emit(c, ot);
                    qcomp_expr(c, t->as.index.idx); qcomp_emit(c, QOP_STORE); qcomp_emit(c, kt);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, ot);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, kt);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, ot);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, kt);
                    qcomp_emit(c, QOP_INDEX_GET);
                    qcomp_expr(c, n->as.assign.val);
                    qcomp_emit(c, bop);
                    qcomp_emit(c, QOP_INDEX_SET);
                } else {
                    qcomp_expr(c, t->as.index.obj);
                    qcomp_expr(c, t->as.index.idx);
                    qcomp_expr(c, n->as.assign.val);
                    qcomp_emit(c, QOP_INDEX_SET);
                }
            } else if (t->kind == QAST_FIELD) {
                int fk = qcomp_str_const(c, t->as.field.field);
                if (bop >= 0) {
                    int ot = qcomp_add_hidden(c);
                    qcomp_expr(c, t->as.field.obj); qcomp_emit(c, QOP_STORE); qcomp_emit(c, ot);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, ot);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, ot);
                    qcomp_emit(c, QOP_FIELD_GET); qcomp_emit(c, fk);
                    qcomp_expr(c, n->as.assign.val);
                    qcomp_emit(c, bop);
                    qcomp_emit(c, QOP_FIELD_SET); qcomp_emit(c, fk);
                } else {
                    qcomp_expr(c, t->as.field.obj);
                    qcomp_expr(c, n->as.assign.val);
                    qcomp_emit(c, QOP_FIELD_SET); qcomp_emit(c, fk);
                }
            }
            break;
        }
        case QAST_FN_DECL: {
            qcomp_compile_fn(c, &n->as.fn, n->line, n->col, n->file_id);
            if (n->as.fn.owner_form) {
                int fk = qcomp_str_const(c, n->as.fn.owner_form);
                int mk = qcomp_str_const(c, n->as.fn.name);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, fk);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, mk);
                qcomp_emit(c, QOP_SET_FORM_METHOD);
            } else {
                qcomp_store_var(c, n->as.fn.name, n->line, n->col, n->file_id);
            }
            break;
        }
        case QAST_FORM_DECL: {
            QObjStr *fname = q_str_cstr(c->vm, n->as.form.name);
            QObjFormDef *fd = q_form_def_new(c->vm, fname, n->as.form.field_len);
            for (int i = 0; i < n->as.form.field_len; i++) {
                fd->fields[i].name = q_str_cstr(c->vm, n->as.form.fields[i].name);
                fd->fields[i].type = qcomp_parse_typespec(c->vm, n->as.form.fields[i].type_name);
                fd->fields[i].has_default = (n->as.form.fields[i].default_expr != NULL);
                fd->fields[i].default_val = Q_NIL;
            }
            int fk = qcomp_add_const(c, Q_OBJ(fd));
            for (int i = 0; i < n->as.form.field_len; i++) {
                if (n->as.form.fields[i].default_expr)
                    qcomp_expr(c, n->as.form.fields[i].default_expr);
            }
            qcomp_emit(c, QOP_DEF_FORM);
            qcomp_emit(c, fk);
            break;
        }
        case QAST_IF: {
            QIntVec ends = { NULL, 0, 0 };
            for (int i = 0; i < n->as.iff.conds.len; i++) {
                qcomp_expr(c, n->as.iff.conds.items[i]);
                int jz = qcomp_emit_jmp(c, QOP_JZ);
                qcomp_block_stmts(c, n->as.iff.branches.items[i], 1);
                qiv_push(&ends, qcomp_emit_jmp(c, QOP_JMP));
                qcomp_patch(c, jz, c->proto->code_len);
            }
            if (n->as.iff.else_branch)
                qcomp_block_stmts(c, n->as.iff.else_branch, 1);
            for (int i = 0; i < ends.len; i++)
                qcomp_patch(c, ends.items[i], c->proto->code_len);
            free(ends.items);
            break;
        }
        case QAST_LOOP: {
            c->proto->has_loop = 1;
            if (c->loop_count >= c->loop_cap) {
                int nc = c->loop_cap < 8 ? 8 : c->loop_cap * 2;
                c->loops = (QLoopState *)realloc(c->loops, (size_t)nc * sizeof(QLoopState));
                c->loop_cap = nc;
            }
            qcomp_begin_scope(c);
            int loop_idx = c->loop_count++;
            memset(&c->loops[loop_idx], 0, sizeof(QLoopState));
            c->loops[loop_idx].depth = c->scope_depth;
            c->loops[loop_idx].skip_target = -1;

            int mode = n->as.loop.mode;
            int start = 0, exit_jz = -1, iter_end = -1;
            if (mode == 0) {
                start = c->proto->code_len;
                c->loops[loop_idx].skip_target = start;
                qcomp_emit(c, QOP_SAFEPOINT);
                qcomp_block_stmts(c, n->as.loop.body, 0);
                qcomp_emit(c, QOP_JMP); qcomp_emit(c, start);
            } else if (mode == 1) {
                start = c->proto->code_len;
                c->loops[loop_idx].skip_target = start;
                qcomp_expr(c, n->as.loop.cond);
                exit_jz = qcomp_emit_jmp(c, QOP_JZ);
                qcomp_emit(c, QOP_SAFEPOINT);
                qcomp_block_stmts(c, n->as.loop.body, 0);
                qcomp_emit(c, QOP_JMP); qcomp_emit(c, start);
                qcomp_patch(c, exit_jz, c->proto->code_len);
            } else if (mode == 2 && n->as.loop.iter_expr->kind == QAST_RANGE) {
                QAst *rng = n->as.loop.iter_expr;
                int zero_copy = !qcomp_ast_assigns_var(n->as.loop.body, n->as.loop.var1);
                if (zero_copy) {
                    int end_slot = qcomp_add_hidden(c);
                    qcomp_expr(c, rng->as.range.start);
                    qcomp_expr(c, rng->as.range.end);
                    qcomp_emit(c, QOP_RANGE_BOUNDS);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, end_slot);
                    int v1 = qcomp_add_local(c, n->as.loop.var1, 0);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v1);

                    int check_pc = c->proto->code_len;
                    c->loops[loop_idx].skip_target = -1;
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, v1);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, end_slot);
                    qcomp_emit(c, rng->as.range.inclusive ? QOP_LE : QOP_LT);
                    exit_jz = qcomp_emit_jmp(c, QOP_JZ);

                    qcomp_emit(c, QOP_SAFEPOINT);
                    qcomp_block_stmts(c, n->as.loop.body, 0);

                    int step_pc = c->proto->code_len;
                    QLoopState *lsk = &c->loops[loop_idx];
                    for (int si = 0; si < lsk->scount; si++)
                        qcomp_patch(c, lsk->skips[si], step_pc);
                    lsk->scount = 0;

                    int k1 = qcomp_add_const(c, Q_INT(1));
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, v1);
                    qcomp_emit(c, QOP_CONST); qcomp_emit(c, k1);
                    qcomp_emit(c, QOP_ADD);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v1);
                    qcomp_emit(c, QOP_JMP); qcomp_emit(c, check_pc);
                    qcomp_patch(c, exit_jz, c->proto->code_len);
                } else {
                    int cur_slot = qcomp_add_hidden(c);
                    int end_slot = qcomp_add_hidden(c);
                    qcomp_expr(c, rng->as.range.start);
                    qcomp_expr(c, rng->as.range.end);
                    qcomp_emit(c, QOP_RANGE_BOUNDS);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, end_slot);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, cur_slot);

                    int v1 = qcomp_add_local(c, n->as.loop.var1, 0);
                    int jmp_check = qcomp_emit_jmp(c, QOP_JMP);

                    int step_pc = c->proto->code_len;
                    c->loops[loop_idx].skip_target = step_pc;
                    int k1 = qcomp_add_const(c, Q_INT(1));
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, cur_slot);
                    qcomp_emit(c, QOP_CONST); qcomp_emit(c, k1);
                    qcomp_emit(c, QOP_ADD);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, cur_slot);

                    int check_pc = c->proto->code_len;
                    qcomp_patch(c, jmp_check, check_pc);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, cur_slot);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, end_slot);
                    qcomp_emit(c, rng->as.range.inclusive ? QOP_LE : QOP_LT);
                    exit_jz = qcomp_emit_jmp(c, QOP_JZ);

                    qcomp_emit(c, QOP_SAFEPOINT);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, cur_slot);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v1);
                    qcomp_block_stmts(c, n->as.loop.body, 0);
                    qcomp_emit(c, QOP_JMP); qcomp_emit(c, step_pc);
                    qcomp_patch(c, exit_jz, c->proto->code_len);
                }
            } else {
                int iter_slot = qcomp_add_hidden(c);
                int idx_slot = qcomp_add_hidden(c);
                int val_slot = qcomp_add_hidden(c);
                qcomp_expr(c, n->as.loop.iter_expr);
                qcomp_emit(c, QOP_ITER_INIT); qcomp_emit(c, iter_slot);

                int v1 = qcomp_add_local(c, n->as.loop.var1, 0);
                int v2 = (mode == 3) ? qcomp_add_local(c, n->as.loop.var2, 0) : -1;

                start = c->proto->code_len;
                c->loops[loop_idx].skip_target = start;
                qcomp_emit(c, QOP_SAFEPOINT);
                qcomp_emit(c, QOP_ITER_NEXT);
                qcomp_emit(c, iter_slot);
                qcomp_emit(c, idx_slot);
                qcomp_emit(c, val_slot);
                iter_end = qcomp_emit(c, 0);

                if (mode == 2) {
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, val_slot);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v1);
                } else {
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, idx_slot);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v1);
                    qcomp_emit(c, QOP_LOAD); qcomp_emit(c, val_slot);
                    qcomp_emit(c, QOP_STORE); qcomp_emit(c, v2);
                }
                qcomp_block_stmts(c, n->as.loop.body, 0);
                qcomp_emit(c, QOP_JMP); qcomp_emit(c, start);
                qcomp_patch(c, iter_end, c->proto->code_len);
            }

            QLoopState *ls = &c->loops[loop_idx];
            for (int i = 0; i < ls->bcount; i++)
                qcomp_patch(c, ls->breaks[i], c->proto->code_len);
            free(ls->breaks);
            free(ls->skips);
            c->loop_count--;
            qcomp_end_scope(c);
            break;
        }
        case QAST_STOP: {
            if (c->loop_count <= 0)
                q_compile_error(c->vm, n->file_id, n->line, n->col, "Syntax error: 'stop' outside orbit loop '@'");
            QLoopState *ls = &c->loops[c->loop_count - 1];
            qcomp_emit_loop_pop_scopes(c, ls->depth);
            int p = qcomp_emit_jmp(c, QOP_JMP);
            if (ls->bcount >= ls->bcap) {
                ls->bcap = ls->bcap < 8 ? 8 : ls->bcap * 2;
                ls->breaks = (int *)realloc(ls->breaks, (size_t)ls->bcap * sizeof(int));
            }
            ls->breaks[ls->bcount++] = p;
            break;
        }
        case QAST_SKIP: {
            if (c->loop_count <= 0)
                q_compile_error(c->vm, n->file_id, n->line, n->col, "Syntax error: 'skip' outside orbit loop '@'");
            QLoopState *ls = &c->loops[c->loop_count - 1];
            qcomp_emit_loop_pop_scopes(c, ls->depth);
            if (ls->skip_target < 0) {
                int p = qcomp_emit_jmp(c, QOP_JMP);
                if (ls->scount >= ls->scap) {
                    ls->scap = ls->scap < 8 ? 8 : ls->scap * 2;
                    ls->skips = (int *)realloc(ls->skips, (size_t)ls->scap * sizeof(int));
                }
                ls->skips[ls->scount++] = p;
            } else {
                qcomp_emit(c, QOP_JMP);
                qcomp_emit(c, ls->skip_target);
            }
            break;
        }
        case QAST_RETURN:
            if (n->as.ret.expr) qcomp_expr(c, n->as.ret.expr);
            else qcomp_emit(c, QOP_NIL);
            qcomp_emit(c, QOP_RET);
            break;
        case QAST_GUARD_ARM: {
            QGuardArm *ga = &n->as.guard_arm;
            int jz = -1;
            if (ga->cond) {
                qcomp_expr(c, ga->cond);
                jz = qcomp_emit_jmp(c, QOP_JZ);
            }
            if (ga->is_ret) {
                if (ga->body) qcomp_expr(c, ga->body);
                else qcomp_emit(c, QOP_NIL);
                qcomp_emit(c, QOP_RET);
            } else if (ga->is_block) {
                qcomp_block_stmts(c, ga->body, 1);
            }
            if (jz >= 0) qcomp_patch(c, jz, c->proto->code_len);
            break;
        }
        case QAST_EMIT:
            qcomp_expr(c, n->as.emit.expr);
            for (int i = 0; i < n->as.emit.attr_len; i++) {
                int kk = qcomp_str_const(c, n->as.emit.attrs[i].key);
                qcomp_emit(c, QOP_CONST); qcomp_emit(c, kk);
                qcomp_expr(c, n->as.emit.attrs[i].val);
            }
            qcomp_emit(c, QOP_EMIT);
            qcomp_emit(c, n->as.emit.attr_len);
            break;
        case QAST_TRY: {
            c->proto->has_try = 1;
            int catch_pos = qcomp_emit_jmp(c, QOP_TRY);
            qcomp_block_stmts(c, n->as.try_stmt.try_body, 1);
            qcomp_emit(c, QOP_ENDTRY);
            int end_pos = qcomp_emit_jmp(c, QOP_JMP);
            qcomp_patch(c, catch_pos, c->proto->code_len);
            qcomp_begin_scope(c);
            int eslot = qcomp_add_local(c, n->as.try_stmt.err_var, 0);
            qcomp_emit(c, QOP_STORE); qcomp_emit(c, eslot);
            qcomp_block_stmts(c, n->as.try_stmt.catch_body, 0);
            qcomp_end_scope(c);
            qcomp_patch(c, end_pos, c->proto->code_len);
            break;
        }
        case QAST_THROW:
            qcomp_expr(c, n->as.throw_stmt.expr);
            qcomp_emit(c, QOP_THROW);
            break;
        default:
            q_compile_error(c->vm, n->file_id, n->line, n->col, "Internal compiler error: unexpected stmt node %d", n->kind);
    }
}

static QObjClosure *q_compile_program(QVM *vm, QAstList *stmts, const char *name) {
    QCompiler comp;
    qcomp_init(&comp, vm, NULL, q_str_cstr(vm, name), 1);
    qcomp_hoist_list(&comp, stmts);
    for (int i = 0; i < stmts->len; i++)
        qcomp_stmt(&comp, stmts->items[i]);
    qcomp_emit(&comp, QOP_HALT);
    QObjProto *proto = comp.proto;
    qcomp_free_meta(&comp);
    q_push_root(vm, (QObj *)proto);
    QObjClosure *cl = q_closure_new(vm, proto);
    q_pop_roots(vm, 1);
    return cl;
}
