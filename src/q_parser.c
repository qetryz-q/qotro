/* ===== PARSER (Q'otro v1.0) ===== */

#define Q_PEEK_BUF 16

typedef struct {
    QVM     *vm;
    QArena  *arena;
    QLexer  *lx;
    QToken   buf[Q_PEEK_BUF];
    int      head;
    int      count;
    char     cur_dir[512];
    char   **linked;
    int      linked_len;
    int      linked_cap;
    int      in_fn_body;
    int      stop_at_gt;
} QParser;

static QToken qparse_peek(QParser *p, int offset) {
    while (p->count <= offset) {
        int idx = (p->head + p->count) % Q_PEEK_BUF;
        p->buf[idx] = qlex_next(p->lx);
        p->count++;
    }
    return p->buf[(p->head + offset) % Q_PEEK_BUF];
}

static QToken qparse_cur(QParser *p) { return qparse_peek(p, 0); }

static QToken qparse_next(QParser *p) {
    QToken tk = qparse_peek(p, 0);
    p->head = (p->head + 1) % Q_PEEK_BUF;
    p->count--;
    return tk;
}

static void qparse_skip_nl(QParser *p) {
    while (qparse_cur(p).type == QTOK_NL || qparse_cur(p).type == QTOK_SEMI)
        qparse_next(p);
}

static QToken qparse_expect(QParser *p, QTokType t, const char *msg) {
    QToken tk = qparse_cur(p);
    if (tk.type != t)
        q_compile_error(p->vm, tk.file_id, tk.line, tk.col, "Syntax error: expected %s", msg);
    return qparse_next(p);
}

static int qparse_is_cont_nl(QParser *p) {
    int i = 0;
    while (qparse_peek(p, i).type == QTOK_NL) i++;
    if (i == 0) return 0;
    QTokType nt = qparse_peek(p, i).type;
    return nt == QTOK_PIPE || nt == QTOK_RPIPE || nt == QTOK_COMPOSE;
}

static void qparse_eat_cont_nl(QParser *p) {
    if (qparse_is_cont_nl(p)) {
        while (qparse_cur(p).type == QTOK_NL) qparse_next(p);
    }
}

static void qparse_opt_nl_after_op(QParser *p) {
    while (qparse_cur(p).type == QTOK_NL) qparse_next(p);
}

static QAst *qparse_expr(QParser *p);
static QAst *qparse_stmt(QParser *p);
static QAst *qparse_block(QParser *p, int allow_guard_arms);

static char *qparse_type_name(QParser *p) {
    QToken tk = qparse_expect(p, QTOK_IDENT, "type name");
    return qarena_strndup(p->arena, tk.start, (size_t)tk.len);
}

static QAttrAst *qparse_attrs(QParser *p, int *out_len) {
    int cap = 4, len = 0;
    QAttrAst *arr = (QAttrAst *)qarena_alloc(p->arena, (size_t)cap * sizeof(QAttrAst));
    qparse_expect(p, QTOK_LT, "'<'");
    int prev_gt = p->stop_at_gt;
    p->stop_at_gt = 1;
    qparse_skip_nl(p);
    while (qparse_cur(p).type != QTOK_GT && qparse_cur(p).type != QTOK_EOF) {
        QToken kt = qparse_expect(p, QTOK_IDENT, "attribute name");
        char *key = qarena_strndup(p->arena, kt.start, (size_t)kt.len);
        QAst *val = NULL;
        if (qparse_cur(p).type == QTOK_COLON) {
            qparse_next(p);
            val = qparse_expr(p);
        } else {
            val = qast_new(p->arena, QAST_BOOL, kt.file_id, kt.line, kt.col);
            val->as.bval = 1;
        }
        if (len >= cap) {
            int nc = cap * 2;
            QAttrAst *na = (QAttrAst *)qarena_alloc(p->arena, (size_t)nc * sizeof(QAttrAst));
            memcpy(na, arr, (size_t)len * sizeof(QAttrAst));
            arr = na; cap = nc;
        }
        arr[len].key = key;
        arr[len].val = val;
        len++;
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
        else break;
    }
    p->stop_at_gt = prev_gt;
    qparse_expect(p, QTOK_GT, "'>'");
    *out_len = len;
    return arr;
}

static void qparse_fn_attrs(QParser *p, QFnAst *fn) {
    qparse_expect(p, QTOK_LT, "'<'");
    int prev_gt = p->stop_at_gt;
    p->stop_at_gt = 1;
    qparse_skip_nl(p);
    int scap = 4;
    QStateAst *states = NULL;
    while (qparse_cur(p).type != QTOK_GT && qparse_cur(p).type != QTOK_EOF) {
        QToken tk = qparse_expect(p, QTOK_IDENT, "function attribute");
        if (tk.len == 4 && !memcmp(tk.start, "memo", 4)) fn->attrs |= QATTR_MEMO;
        else if (tk.len == 4 && !memcmp(tk.start, "pure", 4)) fn->attrs |= QATTR_PURE;
        else if (tk.len == 5 && !memcmp(tk.start, "trace", 5)) fn->attrs |= QATTR_TRACE;
        else if (tk.len == 4 && !memcmp(tk.start, "once", 4)) fn->attrs |= QATTR_ONCE;
        else if (tk.len == 5 && !memcmp(tk.start, "retry", 5)) {
            fn->attrs |= QATTR_RETRY;
            fn->retry_count = 3;
            if (qparse_cur(p).type == QTOK_COLON) {
                qparse_next(p);
                QToken nt = qparse_expect(p, QTOK_INT, "retry count integer");
                fn->retry_count = (int)nt.ival;
                if (fn->retry_count < 1) fn->retry_count = 1;
            }
        } else if (tk.len == 5 && !memcmp(tk.start, "state", 5)) {
            fn->attrs |= QATTR_STATE;
            if (!states) states = (QStateAst *)qarena_alloc(p->arena, (size_t)scap * sizeof(QStateAst));
            if (qparse_cur(p).type == QTOK_COLON) {
                qparse_next(p);
                QToken sv = qparse_expect(p, QTOK_IDENT, "state variable name");
                QAst *init = NULL;
                if (qparse_cur(p).type == QTOK_EQ || qparse_cur(p).type == QTOK_DECL) {
                    qparse_next(p);
                    init = qparse_expr(p);
                } else {
                    init = qast_new(p->arena, QAST_NIL, sv.file_id, sv.line, sv.col);
                }
                if (fn->state_len >= scap) {
                    int nc = scap * 2;
                    QStateAst *ns = (QStateAst *)qarena_alloc(p->arena, (size_t)nc * sizeof(QStateAst));
                    memcpy(ns, states, (size_t)fn->state_len * sizeof(QStateAst));
                    states = ns; scap = nc;
                }
                states[fn->state_len].name = qarena_strndup(p->arena, sv.start, (size_t)sv.len);
                states[fn->state_len].init_expr = init;
                fn->state_len++;
            } else if (qparse_cur(p).type == QTOK_LPAREN) {
                qparse_next(p); qparse_skip_nl(p);
                while (qparse_cur(p).type != QTOK_RPAREN && qparse_cur(p).type != QTOK_EOF) {
                    QToken sv = qparse_expect(p, QTOK_IDENT, "state variable name");
                    QAst *init = NULL;
                    if (qparse_cur(p).type == QTOK_EQ || qparse_cur(p).type == QTOK_DECL) {
                        qparse_next(p);
                        init = qparse_expr(p);
                    } else {
                        init = qast_new(p->arena, QAST_NIL, sv.file_id, sv.line, sv.col);
                    }
                    if (fn->state_len >= scap) {
                        int nc = scap * 2;
                        QStateAst *ns = (QStateAst *)qarena_alloc(p->arena, (size_t)nc * sizeof(QStateAst));
                        memcpy(ns, states, (size_t)fn->state_len * sizeof(QStateAst));
                        states = ns; scap = nc;
                    }
                    states[fn->state_len].name = qarena_strndup(p->arena, sv.start, (size_t)sv.len);
                    states[fn->state_len].init_expr = init;
                    fn->state_len++;
                    qparse_skip_nl(p);
                    if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
                    else break;
                }
                qparse_expect(p, QTOK_RPAREN, "')'");
            } else {
                q_compile_error(p->vm, tk.file_id, tk.line, tk.col, "Syntax error: expected ': name = val' or '(...)' after 'state'");
            }
        } else {
            q_compile_error(p->vm, tk.file_id, tk.line, tk.col,
                            "Unknown function attribute '%.*s' (valid: memo, pure, trace, once, retry, state)",
                            tk.len, tk.start);
        }
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
        else break;
    }
    fn->states = states;
    p->stop_at_gt = prev_gt;
    qparse_expect(p, QTOK_GT, "'>'");
}

