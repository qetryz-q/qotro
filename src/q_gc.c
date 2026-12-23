/* ===== GC & HEAP OBJECT RUNTIME ===== */

static uint64_t q_hash_bytes(const char *s, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h ? h : 1;
}

static QObj *q_gc_alloc(QVM *vm, size_t size, QObjType type) {
    QObj *o = (QObj *)calloc(1, size);
    if (!o) { perror("calloc"); exit(1); }
    o->type = type;
    o->marked = 0;
    o->next = vm->gc_head;
    vm->gc_head = o;
    vm->gc_bytes += size;
    return o;
}

static QObjStr *q_str_new(QVM *vm, const char *s, int64_t len) {
    if (len < 0) len = 0;
    QObjStr *st = (QObjStr *)q_gc_alloc(vm, sizeof(QObjStr), QOBJ_STR);
    st->data = (char *)malloc((size_t)len + 1);
    if (!st->data) { perror("malloc"); exit(1); }
    if (len > 0 && s) memcpy(st->data, s, (size_t)len);
    st->data[len] = '\0';
    st->len = len;
    st->hash = q_hash_bytes(st->data, (size_t)len);
    vm->gc_bytes += (size_t)len + 1;
    return st;
}

static QObjStr *q_str_cstr(QVM *vm, const char *s) {
    if (!s) s = "";
    return q_str_new(vm, s, (int64_t)strlen(s));
}

static QObjStr *q_str_cat(QVM *vm, QObjStr *a, QObjStr *b) {
    int64_t n = a->len + b->len;
    QObjStr *st = (QObjStr *)q_gc_alloc(vm, sizeof(QObjStr), QOBJ_STR);
    st->data = (char *)malloc((size_t)n + 1);
    if (!st->data) { perror("malloc"); exit(1); }
    if (a->len > 0) memcpy(st->data, a->data, (size_t)a->len);
    if (b->len > 0) memcpy(st->data + a->len, b->data, (size_t)b->len);
    st->data[n] = '\0';
    st->len = n;
    st->hash = q_hash_bytes(st->data, (size_t)n);
    vm->gc_bytes += (size_t)n + 1;
    return st;
}

static QObjBytes *q_bytes_new(QVM *vm, int64_t len) {
    if (len < 0) len = 0;
    QObjBytes *b = (QObjBytes *)q_gc_alloc(vm, sizeof(QObjBytes), QOBJ_BYTES);
    b->len = len;
    b->cap = len;
    b->external = 0;
    if (len > 0) {
        b->data = (uint8_t *)calloc((size_t)len, 1);
        if (!b->data) { perror("calloc"); exit(1); }
        vm->gc_bytes += (size_t)len;
    }
    return b;
}

static QObjBytes *q_bytes_from_data(QVM *vm, const uint8_t *data, int64_t len) {
    if (len < 0) len = 0;
    QObjBytes *b = (QObjBytes *)q_gc_alloc(vm, sizeof(QObjBytes), QOBJ_BYTES);
    b->len = len;
    b->cap = len;
    b->external = 0;
    if (len > 0) {
        b->data = (uint8_t *)malloc((size_t)len);
        if (!b->data) { perror("malloc"); exit(1); }
        if (data) memcpy(b->data, data, (size_t)len);
        else memset(b->data, 0, (size_t)len);
        vm->gc_bytes += (size_t)len;
    }
    return b;
}

static QObjBytes *q_bytes_from_ptr(QVM *vm, uint8_t *ptr, int64_t len) {
    if (len < 0) len = 0;
    QObjBytes *b = (QObjBytes *)q_gc_alloc(vm, sizeof(QObjBytes), QOBJ_BYTES);
    b->data = ptr;
    b->len = ptr ? len : 0;
    b->cap = b->len;
    b->external = 1;
    return b;
}

static void q_bytes_reserve(QVM *vm, QObjBytes *b, int64_t need) {
    if (b->external || need <= b->cap) return;
    int64_t old_cap = b->cap;
    int64_t ncap = old_cap < 16 ? 16 : old_cap * 2;
    while (ncap < need) ncap *= 2;
    uint8_t *nd = (uint8_t *)realloc(b->data, (size_t)ncap);
    if (!nd) { perror("realloc"); exit(1); }
    b->data = nd;
    b->cap = ncap;
    vm->gc_bytes += (size_t)(ncap - old_cap);
}

static void q_bytes_push(QVM *vm, QObjBytes *b, uint8_t byte) {
    if (b->external) return;
    q_bytes_reserve(vm, b, b->len + 1);
    b->data[b->len++] = byte;
}

static void q_bytes_append_raw(QVM *vm, QObjBytes *b, const uint8_t *src, int64_t n) {
    if (b->external || n <= 0 || !src) return;
    q_bytes_reserve(vm, b, b->len + n);
    memcpy(b->data + b->len, src, (size_t)n);
    b->len += n;
}

static QObjArr *q_arr_new(QVM *vm, int64_t cap) {
    if (cap < 0) cap = 0;
    QObjArr *a = (QObjArr *)q_gc_alloc(vm, sizeof(QObjArr), QOBJ_ARR);
    a->len = 0;
    a->cap = cap > 0 ? cap : 0;
    if (a->cap > 0) {
        a->data = (QVal *)malloc((size_t)a->cap * sizeof(QVal));
        if (!a->data) { perror("malloc"); exit(1); }
        vm->gc_bytes += (size_t)a->cap * sizeof(QVal);
    }
    return a;
}

