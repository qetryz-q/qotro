/* ===== COMPILE-TIME STATIC TYPE CHECKER (Q'otro v1.1.0) ===== */

#define Q_MAX_DIAGS 128

typedef struct {
    int  file_id;
    int  line;
    int  col;
    int  severity; /* 1 = error, 2 = warning */
    char msg[256];
} QDiag;

typedef struct {
    QDiag items[Q_MAX_DIAGS];
    int   count;
    int   err_count;
    int   warn_count;
} QDiagList;

static void qdiag_add(QDiagList *dl, int file_id, int line, int col, int severity, const char *fmt, ...) {
    if (!dl || dl->count >= Q_MAX_DIAGS) return;
    QDiag *d = &dl->items[dl->count++];
    d->file_id = file_id;
    d->line = line > 0 ? line : 1;
    d->col = col > 0 ? col : 1;
    d->severity = severity;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(d->msg, sizeof(d->msg), fmt, ap);
    va_end(ap);
    if (severity == 1) dl->err_count++;
    else dl->warn_count++;
}

static void qdiag_print_all(QVM *vm, QDiagList *dl) {
    for (int i = 0; i < dl->count; i++) {
        QDiag *d = &dl->items[i];
        const char *fname = (vm && d->file_id >= 0 && d->file_id < vm->file_count)
                            ? vm->files[d->file_id].path : "<input>";
        fprintf(stderr, "[%s:%d:%d] %s: %s\n",
                fname, d->line, d->col, d->severity == 1 ? "Error" : "Warning", d->msg);
        q_print_source_caret(vm, d->file_id, d->line, d->col);
    }
}

typedef struct {
    char name[64];
    QTypeTag tag;
    char form_name[64];
} QSType;

static QSType qs_any(void) { QSType t; memset(&t, 0, sizeof(t)); t.tag = QTYPE_ANY; return t; }
static QSType qs_prim(QTypeTag tag) { QSType t; memset(&t, 0, sizeof(t)); t.tag = tag; return t; }

static QSType qs_from_name(QDiagList *dl, int fid, int line, int col, const char *name,
                           char form_names[][64], int form_count) {
    if (!name || !name[0] || !strcmp(name, "any")) return qs_any();
    if (!strcmp(name, "int")) return qs_prim(QTYPE_INT);
    if (!strcmp(name, "float")) return qs_prim(QTYPE_FLOAT);
    if (!strcmp(name, "bool")) return qs_prim(QTYPE_BOOL);
    if (!strcmp(name, "str")) return qs_prim(QTYPE_STR);
    if (!strcmp(name, "arr")) return qs_prim(QTYPE_ARR);
    if (!strcmp(name, "tuple")) return qs_prim(QTYPE_TUPLE);
    if (!strcmp(name, "map")) return qs_prim(QTYPE_MAP);
    if (!strcmp(name, "range")) return qs_prim(QTYPE_RANGE);
    if (!strcmp(name, "fn")) return qs_prim(QTYPE_FN);
    if (!strcmp(name, "nil")) return qs_prim(QTYPE_NIL);
    if (!strcmp(name, "bytes")) return qs_prim(QTYPE_BYTES);
    for (int i = 0; i < form_count; i++) {
        if (strcmp(form_names[i], name) == 0) {
            QSType t = qs_prim(QTYPE_FORM);
            snprintf(t.form_name, sizeof(t.form_name), "%s", name);
            return t;
        }
    }
    qdiag_add(dl, fid, line, col, 1, "Type error: unknown type '%s'", name);
    return qs_any();
}

static const char *qs_name(QSType *t) {
    switch (t->tag) {
        case QTYPE_ANY:   return "any";
        case QTYPE_INT:   return "int";
        case QTYPE_FLOAT: return "float";
        case QTYPE_BOOL:  return "bool";
        case QTYPE_STR:   return "str";
        case QTYPE_ARR:   return "arr";
        case QTYPE_TUPLE: return "tuple";
        case QTYPE_MAP:   return "map";
        case QTYPE_RANGE: return "range";
        case QTYPE_FN:    return "fn";
        case QTYPE_NIL:   return "nil";
        case QTYPE_BYTES: return "bytes";
        case QTYPE_FORM:  return t->form_name[0] ? t->form_name : "form";
    }
    return "any";
}

static int qs_compat(QSType expected, QSType actual) {
    if (expected.tag == QTYPE_ANY || actual.tag == QTYPE_ANY) return 1;
    if (expected.tag == QTYPE_FLOAT && actual.tag == QTYPE_INT) return 1;
    if (expected.tag == QTYPE_FORM && actual.tag == QTYPE_FORM)
        return strcmp(expected.form_name, actual.form_name) == 0;
    return expected.tag == actual.tag;
}

typedef struct {
    char   name[64];
    QSType type;
    int    is_const;
    int    is_fn;
    int    min_arity;
    int    max_arity;
    QSType param_types[16];
    int    param_count;
    QSType ret_type;
    int    has_ret_type;
    int    depth;
} QTSym;

