/* ===== TRUE MULTITHREADING & CHANNELS (Q'otro v1.1.0) ===== */

/* --- Shared Channels --- */

static QSharedChan *q_shared_chan_new(void) {
    QSharedChan *ch = (QSharedChan *)calloc(1, sizeof(QSharedChan));
    if (!ch) { perror("calloc"); exit(1); }
    q_mutex_init(&ch->mu);
    q_cond_init(&ch->cv);
    ch->refcount = 1;
    ch->cap = 16;
    ch->buf = (QWireVal *)calloc((size_t)ch->cap, sizeof(QWireVal));
    if (!ch->buf) { perror("calloc"); exit(1); }
    return ch;
}

static void q_shared_chan_retain(QSharedChan *ch) {
    if (!ch) return;
    q_mutex_lock(&ch->mu);
    ch->refcount++;
    q_mutex_unlock(&ch->mu);
}

static void q_wire_free(QWireVal *w);

static void q_shared_chan_release(QSharedChan *ch) {
    if (!ch) return;
    q_mutex_lock(&ch->mu);
    ch->refcount--;
    int drop = (ch->refcount <= 0);
    q_mutex_unlock(&ch->mu);
    if (drop) {
        for (int64_t i = 0; i < ch->len; i++) {
            int64_t idx = (ch->head + i) % ch->cap;
            q_wire_free(&ch->buf[idx]);
        }
        free(ch->buf);
        q_cond_destroy(&ch->cv);
        q_mutex_destroy(&ch->mu);
        free(ch);
    }
}

static QObjChan *q_chan_obj_new(QVM *vm, QSharedChan *ch) {
    QObjChan *co = (QObjChan *)q_gc_alloc(vm, sizeof(QObjChan), QOBJ_CHAN);
    co->ch = ch;
    return co;
}

/* --- Shared Threads --- */

static QSharedThread *q_shared_thread_new(void) {
    QSharedThread *th = (QSharedThread *)calloc(1, sizeof(QSharedThread));
    if (!th) { perror("calloc"); exit(1); }
    q_mutex_init(&th->mu);
    th->refcount = 1;
    return th;
}

static void q_shared_thread_release(QSharedThread *th) {
    if (!th) return;
    q_mutex_lock(&th->mu);
    th->refcount--;
    int drop = (th->refcount <= 0);
    q_mutex_unlock(&th->mu);
    if (drop) {
        if (!th->joined) {
#ifdef _WIN32
            if (th->th) CloseHandle(th->th);
#else
            pthread_detach(th->th);
#endif
            th->joined = 1;
        }
        free(th->err_msg);
        q_wire_free(&th->result);
        q_mutex_destroy(&th->mu);
        free(th);
    }
}

static QObjThread *q_thread_obj_new(QVM *vm, QSharedThread *th) {
    QObjThread *to = (QObjThread *)q_gc_alloc(vm, sizeof(QObjThread), QOBJ_THREAD);
    to->th = th;
    return to;
}

/* --- Wire Value Conversion (Zero Shared GC State) --- */

static void q_wire_free(QWireVal *w) {
    if (!w) return;
    switch (w->kind) {
        case QW_STR:
        case QW_BYTES:
            free(w->s);
            break;
        case QW_ARR:
        case QW_TUPLE:
            if (w->items) {
                for (int64_t i = 0; i < w->len; i++) q_wire_free(&w->items[i]);
                free(w->items);
            }
            break;
        case QW_MAP:
            if (w->items) {
                for (int64_t i = 0; i < w->len; i++) q_wire_free(&w->items[i]);
                free(w->items);
            }
            if (w->vals) {
                for (int64_t i = 0; i < w->len; i++) q_wire_free(&w->vals[i]);
                free(w->vals);
            }
            break;
        case QW_CHAN:
            q_shared_chan_release(w->chan);
            break;
        default:
            break;
    }
    memset(w, 0, sizeof(*w));
}