static void q_arr_push(QVM *vm, QObjArr *a, QVal v) {
    if (a->len >= a->cap) {
        int64_t old_cap = a->cap;
        int64_t ncap = old_cap < 8 ? 8 : old_cap * 2;
        QVal *nd = (QVal *)realloc(a->data, (size_t)ncap * sizeof(QVal));
        if (!nd) { perror("realloc"); exit(1); }
        a->data = nd;
        a->cap = ncap;
        vm->gc_bytes += (size_t)(ncap - old_cap) * sizeof(QVal);
    }
    a->data[a->len++] = v;
}

static QObjTuple *q_tuple_new(QVM *vm, int64_t len) {
    if (len < 0) len = 0;
    QObjTuple *t = (QObjTuple *)q_gc_alloc(vm, sizeof(QObjTuple), QOBJ_TUPLE);
    t->len = len;
    if (len > 0) {
        t->items = (QVal *)calloc((size_t)len, sizeof(QVal));
        if (!t->items) { perror("calloc"); exit(1); }
        for (int64_t i = 0; i < len; i++) t->items[i] = Q_NIL;
        vm->gc_bytes += (size_t)len * sizeof(QVal);
    }
    return t;
}

static QObjMap *q_map_new(QVM *vm) {
    QObjMap *m = (QObjMap *)q_gc_alloc(vm, sizeof(QObjMap), QOBJ_MAP);
    m->version = 1;
    return m;
}

static int q_str_eq(QObjStr *a, QObjStr *b) {
    if (a == b) return 1;
    if (a->len != b->len || a->hash != b->hash) return 0;
    return memcmp(a->data, b->data, (size_t)a->len) == 0;
}

static void q_map_rehash(QVM *vm, QObjMap *m, int64_t nbcap) {
    int64_t *nb = (int64_t *)malloc((size_t)nbcap * sizeof(int64_t));
    if (!nb) { perror("malloc"); exit(1); }
    for (int64_t i = 0; i < nbcap; i++) nb[i] = -1;
    int64_t mask = nbcap - 1;
    for (int64_t i = 0; i < m->cap; i++) {
        if (!m->entries[i].used || m->entries[i].tomb) continue;
        int64_t slot = (int64_t)(m->entries[i].key->hash & (uint64_t)mask);
        while (nb[slot] != -1) slot = (slot + 1) & mask;
        nb[slot] = i;
    }
    free(m->buckets);
    vm->gc_bytes += (size_t)(nbcap - m->bcap) * sizeof(int64_t);
    m->buckets = nb;
    m->bcap = nbcap;
}

static int64_t q_map_find_bucket(QObjMap *m, QObjStr *k, int64_t *first_tomb) {
    if (first_tomb) *first_tomb = -1;
    if (m->bcap == 0) return -1;
    int64_t mask = m->bcap - 1;
    int64_t slot = (int64_t)(k->hash & (uint64_t)mask);
    for (;;) {
        int64_t ei = m->buckets[slot];
        if (ei == -1) return -1;
        if (ei == -2) {
            if (first_tomb && *first_tomb < 0) *first_tomb = slot;
        } else if (m->entries[ei].used && !m->entries[ei].tomb && q_str_eq(m->entries[ei].key, k)) {
            return slot;
        }
        slot = (slot + 1) & mask;
    }
}

static void q_map_compact_entries(QVM *vm, QObjMap *m) {
    if (++m->version == 0) m->version = 1;
    if (m->len == 0) { m->cap = 0; free(m->entries); m->entries = NULL; return; }
    int64_t w = 0;
    for (int64_t i = 0; i < m->cap; i++) {
        if (m->entries[i].used && !m->entries[i].tomb) {
            if (w != i) m->entries[w] = m->entries[i];
            w++;
        }
    }
    for (int64_t i = w; i < m->cap; i++) {
        m->entries[i].used = 0;
        m->entries[i].tomb = 0;
        m->entries[i].key = NULL;
        m->entries[i].val = Q_NIL;
    }
    (void)vm;
}

static void q_map_set(QVM *vm, QObjMap *m, QObjStr *k, QVal v) {
    if (!k) return;
    if (m->bcap == 0 || (m->len + 1) * 10 >= m->bcap * 7) {
        int64_t nb = m->bcap < 16 ? 16 : m->bcap * 2;
        if (m->entries && m->len * 2 < m->cap) {
            q_map_compact_entries(vm, m);
            nb = m->bcap;
        }
        q_map_rehash(vm, m, nb);
    }
    int64_t tomb = -1;
    int64_t slot = q_map_find_bucket(m, k, &tomb);
    if (slot >= 0) {
        m->entries[m->buckets[slot]].val = v;
        return;
    }
    /* Find next entry slot at end */
    int64_t ei = -1;
    for (int64_t i = m->cap - 1; i >= 0; i--) {
        if (m->entries[i].used) { ei = i + 1; break; }
    }
    if (ei < 0) ei = 0;
    if (ei >= m->cap) {
        int64_t old_cap = m->cap;
        int64_t ncap = old_cap < 8 ? 8 : old_cap * 2;
        QMapOrderEntry *ne = (QMapOrderEntry *)realloc(m->entries, (size_t)ncap * sizeof(QMapOrderEntry));
        if (!ne) { perror("realloc"); exit(1); }
        memset(ne + old_cap, 0, (size_t)(ncap - old_cap) * sizeof(QMapOrderEntry));
        m->entries = ne;
        m->cap = ncap;
        if (++m->version == 0) m->version = 1;
        vm->gc_bytes += (size_t)(ncap - old_cap) * sizeof(QMapOrderEntry);
    }
    m->entries[ei].key = k;
    m->entries[ei].val = v;
    m->entries[ei].used = 1;
    m->entries[ei].tomb = 0;
    m->len++;
    if (tomb >= 0) {
        m->buckets[tomb] = ei;
    } else {
        int64_t mask = m->bcap - 1;
        int64_t s = (int64_t)(k->hash & (uint64_t)mask);
        while (m->buckets[s] >= 0) s = (s + 1) & mask;
        m->buckets[s] = ei;
    }
}