typedef struct {
    char   name[64];
    QSType type;
    int    has_default;
} QTField;

typedef struct {
    char   name[64];
    int    min_arity;
    int    max_arity;
    QSType param_types[16];
    int    param_count;
    QSType ret_type;
} QTMethod;

typedef struct {
    char     name[64];
    QTField  fields[32];
    int      field_count;
    QTMethod methods[32];
    int      method_count;
} QTForm;

typedef struct {
    QVM       *vm;
    QDiagList *diags;
    QTSym      syms[1024];
    int        sym_count;
    QTForm     forms[64];
    char       form_names[64][64];
    int        form_count;
    int        depth;
    int        loop_depth;
    int        guard_depth;
    int        in_pure;
    int        in_fn;
    QSType     cur_ret_type;
    int        has_cur_ret_type;
    char       cur_fn_name[64];
    char       states[32][64];
    int        state_count;
} QTChecker;

static int qtc_is_builtin(QVM *vm, const char *name, int *out_pure) {
    QObjStr *ks = q_str_cstr(vm, name);
    QVal v;
    if (q_map_get(vm->globals, ks, &v) && Q_IS_OBJ_TYPE(v, QOBJ_BUILTIN)) {
        if (out_pure) *out_pure = ((QObjBuiltin *)v.as.o)->is_pure;
        return 1;
    }
    return 0;
}

static QTForm *qtc_find_form(QTChecker *tc, const char *name) {
    for (int i = 0; i < tc->form_count; i++)
        if (strcmp(tc->forms[i].name, name) == 0) return &tc->forms[i];
    return NULL;
}

static QTSym *qtc_find_sym(QTChecker *tc, const char *name) {
    for (int i = tc->sym_count - 1; i >= 0; i--)
        if (strcmp(tc->syms[i].name, name) == 0) return &tc->syms[i];
    return NULL;
}

static QTSym *qtc_add_sym(QTChecker *tc, const char *name, QSType type, int is_const) {
    if (tc->sym_count >= 1024) return NULL;
    QTSym *s = &tc->syms[tc->sym_count++];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    s->type = type;
    s->is_const = is_const;
    s->depth = tc->depth;
    return s;
}

static void qtc_pop_scope(QTChecker *tc) {
    while (tc->sym_count > 0 && tc->syms[tc->sym_count - 1].depth == tc->depth)
        tc->sym_count--;
    tc->depth--;
}

static void qtc_warn_or_err(QTChecker *tc, int fid, int line, int col, int is_runtime_catchable, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    int sev = (is_runtime_catchable && tc->guard_depth > 0) ? 2 : 1;
    qdiag_add(tc->diags, fid, line, col, sev, "%s", buf);
}

static QSType qtc_expr(QTChecker *tc, QAst *n);
static void qtc_stmt(QTChecker *tc, QAst *n);

static void qtc_collect_forms_list(QTChecker *tc, QAstList *stmts) {
    for (int i = 0; i < stmts->len; i++) {
        QAst *s = stmts->items[i];
        if (s->kind == QAST_LINK) {
            qtc_collect_forms_list(tc, &s->as.link.linked_stmts);
        } else if (s->kind == QAST_FORM_DECL && tc->form_count < 64) {
            if (!qtc_find_form(tc, s->as.form.name)) {
                snprintf(tc->form_names[tc->form_count], 64, "%s", s->as.form.name);
                QTForm *f = &tc->forms[tc->form_count++];
                memset(f, 0, sizeof(*f));
                snprintf(f->name, sizeof(f->name), "%s", s->as.form.name);
                qtc_add_sym(tc, f->name, qs_prim(QTYPE_FORM), 1);
            }
        }
    }
}