static QAst *qparse_qfn(QParser *p, int allow_tail_name) {
    QToken qt = qparse_expect(p, QTOK_QFN, "q'");
    QAst *node = qast_new(p->arena, QAST_FN_EXPR, qt.file_id, qt.line, qt.col);
    QFnAst *fn = &node->as.fn;
    qparse_expect(p, QTOK_LPAREN, "'('");
    qparse_skip_nl(p);

    int pcap = 8;
    fn->params = (QParamAst *)qarena_alloc(p->arena, (size_t)pcap * sizeof(QParamAst));
    while (qparse_cur(p).type != QTOK_RPAREN && qparse_cur(p).type != QTOK_EOF) {
        QToken pt = qparse_expect(p, QTOK_IDENT, "parameter name");
        if (fn->param_len >= pcap) {
            int nc = pcap * 2;
            QParamAst *np = (QParamAst *)qarena_alloc(p->arena, (size_t)nc * sizeof(QParamAst));
            memcpy(np, fn->params, (size_t)fn->param_len * sizeof(QParamAst));
            fn->params = np; pcap = nc;
        }
        QParamAst *pa = &fn->params[fn->param_len++];
        pa->name = qarena_strndup(p->arena, pt.start, (size_t)pt.len);
        if (qparse_cur(p).type == QTOK_COLON) {
            qparse_next(p);
            pa->type_name = qparse_type_name(p);
        }
        if (qparse_cur(p).type == QTOK_EQ) {
            qparse_next(p);
            pa->default_expr = qparse_expr(p);
        }
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_COLONCOLON) {
            fn->has_self = 1;
            qparse_next(p);
            qparse_skip_nl(p);
            continue;
        }
        if (qparse_cur(p).type == QTOK_COMMA) {
            qparse_next(p);
            qparse_skip_nl(p);
            continue;
        }
        break;
    }
    qparse_expect(p, QTOK_RPAREN, "')'");

    /* Optional attributes <...> and optional return type : Type */
    if (qparse_cur(p).type == QTOK_LT) qparse_fn_attrs(p, fn);
    if (qparse_cur(p).type == QTOK_COLON) {
        qparse_next(p);
        fn->ret_type = qparse_type_name(p);
    }
    if (qparse_cur(p).type == QTOK_LT) qparse_fn_attrs(p, fn);

    int saved_in_fn = p->in_fn_body;
    p->in_fn_body = 1;
    if (qparse_cur(p).type == QTOK_FAT_ARROW) {
        qparse_next(p);
        qparse_opt_nl_after_op(p);
        fn->body = qparse_expr(p);
        fn->is_expr_body = 1;
    } else {
        fn->body = qparse_block(p, 1);
        fn->is_expr_body = 0;
    }
    p->in_fn_body = saved_in_fn;

    /* Optional trailing `=> name` or `=> Type::method` */
    if (allow_tail_name && qparse_cur(p).type == QTOK_FAT_ARROW) {
        qparse_next(p);
        QToken nt = qparse_expect(p, QTOK_IDENT, "function name after '=>'");
        char *first = qarena_strndup(p->arena, nt.start, (size_t)nt.len);
        if (qparse_cur(p).type == QTOK_COLONCOLON) {
            qparse_next(p);
            QToken mt = qparse_expect(p, QTOK_IDENT, "method name after '::'");
            fn->owner_form = first;
            fn->name = qarena_strndup(p->arena, mt.start, (size_t)mt.len);
        } else {
            fn->name = first;
        }
        fn->is_named_tail = 1;
        node->kind = QAST_FN_DECL;
    }
    return node;
}

static QPat *qparse_pat(QParser *p);

