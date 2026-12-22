/* ===== BUILT-IN LANGUAGE SERVER PROTOCOL (qotro lsp) ===== */

#define Q_LSP_MAX_DOCS 64

typedef struct {
    char *uri;
    char *path;
    char *text;
    size_t len;
} QLspDoc;

static QLspDoc qlsp_docs[Q_LSP_MAX_DOCS];
static int qlsp_doc_count = 0;

static void qlsp_uri_to_path(const char *uri, char *out, size_t cap) {
    if (!strncmp(uri, "file://", 7)) {
        const char *p = uri + 7;
#ifdef _WIN32
        if (p[0] == '/' && isalpha((unsigned char)p[1]) && p[2] == ':') p++;
#endif
        snprintf(out, cap, "%s", p);
    } else {
        snprintf(out, cap, "%s", uri);
    }
}

static QLspDoc *qlsp_get_doc(const char *uri, int create) {
    for (int i = 0; i < qlsp_doc_count; i++)
        if (strcmp(qlsp_docs[i].uri, uri) == 0) return &qlsp_docs[i];
    if (!create || qlsp_doc_count >= Q_LSP_MAX_DOCS) return NULL;
    QLspDoc *d = &qlsp_docs[qlsp_doc_count++];
    d->uri = strdup(uri);
    char pbuf[1024];
    qlsp_uri_to_path(uri, pbuf, sizeof(pbuf));
    d->path = strdup(pbuf);
    d->text = strdup("");
    d->len = 0;
    return d;
}

static void qlsp_set_doc(const char *uri, const char *text) {
    QLspDoc *d = qlsp_get_doc(uri, 1);
    if (!d) return;
    free(d->text);
    d->len = strlen(text);
    d->text = strdup(text);
}

static void qlsp_send_json(const char *json, size_t len) {
    fprintf(stdout, "Content-Length: %zu\r\n\r\n", len);
    if (len > 0) fwrite(json, 1, len, stdout);
    fflush(stdout);
}

static char *qlsp_read_msg(size_t *out_len) {
    char line[1024];
    size_t content_len = 0;
    int got_hdr = 0;
    while (fgets(line, sizeof(line), stdin)) {
        if (!strcmp(line, "\r\n") || !strcmp(line, "\n")) {
            if (got_hdr) break;
            continue;
        }
        got_hdr = 1;
        if (!strncasecmp(line, "Content-Length:", 15))
            content_len = (size_t)strtoull(line + 15, NULL, 10);
    }
    if (!got_hdr || content_len == 0 || content_len > 16777216u) return NULL;
    char *buf = (char *)malloc(content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < content_len) {
        size_t n = fread(buf + got, 1, content_len - got, stdin);
        if (n == 0) { free(buf); return NULL; }
        got += n;
    }
    buf[content_len] = '\0';
    *out_len = content_len;
    return buf;
}

static void qlsp_publish_diags(const char *uri, const char *path, const char *text, size_t len) {
    QVM vm;
    q_vm_init(&vm);
    vm.diag_mode = 1;
    QDiagList diags;
    memset(&diags, 0, sizeof(diags));

    int fid = q_register_source(&vm, path, text, len);
    QArena arena = { NULL };
    QParser ps;
    memset(&ps, 0, sizeof(ps));
    QLexer lx;
    if (setjmp(vm.diag_jmp) == 0) {
        qlex_init(&lx, &vm, text, fid);
        ps.vm = &vm; ps.arena = &arena; ps.lx = &lx;
        qbundle_dir_of(path, ps.cur_dir, sizeof(ps.cur_dir));
        qparse_mark_linked(&ps, path);
        QAstList prog = qparse_program(&ps);
        q_typecheck_program(&vm, &prog, &diags);
    } else {
        qdiag_add(&diags, vm.diag_err_file, vm.diag_err_line, vm.diag_err_col, 1, "%s", vm.diag_err);
    }
    qarena_free(&arena);
    for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
    free(ps.linked);
    q_vm_free(&vm);

    QSB sb; qsb_init(&sb);
    qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":\"");
    q_json_esc_into(&sb, uri, strlen(uri));
    qsb_adds(&sb, "\",\"diagnostics\":[");
    for (int i = 0; i < diags.count; i++) {
        QDiag *d = &diags.items[i];
        int ln = d->line > 0 ? d->line - 1 : 0;
        int cl = d->col > 0 ? d->col - 1 : 0;
        char pos[160];
        snprintf(pos, sizeof(pos),
                 "%s{\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"severity\":%d,\"source\":\"qotro\",\"message\":\"",
                 i > 0 ? "," : "", ln, cl, ln, cl + 1, d->severity == 1 ? 1 : 2);
        qsb_adds(&sb, pos);
        q_json_esc_into(&sb, d->msg, strlen(d->msg));
        qsb_adds(&sb, "\"}");
    }
    qsb_adds(&sb, "]}}");
    qlsp_send_json(sb.buf, sb.len);
    free(sb.buf);
}