static void qtc_hoist_list(QTChecker *tc, QAstList *stmts) {
    qtc_collect_forms_list(tc, stmts);
    for (int i = 0; i < stmts->len; i++) {
        QAst *s = stmts->items[i];
        if (s->kind == QAST_LINK) {
            qtc_hoist_list(tc, &s->as.link.linked_stmts);
        } else if (s->kind == QAST_FORM_DECL) {
            QTForm *f = qtc_find_form(tc, s->as.form.name);
            if (!f) continue;
            f->field_count = 0;
            for (int k = 0; k < s->as.form.field_len && k < 32; k++) {
                QFieldAst *fa = &s->as.form.fields[k];
                snprintf(f->fields[f->field_count].name, 64, "%s", fa->name);
                f->fields[f->field_count].type = qs_from_name(tc->diags, s->file_id, s->line, s->col,
                                                              fa->type_name, tc->form_names, tc->form_count);
                f->fields[f->field_count].has_default = (fa->default_expr != NULL);
                f->field_count++;
            }
        } else if (s->kind == QAST_FN_DECL && s->as.fn.name) {
            QFnAst *fn = &s->as.fn;
            int min_a = 0;
            for (int k = 0; k < fn->param_len; k++) if (!fn->params[k].default_expr) min_a = k + 1;
            QSType rt = qs_from_name(tc->diags, s->file_id, s->line, s->col, fn->ret_type, tc->form_names, tc->form_count);
            if (fn->owner_form) {
                QTForm *f = qtc_find_form(tc, fn->owner_form);
                if (f && f->method_count < 32) {
                    QTMethod *m = &f->methods[f->method_count++];
                    memset(m, 0, sizeof(*m));
                    snprintf(m->name, 64, "%s", fn->name);
                    m->min_arity = min_a;
                    m->max_arity = fn->param_len;
                    m->param_count = fn->param_len < 16 ? fn->param_len : 16;
                    for (int k = 0; k < m->param_count; k++)
                        m->param_types[k] = qs_from_name(tc->diags, s->file_id, s->line, s->col,
                                                         fn->params[k].type_name, tc->form_names, tc->form_count);
                    m->ret_type = rt;
                }
            } else {
                QTSym *sy = qtc_add_sym(tc, fn->name, qs_prim(QTYPE_FN), 0);
                if (sy) {
                    sy->is_fn = 1;
                    sy->min_arity = min_a;
                    sy->max_arity = fn->param_len;
                    sy->param_count = fn->param_len < 16 ? fn->param_len : 16;
                    for (int k = 0; k < sy->param_count; k++)
                        sy->param_types[k] = qs_from_name(tc->diags, s->file_id, s->line, s->col,
                                                          fn->params[k].type_name, tc->form_names, tc->form_count);
                    sy->ret_type = rt;
                    sy->has_ret_type = (fn->ret_type != NULL);
                }
            }
        }
    }
}

static void qtc_bind_pat(QTChecker *tc, QPat *pat) {
    if (!pat) return;
    if (pat->kind == QPAT_BIND && pat->bind_name) {
        qtc_add_sym(tc, pat->bind_name, qs_any(), 0);
    } else if (pat->kind == QPAT_TUPLE || pat->kind == QPAT_OR) {
        for (int i = 0; i < pat->sub_len; i++) qtc_bind_pat(tc, pat->subs[i]);
    }
}

static QSType qtc_check_fn(QTChecker *tc, QFnAst *fn, int fid, int line, int col) {
    int saved_sym = tc->sym_count;
    int saved_depth = tc->depth;
    int saved_pure = tc->in_pure;
    int saved_in_fn = tc->in_fn;
    int saved_loop = tc->loop_depth;
    int saved_has_ret = tc->has_cur_ret_type;
    QSType saved_ret = tc->cur_ret_type;
    int saved_sc = tc->state_count;
    char saved_states[32][64];
    memcpy(saved_states, tc->states, sizeof(saved_states));
    char saved_fname[64];
    memcpy(saved_fname, tc->cur_fn_name, sizeof(saved_fname));

    tc->depth++;
    tc->in_fn = 1;
    tc->loop_depth = 0;
    tc->in_pure = (fn->attrs & QATTR_PURE) != 0;
    tc->cur_ret_type = qs_from_name(tc->diags, fid, line, col, fn->ret_type, tc->form_names, tc->form_count);
    tc->has_cur_ret_type = (fn->ret_type != NULL);
    snprintf(tc->cur_fn_name, sizeof(tc->cur_fn_name), "%s", fn->name ? fn->name : "<lambda>");

    tc->state_count = 0;
    for (int i = 0; i < fn->state_len && i < 32; i++) {
        qtc_expr(tc, fn->states[i].init_expr);
        snprintf(tc->states[tc->state_count++], 64, "%s", fn->states[i].name);
    }

    for (int i = 0; i < fn->param_len; i++) {
        QSType pt = qs_from_name(tc->diags, fid, line, col, fn->params[i].type_name, tc->form_names, tc->form_count);
        if (fn->params[i].default_expr) {
            QSType dt = qtc_expr(tc, fn->params[i].default_expr);
            if (!qs_compat(pt, dt))
                qtc_warn_or_err(tc, fid, line, col, 1, "Type error: default for parameter '%s' has type '%s', expected '%s'",
                                fn->params[i].name, qs_name(&dt), qs_name(&pt));
        }
        qtc_add_sym(tc, fn->params[i].name, pt, 0);
    }

    if (fn->is_expr_body) {
        QSType bt = qtc_expr(tc, fn->body);
        if (tc->has_cur_ret_type && !qs_compat(tc->cur_ret_type, bt))
            qtc_warn_or_err(tc, fid, line, col, 1, "Type error: '%s' returns '%s', expected '%s'",
                            tc->cur_fn_name, qs_name(&bt), qs_name(&tc->cur_ret_type));
    } else if (fn->body && fn->body->kind == QAST_BLOCK) {
        qtc_hoist_list(tc, &fn->body->as.block.stmts);
        for (int i = 0; i < fn->body->as.block.stmts.len; i++)
            qtc_stmt(tc, fn->body->as.block.stmts.items[i]);
    }

    tc->sym_count = saved_sym;
    tc->depth = saved_depth;
    tc->in_pure = saved_pure;
    tc->in_fn = saved_in_fn;
    tc->loop_depth = saved_loop;
    tc->has_cur_ret_type = saved_has_ret;
    tc->cur_ret_type = saved_ret;
    tc->state_count = saved_sc;
    memcpy(tc->states, saved_states, sizeof(saved_states));
    memcpy(tc->cur_fn_name, saved_fname, sizeof(saved_fname));
    return qs_prim(QTYPE_FN);
}