static int q_map_get(QObjMap *m, QObjStr *k, QVal *out) {
    if (!m || !k || m->bcap == 0) return 0;
    int64_t slot = q_map_find_bucket(m, k, NULL);
    if (slot < 0) return 0;
    if (out) *out = m->entries[m->buckets[slot]].val;
    return 1;
}

static int q_map_has(QObjMap *m, QObjStr *k) {
    if (!m || !k || m->bcap == 0) return 0;
    return q_map_find_bucket(m, k, NULL) >= 0;
}

static int q_map_del(QObjMap *m, QObjStr *k) {
    if (!m || !k || m->bcap == 0) return 0;
    int64_t slot = q_map_find_bucket(m, k, NULL);
    if (slot < 0) return 0;
    int64_t ei = m->buckets[slot];
    m->entries[ei].tomb = 1;
    m->entries[ei].key = NULL;
    m->entries[ei].val = Q_NIL;
    m->buckets[slot] = -2;
    m->len--;
    if (++m->version == 0) m->version = 1;
    return 1;
}

static QObjRange *q_range_new(QVM *vm, int64_t start, int64_t end, int inclusive) {
    QObjRange *r = (QObjRange *)q_gc_alloc(vm, sizeof(QObjRange), QOBJ_RANGE);
    r->start = start;
    r->end = end;
    r->inclusive = inclusive;
    return r;
}

static QObjFormDef *q_form_def_new(QVM *vm, QObjStr *name, int fcount) {
    QObjFormDef *fd = (QObjFormDef *)q_gc_alloc(vm, sizeof(QObjFormDef), QOBJ_FORM_DEF);
    fd->name = name;
    fd->fcount = fcount;
    if (fcount > 0) {
        fd->fields = (QFieldSpec *)calloc((size_t)fcount, sizeof(QFieldSpec));
        if (!fd->fields) { perror("calloc"); exit(1); }
        vm->gc_bytes += (size_t)fcount * sizeof(QFieldSpec);
    }
    q_push_root(vm, (QObj *)fd);
    fd->methods = q_map_new(vm);
    q_pop_roots(vm, 1);
    return fd;
}

static QObjInstance *q_instance_new(QVM *vm, QObjFormDef *def) {
    q_push_root(vm, (QObj *)def);
    QObjInstance *in = (QObjInstance *)q_gc_alloc(vm, sizeof(QObjInstance), QOBJ_INSTANCE);
    in->def = def;
    if (def->fcount > 0) {
        in->fields = (QVal *)malloc((size_t)def->fcount * sizeof(QVal));
        if (!in->fields) { perror("malloc"); exit(1); }
        for (int i = 0; i < def->fcount; i++) in->fields[i] = Q_NIL;
        vm->gc_bytes += (size_t)def->fcount * sizeof(QVal);
    }
    q_pop_roots(vm, 1);
    return in;
}

static QObjProto *q_proto_new(QVM *vm, QObjStr *name) {
    QObjProto *p = (QObjProto *)q_gc_alloc(vm, sizeof(QObjProto), QOBJ_PROTO);
    p->name = name;
    p->retry_count = 3;
    if (vm->proto_count >= vm->proto_cap) {
        int nc = vm->proto_cap < 32 ? 32 : vm->proto_cap * 2;
        vm->protos = (QObjProto **)realloc(vm->protos, (size_t)nc * sizeof(QObjProto *));
        if (!vm->protos) { perror("realloc"); exit(1); }
        vm->proto_cap = nc;
    }
    vm->protos[vm->proto_count++] = p;
    return p;
}

static QObjUpval *q_upval_new(QVM *vm, QVal *slot) {
    QObjUpval *uv = (QObjUpval *)q_gc_alloc(vm, sizeof(QObjUpval), QOBJ_UPVAL);
    uv->location = slot;
    uv->closed = Q_NIL;
    uv->next_open = NULL;
    return uv;
}

static QObjClosure *q_closure_new(QVM *vm, QObjProto *proto) {
    q_push_root(vm, (QObj *)proto);
    QObjClosure *cl = (QObjClosure *)q_gc_alloc(vm, sizeof(QObjClosure), QOBJ_CLOSURE);
    cl->proto = proto;
    cl->upval_count = proto->upval_count;
    if (cl->upval_count > 0) {
        cl->upvalues = (QObjUpval **)calloc((size_t)cl->upval_count, sizeof(QObjUpval *));
        if (!cl->upvalues) { perror("calloc"); exit(1); }
        vm->gc_bytes += (size_t)cl->upval_count * sizeof(QObjUpval *);
    }
    cl->state_count = proto->state_count;
    if (cl->state_count > 0) {
        cl->state_vals = (QVal *)malloc((size_t)cl->state_count * sizeof(QVal));
        if (!cl->state_vals) { perror("malloc"); exit(1); }
        for (int i = 0; i < cl->state_count; i++) cl->state_vals[i] = Q_NIL;
        vm->gc_bytes += (size_t)cl->state_count * sizeof(QVal);
    }
    cl->once_val = Q_NIL;
    q_push_root(vm, (QObj *)cl);
    if (proto->attrs & QATTR_MEMO) cl->memo_map = q_map_new(vm);
    q_pop_roots(vm, 2);
    return cl;
}