static QPat *qparse_pat_single(QParser *p) {
    QToken tk = qparse_cur(p);
    QPat *pat = (QPat *)qarena_alloc(p->arena, sizeof(QPat));
    pat->line = tk.line; pat->col = tk.col; pat->file_id = tk.file_id;

    if (tk.type == QTOK_IDENT && tk.len == 1 && tk.start[0] == '_') {
        qparse_next(p);
        pat->kind = QPAT_WILD;
        return pat;
    }
    if (tk.type == QTOK_LPAREN) {
        qparse_next(p);
        pat->kind = QPAT_TUPLE;
        int cap = 4;
        pat->subs = (QPat **)qarena_alloc(p->arena, (size_t)cap * sizeof(QPat *));
        qparse_skip_nl(p);
        while (qparse_cur(p).type != QTOK_RPAREN && qparse_cur(p).type != QTOK_EOF) {
            if (pat->sub_len >= cap) {
                int nc = cap * 2;
                QPat **ns = (QPat **)qarena_alloc(p->arena, (size_t)nc * sizeof(QPat *));
                memcpy(ns, pat->subs, (size_t)pat->sub_len * sizeof(QPat *));
                pat->subs = ns; cap = nc;
            }
            pat->subs[pat->sub_len++] = qparse_pat(p);
            qparse_skip_nl(p);
            if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
            else break;
        }
        qparse_expect(p, QTOK_RPAREN, "')'");
        return pat;
    }
    if (tk.type == QTOK_MINUS || tk.type == QTOK_INT || tk.type == QTOK_FLOAT ||
        tk.type == QTOK_STR || tk.type == QTOK_TRUE || tk.type == QTOK_FALSE || tk.type == QTOK_NIL) {
        QAst *lit = NULL;
        if (tk.type == QTOK_MINUS) {
            qparse_next(p);
            QToken nt = qparse_cur(p);
            if (nt.type == QTOK_INT) { qparse_next(p); lit = qast_new(p->arena, QAST_INT, tk.file_id, tk.line, tk.col); lit->as.ival = -nt.ival; }
            else if (nt.type == QTOK_FLOAT) { qparse_next(p); lit = qast_new(p->arena, QAST_FLOAT, tk.file_id, tk.line, tk.col); lit->as.fval = -nt.fval; }
            else q_compile_error(p->vm, nt.file_id, nt.line, nt.col, "Syntax error: expected number after '-' in pattern");
        } else if (tk.type == QTOK_INT) {
            qparse_next(p); lit = qast_new(p->arena, QAST_INT, tk.file_id, tk.line, tk.col); lit->as.ival = tk.ival;
        } else if (tk.type == QTOK_FLOAT) {
            qparse_next(p); lit = qast_new(p->arena, QAST_FLOAT, tk.file_id, tk.line, tk.col); lit->as.fval = tk.fval;
        } else if (tk.type == QTOK_STR) {
            qparse_next(p); lit = qast_new(p->arena, QAST_STR, tk.file_id, tk.line, tk.col);
            lit->as.str.s = qarena_strndup(p->arena, tk.sval, (size_t)tk.slen); lit->as.str.len = tk.slen; free(tk.sval);
        } else if (tk.type == QTOK_TRUE || tk.type == QTOK_FALSE) {
            qparse_next(p); lit = qast_new(p->arena, QAST_BOOL, tk.file_id, tk.line, tk.col); lit->as.bval = (tk.type == QTOK_TRUE);
        } else {
            qparse_next(p); lit = qast_new(p->arena, QAST_NIL, tk.file_id, tk.line, tk.col);
        }
        if (qparse_cur(p).type == QTOK_DOTDOT || qparse_cur(p).type == QTOK_DOTDOTEQ) {
            int incl = (qparse_cur(p).type == QTOK_DOTDOTEQ);
            qparse_next(p);
            int neg = 0;
            if (qparse_cur(p).type == QTOK_MINUS) { neg = 1; qparse_next(p); }
            QToken et = qparse_expect(p, QTOK_INT, "range end integer");
            QAst *end = qast_new(p->arena, QAST_INT, et.file_id, et.line, et.col);
            end->as.ival = neg ? -et.ival : et.ival;
            pat->kind = QPAT_RANGE;
            pat->expr = lit;
            pat->expr_end = end;
            pat->inclusive = incl;
            return pat;
        }
        pat->kind = QPAT_LIT;
        pat->expr = lit;
        return pat;
    }
    if (tk.type == QTOK_IDENT) {
        qparse_next(p);
        pat->kind = QPAT_BIND;
        pat->bind_name = qarena_strndup(p->arena, tk.start, (size_t)tk.len);
        return pat;
    }
    q_compile_error(p->vm, tk.file_id, tk.line, tk.col, "Syntax error: invalid match pattern");
    return pat;
}

static QPat *qparse_pat(QParser *p) {
    QPat *first = qparse_pat_single(p);
    if (qparse_cur(p).type != QTOK_BAR) return first;
    QPat *or_pat = (QPat *)qarena_alloc(p->arena, sizeof(QPat));
    or_pat->kind = QPAT_OR;
    or_pat->line = first->line; or_pat->col = first->col; or_pat->file_id = first->file_id;
    int cap = 4;
    or_pat->subs = (QPat **)qarena_alloc(p->arena, (size_t)cap * sizeof(QPat *));
    or_pat->subs[or_pat->sub_len++] = first;
    while (qparse_cur(p).type == QTOK_BAR) {
        qparse_next(p);
        if (or_pat->sub_len >= cap) {
            int nc = cap * 2;
            QPat **ns = (QPat **)qarena_alloc(p->arena, (size_t)nc * sizeof(QPat *));
            memcpy(ns, or_pat->subs, (size_t)or_pat->sub_len * sizeof(QPat *));
            or_pat->subs = ns; cap = nc;
        }
        or_pat->subs[or_pat->sub_len++] = qparse_pat_single(p);
    }
    return or_pat;
}

static QAst *qparse_match(QParser *p) {
    QToken mt = qparse_expect(p, QTOK_MATCH, "'?\?'");
    QAst *n = qast_new(p->arena, QAST_MATCH, mt.file_id, mt.line, mt.col);
    n->as.match.subject = qparse_expr(p);
    qparse_skip_nl(p);
    qparse_expect(p, QTOK_LBRACE, "'{'");
    qparse_skip_nl(p);
    int cap = 8;
    n->as.match.arms = (QMatchArm *)qarena_alloc(p->arena, (size_t)cap * sizeof(QMatchArm));
    while (qparse_cur(p).type != QTOK_RBRACE && qparse_cur(p).type != QTOK_EOF) {
        if (qparse_cur(p).type == QTOK_BAR) qparse_next(p);
        QPat *pat = qparse_pat(p);
        QAst *guard = NULL;
        if (qparse_cur(p).type == QTOK_QMARK) {
            qparse_next(p);
            guard = qparse_expr(p);
        }
        qparse_expect(p, QTOK_FAT_ARROW, "'=>'");
        qparse_opt_nl_after_op(p);
        QAst *body = NULL;
        int is_block = 0;
        if (qparse_cur(p).type == QTOK_LBRACE) {
            body = qparse_block(p, 0);
            is_block = 1;
        } else {
            body = qparse_expr(p);
        }
        if (n->as.match.arm_len >= cap) {
            int nc = cap * 2;
            QMatchArm *na = (QMatchArm *)qarena_alloc(p->arena, (size_t)nc * sizeof(QMatchArm));
            memcpy(na, n->as.match.arms, (size_t)n->as.match.arm_len * sizeof(QMatchArm));
            n->as.match.arms = na; cap = nc;
        }
        n->as.match.arms[n->as.match.arm_len++] = (QMatchArm){ pat, guard, body, is_block };
        qparse_skip_nl(p);
    }
    qparse_expect(p, QTOK_RBRACE, "'}'");
    return n;
}