static QSType qtc_expr(QTChecker *tc, QAst *n) {
    if (!n) return qs_any();
    switch (n->kind) {
        case QAST_INT:   return qs_prim(QTYPE_INT);
        case QAST_FLOAT: return qs_prim(QTYPE_FLOAT);
        case QAST_BOOL:  return qs_prim(QTYPE_BOOL);
        case QAST_NIL:   return qs_prim(QTYPE_NIL);
        case QAST_STR:   return qs_prim(QTYPE_STR);
        case QAST_INTERP:
            for (int i = 0; i < n->as.interp.parts.len; i++) qtc_expr(tc, n->as.interp.parts.items[i]);
            return qs_prim(QTYPE_STR);
        case QAST_IDENT: {
            const char *nm = n->as.ident.name;
            for (int i = 0; i < tc->state_count; i++) if (strcmp(tc->states[i], nm) == 0) return qs_any();
            QTSym *s = qtc_find_sym(tc, nm);
            if (s) return s->type;
            if (qtc_is_builtin(tc->vm, nm, NULL)) return qs_prim(QTYPE_FN);
            qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                            "Error: undefined variable '%s' (wrap text in quotes \"%s\")", nm, nm);
            return qs_any();
        }
        case QAST_ARR:
            for (int i = 0; i < n->as.list.items.len; i++) qtc_expr(tc, n->as.list.items.items[i]);
            return qs_prim(QTYPE_ARR);
        case QAST_TUPLE:
            for (int i = 0; i < n->as.list.items.len; i++) qtc_expr(tc, n->as.list.items.items[i]);
            return qs_prim(QTYPE_TUPLE);
        case QAST_MAP:
            for (int i = 0; i < n->as.map.keys.len; i++) {
                qtc_expr(tc, n->as.map.keys.items[i]);
                qtc_expr(tc, n->as.map.vals.items[i]);
            }
            return qs_prim(QTYPE_MAP);
        case QAST_RANGE:
            qtc_expr(tc, n->as.range.start);
            qtc_expr(tc, n->as.range.end);
            return qs_prim(QTYPE_RANGE);
        case QAST_UNARY: {
            QSType rt = qtc_expr(tc, n->as.unary.rhs);
            if (n->as.unary.op == QTOK_BANG) return qs_prim(QTYPE_BOOL);
            if (rt.tag == QTYPE_INT) return qs_prim(QTYPE_INT);
            if (rt.tag == QTYPE_FLOAT) return qs_prim(QTYPE_FLOAT);
            return qs_any();
        }
        case QAST_BINARY: {
            QSType lt = qtc_expr(tc, n->as.binary.lhs);
            QSType rt = qtc_expr(tc, n->as.binary.rhs);
            QTokType op = n->as.binary.op;
            if (op == QTOK_EQEQ || op == QTOK_NEQ || op == QTOK_LT || op == QTOK_GT || op == QTOK_LE || op == QTOK_GE)
                return qs_prim(QTYPE_BOOL);
            if (op == QTOK_AND || op == QTOK_OR) return qs_any();
            if (op == QTOK_MES) return qs_prim(QTYPE_FLOAT);
            if (op == QTOK_PLUS) {
                if (lt.tag == QTYPE_STR || rt.tag == QTYPE_STR) return qs_prim(QTYPE_STR);
                if (lt.tag == QTYPE_ARR && rt.tag == QTYPE_ARR) return qs_prim(QTYPE_ARR);
                if (lt.tag == QTYPE_BYTES && rt.tag == QTYPE_BYTES) return qs_prim(QTYPE_BYTES);
                if (lt.tag == QTYPE_INT && rt.tag == QTYPE_INT) return qs_prim(QTYPE_INT);
                if ((lt.tag == QTYPE_INT || lt.tag == QTYPE_FLOAT) && (rt.tag == QTYPE_INT || rt.tag == QTYPE_FLOAT))
                    return qs_prim(QTYPE_FLOAT);
                return qs_any();
            }
            if (op == QTOK_MINUS || op == QTOK_SLASH) {
                if (lt.tag == QTYPE_STR || rt.tag == QTYPE_STR) {
                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                    "Type error: cannot apply operator to '%s' and '%s'", qs_name(&lt), qs_name(&rt));
                    return qs_any();
                }
                if (lt.tag == QTYPE_INT && rt.tag == QTYPE_INT) return qs_prim(QTYPE_INT);
                if ((lt.tag == QTYPE_INT || lt.tag == QTYPE_FLOAT) && (rt.tag == QTYPE_INT || rt.tag == QTYPE_FLOAT))
                    return qs_prim(QTYPE_FLOAT);
                return qs_any();
            }
            if (op == QTOK_STAR) {
                if (lt.tag == QTYPE_STR && rt.tag == QTYPE_INT) return qs_prim(QTYPE_STR);
                if (lt.tag == QTYPE_INT && rt.tag == QTYPE_INT) return qs_prim(QTYPE_INT);
                if ((lt.tag == QTYPE_INT || lt.tag == QTYPE_FLOAT) && (rt.tag == QTYPE_INT || rt.tag == QTYPE_FLOAT))
                    return qs_prim(QTYPE_FLOAT);
                return qs_any();
            }
            if (op == QTOK_MOD) return qs_prim(QTYPE_INT);
            return qs_any();
        }
        case QAST_PIPE:
            qtc_expr(tc, n->as.pair.lhs);
            if (n->as.pair.rhs->kind == QAST_EMIT) {
                if (tc->in_pure) qdiag_add(tc->diags, n->file_id, n->line, n->col, 2, "'~>>' inside <pure> function will fault at runtime");
                for (int i = 0; i < n->as.pair.rhs->as.emit.attr_len; i++)
                    qtc_expr(tc, n->as.pair.rhs->as.emit.attrs[i].val);
                return qs_prim(QTYPE_NIL);
            }
            return qtc_expr(tc, n->as.pair.rhs);
        case QAST_RPIPE:
            qtc_expr(tc, n->as.pair.lhs);
            return qtc_expr(tc, n->as.pair.rhs);
        case QAST_COMPOSE:
            qtc_expr(tc, n->as.pair.lhs);
            qtc_expr(tc, n->as.pair.rhs);
            return qs_prim(QTYPE_FN);
        case QAST_INDEX:
            qtc_expr(tc, n->as.index.obj);
            qtc_expr(tc, n->as.index.idx);
            return qs_any();
        case QAST_FIELD: {
            QSType ot = qtc_expr(tc, n->as.field.obj);
            if (ot.tag == QTYPE_FORM) {
                QTForm *f = qtc_find_form(tc, ot.form_name);
                if (f) {
                    for (int i = 0; i < f->field_count; i++)
                        if (strcmp(f->fields[i].name, n->as.field.field) == 0) return f->fields[i].type;
                    for (int i = 0; i < f->method_count; i++)
                        if (strcmp(f->methods[i].name, n->as.field.field) == 0) return qs_prim(QTYPE_FN);
                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                    "Error: form '%s' has no field or method '%s'", f->name, n->as.field.field);
                }
            }
            return qs_any();
        }
        case QAST_CALL: {
            QSType arg_ts[16];
            int ac = n->as.call.args.len;
            for (int i = 0; i < ac; i++) {
                QSType at = qtc_expr(tc, n->as.call.args.items[i]);
                if (i < 16) arg_ts[i] = at;
            }
            QAst *callee = n->as.call.callee;
            if (callee->kind == QAST_IDENT) {
                const char *nm = callee->as.ident.name;
                /* Form constructor? */
                QTForm *f = qtc_find_form(tc, nm);
                if (f) {
                    int req = 0;
                    for (int i = 0; i < f->field_count; i++) if (!f->fields[i].has_default) req = i + 1;
                    if (ac < req || ac > f->field_count)
                        qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                        "Error: form '%s' expects %d..%d field(s), got %d", f->name, req, f->field_count, ac);
                    for (int i = 0; i < ac && i < f->field_count && i < 16; i++) {
                        if (!qs_compat(f->fields[i].type, arg_ts[i]))
                            qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                            "Type error: field '%s.%s' expects '%s', got '%s'",
                                            f->name, f->fields[i].name, qs_name(&f->fields[i].type), qs_name(&arg_ts[i]));
                    }
                    QSType rt = qs_prim(QTYPE_FORM);
                    snprintf(rt.form_name, 64, "%s", f->name);
                    return rt;
                }
                /* Known user function? */
                QTSym *sy = qtc_find_sym(tc, nm);
                if (sy && sy->is_fn) {
                    if (ac < sy->min_arity || ac > sy->max_arity)
                        qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                        "Error: function '%s' expects %d..%d arg(s), got %d",
                                        nm, sy->min_arity, sy->max_arity, ac);
                    for (int i = 0; i < ac && i < sy->param_count && i < 16; i++) {
                        if (!qs_compat(sy->param_types[i], arg_ts[i]))
                            qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                            "Type error: arg %d of '%s' expects '%s', got '%s'",
                                            i + 1, nm, qs_name(&sy->param_types[i]), qs_name(&arg_ts[i]));
                    }
                    return sy->ret_type;
                }
                int is_pure_bi = 1;
                if (qtc_is_builtin(tc->vm, nm, &is_pure_bi)) {
                    if (tc->in_pure && !is_pure_bi)
                        qdiag_add(tc->diags, n->file_id, n->line, n->col, 2,
                                  "Impure builtin '%s' inside <pure> function will fault at runtime", nm);
                    return qs_any();
                }
                if (!sy) {
                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1, "Error: undefined function '%s'", nm);
                }
                return qs_any();
            }
            if (callee->kind == QAST_FIELD) {
                QSType ot = qtc_expr(tc, callee->as.field.obj);
                if (ot.tag == QTYPE_FORM) {
                    QTForm *f = qtc_find_form(tc, ot.form_name);
                    if (f) {
                        for (int i = 0; i < f->method_count; i++) {
                            if (strcmp(f->methods[i].name, callee->as.field.field) == 0) {
                                QTMethod *m = &f->methods[i];
                                int exp_min = m->min_arity > 0 ? m->min_arity - 1 : 0;
                                int exp_max = m->max_arity > 0 ? m->max_arity - 1 : 0;
                                if (ac < exp_min || ac > exp_max)
                                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                                    "Error: method '%s::%s' expects %d..%d arg(s), got %d",
                                                    f->name, m->name, exp_min, exp_max, ac);
                                for (int k = 0; k < ac && k + 1 < m->param_count && k < 16; k++) {
                                    if (!qs_compat(m->param_types[k + 1], arg_ts[k]))
                                        qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                                        "Type error: arg %d of '%s::%s' expects '%s', got '%s'",
                                                        k + 1, f->name, m->name, qs_name(&m->param_types[k + 1]), qs_name(&arg_ts[k]));
                                }
                                return m->ret_type;
                            }
                        }
                        qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                        "Error: form '%s' has no method '%s'", f->name, callee->as.field.field);
                    }
                }
                return qs_any();
            }
            qtc_expr(tc, callee);
            return qs_any();
        }
        case QAST_FN_EXPR:
            return qtc_check_fn(tc, &n->as.fn, n->file_id, n->line, n->col);
        case QAST_RECV:
            if (tc->in_pure) qdiag_add(tc->diags, n->file_id, n->line, n->col, 2, "'<<~' inside <pure> function will fault at runtime");
            for (int i = 0; i < n->as.recv.attr_len; i++) qtc_expr(tc, n->as.recv.attrs[i].val);
            return qs_any();
        case QAST_MATCH: {
            qtc_expr(tc, n->as.match.subject);
            for (int i = 0; i < n->as.match.arm_len; i++) {
                tc->depth++;
                qtc_bind_pat(tc, n->as.match.arms[i].pat);
                if (n->as.match.arms[i].guard_expr) qtc_expr(tc, n->as.match.arms[i].guard_expr);
                if (n->as.match.arms[i].is_block && n->as.match.arms[i].body->kind == QAST_BLOCK) {
                    QAstList *sl = &n->as.match.arms[i].body->as.block.stmts;
                    qtc_hoist_list(tc, sl);
                    for (int s = 0; s < sl->len; s++) qtc_stmt(tc, sl->items[s]);
                } else {
                    qtc_expr(tc, n->as.match.arms[i].body);
                }
                qtc_pop_scope(tc);
            }
            return qs_any();
        }
        default:
            return qs_any();
    }
}