static QObjBuiltin *q_builtin_new(QVM *vm, const char *name, QBuiltinFn fn, int is_pure) {
    QObjStr *ns = q_str_cstr(vm, name);
    q_push_root(vm, (QObj *)ns);
    QObjBuiltin *bi = (QObjBuiltin *)q_gc_alloc(vm, sizeof(QObjBuiltin), QOBJ_BUILTIN);
    bi->name = ns;
    bi->fn = fn;
    bi->is_pure = is_pure;
    q_pop_roots(vm, 1);
    return bi;
}

static QObjComposed *q_composed_new(QVM *vm, QVal first, QVal second) {
    QObjComposed *c = (QObjComposed *)q_gc_alloc(vm, sizeof(QObjComposed), QOBJ_COMPOSED);
    c->first = first;
    c->second = second;
    return c;
}

static QObjBoundMethod *q_bound_method_new(QVM *vm, QVal receiver, QVal method) {
    QObjBoundMethod *bm = (QObjBoundMethod *)q_gc_alloc(vm, sizeof(QObjBoundMethod), QOBJ_BOUND_METHOD);
    bm->receiver = receiver;
    bm->method = method;
    return bm;
}

/* ===== MARK & SWEEP ===== */

static void q_gc_mark_obj(QObj *o);

static inline void q_gc_mark_val(QVal v) {
    if (Q_IS_OBJ(v)) q_gc_mark_obj(v.as.o);
}

static void q_gc_mark_obj(QObj *o) {
    if (!o || o->marked) return;
    o->marked = 1;
    switch (o->type) {
        case QOBJ_STR:
        case QOBJ_RANGE:
            break;
        case QOBJ_ARR: {
            QObjArr *a = (QObjArr *)o;
            for (int64_t i = 0; i < a->len; i++) q_gc_mark_val(a->data[i]);
            break;
        }
        case QOBJ_TUPLE: {
            QObjTuple *t = (QObjTuple *)o;
            for (int64_t i = 0; i < t->len; i++) q_gc_mark_val(t->items[i]);
            break;
        }
        case QOBJ_MAP: {
            QObjMap *m = (QObjMap *)o;
            for (int64_t i = 0; i < m->cap; i++) {
                if (m->entries[i].used && !m->entries[i].tomb) {
                    q_gc_mark_obj((QObj *)m->entries[i].key);
                    q_gc_mark_val(m->entries[i].val);
                }
            }
            break;
        }
        case QOBJ_FORM_DEF: {
            QObjFormDef *fd = (QObjFormDef *)o;
            q_gc_mark_obj((QObj *)fd->name);
            for (int i = 0; i < fd->fcount; i++) {
                q_gc_mark_obj((QObj *)fd->fields[i].name);
                if (fd->fields[i].type.form_name) q_gc_mark_obj((QObj *)fd->fields[i].type.form_name);
                if (fd->fields[i].has_default) q_gc_mark_val(fd->fields[i].default_val);
            }
            q_gc_mark_obj((QObj *)fd->methods);
            break;
        }
        case QOBJ_INSTANCE: {
            QObjInstance *in = (QObjInstance *)o;
            q_gc_mark_obj((QObj *)in->def);
            for (int i = 0; i < in->def->fcount; i++) q_gc_mark_val(in->fields[i]);
            break;
        }
        case QOBJ_PROTO: {
            QObjProto *p = (QObjProto *)o;
            q_gc_mark_obj((QObj *)p->name);
            q_gc_mark_obj((QObj *)p->owner_form);
            if (p->param_types) {
                for (int i = 0; i < p->arity; i++)
                    if (p->param_types[i].form_name) q_gc_mark_obj((QObj *)p->param_types[i].form_name);
            }
            if (p->ret_type.form_name) q_gc_mark_obj((QObj *)p->ret_type.form_name);
            for (int i = 0; i < p->const_len; i++) q_gc_mark_val(p->consts[i]);
            for (int i = 0; i < p->child_len; i++) q_gc_mark_obj((QObj *)p->children[i]);
            if (p->field_ics) {
                for (int i = 0; i < p->code_len; i++)
                    if (p->field_ics[i].def) q_gc_mark_obj((QObj *)p->field_ics[i].def);
            }
            break;
        }
        case QOBJ_UPVAL: {
            QObjUpval *uv = (QObjUpval *)o;
            q_gc_mark_val(uv->closed);
            break;
        }
        case QOBJ_CLOSURE: {
            QObjClosure *cl = (QObjClosure *)o;
            q_gc_mark_obj((QObj *)cl->proto);
            for (int i = 0; i < cl->upval_count; i++) q_gc_mark_obj((QObj *)cl->upvalues[i]);
            for (int i = 0; i < cl->state_count; i++) q_gc_mark_val(cl->state_vals[i]);
            q_gc_mark_obj((QObj *)cl->memo_map);
            q_gc_mark_val(cl->once_val);
            break;
        }
        case QOBJ_BUILTIN: {
            QObjBuiltin *bi = (QObjBuiltin *)o;
            q_gc_mark_obj((QObj *)bi->name);
            break;
        }
        case QOBJ_COMPOSED: {
            QObjComposed *c = (QObjComposed *)o;
            q_gc_mark_val(c->first);
            q_gc_mark_val(c->second);
            break;
        }
        case QOBJ_BOUND_METHOD: {
            QObjBoundMethod *bm = (QObjBoundMethod *)o;
            q_gc_mark_val(bm->receiver);
            q_gc_mark_val(bm->method);
            break;
        }
        case QOBJ_CHAN:
        case QOBJ_THREAD:
        case QOBJ_BYTES:
        case QOBJ_TENSOR:
            break;
        case QOBJ_FFI_LIB: {
            QObjFfiLib *lib = (QObjFfiLib *)o;
            q_gc_mark_obj((QObj *)lib->path);
            break;
        }
        case QOBJ_FFI_FN: {
            QObjFfiFn *fn = (QObjFfiFn *)o;
            q_gc_mark_obj((QObj *)fn->lib);
            q_gc_mark_obj((QObj *)fn->name);
            break;
        }
    }
}