static QAst *qparse_primary(QParser *p) {
    QToken tk = qparse_cur(p);
    if (tk.type == QTOK_INT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_INT, tk.file_id, tk.line, tk.col);
        n->as.ival = tk.ival; return n;
    }
    if (tk.type == QTOK_FLOAT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_FLOAT, tk.file_id, tk.line, tk.col);
        n->as.fval = tk.fval; return n;
    }
    if (tk.type == QTOK_TRUE || tk.type == QTOK_FALSE) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_BOOL, tk.file_id, tk.line, tk.col);
        n->as.bval = (tk.type == QTOK_TRUE); return n;
    }
    if (tk.type == QTOK_NIL) {
        qparse_next(p);
        return qast_new(p->arena, QAST_NIL, tk.file_id, tk.line, tk.col);
    }
    if (tk.type == QTOK_STR) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_STR, tk.file_id, tk.line, tk.col);
        n->as.str.s = qarena_strndup(p->arena, tk.sval, (size_t)tk.slen);
        n->as.str.len = tk.slen;
        free(tk.sval);
        return n;
    }
    if (tk.type == QTOK_STR_PART) {
        QAst *n = qast_new(p->arena, QAST_INTERP, tk.file_id, tk.line, tk.col);
        for (;;) {
            QToken pt = qparse_next(p);
            if (pt.slen > 0) {
                QAst *s = qast_new(p->arena, QAST_STR, pt.file_id, pt.line, pt.col);
                s->as.str.s = qarena_strndup(p->arena, pt.sval, (size_t)pt.slen);
                s->as.str.len = pt.slen;
                qast_list_push(p->arena, &n->as.interp.parts, s);
            }
            free(pt.sval);
            if (pt.type == QTOK_STR_END) break;
            if (pt.type != QTOK_STR_PART)
                q_compile_error(p->vm, pt.file_id, pt.line, pt.col, "Syntax error: malformed string interpolation");
            QAst *expr = qparse_expr(p);
            qast_list_push(p->arena, &n->as.interp.parts, expr);
            QTokType nt = qparse_cur(p).type;
            if (nt != QTOK_STR_PART && nt != QTOK_STR_END)
                q_compile_error(p->vm, qparse_cur(p).file_id, qparse_cur(p).line, qparse_cur(p).col,
                                "Syntax error: expected '}' closing string interpolation");
        }
        return n;
    }
    if (tk.type == QTOK_IDENT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_IDENT, tk.file_id, tk.line, tk.col);
        n->as.ident.name = qarena_strndup(p->arena, tk.start, (size_t)tk.len);
        return n;
    }
    if (tk.type == QTOK_QFN) {
        return qparse_qfn(p, 0);
    }
    if (tk.type == QTOK_MATCH) {
        return qparse_match(p);
    }
    if (tk.type == QTOK_RECV) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_RECV, tk.file_id, tk.line, tk.col);
        if (qparse_cur(p).type == QTOK_LT) {
            n->as.recv.attrs = qparse_attrs(p, &n->as.recv.attr_len);
        }
        return n;
    }
    if (tk.type == QTOK_LBRACKET) {
        qparse_next(p);
        int prev_gt = p->stop_at_gt; p->stop_at_gt = 0;
        QAst *n = qast_new(p->arena, QAST_ARR, tk.file_id, tk.line, tk.col);
        qparse_skip_nl(p);
        while (qparse_cur(p).type != QTOK_RBRACKET && qparse_cur(p).type != QTOK_EOF) {
            qast_list_push(p->arena, &n->as.list.items, qparse_expr(p));
            qparse_skip_nl(p);
            if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
            else break;
        }
        p->stop_at_gt = prev_gt;
        qparse_expect(p, QTOK_RBRACKET, "']'");
        return n;
    }
    if (tk.type == QTOK_LBRACE) {
        qparse_next(p);
        int prev_gt = p->stop_at_gt; p->stop_at_gt = 0;
        QAst *n = qast_new(p->arena, QAST_MAP, tk.file_id, tk.line, tk.col);
        qparse_skip_nl(p);
        while (qparse_cur(p).type != QTOK_RBRACE && qparse_cur(p).type != QTOK_EOF) {
            QAst *k = NULL;
            if (qparse_cur(p).type == QTOK_IDENT && qparse_peek(p, 1).type == QTOK_COLON) {
                QToken kt = qparse_next(p);
                k = qast_new(p->arena, QAST_STR, kt.file_id, kt.line, kt.col);
                k->as.str.s = qarena_strndup(p->arena, kt.start, (size_t)kt.len);
                k->as.str.len = kt.len;
            } else {
                k = qparse_expr(p);
            }
            qparse_expect(p, QTOK_COLON, "':'");
            qparse_opt_nl_after_op(p);
            QAst *v = qparse_expr(p);
            qast_list_push(p->arena, &n->as.map.keys, k);
            qast_list_push(p->arena, &n->as.map.vals, v);
            qparse_skip_nl(p);
            if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
            else break;
        }
        p->stop_at_gt = prev_gt;
        qparse_expect(p, QTOK_RBRACE, "'}'");
        return n;
    }
    if (tk.type == QTOK_LPAREN) {
        qparse_next(p);
        int prev_gt = p->stop_at_gt; p->stop_at_gt = 0;
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_RPAREN) {
            qparse_next(p);
            p->stop_at_gt = prev_gt;
            return qast_new(p->arena, QAST_TUPLE, tk.file_id, tk.line, tk.col);
        }
        QAst *first = qparse_expr(p);
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_COMMA) {
            QAst *tup = qast_new(p->arena, QAST_TUPLE, tk.file_id, tk.line, tk.col);
            qast_list_push(p->arena, &tup->as.list.items, first);
            while (qparse_cur(p).type == QTOK_COMMA) {
                qparse_next(p);
                qparse_skip_nl(p);
                if (qparse_cur(p).type == QTOK_RPAREN) break;
                qast_list_push(p->arena, &tup->as.list.items, qparse_expr(p));
                qparse_skip_nl(p);
            }
            p->stop_at_gt = prev_gt;
            qparse_expect(p, QTOK_RPAREN, "')'");
            return tup;
        }
        p->stop_at_gt = prev_gt;
        qparse_expect(p, QTOK_RPAREN, "')'");
        return first;
    }
    q_compile_error(p->vm, tk.file_id, tk.line, tk.col, "Syntax error: expected expression");
    return NULL;
}