static void qlsp_word_at(const char *text, int line, int col, char *out, size_t cap) {
    out[0] = '\0';
    int cl = 0;
    const char *p = text;
    while (*p && cl < line) { if (*p == '\n') cl++; p++; }
    const char *lp = p;
    int i = 0;
    while (lp[i] && lp[i] != '\n' && i < col) i++;
    const char *cur = lp + i;
    const char *l = cur, *r = cur;
    while (l > lp && (isalnum((unsigned char)l[-1]) || l[-1] == '_')) l--;
    while (*r && (isalnum((unsigned char)*r) || *r == '_')) r++;
    size_t n = (size_t)(r - l);
    if (n >= cap) n = cap - 1;
    memcpy(out, l, n);
    out[n] = '\0';
}

static const char *qlsp_doc_hint(const char *w) {
    struct { const char *k; const char *d; } tbl[] = {
        {"form", "`form Name { field: Type = default }` — define a typed struct"},
        {"guard", "`guard { ... } trap e { ... }` — catch faults (VM & ARM64 JIT)"},
        {"fault", "`fault expr` — raise an error caught by nearest `guard/trap`"},
        {"link", "`link \"path.qo\"` — import a Q'otro module (auto-bundled by `qotro build`)"},
        {"go", "`go(fn, args...) -> thread` — run a Q'otro function in a real parallel OS thread"},
        {"await", "`await(thread) -> val` — join a thread and return its value (propagates faults)"},
        {"chan", "`chan() -> chan` — create a thread-safe FIFO channel"},
        {"send", "`send(ch, val) -> bool` — send a value into a channel"},
        {"recv", "`recv(ch) -> val` — receive next value from a channel (blocks)"},
        {"try_recv", "`try_recv(ch) -> (ok, val)` — non-blocking channel receive"},
        {"close_chan", "`close_chan(ch) -> bool` — close channel and wake receivers"},
        {"map", "`map(iter, fn) -> arr` or `map() -> map`"},
        {"filter", "`filter(iter, fn) -> arr`"},
        {"reduce", "`reduce(iter, init, fn) -> val`"},
        {"json_parse", "`json_parse(str) -> val` — recursive JSON parser"},
        {"json_stringify", "`json_stringify(val) -> str` — serialize Q'otro value to JSON"},
        {"http_req", "`http_req(method, url, body, headers) -> {status, body}` — pure-C HTTP client"},
        {"http_get", "`http_get(url) -> str`"},
        {"http_post", "`http_post(url, body) -> str`"},
        {"mes", "`mes(a, b, t) -> float` — mesorithm interpolation"},
        {"ames", "`ames(a, b, x) -> float` — antimesorithm remap"},
        {"bit_and", "`bit_and(a, b) -> int`"},
        {"bit_or", "`bit_or(a, b) -> int`"},
        {"bit_xor", "`bit_xor(a, b) -> int`"},
        {"bit_shl", "`bit_shl(a, bits) -> int`"},
        {"bit_shr", "`bit_shr(a, bits) -> int`"},
        {"memo", "Function attribute `<memo>` — automatic argument memoization"},
        {"pure", "Function attribute `<pure>` — blocks I/O and outer mutation"},
        {"trace", "Function attribute `<trace>` — live indented call/return log"},
        {"once", "Function attribute `<once>` — execute body once and cache forever"},
        {"retry", "Function attribute `<retry: N>` — auto-retry up to N times on fault"},
        {"state", "Function attribute `<state: x = 0>` — persistent private state"},
        {NULL, NULL}
    };
    for (int i = 0; tbl[i].k; i++) if (!strcmp(tbl[i].k, w)) return tbl[i].d;
    return NULL;
}