static void qtc_stmt(QTChecker *tc, QAst *n) {
    if (!n) return;
    switch (n->kind) {
        case QAST_LINK:
            for (int i = 0; i < n->as.link.linked_stmts.len; i++)
                qtc_stmt(tc, n->as.link.linked_stmts.items[i]);
            break;
        case QAST_FORM_DECL:
            break; /* already hoisted */
        case QAST_FN_DECL:
            qtc_check_fn(tc, &n->as.fn, n->file_id, n->line, n->col);
            break;
        case QAST_DECL: {
            QSType it = qtc_expr(tc, n->as.decl.init);
            QSType ann = qs_from_name(tc->diags, n->file_id, n->line, n->col, n->as.decl.type_name, tc->form_names, tc->form_count);
            if (n->as.decl.type_name && !qs_compat(ann, it))
                qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                "Type error: variable '%s' declared as '%s', got '%s'",
                                n->as.decl.name, qs_name(&ann), qs_name(&it));
            qtc_add_sym(tc, n->as.decl.name, n->as.decl.type_name ? ann : it, n->as.decl.is_const);
            break;
        }
        case QAST_DESTRUCT:
            qtc_expr(tc, n->as.destruct.init);
            for (int i = 0; i < n->as.destruct.nlen; i++) {
                const char *nm = n->as.destruct.names[i];
                if (nm[0] == '_' && nm[1] == '\0') continue;
                if (n->as.destruct.is_decl) qtc_add_sym(tc, nm, qs_any(), n->as.destruct.is_const);
                else {
                    QTSym *s = qtc_find_sym(tc, nm);
                    if (!s) qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1, "Error: undefined variable '%s'", nm);
                    else if (s->is_const) qdiag_add(tc->diags, n->file_id, n->line, n->col, 1, "Error: cannot reassign constant '%s'", nm);
                }
            }
            break;
        case QAST_ASSIGN: {
            QAst *t = n->as.assign.target;
            QSType vt = qtc_expr(tc, n->as.assign.val);
            if (t->kind == QAST_IDENT) {
                const char *nm = t->as.ident.name;
                for (int i = 0; i < tc->state_count; i++) if (strcmp(tc->states[i], nm) == 0) return;
                QTSym *s = qtc_find_sym(tc, nm);
                if (!s) qtc_warn_or_err(tc, t->file_id, t->line, t->col, 1,
                                        "Error: variable '%s' is not declared (use ':=' to declare)", nm);
                else if (s->is_const) qdiag_add(tc->diags, t->file_id, t->line, t->col, 1,
                                                "Error: cannot reassign constant '%s'", nm);
                else if (n->as.assign.op == QTOK_EQ && !qs_compat(s->type, vt) && s->type.tag != QTYPE_ANY)
                    s->type = vt; /* allow dynamic reassignment on untyped vars */
            } else if (t->kind == QAST_FIELD) {
                QSType ot = qtc_expr(tc, t->as.field.obj);
                if (ot.tag == QTYPE_FORM) {
                    QTForm *f = qtc_find_form(tc, ot.form_name);
                    if (f) {
                        int found = 0;
                        for (int i = 0; i < f->field_count; i++) {
                            if (strcmp(f->fields[i].name, t->as.field.field) == 0) {
                                found = 1;
                                if (n->as.assign.op == QTOK_EQ && !qs_compat(f->fields[i].type, vt))
                                    qtc_warn_or_err(tc, t->file_id, t->line, t->col, 1,
                                                    "Type error: field '%s.%s' expects '%s', got '%s'",
                                                    f->name, f->fields[i].name, qs_name(&f->fields[i].type), qs_name(&vt));
                                break;
                            }
                        }
                        if (!found)
                            qtc_warn_or_err(tc, t->file_id, t->line, t->col, 1,
                                            "Error: form '%s' has no field '%s'", f->name, t->as.field.field);
                    }
                }
            } else if (t->kind == QAST_INDEX) {
                qtc_expr(tc, t->as.index.obj);
                qtc_expr(tc, t->as.index.idx);
            }
            break;
        }
        case QAST_IF:
            for (int i = 0; i < n->as.iff.conds.len; i++) {
                qtc_expr(tc, n->as.iff.conds.items[i]);
                tc->depth++;
                QAstList *sl = &n->as.iff.branches.items[i]->as.block.stmts;
                qtc_hoist_list(tc, sl);
                for (int s = 0; s < sl->len; s++) qtc_stmt(tc, sl->items[s]);
                qtc_pop_scope(tc);
            }
            if (n->as.iff.else_branch) {
                tc->depth++;
                QAstList *sl = &n->as.iff.else_branch->as.block.stmts;
                qtc_hoist_list(tc, sl);
                for (int s = 0; s < sl->len; s++) qtc_stmt(tc, sl->items[s]);
                qtc_pop_scope(tc);
            }
            break;
        case QAST_LOOP:
            tc->depth++;
            tc->loop_depth++;
            if (n->as.loop.mode == 1) qtc_expr(tc, n->as.loop.cond);
            if (n->as.loop.mode == 2 || n->as.loop.mode == 3) {
                QSType it = qtc_expr(tc, n->as.loop.iter_expr);
                if (it.tag != QTYPE_ANY && it.tag != QTYPE_ARR && it.tag != QTYPE_TUPLE &&
                    it.tag != QTYPE_RANGE && it.tag != QTYPE_STR && it.tag != QTYPE_MAP && it.tag != QTYPE_BYTES)
                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                    "Type error: cannot iterate over '%s'", qs_name(&it));
                qtc_add_sym(tc, n->as.loop.var1, n->as.loop.mode == 2 && it.tag == QTYPE_RANGE ? qs_prim(QTYPE_INT) : qs_any(), 0);
                if (n->as.loop.mode == 3) qtc_add_sym(tc, n->as.loop.var2, qs_any(), 0);
            }
            if (n->as.loop.body && n->as.loop.body->kind == QAST_BLOCK) {
                QAstList *sl = &n->as.loop.body->as.block.stmts;
                qtc_hoist_list(tc, sl);
                for (int s = 0; s < sl->len; s++) qtc_stmt(tc, sl->items[s]);
            }
            tc->loop_depth--;
            qtc_pop_scope(tc);
            break;
        case QAST_STOP:
            if (tc->loop_depth <= 0)
                qdiag_add(tc->diags, n->file_id, n->line, n->col, 1, "Syntax error: 'stop' outside orbit loop '@'");
            break;
        case QAST_SKIP:
            if (tc->loop_depth <= 0)
                qdiag_add(tc->diags, n->file_id, n->line, n->col, 1, "Syntax error: 'skip' outside orbit loop '@'");
            break;
        case QAST_RETURN:
            if (n->as.ret.expr) {
                QSType rt = qtc_expr(tc, n->as.ret.expr);
                if (tc->has_cur_ret_type && !qs_compat(tc->cur_ret_type, rt))
                    qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                    "Type error: '%s' returns '%s', expected '%s'",
                                    tc->cur_fn_name, qs_name(&rt), qs_name(&tc->cur_ret_type));
            }
            break;
        case QAST_GUARD_ARM:
            if (n->as.guard_arm.cond) qtc_expr(tc, n->as.guard_arm.cond);
            if (n->as.guard_arm.body) {
                if (n->as.guard_arm.is_block && n->as.guard_arm.body->kind == QAST_BLOCK) {
                    tc->depth++;
                    QAstList *sl = &n->as.guard_arm.body->as.block.stmts;
                    qtc_hoist_list(tc, sl);
                    for (int s = 0; s < sl->len; s++) qtc_stmt(tc, sl->items[s]);
                    qtc_pop_scope(tc);
                } else {
                    QSType rt = qtc_expr(tc, n->as.guard_arm.body);
                    if (n->as.guard_arm.is_ret && tc->has_cur_ret_type && !qs_compat(tc->cur_ret_type, rt))
                        qtc_warn_or_err(tc, n->file_id, n->line, n->col, 1,
                                        "Type error: '%s' returns '%s', expected '%s'",
                                        tc->cur_fn_name, qs_name(&rt), qs_name(&tc->cur_ret_type));
                }
            }
            break;
        case QAST_EMIT:
            if (tc->in_pure) qdiag_add(tc->diags, n->file_id, n->line, n->col, 2, "'~>>' inside <pure> function will fault at runtime");
            qtc_expr(tc, n->as.emit.expr);
            for (int i = 0; i < n->as.emit.attr_len; i++) qtc_expr(tc, n->as.emit.attrs[i].val);
            break;
        case QAST_TRY:
            tc->guard_depth++;
            tc->depth++;
            for (int i = 0; i < n->as.try_stmt.try_body->as.block.stmts.len; i++)
                qtc_stmt(tc, n->as.try_stmt.try_body->as.block.stmts.items[i]);
            qtc_pop_scope(tc);
            tc->guard_depth--;

            tc->depth++;
            qtc_add_sym(tc, n->as.try_stmt.err_var, qs_any(), 0);
            for (int i = 0; i < n->as.try_stmt.catch_body->as.block.stmts.len; i++)
                qtc_stmt(tc, n->as.try_stmt.catch_body->as.block.stmts.items[i]);
            qtc_pop_scope(tc);
            break;
        case QAST_THROW:
            qtc_expr(tc, n->as.throw_stmt.expr);
            break;
        case QAST_EXPR_STMT:
            qtc_expr(tc, n->as.expr_stmt.expr);
            break;
        default:
            break;
    }
}