static QAst *qparse_postfix(QParser *p) {
    QAst *expr = qparse_primary(p);
    for (;;) {
        QToken tk = qparse_cur(p);
        if (tk.type == QTOK_LPAREN) {
            qparse_next(p);
            QAst *c = qast_new(p->arena, QAST_CALL, tk.file_id, tk.line, tk.col);
            c->as.call.callee = expr;
            qparse_skip_nl(p);
            while (qparse_cur(p).type != QTOK_RPAREN && qparse_cur(p).type != QTOK_EOF) {
                qast_list_push(p->arena, &c->as.call.args, qparse_expr(p));
                qparse_skip_nl(p);
                if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
                else break;
            }
            qparse_expect(p, QTOK_RPAREN, "')'");
            expr = c;
        } else if (tk.type == QTOK_LBRACKET) {
            qparse_next(p);
            QAst *idx = qparse_expr(p);
            qparse_expect(p, QTOK_RBRACKET, "']'");
            QAst *n = qast_new(p->arena, QAST_INDEX, tk.file_id, tk.line, tk.col);
            n->as.index.obj = expr;
            n->as.index.idx = idx;
            expr = n;
        } else if (tk.type == QTOK_DOT) {
            qparse_next(p);
            QToken ft = qparse_expect(p, QTOK_IDENT, "field or method name after '.'");
            QAst *n = qast_new(p->arena, QAST_FIELD, tk.file_id, tk.line, tk.col);
            n->as.field.obj = expr;
            n->as.field.field = qarena_strndup(p->arena, ft.start, (size_t)ft.len);
            expr = n;
        } else {
            break;
        }
    }
    return expr;
}

static QAst *qparse_unary(QParser *p) {
    QToken tk = qparse_cur(p);
    if (tk.type == QTOK_MINUS || tk.type == QTOK_BANG) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_UNARY, tk.file_id, tk.line, tk.col);
        n->as.unary.op = tk.type;
        n->as.unary.rhs = qparse_unary(p);
        return n;
    }
    return qparse_postfix(p);
}