static void qlsp_add_comp(QSB *sb, int *first, const char *label, int kind, const char *detail) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s{\"label\":\"", *first ? "" : ",");
    *first = 0;
    qsb_adds(sb, buf);
    q_json_esc_into(sb, label, strlen(label));
    snprintf(buf, sizeof(buf), "\",\"kind\":%d,\"detail\":\"", kind);
    qsb_adds(sb, buf);
    q_json_esc_into(sb, detail, strlen(detail));
    qsb_adds(sb, "\"}");
}

static void qlsp_collect_symbols_ast(QAstList *stmts, QSB *sb, int *first, int as_completion) {
    for (int i = 0; i < stmts->len; i++) {
        QAst *s = stmts->items[i];
        if (s->kind == QAST_FORM_DECL) {
            if (as_completion) qlsp_add_comp(sb, first, s->as.form.name, 22, "form");
            else {
                int ln = s->line > 0 ? s->line - 1 : 0, cl = s->col > 0 ? s->col - 1 : 0;
                char tmp[256];
                snprintf(tmp, sizeof(tmp),
                         "%s{\"name\":\"%s\",\"kind\":23,\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"selectionRange\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}}",
                         *first ? "" : ",", s->as.form.name, ln, cl, ln, cl + 1, ln, cl, ln, cl + 1);
                *first = 0;
                qsb_adds(sb, tmp);
            }
        } else if (s->kind == QAST_FN_DECL && s->as.fn.name) {
            char nm[160];
            if (s->as.fn.owner_form) snprintf(nm, sizeof(nm), "%s::%s", s->as.fn.owner_form, s->as.fn.name);
            else snprintf(nm, sizeof(nm), "%s", s->as.fn.name);
            if (as_completion) qlsp_add_comp(sb, first, s->as.fn.name, s->as.fn.owner_form ? 2 : 3, nm);
            else {
                int ln = s->line > 0 ? s->line - 1 : 0, cl = s->col > 0 ? s->col - 1 : 0;
                char tmp[320];
                snprintf(tmp, sizeof(tmp),
                         "%s{\"name\":\"%s\",\"kind\":%d,\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"selectionRange\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}}",
                         *first ? "" : ",", nm, s->as.fn.owner_form ? 6 : 12, ln, cl, ln, cl + 1, ln, cl, ln, cl + 1);
                *first = 0;
                qsb_adds(sb, tmp);
            }
        } else if (as_completion && s->kind == QAST_DECL) {
            qlsp_add_comp(sb, first, s->as.decl.name, 6, s->as.decl.is_const ? "const" : "var");
        }
    }
}