static size_t q_gc_free_obj(QObj *o) {
    size_t freed = 0;
    switch (o->type) {
        case QOBJ_STR: {
            QObjStr *st = (QObjStr *)o;
            freed = sizeof(QObjStr) + (size_t)st->len + 1;
            free(st->data);
            break;
        }
        case QOBJ_ARR: {
            QObjArr *a = (QObjArr *)o;
            freed = sizeof(QObjArr) + (size_t)a->cap * sizeof(QVal);
            free(a->data);
            break;
        }
        case QOBJ_TUPLE: {
            QObjTuple *t = (QObjTuple *)o;
            freed = sizeof(QObjTuple) + (size_t)t->len * sizeof(QVal);
            free(t->items);
            break;
        }
        case QOBJ_MAP: {
            QObjMap *m = (QObjMap *)o;
            freed = sizeof(QObjMap) + (size_t)m->cap * sizeof(QMapOrderEntry) + (size_t)m->bcap * sizeof(int64_t);
            free(m->entries);
            free(m->buckets);
            break;
        }
        case QOBJ_RANGE:
            freed = sizeof(QObjRange);
            break;
        case QOBJ_FORM_DEF: {
            QObjFormDef *fd = (QObjFormDef *)o;
            freed = sizeof(QObjFormDef) + (size_t)fd->fcount * sizeof(QFieldSpec);
            free(fd->fields);
            break;
        }
        case QOBJ_INSTANCE: {
            QObjInstance *in = (QObjInstance *)o;
            freed = sizeof(QObjInstance) + (size_t)(in->def ? in->def->fcount : 0) * sizeof(QVal);
            free(in->fields);
            break;
        }
        case QOBJ_PROTO: {
            QObjProto *p = (QObjProto *)o;
            freed = sizeof(QObjProto);
            q_jit_free_proto(p);
            free(p->param_types);
            free(p->param_has_default);
            free(p->default_addrs);
            free(p->upvals);
            free(p->code);
            free(p->locs);
            free(p->consts);
            free(p->children);
            free(p->global_ics);
            free(p->field_ics);
            break;
        }
        case QOBJ_UPVAL:
            freed = sizeof(QObjUpval);
            break;
        case QOBJ_CLOSURE: {
            QObjClosure *cl = (QObjClosure *)o;
            freed = sizeof(QObjClosure) + (size_t)cl->upval_count * sizeof(QObjUpval *) + (size_t)cl->state_count * sizeof(QVal);
            free(cl->upvalues);
            free(cl->state_vals);
            break;
        }
        case QOBJ_BUILTIN:
            freed = sizeof(QObjBuiltin);
            break;
        case QOBJ_COMPOSED:
            freed = sizeof(QObjComposed);
            break;
        case QOBJ_BOUND_METHOD:
            freed = sizeof(QObjBoundMethod);
            break;
        case QOBJ_CHAN: {
            QObjChan *co = (QObjChan *)o;
            q_shared_chan_release(co->ch);
            freed = sizeof(QObjChan);
            break;
        }
        case QOBJ_THREAD: {
            QObjThread *to = (QObjThread *)o;
            q_shared_thread_release(to->th);
            freed = sizeof(QObjThread);
            break;
        }
        case QOBJ_BYTES: {
            QObjBytes *b = (QObjBytes *)o;
            freed = sizeof(QObjBytes) + (b->external ? 0 : (size_t)b->cap);
            if (!b->external) free(b->data);
            break;
        }
        case QOBJ_FFI_LIB: {
            QObjFfiLib *lib = (QObjFfiLib *)o;
            q_ffi_lib_free_handle(lib);
            freed = sizeof(QObjFfiLib);
            break;
        }
        case QOBJ_FFI_FN:
            freed = sizeof(QObjFfiFn);
            break;
        case QOBJ_TENSOR: {
            QObjTensor *t = (QObjTensor *)o;
            freed = sizeof(QObjTensor) + (size_t)(t->size > 0 ? t->size : 1) * sizeof(double);
            free(t->data);
            break;
        }
    }
    free(o);
    return freed;
}