static QWireVal q_val_to_wire_depth(QVM *vm, QVal v, int depth) {
    QWireVal w;
    memset(&w, 0, sizeof(w));
    if (depth > 32) { w.kind = QW_NIL; return w; }
    switch (v.tag) {
        case QVAL_NIL:   w.kind = QW_NIL; break;
        case QVAL_INT:   w.kind = QW_INT; w.i = v.as.i; break;
        case QVAL_FLOAT: w.kind = QW_FLOAT; w.f = v.as.f; break;
        case QVAL_BOOL:  w.kind = QW_BOOL; w.i = v.as.b; break;
        case QVAL_OBJ: {
            if (!v.as.o) { w.kind = QW_NIL; break; }
            switch (v.as.o->type) {
                case QOBJ_STR: {
                    QObjStr *s = (QObjStr *)v.as.o;
                    w.kind = QW_STR;
                    w.slen = (size_t)s->len;
                    w.s = (char *)malloc(w.slen + 1);
                    if (w.slen > 0) memcpy(w.s, s->data, w.slen);
                    w.s[w.slen] = '\0';
                    break;
                }
                case QOBJ_ARR: {
                    QObjArr *a = (QObjArr *)v.as.o;
                    w.kind = QW_ARR;
                    w.len = a->len;
                    if (a->len > 0) {
                        w.items = (QWireVal *)calloc((size_t)a->len, sizeof(QWireVal));
                        for (int64_t i = 0; i < a->len; i++)
                            w.items[i] = q_val_to_wire_depth(vm, a->data[i], depth + 1);
                    }
                    break;
                }
                case QOBJ_TUPLE: {
                    QObjTuple *t = (QObjTuple *)v.as.o;
                    w.kind = QW_TUPLE;
                    w.len = t->len;
                    if (t->len > 0) {
                        w.items = (QWireVal *)calloc((size_t)t->len, sizeof(QWireVal));
                        for (int64_t i = 0; i < t->len; i++)
                            w.items[i] = q_val_to_wire_depth(vm, t->items[i], depth + 1);
                    }
                    break;
                }
                case QOBJ_MAP: {
                    QObjMap *m = (QObjMap *)v.as.o;
                    w.kind = QW_MAP;
                    w.len = m->len;
                    if (m->len > 0) {
                        w.items = (QWireVal *)calloc((size_t)m->len, sizeof(QWireVal));
                        w.vals = (QWireVal *)calloc((size_t)m->len, sizeof(QWireVal));
                        int64_t out = 0;
                        for (int64_t i = 0; i < m->cap && out < m->len; i++) {
                            if (!m->entries[i].used || m->entries[i].tomb) continue;
                            w.items[out] = q_val_to_wire_depth(vm, Q_OBJ(m->entries[i].key), depth + 1);
                            w.vals[out] = q_val_to_wire_depth(vm, m->entries[i].val, depth + 1);
                            out++;
                        }
                        w.len = out;
                    }
                    break;
                }
                case QOBJ_RANGE: {
                    QObjRange *r = (QObjRange *)v.as.o;
                    w.kind = QW_RANGE;
                    w.i = r->start;
                    w.i2 = r->end;
                    w.incl = r->inclusive;
                    break;
                }
                case QOBJ_CHAN: {
                    QObjChan *co = (QObjChan *)v.as.o;
                    q_shared_chan_retain(co->ch);
                    w.kind = QW_CHAN;
                    w.chan = co->ch;
                    break;
                }
                case QOBJ_BYTES: {
                    QObjBytes *b = (QObjBytes *)v.as.o;
                    w.kind = QW_BYTES;
                    w.slen = (size_t)b->len;
                    if (w.slen > 0) {
                        w.s = (char *)malloc(w.slen);
                        memcpy(w.s, b->data, w.slen);
                    }
                    break;
                }
                default: {
                    QObjStr *s = q_val_to_str(vm, v, 0);
                    w.kind = QW_STR;
                    w.slen = (size_t)s->len;
                    w.s = (char *)malloc(w.slen + 1);
                    if (w.slen > 0) memcpy(w.s, s->data, w.slen);
                    w.s[w.slen] = '\0';
                    break;
                }
            }
            break;
        }
    }
    return w;
}

static QWireVal q_val_to_wire(QVM *vm, QVal v) {
    return q_val_to_wire_depth(vm, v, 0);
}

static QVal q_wire_to_val(QVM *vm, const QWireVal *w) {
    switch (w->kind) {
        case QW_NIL:   return Q_NIL;
        case QW_INT:   return Q_INT(w->i);
        case QW_FLOAT: return Q_FLOAT(w->f);
        case QW_BOOL:  return Q_BOOL(w->i);
        case QW_STR:   return Q_OBJ(q_str_new(vm, w->s ? w->s : "", (int64_t)w->slen));
        case QW_BYTES: return Q_OBJ(q_bytes_from_data(vm, (const uint8_t *)w->s, (int64_t)w->slen));
        case QW_RANGE: return Q_OBJ(q_range_new(vm, w->i, w->i2, w->incl));
        case QW_CHAN:
            q_shared_chan_retain(w->chan);
            return Q_OBJ(q_chan_obj_new(vm, w->chan));
        case QW_ARR: {
            QObjArr *a = q_arr_new(vm, w->len);
            q_push_root(vm, (QObj *)a);
            for (int64_t i = 0; i < w->len; i++) {
                QVal el = q_wire_to_val(vm, &w->items[i]);
                q_arr_push(vm, a, el);
            }
            q_pop_roots(vm, 1);
            return Q_OBJ(a);
        }
        case QW_TUPLE: {
            QObjTuple *t = q_tuple_new(vm, w->len);
            q_push_root(vm, (QObj *)t);
            for (int64_t i = 0; i < w->len; i++)
                t->items[i] = q_wire_to_val(vm, &w->items[i]);
            q_pop_roots(vm, 1);
            return Q_OBJ(t);
        }
        case QW_MAP: {
            QObjMap *m = q_map_new(vm);
            q_push_root(vm, (QObj *)m);
            for (int64_t i = 0; i < w->len; i++) {
                QVal kv = q_wire_to_val(vm, &w->items[i]);
                QObjStr *ks = q_val_to_str(vm, kv, 0);
                q_push_root(vm, (QObj *)ks);
                QVal vv = q_wire_to_val(vm, &w->vals[i]);
                q_map_set(vm, m, ks, vv);
                q_pop_roots(vm, 1);
            }
            q_pop_roots(vm, 1);
            return Q_OBJ(m);
        }
    }
    return Q_NIL;
}