static int q_run_lsp(void) {
    size_t mlen = 0;
    char *msg;
    int shutdown_req = 0;
    while ((msg = qlsp_read_msg(&mlen)) != NULL) {
        QVM jvm; q_vm_init(&jvm);
        QVal root = q_json_parse_str(&jvm, msg, mlen);
        free(msg);
        if (!Q_IS_OBJ_TYPE(root, QOBJ_MAP)) { q_vm_free(&jvm); continue; }
        QObjMap *rm = (QObjMap *)root.as.o;
        QVal id_v = Q_NIL, meth_v = Q_NIL, params_v = Q_NIL;
        int has_id = q_map_get(rm, q_str_cstr(&jvm, "id"), &id_v);
        q_map_get(rm, q_str_cstr(&jvm, "method"), &meth_v);
        q_map_get(rm, q_str_cstr(&jvm, "params"), &params_v);
        const char *method = Q_IS_OBJ_TYPE(meth_v, QOBJ_STR) ? ((QObjStr *)meth_v.as.o)->data : "";
        QObjStr *id_json = has_id ? q_json_stringify_val(&jvm, id_v) : NULL;

        if (!strcmp(method, "initialize")) {
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            qsb_adds(&sb, ",\"result\":{\"capabilities\":{\"textDocumentSync\":1,\"hoverProvider\":true,\"documentSymbolProvider\":true,\"completionProvider\":{\"triggerCharacters\":[\".\",\"<\",\":\"]}},\"serverInfo\":{\"name\":\"qotro-lsp\",\"version\":\"" QOTRO_VERSION "\"}}}");
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        } else if (!strcmp(method, "shutdown")) {
            shutdown_req = 1;
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            qsb_adds(&sb, ",\"result\":null}");
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        } else if (!strcmp(method, "exit")) {
            q_vm_free(&jvm);
            return shutdown_req ? 0 : 1;
        } else if (!strcmp(method, "textDocument/didOpen") && Q_IS_OBJ_TYPE(params_v, QOBJ_MAP)) {
            QVal td_v = Q_NIL;
            if (q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "textDocument"), &td_v) && Q_IS_OBJ_TYPE(td_v, QOBJ_MAP)) {
                QVal uri_v = Q_NIL, txt_v = Q_NIL;
                q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "uri"), &uri_v);
                q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "text"), &txt_v);
                if (Q_IS_OBJ_TYPE(uri_v, QOBJ_STR) && Q_IS_OBJ_TYPE(txt_v, QOBJ_STR)) {
                    const char *uri = ((QObjStr *)uri_v.as.o)->data;
                    const char *txt = ((QObjStr *)txt_v.as.o)->data;
                    qlsp_set_doc(uri, txt);
                    QLspDoc *d = qlsp_get_doc(uri, 0);
                    if (d) qlsp_publish_diags(d->uri, d->path, d->text, d->len);
                }
            }
        } else if (!strcmp(method, "textDocument/didChange") && Q_IS_OBJ_TYPE(params_v, QOBJ_MAP)) {
            QVal td_v = Q_NIL, ch_v = Q_NIL;
            q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "textDocument"), &td_v);
            q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "contentChanges"), &ch_v);
            if (Q_IS_OBJ_TYPE(td_v, QOBJ_MAP) && Q_IS_OBJ_TYPE(ch_v, QOBJ_ARR) && ((QObjArr *)ch_v.as.o)->len > 0) {
                QVal uri_v = Q_NIL;
                q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "uri"), &uri_v);
                QVal last_c = ((QObjArr *)ch_v.as.o)->data[((QObjArr *)ch_v.as.o)->len - 1];
                QVal txt_v = Q_NIL;
                if (Q_IS_OBJ_TYPE(uri_v, QOBJ_STR) && Q_IS_OBJ_TYPE(last_c, QOBJ_MAP) &&
                    q_map_get((QObjMap *)last_c.as.o, q_str_cstr(&jvm, "text"), &txt_v) && Q_IS_OBJ_TYPE(txt_v, QOBJ_STR)) {
                    const char *uri = ((QObjStr *)uri_v.as.o)->data;
                    qlsp_set_doc(uri, ((QObjStr *)txt_v.as.o)->data);
                    QLspDoc *d = qlsp_get_doc(uri, 0);
                    if (d) qlsp_publish_diags(d->uri, d->path, d->text, d->len);
                }
            }
        } else if (!strcmp(method, "textDocument/completion") && Q_IS_OBJ_TYPE(params_v, QOBJ_MAP)) {
            QVal td_v = Q_NIL;
            QLspDoc *d = NULL;
            if (q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "textDocument"), &td_v) && Q_IS_OBJ_TYPE(td_v, QOBJ_MAP)) {
                QVal uri_v = Q_NIL;
                if (q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "uri"), &uri_v) && Q_IS_OBJ_TYPE(uri_v, QOBJ_STR))
                    d = qlsp_get_doc(((QObjStr *)uri_v.as.o)->data, 0);
            }
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            qsb_adds(&sb, ",\"result\":[");
            int first = 1;
            const char *kws[] = {"form","guard","trap","fault","link","stop","skip","true","false","nil",
                                 "memo","pure","trace","once","retry","state","tag","color","end","sep","to","time","repeat","json","pad","prompt","as","default",NULL};
            for (int i = 0; kws[i]; i++) qlsp_add_comp(&sb, &first, kws[i], 14, i < 10 ? "keyword" : "attribute");
            for (int64_t i = 0; i < jvm.globals->cap; i++) {
                if (!jvm.globals->entries[i].used || jvm.globals->entries[i].tomb) continue;
                if (Q_IS_OBJ_TYPE(jvm.globals->entries[i].val, QOBJ_BUILTIN))
                    qlsp_add_comp(&sb, &first, jvm.globals->entries[i].key->data, 3, "builtin");
            }
            if (d) {
                QVM pvm; q_vm_init(&pvm); pvm.diag_mode = 1;
                int fid = q_register_source(&pvm, d->path, d->text, d->len);
                QArena arena = { NULL };
                QParser ps; memset(&ps, 0, sizeof(ps));
                QLexer lx;
                if (setjmp(pvm.diag_jmp) == 0) {
                    qlex_init(&lx, &pvm, d->text, fid);
                    ps.vm = &pvm; ps.arena = &arena; ps.lx = &lx;
                    qbundle_dir_of(d->path, ps.cur_dir, sizeof(ps.cur_dir));
                    qparse_mark_linked(&ps, d->path);
                    QAstList prog = qparse_program(&ps);
                    qlsp_collect_symbols_ast(&prog, &sb, &first, 1);
                }
                qarena_free(&arena);
                for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
                free(ps.linked);
                q_vm_free(&pvm);
            }
            qsb_adds(&sb, "]}");
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        } else if (!strcmp(method, "textDocument/hover") && Q_IS_OBJ_TYPE(params_v, QOBJ_MAP)) {
            QVal td_v = Q_NIL, pos_v = Q_NIL;
            q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "textDocument"), &td_v);
            q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "position"), &pos_v);
            char word[128] = "";
            if (Q_IS_OBJ_TYPE(td_v, QOBJ_MAP) && Q_IS_OBJ_TYPE(pos_v, QOBJ_MAP)) {
                QVal uri_v = Q_NIL, ln_v = Q_NIL, ch_v = Q_NIL;
                q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "uri"), &uri_v);
                q_map_get((QObjMap *)pos_v.as.o, q_str_cstr(&jvm, "line"), &ln_v);
                q_map_get((QObjMap *)pos_v.as.o, q_str_cstr(&jvm, "character"), &ch_v);
                if (Q_IS_OBJ_TYPE(uri_v, QOBJ_STR)) {
                    QLspDoc *d = qlsp_get_doc(((QObjStr *)uri_v.as.o)->data, 0);
                    if (d) qlsp_word_at(d->text, (int)ln_v.as.i, (int)ch_v.as.i, word, sizeof(word));
                }
            }
            const char *hint = word[0] ? qlsp_doc_hint(word) : NULL;
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            if (hint) {
                qsb_adds(&sb, ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":\"");
                q_json_esc_into(&sb, hint, strlen(hint));
                qsb_adds(&sb, "\"}}}");
            } else {
                qsb_adds(&sb, ",\"result\":null}");
            }
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        } else if (!strcmp(method, "textDocument/documentSymbol") && Q_IS_OBJ_TYPE(params_v, QOBJ_MAP)) {
            QVal td_v = Q_NIL; QLspDoc *d = NULL;
            if (q_map_get((QObjMap *)params_v.as.o, q_str_cstr(&jvm, "textDocument"), &td_v) && Q_IS_OBJ_TYPE(td_v, QOBJ_MAP)) {
                QVal uri_v = Q_NIL;
                if (q_map_get((QObjMap *)td_v.as.o, q_str_cstr(&jvm, "uri"), &uri_v) && Q_IS_OBJ_TYPE(uri_v, QOBJ_STR))
                    d = qlsp_get_doc(((QObjStr *)uri_v.as.o)->data, 0);
            }
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            qsb_adds(&sb, ",\"result\":[");
            if (d) {
                int first = 1;
                QVM pvm; q_vm_init(&pvm); pvm.diag_mode = 1;
                int fid = q_register_source(&pvm, d->path, d->text, d->len);
                QArena arena = { NULL };
                QParser ps; memset(&ps, 0, sizeof(ps));
                QLexer lx;
                if (setjmp(pvm.diag_jmp) == 0) {
                    qlex_init(&lx, &pvm, d->text, fid);
                    ps.vm = &pvm; ps.arena = &arena; ps.lx = &lx;
                    qbundle_dir_of(d->path, ps.cur_dir, sizeof(ps.cur_dir));
                    qparse_mark_linked(&ps, d->path);
                    QAstList prog = qparse_program(&ps);
                    qlsp_collect_symbols_ast(&prog, &sb, &first, 0);
                }
                qarena_free(&arena);
                for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
                free(ps.linked);
                q_vm_free(&pvm);
            }
            qsb_adds(&sb, "]}");
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        } else if (has_id) {
            QSB sb; qsb_init(&sb);
            qsb_adds(&sb, "{\"jsonrpc\":\"2.0\",\"id\":");
            qsb_adds(&sb, id_json ? id_json->data : "null");
            qsb_adds(&sb, ",\"result\":null}");
            qlsp_send_json(sb.buf, sb.len);
            free(sb.buf);
        }
        q_vm_free(&jvm);
    }
    return 0;
}