static void q_gc_collect(QVM *vm) {
    if (vm->gc_paused) return;
    vm->gc_paused = 1;

    for (QVal *slot = vm->stack; slot < vm->sp; slot++) q_gc_mark_val(*slot);
    for (int i = 0; i < vm->frame_count; i++) {
        q_gc_mark_obj((QObj *)vm->frames[i].closure);
    }
    for (QObjUpval *uv = vm->open_upvalues; uv; uv = uv->next_open) q_gc_mark_obj((QObj *)uv);
    q_gc_mark_obj((QObj *)vm->globals);
    q_gc_mark_obj((QObj *)vm->global_consts);
    q_gc_mark_obj((QObj *)vm->forms);
    for (int i = 0; i < vm->proto_count; i++) q_gc_mark_obj((QObj *)vm->protos[i]);
    q_gc_mark_val(vm->err_val);
    for (int i = 0; i < vm->temp_top; i++) q_gc_mark_obj(vm->temp_roots[i]);
    for (int i = 0; i < vm->kv_count; i++) {
        if (vm->kvs[i].active) q_gc_mark_obj((QObj *)vm->kvs[i].map);
    }

    QObj **pp = &vm->gc_head;
    while (*pp) {
        QObj *cur = *pp;
        if (!cur->marked) {
            *pp = cur->next;
            size_t f = q_gc_free_obj(cur);
            if (f <= vm->gc_bytes) vm->gc_bytes -= f;
            else vm->gc_bytes = 0;
        } else {
            cur->marked = 0;
            pp = &cur->next;
        }
    }

    vm->gc_collections++;
    size_t next = vm->gc_bytes * 2;
    if (next < 2u * 1024u * 1024u) next = 2u * 1024u * 1024u;
    vm->gc_next = next;
    vm->gc_paused = 0;
}

static void q_gc_safepoint(QVM *vm) {
    if (!vm->gc_paused && vm->gc_bytes >= vm->gc_next) q_gc_collect(vm);
}

/* ===== VALUE HELPERS ===== */

static int q_val_truthy(QVal v) {
    switch (v.tag) {
        case QVAL_NIL:   return 0;
        case QVAL_BOOL:  return v.as.b != 0;
        case QVAL_INT:   return v.as.i != 0;
        case QVAL_FLOAT: return v.as.f != 0.0;
        case QVAL_OBJ: {
            if (!v.as.o) return 0;
            if (v.as.o->type == QOBJ_STR) return ((QObjStr *)v.as.o)->len > 0;
            if (v.as.o->type == QOBJ_ARR) return ((QObjArr *)v.as.o)->len > 0;
            if (v.as.o->type == QOBJ_TUPLE) return ((QObjTuple *)v.as.o)->len > 0;
            if (v.as.o->type == QOBJ_MAP) return ((QObjMap *)v.as.o)->len > 0;
            if (v.as.o->type == QOBJ_BYTES) return ((QObjBytes *)v.as.o)->len > 0;
            if (v.as.o->type == QOBJ_TENSOR) return ((QObjTensor *)v.as.o)->size > 0;
            return 1;
        }
    }
    return 0;
}

static int q_val_equal(QVal a, QVal b) {
    if (Q_IS_NUM(a) && Q_IS_NUM(b)) {
        if (Q_IS_INT(a) && Q_IS_INT(b)) return a.as.i == b.as.i;
        return q_as_double(a) == q_as_double(b);
    }
    if (a.tag != b.tag) return 0;
    if (a.tag == QVAL_NIL) return 1;
    if (a.tag == QVAL_BOOL) return a.as.b == b.as.b;
    QObj *oa = a.as.o, *ob = b.as.o;
    if (oa == ob) return 1;
    if (!oa || !ob || oa->type != ob->type) return 0;
    switch (oa->type) {
        case QOBJ_STR: return q_str_eq((QObjStr *)oa, (QObjStr *)ob);
        case QOBJ_BYTES: {
            QObjBytes *x = (QObjBytes *)oa, *y = (QObjBytes *)ob;
            if (x->len != y->len) return 0;
            if (x->len == 0) return 1;
            return memcmp(x->data, y->data, (size_t)x->len) == 0;
        }
        case QOBJ_ARR: {
            QObjArr *x = (QObjArr *)oa, *y = (QObjArr *)ob;
            if (x->len != y->len) return 0;
            for (int64_t i = 0; i < x->len; i++) if (!q_val_equal(x->data[i], y->data[i])) return 0;
            return 1;
        }
        case QOBJ_TUPLE: {
            QObjTuple *x = (QObjTuple *)oa, *y = (QObjTuple *)ob;
            if (x->len != y->len) return 0;
            for (int64_t i = 0; i < x->len; i++) if (!q_val_equal(x->items[i], y->items[i])) return 0;
            return 1;
        }
        case QOBJ_RANGE: {
            QObjRange *x = (QObjRange *)oa, *y = (QObjRange *)ob;
            return x->start == y->start && x->end == y->end && x->inclusive == y->inclusive;
        }
        case QOBJ_MAP: {
            QObjMap *x = (QObjMap *)oa, *y = (QObjMap *)ob;
            if (x->len != y->len) return 0;
            for (int64_t i = 0; i < x->cap; i++) {
                if (!x->entries[i].used || x->entries[i].tomb) continue;
                QVal yv;
                if (!q_map_get(y, x->entries[i].key, &yv) || !q_val_equal(x->entries[i].val, yv)) return 0;
            }
            return 1;
        }
        default: return 0;
    }
}