/* --- Deep VM Isolator (Clones Closures, Forms, Globals into Worker VM) --- */

typedef struct {
    const void *src;
    void       *dst;
} QCloneEntry;

typedef struct {
    QCloneEntry *entries;
    int len;
    int cap;
    QVM *dst_vm;
} QCloneMap;

static void *q_clone_find(QCloneMap *cm, const void *src) {
    for (int i = 0; i < cm->len; i++) if (cm->entries[i].src == src) return cm->entries[i].dst;
    return NULL;
}

static void q_clone_put(QCloneMap *cm, const void *src, void *dst) {
    if (cm->len >= cm->cap) {
        cm->cap = cm->cap < 64 ? 64 : cm->cap * 2;
        cm->entries = (QCloneEntry *)realloc(cm->entries, (size_t)cm->cap * sizeof(QCloneEntry));
    }
    cm->entries[cm->len++] = (QCloneEntry){ src, dst };
}

static QObj *q_clone_obj(QCloneMap *cm, QObj *src);

static QVal q_clone_val(QCloneMap *cm, QVal v) {
    if (!Q_IS_OBJ(v)) return v;
    QObj *co = q_clone_obj(cm, v.as.o);
    return co ? Q_OBJ(co) : Q_NIL;
}

static QObjStr *q_clone_str(QCloneMap *cm, QObjStr *s) {
    if (!s) return NULL;
    return (QObjStr *)q_clone_obj(cm, (QObj *)s);
}