static void q_typecheck_program(QVM *vm, QAstList *prog, QDiagList *diags) {
    QTChecker *tc = (QTChecker *)calloc(1, sizeof(QTChecker));
    if (!tc) return;
    tc->vm = vm;
    tc->diags = diags;
    /* Pre-populate existing REPL globals/forms if running interactively */
    for (int64_t i = 0; i < vm->globals->cap; i++) {
        if (!vm->globals->entries[i].used || vm->globals->entries[i].tomb) continue;
        QObjStr *k = vm->globals->entries[i].key;
        QVal v = vm->globals->entries[i].val;
        if (Q_IS_OBJ_TYPE(v, QOBJ_BUILTIN)) continue;
        int is_c = q_map_has(vm->global_consts, k);
        QTSym *sy = qtc_add_sym(tc, k->data, qs_any(), is_c);
        if (sy && Q_IS_OBJ_TYPE(v, QOBJ_CLOSURE)) {
            QObjProto *p = ((QObjClosure *)v.as.o)->proto;
            sy->is_fn = 1; sy->min_arity = p->min_arity; sy->max_arity = p->arity;
        }
    }
    for (int64_t i = 0; i < vm->forms->cap && tc->form_count < 64; i++) {
        if (!vm->forms->entries[i].used || vm->forms->entries[i].tomb) continue;
        QObjFormDef *fd = (QObjFormDef *)vm->forms->entries[i].val.as.o;
        snprintf(tc->form_names[tc->form_count], 64, "%s", fd->name->data);
        QTForm *f = &tc->forms[tc->form_count++];
        snprintf(f->name, 64, "%s", fd->name->data);
        for (int k = 0; k < fd->fcount && k < 32; k++) {
            snprintf(f->fields[f->field_count].name, 64, "%s", fd->fields[k].name->data);
            f->fields[f->field_count].type = qs_prim(fd->fields[k].type.tag);
            if (fd->fields[k].type.form_name)
                snprintf(f->fields[f->field_count].type.form_name, 64, "%s", fd->fields[k].type.form_name->data);
            f->fields[f->field_count].has_default = fd->fields[k].has_default;
            f->field_count++;
        }
    }
    qtc_hoist_list(tc, prog);
    for (int i = 0; i < prog->len; i++) qtc_stmt(tc, prog->items[i]);
    free(tc);
}