static const char *q_val_typeof(QVal v) {
    switch (v.tag) {
        case QVAL_INT:   return "int";
        case QVAL_FLOAT: return "float";
        case QVAL_BOOL:  return "bool";
        case QVAL_NIL:   return "nil";
        case QVAL_OBJ:
            if (!v.as.o) return "nil";
            switch (v.as.o->type) {
                case QOBJ_STR:          return "str";
                case QOBJ_ARR:          return "arr";
                case QOBJ_TUPLE:        return "tuple";
                case QOBJ_MAP:          return "map";
                case QOBJ_RANGE:        return "range";
                case QOBJ_FORM_DEF:     return "form";
                case QOBJ_INSTANCE:     return ((QObjInstance *)v.as.o)->def->name->data;
                case QOBJ_CLOSURE:
                case QOBJ_BUILTIN:
                case QOBJ_COMPOSED:
                case QOBJ_BOUND_METHOD:
                case QOBJ_FFI_FN:       return "fn";
                case QOBJ_CHAN:         return "chan";
                case QOBJ_THREAD:       return "thread";
                case QOBJ_BYTES:        return "bytes";
                case QOBJ_FFI_LIB:      return "ffi_lib";
                case QOBJ_TENSOR:       return "tensor";
                default:                return "obj";
            }
    }
    return "nil";
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} QSB;

static void qsb_init(QSB *sb) {
    sb->cap = 64;
    sb->len = 0;
    sb->buf = (char *)malloc(sb->cap);
    if (!sb->buf) { perror("malloc"); exit(1); }
    sb->buf[0] = '\0';
}