static QObj *q_clone_obj(QCloneMap *cm, QObj *src) {
    if (!src) return NULL;
    void *hit = q_clone_find(cm, src);
    if (hit) return (QObj *)hit;
    QVM *dvm = cm->dst_vm;

    switch (src->type) {
        case QOBJ_STR: {
            QObjStr *s = (QObjStr *)src;
            QObjStr *ns = q_str_new(dvm, s->data, s->len);
            q_clone_put(cm, src, ns);
            return (QObj *)ns;
        }
        case QOBJ_TENSOR: {
            QObjTensor *st = (QObjTensor *)src;
            QObjTensor *nt = (QObjTensor *)q_gc_alloc(dvm, sizeof(QObjTensor), QOBJ_TENSOR);
            nt->ndim = st->ndim;
            nt->size = st->size;
            for (int i = 0; i < 8; i++) nt->shape[i] = st->shape[i];
            nt->data = (double *)malloc((size_t)(st->size > 0 ? st->size : 1) * sizeof(double));
            if (!nt->data) { perror("malloc"); exit(1); }
            memcpy(nt->data, st->data, (size_t)(st->size > 0 ? st->size : 1) * sizeof(double));
            return (QObj *)nt;
        }
        case QOBJ_BYTES: {
            QObjBytes *b = (QObjBytes *)src;
            QObjBytes *nb = q_bytes_from_data(dvm, b->data, b->len);
            q_clone_put(cm, src, nb);
            return (QObj *)nb;
        }
        case QOBJ_FFI_LIB:
        case QOBJ_FFI_FN:
            return NULL;
        case QOBJ_RANGE: {
            QObjRange *r = (QObjRange *)src;
            QObjRange *nr = q_range_new(dvm, r->start, r->end, r->inclusive);
            q_clone_put(cm, src, nr);
            return (QObj *)nr;
        }
        case QOBJ_CHAN: {
            QObjChan *co = (QObjChan *)src;
            q_shared_chan_retain(co->ch);
            QObjChan *nc = q_chan_obj_new(dvm, co->ch);
            q_clone_put(cm, src, nc);
            return (QObj *)nc;
        }
        case QOBJ_THREAD: {
            QObjThread *to = (QObjThread *)src;
            q_mutex_lock(&to->th->mu);
            to->th->refcount++;
            q_mutex_unlock(&to->th->mu);
            QObjThread *nt = q_thread_obj_new(dvm, to->th);
            q_clone_put(cm, src, nt);
            return (QObj *)nt;
        }
        case QOBJ_BUILTIN: {
            QObjBuiltin *bi = (QObjBuiltin *)src;
            QVal existing;
            if (q_map_get(dvm->globals, bi->name, &existing) && Q_IS_OBJ_TYPE(existing, QOBJ_BUILTIN)) {
                q_clone_put(cm, src, existing.as.o);
                return existing.as.o;
            }
            QObjBuiltin *nb = q_builtin_new(dvm, bi->name->data, bi->fn, bi->is_pure);
            q_clone_put(cm, src, nb);
            return (QObj *)nb;
        }
        case QOBJ_ARR: {
            QObjArr *a = (QObjArr *)src;
            QObjArr *na = q_arr_new(dvm, a->len);
            q_clone_put(cm, src, na);
            for (int64_t i = 0; i < a->len; i++) q_arr_push(dvm, na, q_clone_val(cm, a->data[i]));
            return (QObj *)na;
        }
        case QOBJ_TUPLE: {
            QObjTuple *t = (QObjTuple *)src;
            QObjTuple *nt = q_tuple_new(dvm, t->len);
            q_clone_put(cm, src, nt);
            for (int64_t i = 0; i < t->len; i++) nt->items[i] = q_clone_val(cm, t->items[i]);
            return (QObj *)nt;
        }
        case QOBJ_MAP: {
            QObjMap *m = (QObjMap *)src;
            QObjMap *nm = q_map_new(dvm);
            q_clone_put(cm, src, nm);
            for (int64_t i = 0; i < m->cap; i++) {
                if (!m->entries[i].used || m->entries[i].tomb) continue;
                QObjStr *nk = q_clone_str(cm, m->entries[i].key);
                QVal nv = q_clone_val(cm, m->entries[i].val);
                q_map_set(dvm, nm, nk, nv);
            }
            return (QObj *)nm;
        }
        case QOBJ_FORM_DEF: {
            QObjFormDef *fd = (QObjFormDef *)src;
            QObjFormDef *nfd = q_form_def_new(dvm, q_clone_str(cm, fd->name), fd->fcount);
            q_clone_put(cm, src, nfd);
            for (int i = 0; i < fd->fcount; i++) {
                nfd->fields[i].name = q_clone_str(cm, fd->fields[i].name);
                nfd->fields[i].type.tag = fd->fields[i].type.tag;
                nfd->fields[i].type.form_name = q_clone_str(cm, fd->fields[i].type.form_name);
                nfd->fields[i].has_default = fd->fields[i].has_default;
                if (fd->fields[i].has_default)
                    nfd->fields[i].default_val = q_clone_val(cm, fd->fields[i].default_val);
            }
            nfd->methods = (QObjMap *)q_clone_obj(cm, (QObj *)fd->methods);
            return (QObj *)nfd;
        }
        case QOBJ_INSTANCE: {
            QObjInstance *in = (QObjInstance *)src;
            QObjFormDef *nfd = (QObjFormDef *)q_clone_obj(cm, (QObj *)in->def);
            QObjInstance *nin = q_instance_new(dvm, nfd);
            q_clone_put(cm, src, nin);
            for (int i = 0; i < nfd->fcount; i++) nin->fields[i] = q_clone_val(cm, in->fields[i]);
            return (QObj *)nin;
        }
        case QOBJ_PROTO: {
            QObjProto *p = (QObjProto *)src;
            QObjProto *np = q_proto_new(dvm, q_clone_str(cm, p->name));
            q_clone_put(cm, src, np);
            np->owner_form = q_clone_str(cm, p->owner_form);
            np->arity = p->arity;
            np->min_arity = p->min_arity;
            np->max_locals = p->max_locals;
            np->state_count = p->state_count;
            np->upval_count = p->upval_count;
            np->attrs = p->attrs;
            np->retry_count = p->retry_count;
            np->has_ret_type = p->has_ret_type;
            np->ret_type.tag = p->ret_type.tag;
            np->ret_type.form_name = q_clone_str(cm, p->ret_type.form_name);
            if (p->arity > 0) {
                np->param_types = (QTypeSpec *)calloc((size_t)p->arity, sizeof(QTypeSpec));
                np->param_has_default = (int *)calloc((size_t)p->arity, sizeof(int));
                np->default_addrs = (int *)malloc((size_t)p->arity * sizeof(int));
                for (int i = 0; i < p->arity; i++) {
                    np->param_types[i].tag = p->param_types[i].tag;
                    np->param_types[i].form_name = q_clone_str(cm, p->param_types[i].form_name);
                    np->param_has_default[i] = p->param_has_default[i];
                    np->default_addrs[i] = p->default_addrs[i];
                }
            }
            if (p->upval_count > 0) {
                np->upvals = (QUpvalDesc *)malloc((size_t)p->upval_count * sizeof(QUpvalDesc));
                memcpy(np->upvals, p->upvals, (size_t)p->upval_count * sizeof(QUpvalDesc));
            }
            if (p->code_len > 0) {
                np->code = (int32_t *)malloc((size_t)p->code_len * sizeof(int32_t));
                memcpy(np->code, p->code, (size_t)p->code_len * sizeof(int32_t));
                np->code_len = p->code_len;
                np->code_cap = p->code_len;
            }
            if (p->locs && p->code_len > 0) {
                np->locs = (QLoc *)malloc((size_t)p->code_len * sizeof(QLoc));
                memcpy(np->locs, p->locs, (size_t)p->code_len * sizeof(QLoc));
                np->locs_cap = p->code_len;
            }
            if (p->const_len > 0) {
                np->consts = (QVal *)malloc((size_t)p->const_len * sizeof(QVal));
                np->const_len = p->const_len;
                np->const_cap = p->const_len;
                for (int i = 0; i < p->const_len; i++) np->consts[i] = q_clone_val(cm, p->consts[i]);
            }
            if (p->child_len > 0) {
                np->children = (QObjProto **)malloc((size_t)p->child_len * sizeof(QObjProto *));
                np->child_len = p->child_len;
                np->child_cap = p->child_len;
                for (int i = 0; i < p->child_len; i++)
                    np->children[i] = (QObjProto *)q_clone_obj(cm, (QObj *)p->children[i]);
            }
            np->jit_code = NULL;
            np->jit_size = 0;
            np->jit_failed = 0;
            np->global_ics = NULL;
            np->field_ics = NULL;
            np->has_loop = p->has_loop;
            np->has_try = p->has_try;
            np->fast_call = p->fast_call;
            memcpy(np->fast_param_tags, p->fast_param_tags, 4);
            np->fast_ret_tag = p->fast_ret_tag;
            return (QObj *)np;
        }
        case QOBJ_UPVAL: {
            QObjUpval *uv = (QObjUpval *)src;
            QObjUpval *nuv = q_upval_new(dvm, NULL);
            q_clone_put(cm, src, nuv);
            nuv->closed = q_clone_val(cm, uv->location ? *uv->location : uv->closed);
            nuv->location = &nuv->closed;
            return (QObj *)nuv;
        }
        case QOBJ_CLOSURE: {
            QObjClosure *cl = (QObjClosure *)src;
            QObjProto *np = (QObjProto *)q_clone_obj(cm, (QObj *)cl->proto);
            QObjClosure *ncl = q_closure_new(dvm, np);
            q_clone_put(cm, src, ncl);
            for (int i = 0; i < cl->upval_count; i++)
                ncl->upvalues[i] = (QObjUpval *)q_clone_obj(cm, (QObj *)cl->upvalues[i]);
            for (int i = 0; i < cl->state_count; i++)
                ncl->state_vals[i] = q_clone_val(cm, cl->state_vals[i]);
            ncl->once_done = cl->once_done;
            ncl->once_val = q_clone_val(cm, cl->once_val);
            if (cl->memo_map) ncl->memo_map = (QObjMap *)q_clone_obj(cm, (QObj *)cl->memo_map);
            return (QObj *)ncl;
        }
        case QOBJ_COMPOSED: {
            QObjComposed *c = (QObjComposed *)src;
            QObjComposed *nc = q_composed_new(dvm, Q_NIL, Q_NIL);
            q_clone_put(cm, src, nc);
            nc->first = q_clone_val(cm, c->first);
            nc->second = q_clone_val(cm, c->second);
            return (QObj *)nc;
        }
        case QOBJ_BOUND_METHOD: {
            QObjBoundMethod *bm = (QObjBoundMethod *)src;
            QObjBoundMethod *nb = q_bound_method_new(dvm, Q_NIL, Q_NIL);
            q_clone_put(cm, src, nb);
            nb->receiver = q_clone_val(cm, bm->receiver);
            nb->method = q_clone_val(cm, bm->method);
            return (QObj *)nb;
        }
    }
    return NULL;
}