static QAst *qparse_mul(QParser *p) {
    QAst *lhs = qparse_unary(p);
    while (qparse_cur(p).type == QTOK_STAR || qparse_cur(p).type == QTOK_SLASH || qparse_cur(p).type == QTOK_MOD) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_unary(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_add(QParser *p) {
    QAst *lhs = qparse_mul(p);
    while (qparse_cur(p).type == QTOK_PLUS || qparse_cur(p).type == QTOK_MINUS) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_mul(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_mes(QParser *p) {
    QAst *lhs = qparse_add(p);
    while (qparse_cur(p).type == QTOK_MES) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_add(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_cmp(QParser *p) {
    QAst *lhs = qparse_mes(p);
    for (;;) {
        QTokType t = qparse_cur(p).type;
        if (t == QTOK_GT && p->stop_at_gt) break;
        if (t != QTOK_EQEQ && t != QTOK_NEQ && t != QTOK_LT && t != QTOK_GT && t != QTOK_LE && t != QTOK_GE) break;
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_mes(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_and(QParser *p) {
    QAst *lhs = qparse_cmp(p);
    while (qparse_cur(p).type == QTOK_AND) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_cmp(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_or(QParser *p) {
    QAst *lhs = qparse_and(p);
    while (qparse_cur(p).type == QTOK_OR) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_and(p);
        QAst *n = qast_new(p->arena, QAST_BINARY, op.file_id, op.line, op.col);
        n->as.binary.op = op.type; n->as.binary.lhs = lhs; n->as.binary.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_range(QParser *p) {
    QAst *lhs = qparse_or(p);
    if (qparse_cur(p).type == QTOK_DOTDOT || qparse_cur(p).type == QTOK_DOTDOTEQ) {
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_or(p);
        QAst *n = qast_new(p->arena, QAST_RANGE, op.file_id, op.line, op.col);
        n->as.range.start = lhs;
        n->as.range.end = rhs;
        n->as.range.inclusive = (op.type == QTOK_DOTDOTEQ);
        return n;
    }
    return lhs;
}

static QAst *qparse_compose(QParser *p) {
    QAst *lhs = qparse_range(p);
    for (;;) {
        if (qparse_is_cont_nl(p)) {
            int i = 0; while (qparse_peek(p, i).type == QTOK_NL) i++;
            if (qparse_peek(p, i).type == QTOK_COMPOSE) { qparse_eat_cont_nl(p); }
        }
        if (qparse_cur(p).type != QTOK_COMPOSE) break;
        QToken op = qparse_next(p);
        qparse_opt_nl_after_op(p);
        QAst *rhs = qparse_range(p);
        QAst *n = qast_new(p->arena, QAST_COMPOSE, op.file_id, op.line, op.col);
        n->as.pair.lhs = lhs;
        n->as.pair.rhs = rhs;
        lhs = n;
    }
    return lhs;
}

static QAst *qparse_pipe(QParser *p) {
    QAst *lhs = qparse_compose(p);
    for (;;) {
        if (qparse_is_cont_nl(p)) {
            int i = 0; while (qparse_peek(p, i).type == QTOK_NL) i++;
            if (qparse_peek(p, i).type == QTOK_PIPE) qparse_eat_cont_nl(p);
        }
        if (qparse_cur(p).type == QTOK_PIPE) {
            QToken op = qparse_next(p);
            qparse_opt_nl_after_op(p);
            QAst *rhs = NULL;
            if (qparse_cur(p).type == QTOK_EMIT) {
                QToken et = qparse_next(p);
                rhs = qast_new(p->arena, QAST_EMIT, et.file_id, et.line, et.col);
                if (qparse_cur(p).type == QTOK_LT)
                    rhs->as.emit.attrs = qparse_attrs(p, &rhs->as.emit.attr_len);
                rhs->as.emit.expr = NULL; /* injected by pipe */
            } else {
                rhs = qparse_compose(p);
            }
            QAst *n = qast_new(p->arena, QAST_PIPE, op.file_id, op.line, op.col);
            n->as.pair.lhs = lhs;
            n->as.pair.rhs = rhs;
            lhs = n;
        } else if (qparse_cur(p).type == QTOK_RPIPE) {
            QToken op = qparse_next(p);
            qparse_opt_nl_after_op(p);
            QAst *rhs = qparse_pipe(p);
            QAst *n = qast_new(p->arena, QAST_RPIPE, op.file_id, op.line, op.col);
            n->as.pair.lhs = lhs;
            n->as.pair.rhs = rhs;
            return n;
        } else {
            break;
        }
    }
    return lhs;
}

static QAst *qparse_expr(QParser *p) {
    return qparse_pipe(p);
}

static QAst *qparse_block(QParser *p, int allow_guard_arms) {
    qparse_skip_nl(p);
    QToken bt = qparse_expect(p, QTOK_LBRACE, "'{'");
    QAst *blk = qast_new(p->arena, QAST_BLOCK, bt.file_id, bt.line, bt.col);
    qparse_skip_nl(p);
    while (qparse_cur(p).type != QTOK_RBRACE && qparse_cur(p).type != QTOK_EOF) {
        if (allow_guard_arms && qparse_cur(p).type == QTOK_BAR) {
            QToken bar = qparse_next(p);
            QAst *ga = qast_new(p->arena, QAST_GUARD_ARM, bar.file_id, bar.line, bar.col);
            if (qparse_cur(p).type == QTOK_IDENT && qparse_cur(p).len == 1 && qparse_cur(p).start[0] == '_') {
                qparse_next(p);
                ga->as.guard_arm.cond = NULL;
            } else {
                ga->as.guard_arm.cond = qparse_expr(p);
            }
            qparse_expect(p, QTOK_FAT_ARROW, "'=>'");
            qparse_opt_nl_after_op(p);
            if (qparse_cur(p).type == QTOK_CARET) {
                qparse_next(p);
                ga->as.guard_arm.is_ret = 1;
                if (qparse_cur(p).type != QTOK_NL && qparse_cur(p).type != QTOK_BAR && qparse_cur(p).type != QTOK_RBRACE)
                    ga->as.guard_arm.body = qparse_expr(p);
            } else if (qparse_cur(p).type == QTOK_LBRACE) {
                ga->as.guard_arm.is_block = 1;
                ga->as.guard_arm.body = qparse_block(p, 0);
            } else {
                ga->as.guard_arm.is_ret = 1;
                ga->as.guard_arm.body = qparse_expr(p);
            }
            qast_list_push(p->arena, &blk->as.block.stmts, ga);
        } else {
            qast_list_push(p->arena, &blk->as.block.stmts, qparse_stmt(p));
        }
        qparse_skip_nl(p);
    }
    qparse_expect(p, QTOK_RBRACE, "'}'");
    return blk;
}

static int qparse_is_linked(QParser *p, const char *path) {
    for (int i = 0; i < p->linked_len; i++)
        if (strcmp(p->linked[i], path) == 0) return 1;
    return 0;
}

static void qparse_mark_linked(QParser *p, const char *path) {
    if (p->linked_len >= p->linked_cap) {
        int nc = p->linked_cap < 16 ? 16 : p->linked_cap * 2;
        p->linked = (char **)realloc(p->linked, (size_t)nc * sizeof(char *));
        p->linked_cap = nc;
    }
    p->linked[p->linked_len++] = strdup(path);
}

static char *qparse_resolve_link(QVM *vm, const char *cur_dir, const char *raw, char *resolved_out, size_t cap, size_t *out_len) {
    char cand[1024];
    /* 1. Relative to cur_dir */
    if (raw[0] == '/' || (isalpha((unsigned char)raw[0]) && raw[1] == ':'))
        snprintf(cand, sizeof(cand), "%s", raw);
    else if (cur_dir[0] && strcmp(cur_dir, ".") != 0)
        snprintf(cand, sizeof(cand), "%s/%s", cur_dir, raw);
    else
        snprintf(cand, sizeof(cand), "%s", raw);
    char *content = q_read_text_disk_or_vfs(vm, cand, out_len);
    if (content) { snprintf(resolved_out, cap, "%s", cand); return content; }

    /* 2. Direct path (CWD or VFS) */
    content = q_read_text_disk_or_vfs(vm, raw, out_len);
    if (content) { snprintf(resolved_out, cap, "%s", raw); return content; }

    /* 2b. Package modules in qotro_modules/ */
    {
        static const char *fmts[] = {
            "qotro_modules/%s",
            "qotro_modules/%s.qo",
            "qotro_modules/%s/init.qo",
            "qotro_modules/%s/main.qo",
            NULL
        };
        for (int k = 0; fmts[k]; k++) {
            snprintf(cand, sizeof(cand), fmts[k], raw);
            content = q_read_text_disk_or_vfs(vm, cand, out_len);
            if (content) { snprintf(resolved_out, cap, "%s", cand); return content; }
        }
    }

    /* 3. Relative to qotro executable dir & ../share/qotro */
    char self_p[1024];
    if (q_get_self_path(NULL, self_p, sizeof(self_p))) {
        char *sl = strrchr(self_p, '/');
        char *bs = strrchr(self_p, '\\');
        if (bs && (!sl || bs > sl)) sl = bs;
        if (sl) {
            *sl = '\0';
            snprintf(cand, sizeof(cand), "%s/%s", self_p, raw);
            content = q_read_text_disk_or_vfs(vm, cand, out_len);
            if (content) { snprintf(resolved_out, cap, "%s", cand); return content; }
            snprintf(cand, sizeof(cand), "%s/../share/qotro/%s", self_p, raw);
            content = q_read_text_disk_or_vfs(vm, cand, out_len);
            if (content) { snprintf(resolved_out, cap, "%s", cand); return content; }
        }
    }

    /* 4. $QOTRO_HOME */
    const char *qh = getenv("QOTRO_HOME");
    if (qh && qh[0]) {
        snprintf(cand, sizeof(cand), "%s/%s", qh, raw);
        content = q_read_text_disk_or_vfs(vm, cand, out_len);
        if (content) { snprintf(resolved_out, cap, "%s", cand); return content; }
    }
    return NULL;
}

static QAst *qparse_link(QParser *p) {
    QToken lt = qparse_expect(p, QTOK_LINK, "'link'");
    QToken pt = qparse_expect(p, QTOK_STR, "module path string");
    char *raw = qarena_strndup(p->arena, pt.sval, (size_t)pt.slen);
    free(pt.sval);

    char full[1024];
    size_t flen = 0;
    char *content = qparse_resolve_link(p->vm, p->cur_dir, raw, full, sizeof(full), &flen);
    if (!content) {
        q_compile_error(p->vm, lt.file_id, lt.line, lt.col, "Link error: cannot open module '%s'", raw);
    }

    QAst *node = qast_new(p->arena, QAST_LINK, lt.file_id, lt.line, lt.col);
    node->as.link.path = qarena_strdup(p->arena, full);

    if (qparse_is_linked(p, full) || qparse_is_linked(p, raw)) { free(content); return node; }
    qparse_mark_linked(p, full);
    qparse_mark_linked(p, raw);

    int fid = q_register_source(p->vm, full, content, flen);
    QLexer sub_lx;
    qlex_init(&sub_lx, p->vm, content, fid);

    QLexer *saved_lx = p->lx;
    QToken saved_buf[Q_PEEK_BUF];
    memcpy(saved_buf, p->buf, sizeof(saved_buf));
    int saved_head = p->head, saved_count = p->count;
    char saved_dir[512];
    memcpy(saved_dir, p->cur_dir, sizeof(saved_dir));

    const char *sl = strrchr(full, '/');
    const char *bs = strrchr(full, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (sl) {
        size_t dl = (size_t)(sl - full);
        if (dl >= sizeof(p->cur_dir)) dl = sizeof(p->cur_dir) - 1;
        memcpy(p->cur_dir, full, dl);
        p->cur_dir[dl] = '\0';
    }

    p->lx = &sub_lx;
    p->head = 0; p->count = 0;
    qparse_skip_nl(p);
    while (qparse_cur(p).type != QTOK_EOF) {
        qast_list_push(p->arena, &node->as.link.linked_stmts, qparse_stmt(p));
        qparse_skip_nl(p);
    }

    p->lx = saved_lx;
    memcpy(p->buf, saved_buf, sizeof(saved_buf));
    p->head = saved_head; p->count = saved_count;
    memcpy(p->cur_dir, saved_dir, sizeof(saved_dir));
    free(content);
    return node;
}

/* Look ahead to check if `(ident, ident, ...) :=` or `=` destructuring */
static int qparse_is_destruct(QParser *p) {
    if (qparse_cur(p).type != QTOK_LPAREN) return 0;
    int i = 1;
    while (qparse_peek(p, i).type == QTOK_NL) i++;
    if (qparse_peek(p, i).type != QTOK_IDENT) return 0;
    i++;
    int saw_comma = 0;
    for (;;) {
        while (qparse_peek(p, i).type == QTOK_NL) i++;
        QTokType t = qparse_peek(p, i).type;
        if (t == QTOK_COMMA) {
            saw_comma = 1; i++;
            while (qparse_peek(p, i).type == QTOK_NL) i++;
            if (qparse_peek(p, i).type == QTOK_RPAREN) break;
            if (qparse_peek(p, i).type != QTOK_IDENT) return 0;
            i++;
        } else if (t == QTOK_RPAREN) {
            break;
        } else {
            return 0;
        }
    }
    if (!saw_comma) return 0;
    i++;
    QTokType after = qparse_peek(p, i).type;
    return after == QTOK_DECL || after == QTOK_CONST_EQ || after == QTOK_EQ;
}

static QAst *qparse_stmt(QParser *p) {
    qparse_skip_nl(p);
    QToken tk = qparse_cur(p);

    if (tk.type == QTOK_LINK) return qparse_link(p);

    if (tk.type == QTOK_FORM) {
        qparse_next(p);
        QToken nt = qparse_expect(p, QTOK_IDENT, "form name");
        QAst *n = qast_new(p->arena, QAST_FORM_DECL, tk.file_id, tk.line, tk.col);
        n->as.form.name = qarena_strndup(p->arena, nt.start, (size_t)nt.len);
        qparse_skip_nl(p);
        qparse_expect(p, QTOK_LBRACE, "'{'");
        qparse_skip_nl(p);
        int cap = 8;
        n->as.form.fields = (QFieldAst *)qarena_alloc(p->arena, (size_t)cap * sizeof(QFieldAst));
        while (qparse_cur(p).type != QTOK_RBRACE && qparse_cur(p).type != QTOK_EOF) {
            QToken ft = qparse_expect(p, QTOK_IDENT, "field name");
            char *fname = qarena_strndup(p->arena, ft.start, (size_t)ft.len);
            char *ftype = NULL;
            QAst *def = NULL;
            if (qparse_cur(p).type == QTOK_COLON) {
                qparse_next(p);
                ftype = qparse_type_name(p);
            }
            if (qparse_cur(p).type == QTOK_EQ) {
                qparse_next(p);
                def = qparse_expr(p);
            }
            if (n->as.form.field_len >= cap) {
                int nc = cap * 2;
                QFieldAst *nf = (QFieldAst *)qarena_alloc(p->arena, (size_t)nc * sizeof(QFieldAst));
                memcpy(nf, n->as.form.fields, (size_t)n->as.form.field_len * sizeof(QFieldAst));
                n->as.form.fields = nf; cap = nc;
            }
            n->as.form.fields[n->as.form.field_len++] = (QFieldAst){ fname, ftype, def };
            if (qparse_cur(p).type == QTOK_COMMA) qparse_next(p);
            qparse_skip_nl(p);
        }
        qparse_expect(p, QTOK_RBRACE, "'}'");
        return n;
    }

    if (tk.type == QTOK_QFN) {
        return qparse_qfn(p, 1);
    }

    if (tk.type == QTOK_EMIT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_EMIT, tk.file_id, tk.line, tk.col);
        if (qparse_cur(p).type == QTOK_LT) {
            n->as.emit.attrs = qparse_attrs(p, &n->as.emit.attr_len);
        }
        n->as.emit.expr = qparse_expr(p);
        return n;
    }

    if (tk.type == QTOK_CARET) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_RETURN, tk.file_id, tk.line, tk.col);
        QTokType nt = qparse_cur(p).type;
        if (nt != QTOK_NL && nt != QTOK_SEMI && nt != QTOK_RBRACE && nt != QTOK_EOF && nt != QTOK_BAR)
            n->as.ret.expr = qparse_expr(p);
        return n;
    }

    if (tk.type == QTOK_STOP) {
        qparse_next(p);
        return qast_new(p->arena, QAST_STOP, tk.file_id, tk.line, tk.col);
    }
    if (tk.type == QTOK_SKIP) {
        qparse_next(p);
        return qast_new(p->arena, QAST_SKIP, tk.file_id, tk.line, tk.col);
    }

    if (tk.type == QTOK_GUARD) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_TRY, tk.file_id, tk.line, tk.col);
        n->as.try_stmt.try_body = qparse_block(p, 0);
        qparse_skip_nl(p);
        qparse_expect(p, QTOK_TRAP, "'trap'");
        QToken et = qparse_expect(p, QTOK_IDENT, "error variable name after 'trap'");
        n->as.try_stmt.err_var = qarena_strndup(p->arena, et.start, (size_t)et.len);
        n->as.try_stmt.catch_body = qparse_block(p, 0);
        return n;
    }

    if (tk.type == QTOK_FAULT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_THROW, tk.file_id, tk.line, tk.col);
        n->as.throw_stmt.expr = qparse_expr(p);
        return n;
    }

    if (tk.type == QTOK_QMARK) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_IF, tk.file_id, tk.line, tk.col);
        qast_list_push(p->arena, &n->as.iff.conds, qparse_expr(p));
        qast_list_push(p->arena, &n->as.iff.branches, qparse_block(p, 0));
        for (;;) {
            qparse_skip_nl(p);
            if (qparse_cur(p).type == QTOK_ELIF) {
                qparse_next(p);
                qast_list_push(p->arena, &n->as.iff.conds, qparse_expr(p));
                qast_list_push(p->arena, &n->as.iff.branches, qparse_block(p, 0));
            } else if (qparse_cur(p).type == QTOK_BANG) {
                qparse_next(p);
                qparse_skip_nl(p);
                if (qparse_cur(p).type == QTOK_QMARK) {
                    qparse_next(p);
                    qast_list_push(p->arena, &n->as.iff.conds, qparse_expr(p));
                    qast_list_push(p->arena, &n->as.iff.branches, qparse_block(p, 0));
                } else {
                    n->as.iff.else_branch = qparse_block(p, 0);
                    break;
                }
            } else {
                break;
            }
        }
        return n;
    }

    if (tk.type == QTOK_AT) {
        qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_LOOP, tk.file_id, tk.line, tk.col);
        qparse_skip_nl(p);
        if (qparse_cur(p).type == QTOK_LBRACE) {
            n->as.loop.mode = 0; /* infinite @ { ... } */
        } else if (qparse_cur(p).type == QTOK_IDENT && qparse_peek(p, 1).type == QTOK_LARROW) {
            QToken v1 = qparse_next(p);
            qparse_next(p); /* <- */
            n->as.loop.mode = 2;
            n->as.loop.var1 = qarena_strndup(p->arena, v1.start, (size_t)v1.len);
            n->as.loop.iter_expr = qparse_expr(p);
        } else if (qparse_cur(p).type == QTOK_LPAREN &&
                   qparse_peek(p, 1).type == QTOK_IDENT &&
                   qparse_peek(p, 2).type == QTOK_COMMA &&
                   qparse_peek(p, 3).type == QTOK_IDENT &&
                   qparse_peek(p, 4).type == QTOK_RPAREN &&
                   qparse_peek(p, 5).type == QTOK_LARROW) {
            qparse_next(p); /* ( */
            QToken v1 = qparse_next(p);
            qparse_next(p); /* , */
            QToken v2 = qparse_next(p);
            qparse_next(p); /* ) */
            qparse_next(p); /* <- */
            n->as.loop.mode = 3;
            n->as.loop.var1 = qarena_strndup(p->arena, v1.start, (size_t)v1.len);
            n->as.loop.var2 = qarena_strndup(p->arena, v2.start, (size_t)v2.len);
            n->as.loop.iter_expr = qparse_expr(p);
        } else {
            n->as.loop.mode = 1; /* while @ cond { ... } */
            n->as.loop.cond = qparse_expr(p);
        }
        n->as.loop.body = qparse_block(p, 0);
        return n;
    }

    if (qparse_is_destruct(p)) {
        QAst *n = qast_new(p->arena, QAST_DESTRUCT, tk.file_id, tk.line, tk.col);
        qparse_next(p); /* ( */
        int cap = 4;
        n->as.destruct.names = (char **)qarena_alloc(p->arena, (size_t)cap * sizeof(char *));
        qparse_skip_nl(p);
        while (qparse_cur(p).type != QTOK_RPAREN && qparse_cur(p).type != QTOK_EOF) {
            QToken id = qparse_expect(p, QTOK_IDENT, "variable name");
            if (n->as.destruct.nlen >= cap) {
                int nc = cap * 2;
                char **nn = (char **)qarena_alloc(p->arena, (size_t)nc * sizeof(char *));
                memcpy(nn, n->as.destruct.names, (size_t)n->as.destruct.nlen * sizeof(char *));
                n->as.destruct.names = nn; cap = nc;
            }
            n->as.destruct.names[n->as.destruct.nlen++] = qarena_strndup(p->arena, id.start, (size_t)id.len);
            qparse_skip_nl(p);
            if (qparse_cur(p).type == QTOK_COMMA) { qparse_next(p); qparse_skip_nl(p); }
            else break;
        }
        qparse_expect(p, QTOK_RPAREN, "')'");
        QToken op = qparse_next(p);
        n->as.destruct.is_decl = (op.type == QTOK_DECL || op.type == QTOK_CONST_EQ);
        n->as.destruct.is_const = (op.type == QTOK_CONST_EQ);
        n->as.destruct.init = qparse_expr(p);
        return n;
    }

    /* Typed or untyped declaration: `name := expr`, `name ::= expr`, `name: Type := expr` */
    if (tk.type == QTOK_IDENT) {
        QTokType t1 = qparse_peek(p, 1).type;
        if (t1 == QTOK_DECL || t1 == QTOK_CONST_EQ) {
            qparse_next(p);
            QToken op = qparse_next(p);
            QAst *n = qast_new(p->arena, QAST_DECL, tk.file_id, tk.line, tk.col);
            n->as.decl.name = qarena_strndup(p->arena, tk.start, (size_t)tk.len);
            n->as.decl.is_const = (op.type == QTOK_CONST_EQ);
            n->as.decl.init = qparse_expr(p);
            return n;
        }
        if (t1 == QTOK_COLON && qparse_peek(p, 2).type == QTOK_IDENT &&
            (qparse_peek(p, 3).type == QTOK_DECL || qparse_peek(p, 3).type == QTOK_CONST_EQ)) {
            qparse_next(p); /* name */
            qparse_next(p); /* : */
            char *tname = qparse_type_name(p);
            QToken op = qparse_next(p);
            QAst *n = qast_new(p->arena, QAST_DECL, tk.file_id, tk.line, tk.col);
            n->as.decl.name = qarena_strndup(p->arena, tk.start, (size_t)tk.len);
            n->as.decl.type_name = tname;
            n->as.decl.is_const = (op.type == QTOK_CONST_EQ);
            n->as.decl.init = qparse_expr(p);
            return n;
        }
    }

    QAst *expr = qparse_expr(p);
    QTokType op = qparse_cur(p).type;
    if (op == QTOK_EQ || op == QTOK_PLUSEQ || op == QTOK_MINUSEQ ||
        op == QTOK_STAREQ || op == QTOK_SLASHEQ || op == QTOK_MODEQ) {
        if (expr->kind != QAST_IDENT && expr->kind != QAST_INDEX && expr->kind != QAST_FIELD)
            q_compile_error(p->vm, qparse_cur(p).file_id, qparse_cur(p).line, qparse_cur(p).col,
                            "Syntax error: invalid assignment target");
        QToken ot = qparse_next(p);
        QAst *n = qast_new(p->arena, QAST_ASSIGN, ot.file_id, ot.line, ot.col);
        n->as.assign.target = expr;
        n->as.assign.op = ot.type;
        n->as.assign.val = qparse_expr(p);
        return n;
    }

    QAst *es = qast_new(p->arena, QAST_EXPR_STMT, tk.file_id, tk.line, tk.col);
    es->as.expr_stmt.expr = expr;
    return es;
}

static QAstList qparse_program(QParser *p) {
    QAstList list = { NULL, 0, 0 };
    qparse_skip_nl(p);
    while (qparse_cur(p).type != QTOK_EOF) {
        qast_list_push(p->arena, &list, qparse_stmt(p));
        qparse_skip_nl(p);
    }
    return list;
}