static void qsb_add(QSB *sb, const char *s, size_t n) {
    if (sb->len + n + 1 > sb->cap) {
        while (sb->len + n + 1 > sb->cap) sb->cap *= 2;
        sb->buf = (char *)realloc(sb->buf, sb->cap);
        if (!sb->buf) { perror("realloc"); exit(1); }
    }
    if (n > 0) memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

static void qsb_adds(QSB *sb, const char *s) {
    qsb_add(sb, s, strlen(s));
}

static void qsb_fmt_val(QSB *sb, QVal v, int quote_nested, int depth) {
    if (depth > 24) { qsb_adds(sb, "..."); return; }
    char tmp[64];
    switch (v.tag) {
        case QVAL_INT: {
            int n = snprintf(tmp, sizeof(tmp), "%" PRId64, v.as.i);
            qsb_add(sb, tmp, (size_t)n);
            break;
        }
        case QVAL_FLOAT: {
            int n = snprintf(tmp, sizeof(tmp), "%.12g", v.as.f);
            qsb_add(sb, tmp, (size_t)n);
            break;
        }
        case QVAL_BOOL:
            qsb_adds(sb, v.as.b ? "true" : "false");
            break;
        case QVAL_NIL:
            qsb_adds(sb, "nil");
            break;
        case QVAL_OBJ: {
            QObj *o = v.as.o;
            if (!o) { qsb_adds(sb, "nil"); break; }
            switch (o->type) {
                case QOBJ_STR: {
                    QObjStr *st = (QObjStr *)o;
                    if (quote_nested) {
                        qsb_add(sb, "\"", 1);
                        qsb_add(sb, st->data, (size_t)st->len);
                        qsb_add(sb, "\"", 1);
                    } else {
                        qsb_add(sb, st->data, (size_t)st->len);
                    }
                    break;
                }
                case QOBJ_ARR: {
                    QObjArr *a = (QObjArr *)o;
                    qsb_add(sb, "[", 1);
                    for (int64_t i = 0; i < a->len; i++) {
                        if (i > 0) qsb_adds(sb, ", ");
                        qsb_fmt_val(sb, a->data[i], 1, depth + 1);
                    }
                    qsb_add(sb, "]", 1);
                    break;
                }
                case QOBJ_TUPLE: {
                    QObjTuple *t = (QObjTuple *)o;
                    qsb_add(sb, "(", 1);
                    for (int64_t i = 0; i < t->len; i++) {
                        if (i > 0) qsb_adds(sb, ", ");
                        qsb_fmt_val(sb, t->items[i], 1, depth + 1);
                    }
                    if (t->len == 1) qsb_add(sb, ",", 1);
                    qsb_add(sb, ")", 1);
                    break;
                }
                case QOBJ_MAP: {
                    QObjMap *m = (QObjMap *)o;
                    qsb_add(sb, "{", 1);
                    int first = 1;
                    for (int64_t i = 0; i < m->cap; i++) {
                        if (!m->entries[i].used || m->entries[i].tomb) continue;
                        if (!first) qsb_adds(sb, ", ");
                        first = 0;
                        qsb_add(sb, "\"", 1);
                        qsb_add(sb, m->entries[i].key->data, (size_t)m->entries[i].key->len);
                        qsb_adds(sb, "\": ");
                        qsb_fmt_val(sb, m->entries[i].val, 1, depth + 1);
                    }
                    qsb_add(sb, "}", 1);
                    break;
                }
                case QOBJ_RANGE: {
                    QObjRange *r = (QObjRange *)o;
                    int n = snprintf(tmp, sizeof(tmp), "%" PRId64 "..%s%" PRId64,
                                     r->start, r->inclusive ? "=" : "", r->end);
                    qsb_add(sb, tmp, (size_t)n);
                    break;
                }
                case QOBJ_FORM_DEF: {
                    QObjFormDef *fd = (QObjFormDef *)o;
                    qsb_adds(sb, "<form ");
                    qsb_add(sb, fd->name->data, (size_t)fd->name->len);
                    qsb_add(sb, ">", 1);
                    break;
                }
                case QOBJ_INSTANCE: {
                    QObjInstance *in = (QObjInstance *)o;
                    qsb_add(sb, in->def->name->data, (size_t)in->def->name->len);
                    qsb_add(sb, "{", 1);
                    for (int i = 0; i < in->def->fcount; i++) {
                        if (i > 0) qsb_adds(sb, ", ");
                        qsb_add(sb, in->def->fields[i].name->data, (size_t)in->def->fields[i].name->len);
                        qsb_adds(sb, ": ");
                        qsb_fmt_val(sb, in->fields[i], 1, depth + 1);
                    }
                    qsb_add(sb, "}", 1);
                    break;
                }
                case QOBJ_CLOSURE: {
                    QObjClosure *cl = (QObjClosure *)o;
                    qsb_adds(sb, "<q'");
                    if (cl->proto && cl->proto->name) qsb_add(sb, cl->proto->name->data, (size_t)cl->proto->name->len);
                    qsb_add(sb, ">", 1);
                    break;
                }
                case QOBJ_BUILTIN: {
                    QObjBuiltin *bi = (QObjBuiltin *)o;
                    qsb_adds(sb, "<builtin ");
                    qsb_add(sb, bi->name->data, (size_t)bi->name->len);
                    qsb_add(sb, ">", 1);
                    break;
                }
                case QOBJ_COMPOSED:
                    qsb_adds(sb, "<composed>");
                    break;
                case QOBJ_BOUND_METHOD:
                    qsb_adds(sb, "<method>");
                    break;
                case QOBJ_CHAN:
                    qsb_adds(sb, "<chan>");
                    break;
                case QOBJ_THREAD:
                    qsb_adds(sb, "<thread>");
                    break;
                case QOBJ_BYTES: {
                    QObjBytes *b = (QObjBytes *)o;
                    int n = snprintf(tmp, sizeof(tmp), "<bytes len=%" PRId64 ">", b->len);
                    qsb_add(sb, tmp, (size_t)n);
                    break;
                }
                case QOBJ_TENSOR: {
                    QObjTensor *t = (QObjTensor *)o;
                    qsb_adds(sb, "<tensor shape=[");
                    for (int i = 0; i < t->ndim; i++) {
                        int n = snprintf(tmp, sizeof(tmp), "%s%" PRId64, i ? "," : "", t->shape[i]);
                        qsb_add(sb, tmp, (size_t)n);
                    }
                    qsb_adds(sb, "]>");
                    break;
                }
                case QOBJ_FFI_LIB: {
                    QObjFfiLib *lib = (QObjFfiLib *)o;
                    qsb_adds(sb, "<ffi_lib ");
                    if (lib->path) qsb_add(sb, lib->path->data, (size_t)lib->path->len);
                    qsb_add(sb, ">", 1);
                    break;
                }
                case QOBJ_FFI_FN: {
                    QObjFfiFn *fn = (QObjFfiFn *)o;
                    qsb_adds(sb, "<ffi_fn ");
                    if (fn->name) qsb_add(sb, fn->name->data, (size_t)fn->name->len);
                    qsb_add(sb, ">", 1);
                    break;
                }
                default:
                    qsb_adds(sb, "<obj>");
                    break;
            }
            break;
        }
    }
}

static QObjStr *q_val_to_str(QVM *vm, QVal v, int quote_nested) {
    if (!quote_nested && Q_IS_OBJ_TYPE(v, QOBJ_STR)) return (QObjStr *)v.as.o;
    QSB sb;
    qsb_init(&sb);
    qsb_fmt_val(&sb, v, quote_nested, 0);
    QObjStr *res = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return res;
}

static QObjStr *q_val_key_repr(QVM *vm, QVal v) {
    QSB sb;
    qsb_init(&sb);
    char t[16];
    int n = snprintf(t, sizeof(t), "%u:", (unsigned)v.tag);
    qsb_add(&sb, t, (size_t)n);
    qsb_fmt_val(&sb, v, 1, 0);
    QObjStr *res = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return res;
}

static int q_type_matches(QVal v, QTypeSpec spec) {
    switch (spec.tag) {
        case QTYPE_ANY:   return 1;
        case QTYPE_INT:   return Q_IS_INT(v);
        case QTYPE_FLOAT: return Q_IS_FLOAT(v) || Q_IS_INT(v);
        case QTYPE_BOOL:  return Q_IS_BOOL(v);
        case QTYPE_STR:   return Q_IS_OBJ_TYPE(v, QOBJ_STR);
        case QTYPE_ARR:   return Q_IS_OBJ_TYPE(v, QOBJ_ARR);
        case QTYPE_TUPLE: return Q_IS_OBJ_TYPE(v, QOBJ_TUPLE);
        case QTYPE_MAP:   return Q_IS_OBJ_TYPE(v, QOBJ_MAP);
        case QTYPE_RANGE: return Q_IS_OBJ_TYPE(v, QOBJ_RANGE);
        case QTYPE_NIL:   return Q_IS_NIL(v);
        case QTYPE_BYTES: return Q_IS_OBJ_TYPE(v, QOBJ_BYTES);
        case QTYPE_FN:
            return Q_IS_OBJ_TYPE(v, QOBJ_CLOSURE) || Q_IS_OBJ_TYPE(v, QOBJ_BUILTIN) ||
                   Q_IS_OBJ_TYPE(v, QOBJ_COMPOSED) || Q_IS_OBJ_TYPE(v, QOBJ_BOUND_METHOD) ||
                   Q_IS_OBJ_TYPE(v, QOBJ_FFI_FN);
        case QTYPE_FORM:
            return Q_IS_OBJ_TYPE(v, QOBJ_INSTANCE) &&
                   spec.form_name &&
                   q_str_eq(((QObjInstance *)v.as.o)->def->name, spec.form_name);
    }
    return 1;
}