/* --- Worker Thread Launch & Join --- */

typedef struct {
    QVM           *worker_vm;
    QSharedThread *shared;
    QVal           fn;
    int            argc;
    QVal          *args;
} QWorkerCtx;

static void q_worker_body(QWorkerCtx *ctx) {
    QVM *wvm = ctx->worker_vm;
    QSharedThread *st = ctx->shared;
    QVal res = q_call_val(wvm, ctx->fn, ctx->argc, ctx->args);
    q_mutex_lock(&st->mu);
    if (wvm->has_err) {
        QObjStr *es = q_val_to_str(wvm, wvm->err_val, 0);
        st->has_err = 1;
        st->err_msg = strdup(es->data);
    } else {
        st->result = q_val_to_wire(wvm, res);
    }
    st->done = 1;
    q_mutex_unlock(&st->mu);
    free(ctx->args);
    q_vm_free(wvm);
    free(wvm);
    free(ctx);
}

#ifdef _WIN32
static DWORD WINAPI q_worker_win(LPVOID p) { q_worker_body((QWorkerCtx *)p); return 0; }
#else
static void *q_worker_posix(void *p) { q_worker_body((QWorkerCtx *)p); return NULL; }
#endif

static QVal qbi_go(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "go")) return Q_NIL;
    if (argc < 1) { q_vm_raise_str(vm, "Error: go() expects a function argument"); return Q_NIL; }

    QVM *wvm = (QVM *)malloc(sizeof(QVM));
    q_vm_init(wvm);
    wvm->use_jit = vm->use_jit;
    wvm->start_ms = vm->start_ms;
    wvm->gc_paused = 1; /* Pause GC during cross-VM cloning */

    QCloneMap cm = { NULL, 0, 0, wvm };
    /* Copy globals, constants, and forms from parent into isolated worker VM */
    QObjMap *pm = vm->globals;
    for (int64_t i = 0; i < pm->cap; i++) {
        if (!pm->entries[i].used || pm->entries[i].tomb) continue;
        QObjStr *k = pm->entries[i].key;
        QVal v = pm->entries[i].val;
        if (Q_IS_OBJ_TYPE(v, QOBJ_BUILTIN) && q_map_has(wvm->globals, k)) continue;
        q_map_set(wvm, wvm->globals, q_clone_str(&cm, k), q_clone_val(&cm, v));
    }
    for (int64_t i = 0; i < vm->global_consts->cap; i++) {
        if (!vm->global_consts->entries[i].used || vm->global_consts->entries[i].tomb) continue;
        q_map_set(wvm, wvm->global_consts, q_clone_str(&cm, vm->global_consts->entries[i].key), Q_BOOL(1));
    }
    for (int64_t i = 0; i < vm->forms->cap; i++) {
        if (!vm->forms->entries[i].used || vm->forms->entries[i].tomb) continue;
        q_map_set(wvm, wvm->forms, q_clone_str(&cm, vm->forms->entries[i].key), q_clone_val(&cm, vm->forms->entries[i].val));
    }
    QVal cloned_fn = q_clone_val(&cm, args[0]);
    int call_argc = argc - 1;
    QVal *cloned_args = call_argc > 0 ? (QVal *)malloc((size_t)call_argc * sizeof(QVal)) : NULL;
    for (int i = 0; i < call_argc; i++) cloned_args[i] = q_clone_val(&cm, args[i + 1]);
    free(cm.entries);
    wvm->gc_paused = 0;

    QSharedThread *st = q_shared_thread_new();
    st->refcount = 1;
    QWorkerCtx *ctx = (QWorkerCtx *)malloc(sizeof(QWorkerCtx));
    ctx->worker_vm = wvm;
    ctx->shared = st;
    ctx->fn = cloned_fn;
    ctx->argc = call_argc;
    ctx->args = cloned_args;

#ifdef _WIN32
    st->th = CreateThread(NULL, 0, q_worker_win, ctx, 0, NULL);
    if (!st->th) {
        free(cloned_args); q_vm_free(wvm); free(wvm); free(ctx); q_shared_thread_release(st);
        q_vm_raise_str(vm, "Runtime error: failed to spawn thread");
        return Q_NIL;
    }
#else
    if (pthread_create(&st->th, NULL, q_worker_posix, ctx) != 0) {
        free(cloned_args); q_vm_free(wvm); free(wvm); free(ctx); q_shared_thread_release(st);
        q_vm_raise_str(vm, "Runtime error: failed to spawn thread");
        return Q_NIL;
    }
#endif
    return Q_OBJ(q_thread_obj_new(vm, st));
}

static QVal qbi_await(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    if (Q_IS_INT(args[0])) return qbi_task_wait(vm, argc, args);
    if (!Q_IS_OBJ_TYPE(args[0], QOBJ_THREAD)) return args[0];
    QSharedThread *st = ((QObjThread *)args[0].as.o)->th;
    if (!st->joined) {
#ifdef _WIN32
        WaitForSingleObject(st->th, INFINITE);
        CloseHandle(st->th);
#else
        pthread_join(st->th, NULL);
#endif
        st->joined = 1;
    }
    q_mutex_lock(&st->mu);
    int has_err = st->has_err;
    char *emsg = has_err && st->err_msg ? strdup(st->err_msg) : NULL;
    QVal res = has_err ? Q_NIL : q_wire_to_val(vm, &st->result);
    q_mutex_unlock(&st->mu);
    if (has_err) {
        q_vm_raise_str(vm, "%s", emsg ? emsg : "thread fault");
        free(emsg);
        return Q_NIL;
    }
    return res;
}

static QVal qbi_spawn_v11(QVM *vm, int argc, QVal *args) {
    if (argc >= 1 && Q_IS_OBJ(args[0]) &&
        (args[0].as.o->type == QOBJ_CLOSURE || args[0].as.o->type == QOBJ_BUILTIN ||
         args[0].as.o->type == QOBJ_COMPOSED || args[0].as.o->type == QOBJ_BOUND_METHOD)) {
        return qbi_go(vm, argc, args);
    }
    return qbi_spawn(vm, argc, args);
}

static QVal qbi_task_done_v11(QVM *vm, int argc, QVal *args) {
    if (argc >= 1 && Q_IS_OBJ_TYPE(args[0], QOBJ_THREAD)) {
        QSharedThread *st = ((QObjThread *)args[0].as.o)->th;
        return Q_BOOL(st->done != 0);
    }
    return qbi_task_done(vm, argc, args);
}

static QVal qbi_task_wait_v11(QVM *vm, int argc, QVal *args) {
    return qbi_await(vm, argc, args);
}

/* --- Channel Builtins --- */

static void q_chan_notify_waiters_locked(QSharedChan *ch);

static QVal qbi_chan(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    return Q_OBJ(q_chan_obj_new(vm, q_shared_chan_new()));
}

static QVal qbi_send(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "send")) return Q_BOOL(0);
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) {
        q_vm_raise_str(vm, "Type error: send() expects (chan, value)");
        return Q_BOOL(0);
    }
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    QWireVal w = q_val_to_wire(vm, args[1]);
    q_mutex_lock(&ch->mu);
    if (ch->closed) {
        q_mutex_unlock(&ch->mu);
        q_wire_free(&w);
        return Q_BOOL(0);
    }
    if (ch->len >= ch->cap) {
        int64_t ncap = ch->cap * 2;
        QWireVal *nb = (QWireVal *)calloc((size_t)ncap, sizeof(QWireVal));
        for (int64_t i = 0; i < ch->len; i++) nb[i] = ch->buf[(ch->head + i) % ch->cap];
        free(ch->buf);
        ch->buf = nb;
        ch->head = 0;
        ch->tail = ch->len;
        ch->cap = ncap;
    }
    ch->buf[ch->tail] = w;
    ch->tail = (ch->tail + 1) % ch->cap;
    ch->len++;
    q_cond_signal(&ch->cv);
    q_chan_notify_waiters_locked(ch);
    q_mutex_unlock(&ch->mu);
    return Q_BOOL(1);
}

static QVal qbi_recv(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "recv")) return Q_NIL;
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) {
        q_vm_raise_str(vm, "Type error: recv() expects a chan");
        return Q_NIL;
    }
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    q_mutex_lock(&ch->mu);
    while (ch->len == 0 && !ch->closed) {
        q_cond_wait(&ch->cv, &ch->mu);
    }
    if (ch->len == 0) {
        q_mutex_unlock(&ch->mu);
        return Q_NIL;
    }
    QWireVal w = ch->buf[ch->head];
    memset(&ch->buf[ch->head], 0, sizeof(QWireVal));
    ch->head = (ch->head + 1) % ch->cap;
    ch->len--;
    q_mutex_unlock(&ch->mu);
    QVal out = q_wire_to_val(vm, &w);
    q_wire_free(&w);
    return out;
}

static QVal qbi_try_recv(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "try_recv")) return Q_NIL;
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) {
        q_vm_raise_str(vm, "Type error: try_recv() expects a chan");
        return Q_NIL;
    }
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    QObjTuple *tup = q_tuple_new(vm, 2);
    q_mutex_lock(&ch->mu);
    if (ch->len == 0) {
        q_mutex_unlock(&ch->mu);
        tup->items[0] = Q_BOOL(0);
        tup->items[1] = Q_NIL;
        return Q_OBJ(tup);
    }
    QWireVal w = ch->buf[ch->head];
    memset(&ch->buf[ch->head], 0, sizeof(QWireVal));
    ch->head = (ch->head + 1) % ch->cap;
    ch->len--;
    q_mutex_unlock(&ch->mu);
    q_push_root(vm, (QObj *)tup);
    tup->items[0] = Q_BOOL(1);
    tup->items[1] = q_wire_to_val(vm, &w);
    q_pop_roots(vm, 1);
    q_wire_free(&w);
    return Q_OBJ(tup);
}

static QVal qbi_close_chan(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "close_chan")) return Q_BOOL(0);
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) return Q_BOOL(0);
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    q_mutex_lock(&ch->mu);
    ch->closed = 1;
    q_cond_broadcast(&ch->cv);
    q_chan_notify_waiters_locked(ch);
    q_mutex_unlock(&ch->mu);
    return Q_BOOL(1);
}


static void q_chan_notify_waiters_locked(QSharedChan *ch) {
    for (QSelectWaiter *w = ch->waiters; w; w = w->next) {
        q_mutex_lock(w->mu);
        *w->notified = 1;
        q_cond_signal(w->cv);
        q_mutex_unlock(w->mu);
    }
}

static void q_chan_add_waiter(QSharedChan *ch, QSelectWaiter *w) {
    q_mutex_lock(&ch->mu);
    w->next = ch->waiters;
    ch->waiters = w;
    q_mutex_unlock(&ch->mu);
}

static void q_chan_remove_waiter(QSharedChan *ch, QSelectWaiter *w) {
    q_mutex_lock(&ch->mu);
    QSelectWaiter **pp = &ch->waiters;
    while (*pp) {
        if (*pp == w) { *pp = w->next; break; }
        pp = &(*pp)->next;
    }
    q_mutex_unlock(&ch->mu);
}

static int q_chan_try_pop(QSharedChan *ch, QWireVal *out, int *is_closed) {
    q_mutex_lock(&ch->mu);
    if (ch->len > 0) {
        *out = ch->buf[ch->head];
        memset(&ch->buf[ch->head], 0, sizeof(QWireVal));
        ch->head = (ch->head + 1) % ch->cap;
        ch->len--;
        if (is_closed) *is_closed = ch->closed;
        q_mutex_unlock(&ch->mu);
        return 1;
    }
    if (is_closed) *is_closed = ch->closed;
    q_mutex_unlock(&ch->mu);
    return 0;
}

static QVal qbi_select(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "select")) return Q_NIL;
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) {
        q_vm_raise_str(vm, "Type error: select() expects an array of channels [, timeout_ms]");
        return Q_NIL;
    }
    QObjArr *arr = (QObjArr *)args[0].as.o;
    int64_t n = arr->len;
    int64_t timeout_ms = argc >= 2 ? q_arg_i(argc, args, 1, -1) : -1;

    QObjTuple *tup = q_tuple_new(vm, 2);
    tup->items[0] = Q_INT(-1);
    tup->items[1] = Q_NIL;
    if (n <= 0) return Q_OBJ(tup);

    QSharedChan **chs = (QSharedChan **)malloc((size_t)n * sizeof(QSharedChan *));
    for (int64_t i = 0; i < n; i++) {
        if (!Q_IS_OBJ_TYPE(arr->data[i], QOBJ_CHAN)) {
            free(chs);
            q_vm_raise_str(vm, "Type error: select() element %" PRId64 " is not a chan", i);
            return Q_NIL;
        }
        chs[i] = ((QObjChan *)arr->data[i].as.o)->ch;
    }

    static unsigned q_select_rr = 0;
    int64_t start = (int64_t)((q_select_rr++) % (unsigned)n);

    /* Fast non-blocking pass */
    int all_closed = 1;
    for (int64_t k = 0; k < n; k++) {
        int64_t idx = (start + k) % n;
        QWireVal w;
        int closed = 0;
        if (q_chan_try_pop(chs[idx], &w, &closed)) {
            free(chs);
            q_push_root(vm, (QObj *)tup);
            tup->items[0] = Q_INT(idx);
            tup->items[1] = q_wire_to_val(vm, &w);
            q_pop_roots(vm, 1);
            q_wire_free(&w);
            return Q_OBJ(tup);
        }
        if (!closed) all_closed = 0;
    }

    if (timeout_ms == 0 || all_closed) {
        free(chs);
        return Q_OBJ(tup);
    }

    /* Register waiter on each channel (avoiding duplicates in the same array) */
    q_mutex_t wmu;
    q_cond_t  wcv;
    int       notified = 0;
    q_mutex_init(&wmu);
    q_cond_init(&wcv);

    QSelectWaiter *nodes = (QSelectWaiter *)calloc((size_t)n, sizeof(QSelectWaiter));
    int *registered = (int *)calloc((size_t)n, sizeof(int));
    for (int64_t i = 0; i < n; i++) {
        int dup = 0;
        for (int64_t j = 0; j < i; j++) if (chs[j] == chs[i]) { dup = 1; break; }
        if (dup) continue;
        nodes[i].mu = &wmu;
        nodes[i].cv = &wcv;
        nodes[i].notified = &notified;
        q_chan_add_waiter(chs[i], &nodes[i]);
        registered[i] = 1;
    }

    int64_t deadline = timeout_ms > 0 ? (q_raw_time_ms() + timeout_ms) : -1;
    int64_t found_idx = -1;
    QWireVal found_val;
    memset(&found_val, 0, sizeof(found_val));

    for (;;) {
        all_closed = 1;
        for (int64_t k = 0; k < n; k++) {
            int64_t idx = (start + k) % n;
            int closed = 0;
            if (q_chan_try_pop(chs[idx], &found_val, &closed)) {
                found_idx = idx;
                break;
            }
            if (!closed) all_closed = 0;
        }
        if (found_idx >= 0 || all_closed) break;

        int64_t rem = -1;
        if (deadline >= 0) {
            rem = deadline - q_raw_time_ms();
            if (rem <= 0) break;
        }

        q_mutex_lock(&wmu);
        if (!notified) {
            q_cond_timedwait(&wcv, &wmu, rem);
        }
        notified = 0;
        q_mutex_unlock(&wmu);
    }

    for (int64_t i = 0; i < n; i++) {
        if (registered[i]) q_chan_remove_waiter(chs[i], &nodes[i]);
    }
    free(registered);
    free(nodes);
    free(chs);
    q_cond_destroy(&wcv);
    q_mutex_destroy(&wmu);

    if (found_idx >= 0) {
        q_push_root(vm, (QObj *)tup);
        tup->items[0] = Q_INT(found_idx);
        tup->items[1] = q_wire_to_val(vm, &found_val);
        q_pop_roots(vm, 1);
        q_wire_free(&found_val);
    }
    return Q_OBJ(tup);
}

static QVal qbi_chan_len(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) return Q_INT(0);
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    q_mutex_lock(&ch->mu);
    int64_t len = ch->len;
    q_mutex_unlock(&ch->mu);
    return Q_INT(len);
}

static QVal qbi_chan_closed(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_CHAN)) return Q_BOOL(1);
    QSharedChan *ch = ((QObjChan *)args[0].as.o)->ch;
    q_mutex_lock(&ch->mu);
    int cl = ch->closed;
    q_mutex_unlock(&ch->mu);
    return Q_BOOL(cl != 0);
}

static void q_register_thread_builtins(QVM *vm) {
    q_def_bi(vm, "go", qbi_go, 0);
    q_def_bi(vm, "await", qbi_await, 0);
    q_def_bi(vm, "spawn", qbi_spawn_v11, 0);
    q_def_bi(vm, "task_done", qbi_task_done_v11, 1);
    q_def_bi(vm, "task_wait", qbi_task_wait_v11, 0);
    q_def_bi(vm, "chan", qbi_chan, 0);
    q_def_bi(vm, "send", qbi_send, 0);
    q_def_bi(vm, "recv", qbi_recv, 0);
    q_def_bi(vm, "try_recv", qbi_try_recv, 0);
    q_def_bi(vm, "close_chan", qbi_close_chan, 0);
    q_def_bi(vm, "select", qbi_select, 0);
    q_def_bi(vm, "chan_len", qbi_chan_len, 1);
    q_def_bi(vm, "chan_closed", qbi_chan_closed, 1);
}
