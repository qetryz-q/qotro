/* ===== BYTECODE VM (Q'otro v1.0) ===== */

/* Frame argc array shared cleanly between VM and JIT */

static QObjUpval *q_capture_upvalue(QVM *vm, QVal *local) {
    QObjUpval *prev = NULL;
    QObjUpval *uv = vm->open_upvalues;
    while (uv && uv->location > local) {
        prev = uv;
        uv = uv->next_open;
    }
    if (uv && uv->location == local) return uv;
    QObjUpval *created = q_upval_new(vm, local);
    created->next_open = uv;
    if (prev) prev->next_open = created;
    else vm->open_upvalues = created;
    return created;
}

static void q_close_upvalues(QVM *vm, QVal *last) {
    while (vm->open_upvalues && vm->open_upvalues->location >= last) {
        QObjUpval *uv = vm->open_upvalues;
        uv->closed = *uv->location;
        uv->location = &uv->closed;
        vm->open_upvalues = uv->next_open;
        uv->next_open = NULL;
    }
}

static QVal q_bin_op(QVM *vm, int op, QVal a, QVal b) {
    switch (op) {
        case QOP_ADD:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_INT(a.as.i + b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_FLOAT(q_as_double(a) + q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) || Q_IS_OBJ_TYPE(b, QOBJ_STR)) {
                QObjStr *sa = q_val_to_str(vm, a, 0);
                q_push_root(vm, (QObj *)sa);
                QObjStr *sb = q_val_to_str(vm, b, 0);
                QObjStr *res = q_str_cat(vm, sa, sb);
                q_pop_roots(vm, 1);
                return Q_OBJ(res);
            }
            if (Q_IS_OBJ_TYPE(a, QOBJ_ARR) && Q_IS_OBJ_TYPE(b, QOBJ_ARR)) {
                QObjArr *x = (QObjArr *)a.as.o, *y = (QObjArr *)b.as.o;
                QObjArr *out = q_arr_new(vm, x->len + y->len);
                for (int64_t i = 0; i < x->len; i++) q_arr_push(vm, out, x->data[i]);
                for (int64_t i = 0; i < y->len; i++) q_arr_push(vm, out, y->data[i]);
                return Q_OBJ(out);
            }
            if (Q_IS_OBJ_TYPE(a, QOBJ_BYTES) && Q_IS_OBJ_TYPE(b, QOBJ_BYTES)) {
                QObjBytes *x = (QObjBytes *)a.as.o, *y = (QObjBytes *)b.as.o;
                QObjBytes *out = q_bytes_new(vm, x->len + y->len);
                if (x->len > 0) memcpy(out->data, x->data, (size_t)x->len);
                if (y->len > 0) memcpy(out->data + x->len, y->data, (size_t)y->len);
                return Q_OBJ(out);
            }
            q_vm_raise_str(vm, "Type error: cannot apply '+' to %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_SUB:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_INT(a.as.i - b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_FLOAT(q_as_double(a) - q_as_double(b));
            q_vm_raise_str(vm, "Type error: cannot apply '-' to %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_MUL:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_INT(a.as.i * b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_FLOAT(q_as_double(a) * q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_INT(b)) {
                QObjStr *s = (QObjStr *)a.as.o;
                int64_t n = b.as.i < 0 ? 0 : b.as.i;
                if (n > 100000) n = 100000;
                QSB sb; qsb_init(&sb);
                for (int64_t i = 0; i < n; i++) qsb_add(&sb, s->data, (size_t)s->len);
                QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len); free(sb.buf);
                return Q_OBJ(r);
            }
            q_vm_raise_str(vm, "Type error: cannot apply '*' to %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_DIV:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_INT(b.as.i == 0 ? 0 : a.as.i / b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) {
                double db = q_as_double(b);
                return Q_FLOAT(db == 0.0 ? 0.0 : q_as_double(a) / db);
            }
            q_vm_raise_str(vm, "Type error: cannot apply '/' to %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_MOD:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_INT(b.as.i == 0 ? 0 : a.as.i % b.as.i);
            q_vm_raise_str(vm, "Type error: '%%' requires integers (got %s and %s)", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_MES:
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_FLOAT((q_as_double(a) + q_as_double(b)) * 0.5);
            q_vm_raise_str(vm, "Type error: '~>' requires numbers (got %s and %s)", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_EQ:  return Q_BOOL(q_val_equal(a, b));
        case QOP_NEQ: return Q_BOOL(!q_val_equal(a, b));
        case QOP_LT:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_BOOL(a.as.i < b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_BOOL(q_as_double(a) < q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_OBJ_TYPE(b, QOBJ_STR))
                return Q_BOOL(strcmp(((QObjStr *)a.as.o)->data, ((QObjStr *)b.as.o)->data) < 0);
            q_vm_raise_str(vm, "Type error: cannot compare %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_GT:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_BOOL(a.as.i > b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_BOOL(q_as_double(a) > q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_OBJ_TYPE(b, QOBJ_STR))
                return Q_BOOL(strcmp(((QObjStr *)a.as.o)->data, ((QObjStr *)b.as.o)->data) > 0);
            q_vm_raise_str(vm, "Type error: cannot compare %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_LE:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_BOOL(a.as.i <= b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_BOOL(q_as_double(a) <= q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_OBJ_TYPE(b, QOBJ_STR))
                return Q_BOOL(strcmp(((QObjStr *)a.as.o)->data, ((QObjStr *)b.as.o)->data) <= 0);
            q_vm_raise_str(vm, "Type error: cannot compare %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        case QOP_GE:
            if (Q_IS_INT(a) && Q_IS_INT(b)) return Q_BOOL(a.as.i >= b.as.i);
            if (Q_IS_NUM(a) && Q_IS_NUM(b)) return Q_BOOL(q_as_double(a) >= q_as_double(b));
            if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_OBJ_TYPE(b, QOBJ_STR))
                return Q_BOOL(strcmp(((QObjStr *)a.as.o)->data, ((QObjStr *)b.as.o)->data) >= 0);
            q_vm_raise_str(vm, "Type error: cannot compare %s and %s", q_val_typeof(a), q_val_typeof(b));
            return Q_NIL;
        default: return Q_NIL;
    }
}

static QVal q_neg_op(QVM *vm, QVal a) {
    if (Q_IS_INT(a)) return Q_INT(-a.as.i);
    if (Q_IS_FLOAT(a)) return Q_FLOAT(-a.as.f);
    q_vm_raise_str(vm, "Type error: unary '-' requires a number (got %s)", q_val_typeof(a));
    return Q_NIL;
}

static QVal q_not_op(QVM *vm, QVal a) {
    (void)vm;
    return Q_BOOL(!q_val_truthy(a));
}

static QVal q_index_get_val(QVM *vm, QVal obj, QVal idx) {
    if (Q_IS_OBJ_TYPE(obj, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += a->len;
        if (i < 0 || i >= a->len) return Q_NIL;
        return a->data[i];
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_TUPLE)) {
        QObjTuple *t = (QObjTuple *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += t->len;
        if (i < 0 || i >= t->len) return Q_NIL;
        return t->items[i];
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_STR)) {
        QObjStr *s = (QObjStr *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += s->len;
        if (i < 0 || i >= s->len) return Q_OBJ(q_str_cstr(vm, ""));
        return Q_OBJ(q_str_new(vm, s->data + i, 1));
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += b->len;
        if (i < 0 || i >= b->len) return Q_NIL;
        return Q_INT((int64_t)b->data[i]);
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_MAP)) {
        QObjStr *k = q_val_to_str(vm, idx, 0);
        QVal out = Q_NIL;
        q_map_get((QObjMap *)obj.as.o, k, &out);
        return out;
    }
    q_vm_raise_str(vm, "Type error: cannot index value of type '%s'", q_val_typeof(obj));
    return Q_NIL;
}

static void q_index_set_val(QVM *vm, QVal obj, QVal idx, QVal val) {
    if (Q_IS_OBJ_TYPE(obj, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += a->len;
        if (i < 0 || i >= a->len) { q_vm_raise_str(vm, "Index error: array index %" PRId64 " out of bounds (len %" PRId64 ")", i, a->len); return; }
        a->data[i] = val;
        return;
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)obj.as.o;
        int64_t i = Q_IS_INT(idx) ? idx.as.i : -1;
        if (i < 0) i += b->len;
        if (i < 0 || i >= b->len) { q_vm_raise_str(vm, "Index error: bytes index %" PRId64 " out of bounds (len %" PRId64 ")", i, b->len); return; }
        int64_t v = Q_IS_INT(val) ? val.as.i : (Q_IS_FLOAT(val) ? (int64_t)val.as.f : 0);
        b->data[i] = (uint8_t)(v & 0xFF);
        return;
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_MAP)) {
        q_map_set(vm, (QObjMap *)obj.as.o, q_val_to_str(vm, idx, 0), val);
        return;
    }
    q_vm_raise_str(vm, "Type error: cannot assign index on '%s'", q_val_typeof(obj));
}

static QVal q_field_get_val(QVM *vm, QVal obj, QObjStr *fname, int bind_method) {
    if (Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE)) {
        QObjInstance *in = (QObjInstance *)obj.as.o;
        for (int i = 0; i < in->def->fcount; i++) {
            if (q_str_eq(in->def->fields[i].name, fname)) return in->fields[i];
        }
        QVal m;
        if (q_map_get(in->def->methods, fname, &m)) {
            return bind_method ? Q_OBJ(q_bound_method_new(vm, obj, m)) : m;
        }
        q_vm_raise_str(vm, "Error: form '%s' has no field or method '%s'", in->def->name->data, fname->data);
        return Q_NIL;
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_MAP)) {
        QVal out = Q_NIL;
        q_map_get((QObjMap *)obj.as.o, fname, &out);
        return out;
    }
    q_vm_raise_str(vm, "Type error: cannot access '.%s' on '%s'", fname->data, q_val_typeof(obj));
    return Q_NIL;
}

static void q_field_set_val(QVM *vm, QVal obj, QObjStr *fname, QVal val) {
    if (Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE)) {
        QObjInstance *in = (QObjInstance *)obj.as.o;
        for (int i = 0; i < in->def->fcount; i++) {
            if (q_str_eq(in->def->fields[i].name, fname)) {
                QFieldSpec *fs = &in->def->fields[i];
                if (fs->type.tag == QTYPE_FLOAT && Q_IS_INT(val)) val = Q_FLOAT((double)val.as.i);
                if (!q_type_matches(val, fs->type)) {
                    q_vm_raise_str(vm, "Type error: field '%s.%s' has incompatible type '%s'",
                                   in->def->name->data, fname->data, q_val_typeof(val));
                    return;
                }
                in->fields[i] = val;
                return;
            }
        }
        q_vm_raise_str(vm, "Error: form '%s' has no field '%s'", in->def->name->data, fname->data);
        return;
    }
    if (Q_IS_OBJ_TYPE(obj, QOBJ_MAP)) {
        q_map_set(vm, (QObjMap *)obj.as.o, fname, val);
        return;
    }
    q_vm_raise_str(vm, "Type error: cannot assign '.%s' on '%s'", fname->data, q_val_typeof(obj));
}

static QObjStr *q_build_memo_key(QVM *vm, int argc, QVal *args) {
    QSB sb; qsb_init(&sb);
    for (int i = 0; i < argc; i++) {
        if (i > 0) qsb_add(&sb, "|", 1);
        QObjStr *k = q_val_key_repr(vm, args[i]);
        qsb_add(&sb, k->data, (size_t)k->len);
    }
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return r;
}

/* Frame argc stored inside vm->frame_argc[fid] for thread safety */

static QVal q_vm_exec_frame(QVM *vm, QObjClosure *cl, QVal *base);

static QVal q_call_closure(QVM *vm, QObjClosure *cl, int argc, QVal *args) {
    QObjProto *p = cl->proto;
    if ((p->attrs & QATTR_ONCE) && cl->once_done) return cl->once_val;

    QObjStr *memo_key = NULL;
    if (p->attrs & QATTR_MEMO) {
        memo_key = q_build_memo_key(vm, argc, args);
        QVal cached;
        if (q_map_get(cl->memo_map, memo_key, &cached)) return cached;
        q_push_root(vm, (QObj *)memo_key);
    }

    int is_trace = (p->attrs & QATTR_TRACE) != 0;
    int is_pure = (p->attrs & QATTR_PURE) != 0;
    int attempts = (p->attrs & QATTR_RETRY) ? p->retry_count : 1;
    if (attempts < 1) attempts = 1;

    if (is_trace) {
        for (int i = 0; i < vm->trace_depth; i++) fputs("  ", stdout);
        printf("~> %s(", p->name ? p->name->data : "<lambda>");
        for (int i = 0; i < argc; i++) {
            if (i > 0) fputs(", ", stdout);
            QObjStr *as = q_val_to_str(vm, args[i], 1);
            fputs(as->data, stdout);
        }
        fputs(")\n", stdout);
        fflush(stdout);
        vm->trace_depth++;
    }

    QVal res = Q_NIL;
    for (int att = 0; att < attempts; att++) {
        vm->has_err = 0;
        if (vm->frame_count >= Q_MAX_FRAMES) {
            q_vm_raise_str(vm, "Runtime error: call stack overflow (max %d)", Q_MAX_FRAMES);
            break;
        }
        if (argc < p->min_arity || argc > p->arity) {
            q_vm_raise_str(vm, "Error: function '%s' expects %d..%d arg(s), got %d",
                           p->name ? p->name->data : "?", p->min_arity, p->arity, argc);
            break;
        }

        QVal *saved_sp = vm->sp;
        QVal *base = saved_sp;
        if (base + p->max_locals + 128 >= vm->stack + Q_MAX_STACK) {
            q_vm_raise_str(vm, "Runtime error: value stack overflow");
            break;
        }
        for (int i = argc; i < p->max_locals; i++) base[i] = Q_NIL;
        int type_err = 0;
        for (int i = 0; i < argc; i++) {
            QVal v = args[i];
            if (p->param_types) {
                if (p->param_types[i].tag == QTYPE_FLOAT && Q_IS_INT(v)) v = Q_FLOAT((double)v.as.i);
                if (!q_type_matches(v, p->param_types[i])) {
                    q_vm_raise_str(vm, "Type error: arg %d of '%s' got '%s'",
                                   i + 1, p->name ? p->name->data : "?", q_val_typeof(v));
                    type_err = 1;
                    break;
                }
            }
            base[i] = v;
        }
        if (type_err) break;

        vm->sp = base + p->max_locals;
        int fid = vm->frame_count++;
        vm->frames[fid].closure = cl;
        vm->frames[fid].ip = p->code;
        vm->frames[fid].locals = base;
        vm->frames[fid].is_jit = 0;
        vm->frame_argc[fid] = argc;
        if (is_pure) vm->pure_depth++;

        uint64_t prof_t0 = 0;
        if (vm->profile_mode) {
            vm->prof_child_ns[fid] = 0;
            prof_t0 = q_raw_time_ns();
        }
        p->jit_calls++;

        QVal out = Q_NIL;
#if defined(__aarch64__) || defined(__x86_64__) || defined(_M_X64)
        if (vm->use_jit && !p->jit_failed && (vm->jit_eager || p->jit_code != NULL || p->has_loop || p->jit_calls >= 2)) {
            vm->frames[fid].is_jit = 1;
            if (!q_jit_exec_closure(vm, cl, base, &out)) {
                vm->frames[fid].is_jit = 0;
                out = q_vm_exec_frame(vm, cl, base);
            }
        } else {
            out = q_vm_exec_frame(vm, cl, base);
        }
#else
        out = q_vm_exec_frame(vm, cl, base);
#endif

        if (vm->profile_mode) {
            uint64_t dt_ns = q_raw_time_ns() - prof_t0;
            uint64_t child_ns = vm->prof_child_ns[fid];
            p->prof_calls++;
            p->prof_total_ns += dt_ns;
            p->prof_self_ns += (dt_ns > child_ns) ? (dt_ns - child_ns) : 0;
            if (fid > 0) vm->prof_child_ns[fid - 1] += dt_ns;
        }

        if (is_pure) vm->pure_depth--;
        q_close_upvalues(vm, base);
        /* Clean any try handlers belonging to this frame */
        while (vm->try_sp > 0 && vm->try_stack[vm->try_sp - 1].frame_id >= fid) vm->try_sp--;
        vm->frame_count = fid;
        vm->sp = saved_sp;
        res = out;
        if (!vm->has_err) break;
    }

    if (is_trace) {
        vm->trace_depth--;
        for (int i = 0; i < vm->trace_depth; i++) fputs("  ", stdout);
        if (vm->has_err) {
            QObjStr *es = q_val_to_str(vm, vm->err_val, 1);
            printf("<= %s FAULT: %s\n", p->name ? p->name->data : "<lambda>", es->data);
        } else {
            QObjStr *rs = q_val_to_str(vm, res, 1);
            printf("<= %s => %s\n", p->name ? p->name->data : "<lambda>", rs->data);
        }
        fflush(stdout);
    }

    if (!vm->has_err) {
        if (p->has_ret_type) {
            if (p->ret_type.tag == QTYPE_FLOAT && Q_IS_INT(res)) res = Q_FLOAT((double)res.as.i);
            if (!q_type_matches(res, p->ret_type)) {
                q_vm_raise_str(vm, "Type error: return value of '%s' got '%s'",
                               p->name ? p->name->data : "?", q_val_typeof(res));
            }
        }
        if (!vm->has_err && (p->attrs & QATTR_MEMO) && memo_key) {
            q_map_set(vm, cl->memo_map, memo_key, res);
        }
        if (!vm->has_err && (p->attrs & QATTR_ONCE)) {
            cl->once_done = 1;
            cl->once_val = res;
        }
    }
    if (memo_key) q_pop_roots(vm, 1);
    return res;
}

static QVal q_call_val(QVM *vm, QVal callee, int argc, QVal *args) {
    if (!Q_IS_OBJ(callee)) {
        q_vm_raise_str(vm, "Type error: value of type '%s' is not callable", q_val_typeof(callee));
        return Q_NIL;
    }
    QObj *o = callee.as.o;
    switch (o->type) {
        case QOBJ_CLOSURE:
            return q_call_closure(vm, (QObjClosure *)o, argc, args);
        case QOBJ_BUILTIN: {
            QObjBuiltin *bi = (QObjBuiltin *)o;
            if (!bi->is_pure && !q_check_pure(vm, bi->name->data)) return Q_NIL;
            return bi->fn(vm, argc, args);
        }
        case QOBJ_FFI_FN:
            return q_ffi_call_fn(vm, (QObjFfiFn *)o, argc, args);
        case QOBJ_COMPOSED: {
            QObjComposed *c = (QObjComposed *)o;
            QVal mid = q_call_val(vm, c->first, argc, args);
            if (vm->has_err) return Q_NIL;
            return q_call_val(vm, c->second, 1, &mid);
        }
        case QOBJ_BOUND_METHOD: {
            QObjBoundMethod *bm = (QObjBoundMethod *)o;
            QVal stack_args[16];
            QVal *all = (argc + 1 <= 16) ? stack_args : (QVal *)malloc((size_t)(argc + 1) * sizeof(QVal));
            all[0] = bm->receiver;
            for (int i = 0; i < argc; i++) all[i + 1] = args[i];
            QVal r = q_call_val(vm, bm->method, argc + 1, all);
            if (all != stack_args) free(all);
            return r;
        }
        case QOBJ_FORM_DEF: {
            QObjFormDef *fd = (QObjFormDef *)o;
            if (argc > fd->fcount) {
                q_vm_raise_str(vm, "Error: form '%s' expects at most %d field(s), got %d",
                               fd->name->data, fd->fcount, argc);
                return Q_NIL;
            }
            QObjInstance *in = q_instance_new(vm, fd);
            for (int i = 0; i < fd->fcount; i++) {
                QVal v;
                if (i < argc) {
                    v = args[i];
                } else if (fd->fields[i].has_default) {
                    v = fd->fields[i].default_val;
                } else {
                    q_vm_raise_str(vm, "Error: form '%s' missing required field '%s'",
                                   fd->name->data, fd->fields[i].name->data);
                    return Q_NIL;
                }
                if (fd->fields[i].type.tag == QTYPE_FLOAT && Q_IS_INT(v)) v = Q_FLOAT((double)v.as.i);
                if (!q_type_matches(v, fd->fields[i].type)) {
                    q_vm_raise_str(vm, "Type error: field '%s.%s' got '%s'",
                                   fd->name->data, fd->fields[i].name->data, q_val_typeof(v));
                    return Q_NIL;
                }
                in->fields[i] = v;
            }
            return Q_OBJ(in);
        }
        default:
            q_vm_raise_str(vm, "Type error: value of type '%s' is not callable", q_val_typeof(callee));
            return Q_NIL;
    }
}

/* Iterator state stored in a QObjTuple(3): [0]=source, [1]=cursor(int), [2]=aux(keys_arr for map or nil) */
static void q_iter_init_slot(QVM *vm, QVal *slot, QVal iterable) {
    QObjTuple *st = q_tuple_new(vm, 3);
    st->items[0] = iterable;
    st->items[1] = Q_INT(0);
    st->items[2] = Q_NIL;
    if (Q_IS_OBJ_TYPE(iterable, QOBJ_MAP)) {
        QObjMap *m = (QObjMap *)iterable.as.o;
        QObjArr *keys = q_arr_new(vm, m->len);
        q_push_root(vm, (QObj *)st);
        for (int64_t i = 0; i < m->cap; i++)
            if (m->entries[i].used && !m->entries[i].tomb) q_arr_push(vm, keys, Q_OBJ(m->entries[i].key));
        q_pop_roots(vm, 1);
        st->items[2] = Q_OBJ(keys);
    } else if (!Q_IS_OBJ(iterable) ||
               (iterable.as.o->type != QOBJ_ARR && iterable.as.o->type != QOBJ_TUPLE &&
                iterable.as.o->type != QOBJ_RANGE && iterable.as.o->type != QOBJ_STR &&
                iterable.as.o->type != QOBJ_BYTES)) {
        q_vm_raise_str(vm, "Type error: cannot iterate over '%s'", q_val_typeof(iterable));
        return;
    }
    *slot = Q_OBJ(st);
}

static int q_iter_next_slot(QVM *vm, QVal *iter_slot, QVal *idx_slot, QVal *val_slot) {
    QObjTuple *st = (QObjTuple *)iter_slot->as.o;
    QVal src = st->items[0];
    int64_t pos = st->items[1].as.i;
    if (Q_IS_OBJ_TYPE(src, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)src.as.o;
        if (pos >= a->len) return 0;
        *idx_slot = Q_INT(pos);
        *val_slot = a->data[pos];
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    if (Q_IS_OBJ_TYPE(src, QOBJ_TUPLE)) {
        QObjTuple *t = (QObjTuple *)src.as.o;
        if (pos >= t->len) return 0;
        *idx_slot = Q_INT(pos);
        *val_slot = t->items[pos];
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    if (Q_IS_OBJ_TYPE(src, QOBJ_RANGE)) {
        QObjRange *r = (QObjRange *)src.as.o;
        int64_t cur = r->start + pos;
        int64_t lim = r->inclusive ? r->end + 1 : r->end;
        if (cur >= lim) return 0;
        *idx_slot = Q_INT(pos);
        *val_slot = Q_INT(cur);
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    if (Q_IS_OBJ_TYPE(src, QOBJ_STR)) {
        QObjStr *s = (QObjStr *)src.as.o;
        if (pos >= s->len) return 0;
        *idx_slot = Q_INT(pos);
        *val_slot = Q_OBJ(q_str_new(vm, s->data + pos, 1));
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    if (Q_IS_OBJ_TYPE(src, QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)src.as.o;
        if (pos >= b->len) return 0;
        *idx_slot = Q_INT(pos);
        *val_slot = Q_INT((int64_t)b->data[pos]);
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    if (Q_IS_OBJ_TYPE(src, QOBJ_MAP)) {
        QObjArr *keys = (QObjArr *)st->items[2].as.o;
        if (pos >= keys->len) return 0;
        QObjStr *k = (QObjStr *)keys->data[pos].as.o;
        QVal v = Q_NIL;
        q_map_get((QObjMap *)src.as.o, k, &v);
        *idx_slot = Q_OBJ(k);
        *val_slot = v;
        st->items[1] = Q_INT(pos + 1);
        return 1;
    }
    return 0;
}

static void q_ensure_global_ics(QObjProto *p) {
    if (!p->global_ics && p->code_len > 0) {
        p->global_ics = (QGlobalIC *)calloc((size_t)p->code_len, sizeof(QGlobalIC));
    }
}

static void q_ensure_field_ics(QObjProto *p) {
    if (!p->field_ics && p->code_len > 0) {
        p->field_ics = (QFieldIC *)calloc((size_t)p->code_len, sizeof(QFieldIC));
    }
}

static QVal q_get_global_ic(QVM *vm, QObjProto *p, int pc, int name_idx) {
    QObjStr *nm = (QObjStr *)p->consts[name_idx].as.o;
    int64_t slot = q_map_find_bucket(vm->globals, nm, NULL);
    if (slot < 0) {
        q_vm_raise_str(vm, "Error: undefined variable '%s' (wrap text in quotes \"%s\")", nm->data, nm->data);
        return Q_NIL;
    }
    int64_t ei = vm->globals->buckets[slot];
    q_ensure_global_ics(p);
    if (p->global_ics && pc >= 0 && pc < p->code_len) {
        p->global_ics[pc].entry_idx = ei;
        p->global_ics[pc].version = vm->globals->version;
    }
    return vm->globals->entries[ei].val;
}

static QVal q_field_get_ic(QVM *vm, QObjProto *p, int pc, int name_idx, QVal obj, int bind_method) {
    QObjStr *fn = (QObjStr *)p->consts[name_idx].as.o;
    if (Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE)) {
        QObjInstance *in = (QObjInstance *)obj.as.o;
        for (int i = 0; i < in->def->fcount; i++) {
            if (q_str_eq(in->def->fields[i].name, fn)) {
                q_ensure_field_ics(p);
                if (p->field_ics && pc >= 0 && pc < p->code_len) {
                    p->field_ics[pc].def = in->def;
                    p->field_ics[pc].slot = i;
                    p->field_ics[pc].type_tag = (uint8_t)in->def->fields[i].type.tag;
                }
                return in->fields[i];
            }
        }
    }
    return q_field_get_val(vm, obj, fn, bind_method);
}

static void q_field_set_ic(QVM *vm, QObjProto *p, int pc, int name_idx, QVal obj, QVal val) {
    QObjStr *fn = (QObjStr *)p->consts[name_idx].as.o;
    if (Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE)) {
        QObjInstance *in = (QObjInstance *)obj.as.o;
        for (int i = 0; i < in->def->fcount; i++) {
            if (q_str_eq(in->def->fields[i].name, fn)) {
                QFieldSpec *fs = &in->def->fields[i];
                if (fs->type.tag == QTYPE_FLOAT && Q_IS_INT(val)) val = Q_FLOAT((double)val.as.i);
                if (!q_type_matches(val, fs->type)) {
                    q_vm_raise_str(vm, "Type error: field '%s.%s' has incompatible type '%s'",
                                   in->def->name->data, fn->data, q_val_typeof(val));
                    return;
                }
                in->fields[i] = val;
                q_ensure_field_ics(p);
                if (p->field_ics && pc >= 0 && pc < p->code_len) {
                    p->field_ics[pc].def = in->def;
                    p->field_ics[pc].slot = i;
                    p->field_ics[pc].type_tag = (uint8_t)fs->type.tag;
                }
                return;
            }
        }
    }
    q_field_set_val(vm, obj, fn, val);
}

static void q_x64_check_ret_type(QVM *vm, QObjProto *p, QVal *out_res) {
    if (!p->has_ret_type) return;
    QVal res = *out_res;
    if (p->ret_type.tag == QTYPE_FLOAT && Q_IS_INT(res)) {
        *out_res = Q_FLOAT((double)res.as.i);
        return;
    }
    if (!q_type_matches(res, p->ret_type)) {
        q_vm_raise_str(vm, "Type error: return value of '%s' got '%s'",
                       p->name ? p->name->data : "?", q_val_typeof(res));
    }
}

static void q_exec_complex_op(QVM *vm, QObjClosure *cl, int op, int32_t a1, int32_t a2, int32_t a3, int32_t a4) {
    QObjProto *p = cl->proto;
    int fid = vm->frame_count - 1;
    QVal *locals = vm->frames[fid].locals;
    switch (op) {
        case QOP_GET_GLOBAL: {
            QObjStr *nm = (QObjStr *)p->consts[a1].as.o;
            QVal v;
            if (!q_map_get(vm->globals, nm, &v)) {
                q_vm_raise_str(vm, "Error: undefined variable '%s' (wrap text in quotes \"%s\")", nm->data, nm->data);
                return;
            }
            *vm->sp++ = v;
            break;
        }
        case QOP_SET_GLOBAL: {
            QObjStr *nm = (QObjStr *)p->consts[a1].as.o;
            if (vm->pure_depth > 0) {
                q_vm_raise_str(vm, "Purity violation: cannot mutate global '%s' inside <pure>", nm->data);
                return;
            }
            if (q_map_has(vm->global_consts, nm)) {
                q_vm_raise_str(vm, "Error: cannot reassign constant '%s'", nm->data);
                return;
            }
            if (!q_map_has(vm->globals, nm)) {
                q_vm_raise_str(vm, "Error: variable '%s' is not declared (use ':=' to declare)", nm->data);
                return;
            }
            q_map_set(vm, vm->globals, nm, *--vm->sp);
            break;
        }
        case QOP_DEF_GLOBAL: {
            QObjStr *nm = (QObjStr *)p->consts[a1].as.o;
            q_map_set(vm, vm->globals, nm, *--vm->sp);
            break;
        }
        case QOP_DEF_GLOBAL_CONST: {
            QObjStr *nm = (QObjStr *)p->consts[a1].as.o;
            q_map_set(vm, vm->globals, nm, *--vm->sp);
            q_map_set(vm, vm->global_consts, nm, Q_BOOL(1));
            break;
        }
        case QOP_GET_UPVAL:
            *vm->sp++ = *cl->upvalues[a1]->location;
            break;
        case QOP_SET_UPVAL:
            if (vm->pure_depth > 0) {
                q_vm_raise_str(vm, "Purity violation: cannot mutate outer variable inside <pure>");
                return;
            }
            *cl->upvalues[a1]->location = *--vm->sp;
            break;
        case QOP_GET_STATE:
            *vm->sp++ = cl->state_vals[a1];
            break;
        case QOP_SET_STATE:
            cl->state_vals[a1] = *--vm->sp;
            break;
        case QOP_CLOSE_UPVAL:
            q_close_upvalues(vm, &locals[a1]);
            break;
        case QOP_CALL: {
            int argc = a1;
            QVal *call_base = vm->sp - argc - 1;
            QVal callee = call_base[0];
            QVal *call_args = call_base + 1;
            QVal r = q_call_val(vm, callee, argc, call_args);
            vm->sp = call_base;
            if (!vm->has_err) *vm->sp++ = r;
            break;
        }
        case QOP_CALL_METHOD: {
            QObjStr *mname = (QObjStr *)p->consts[a1].as.o;
            int argc = a2;
            QVal *call_base = vm->sp - argc - 1;
            QVal obj = call_base[0];
            QVal *call_args = call_base + 1;
            if (Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE)) {
                QObjInstance *in = (QObjInstance *)obj.as.o;
                QVal m;
                if (q_map_get(in->def->methods, mname, &m)) {
                    QVal sbuf[16];
                    QVal *all = (argc + 1 <= 16) ? sbuf : (QVal *)malloc((size_t)(argc + 1) * sizeof(QVal));
                    all[0] = obj;
                    for (int i = 0; i < argc; i++) all[i + 1] = call_args[i];
                    QVal r = q_call_val(vm, m, argc + 1, all);
                    if (all != sbuf) free(all);
                    vm->sp = call_base;
                    if (!vm->has_err) *vm->sp++ = r;
                    break;
                }
            }
            QVal field = q_field_get_val(vm, obj, mname, 0);
            if (!vm->has_err) {
                QVal r = q_call_val(vm, field, argc, call_args);
                vm->sp = call_base;
                if (!vm->has_err) *vm->sp++ = r;
            } else {
                vm->sp = call_base;
            }
            break;
        }
        case QOP_COMPOSE: {
            QVal g = *--vm->sp, f = *--vm->sp;
            *vm->sp++ = Q_OBJ(q_composed_new(vm, f, g));
            break;
        }
        case QOP_BUILD_ARR: {
            int cnt = a1;
            QObjArr *a = q_arr_new(vm, cnt);
            QVal *src = vm->sp - cnt;
            for (int i = 0; i < cnt; i++) q_arr_push(vm, a, src[i]);
            vm->sp -= cnt;
            *vm->sp++ = Q_OBJ(a);
            break;
        }
        case QOP_BUILD_TUPLE: {
            int cnt = a1;
            QObjTuple *t = q_tuple_new(vm, cnt);
            QVal *src = vm->sp - cnt;
            for (int i = 0; i < cnt; i++) t->items[i] = src[i];
            vm->sp -= cnt;
            *vm->sp++ = Q_OBJ(t);
            break;
        }
        case QOP_BUILD_MAP: {
            int pairs = a1;
            QObjMap *m = q_map_new(vm);
            q_push_root(vm, (QObj *)m);
            QVal *src = vm->sp - pairs * 2;
            for (int i = 0; i < pairs; i++) {
                QObjStr *k = q_val_to_str(vm, src[i * 2], 0);
                q_map_set(vm, m, k, src[i * 2 + 1]);
            }
            q_pop_roots(vm, 1);
            vm->sp -= pairs * 2;
            *vm->sp++ = Q_OBJ(m);
            break;
        }
        case QOP_BUILD_RANGE: {
            QVal ev = *--vm->sp, sv = *--vm->sp;
            if (!Q_IS_NUM(sv) || !Q_IS_NUM(ev)) {
                q_vm_raise_str(vm, "Type error: range bounds must be integers");
                return;
            }
            int64_t s = Q_IS_INT(sv) ? sv.as.i : (int64_t)sv.as.f;
            int64_t e = Q_IS_INT(ev) ? ev.as.i : (int64_t)ev.as.f;
            *vm->sp++ = Q_OBJ(q_range_new(vm, s, e, a1));
            break;
        }
        case QOP_INDEX_GET: {
            QVal idx = *--vm->sp, obj = *--vm->sp;
            QVal r = q_index_get_val(vm, obj, idx);
            if (!vm->has_err) *vm->sp++ = r;
            break;
        }
        case QOP_INDEX_SET: {
            QVal val = *--vm->sp, idx = *--vm->sp, obj = *--vm->sp;
            q_index_set_val(vm, obj, idx, val);
            break;
        }
        case QOP_FIELD_GET: {
            QObjStr *fn = (QObjStr *)p->consts[a1].as.o;
            QVal obj = *--vm->sp;
            QVal r = q_field_get_val(vm, obj, fn, 0);
            if (!vm->has_err) *vm->sp++ = r;
            break;
        }
        case QOP_GET_METHOD: {
            QObjStr *fn = (QObjStr *)p->consts[a1].as.o;
            QVal obj = *--vm->sp;
            QVal r = q_field_get_val(vm, obj, fn, 1);
            if (!vm->has_err) *vm->sp++ = r;
            break;
        }
        case QOP_FIELD_SET: {
            QObjStr *fn = (QObjStr *)p->consts[a1].as.o;
            QVal val = *--vm->sp, obj = *--vm->sp;
            q_field_set_val(vm, obj, fn, val);
            break;
        }
        case QOP_CLOSURE: {
            QObjProto *cp = p->children[a1];
            int scnt = a2;
            QObjClosure *nc = q_closure_new(vm, cp);
            for (int i = scnt - 1; i >= 0; i--) nc->state_vals[i] = *--vm->sp;
            for (int i = 0; i < cp->upval_count; i++) {
                if (cp->upvals[i].is_local)
                    nc->upvalues[i] = q_capture_upvalue(vm, &locals[cp->upvals[i].index]);
                else
                    nc->upvalues[i] = cl->upvalues[cp->upvals[i].index];
            }
            *vm->sp++ = Q_OBJ(nc);
            break;
        }
        case QOP_DEF_FORM: {
            QObjFormDef *fd = (QObjFormDef *)p->consts[a1].as.o;
            int def_cnt = 0;
            for (int i = 0; i < fd->fcount; i++) if (fd->fields[i].has_default) def_cnt++;
            QVal *defs = vm->sp - def_cnt;
            int di = 0;
            for (int i = 0; i < fd->fcount; i++) {
                if (fd->fields[i].has_default) fd->fields[i].default_val = defs[di++];
            }
            vm->sp -= def_cnt;
            q_map_set(vm, vm->forms, fd->name, Q_OBJ(fd));
            q_map_set(vm, vm->globals, fd->name->data ? fd->name : q_str_cstr(vm, ""), Q_OBJ(fd));
            break;
        }
        case QOP_SET_FORM_METHOD: {
            QObjStr *mname = (QObjStr *)(--vm->sp)->as.o;
            QObjStr *fname = (QObjStr *)(--vm->sp)->as.o;
            QVal clv = *--vm->sp;
            QVal fdv;
            if (!q_map_get(vm->forms, fname, &fdv) || !Q_IS_OBJ_TYPE(fdv, QOBJ_FORM_DEF)) {
                q_vm_raise_str(vm, "Error: unknown form '%s' for method '%s'", fname->data, mname->data);
                return;
            }
            q_map_set(vm, ((QObjFormDef *)fdv.as.o)->methods, mname, clv);
            break;
        }
        case QOP_ITER_INIT: {
            QVal it = *--vm->sp;
            q_iter_init_slot(vm, &locals[a1], it);
            break;
        }
        case QOP_ITER_NEXT: {
            int ok = q_iter_next_slot(vm, &locals[a1], &locals[a2], &locals[a3]);
            *vm->sp++ = Q_BOOL(ok);
            (void)a4;
            break;
        }
        case QOP_EMIT: {
            int acnt = a1;
            QVal *attrs = vm->sp - acnt * 2;
            QVal val = attrs[-1];
            vm->sp = attrs - 1;
            q_emit_val(vm, val, acnt, attrs);
            break;
        }
        case QOP_RECV: {
            int acnt = a1;
            QVal *attrs = vm->sp - acnt * 2;
            vm->sp = attrs;
            QVal r = q_recv_val(vm, acnt, attrs);
            if (!vm->has_err) *vm->sp++ = r;
            break;
        }
        case QOP_MATCH_CHECK_TUPLE: {
            QVal s = *--vm->sp;
            int ok = 0;
            if (Q_IS_OBJ_TYPE(s, QOBJ_TUPLE) && ((QObjTuple *)s.as.o)->len == a1) ok = 1;
            else if (Q_IS_OBJ_TYPE(s, QOBJ_ARR) && ((QObjArr *)s.as.o)->len == a1) ok = 1;
            *vm->sp++ = Q_BOOL(ok);
            break;
        }
        case QOP_MATCH_RANGE: {
            QVal rv = *--vm->sp, sv = *--vm->sp;
            int ok = 0;
            if (Q_IS_OBJ_TYPE(rv, QOBJ_RANGE) && Q_IS_NUM(sv)) {
                QObjRange *r = (QObjRange *)rv.as.o;
                double x = q_as_double(sv);
                ok = r->inclusive ? (x >= (double)r->start && x <= (double)r->end)
                                  : (x >= (double)r->start && x < (double)r->end);
            }
            *vm->sp++ = Q_BOOL(ok);
            break;
        }
        case QOP_CHECK_DEFAULT: {
            int provided = vm->frame_argc[fid];
            *vm->sp++ = Q_BOOL(provided > a1);
            break;
        }
        case QOP_RANGE_BOUNDS: {
            QVal ev = vm->sp[-1], sv = vm->sp[-2];
            if (!Q_IS_NUM(sv) || !Q_IS_NUM(ev)) {
                q_vm_raise_str(vm, "Type error: range bounds must be integers");
                return;
            }
            vm->sp[-2] = Q_INT(Q_IS_INT(sv) ? sv.as.i : (int64_t)sv.as.f);
            vm->sp[-1] = Q_INT(Q_IS_INT(ev) ? ev.as.i : (int64_t)ev.as.f);
            break;
        }
        case QOP_THROW: {
            QVal err = *--vm->sp;
            q_vm_raise(vm, err);
            break;
        }
        default:
            break;
    }
}

static void q_vm_exec_op(QVM *vm, QObjClosure *cl, int op, int32_t a1, int32_t a2, int32_t a3, int32_t a4) {
    q_exec_complex_op(vm, cl, op, a1, a2, a3, a4);
}

static QVal q_vm_exec_frame(QVM *vm, QObjClosure *cl, QVal *locals) {
    static const void *dispatch[] = {
        &&L_CONST, &&L_NIL, &&L_TRUE, &&L_FALSE, &&L_LOAD, &&L_STORE, &&L_STORE_KEEP,
        &&L_GET_GLOBAL, &&L_SET_GLOBAL, &&L_DEF_GLOBAL, &&L_DEF_GLOBAL_CONST,
        &&L_GET_UPVAL, &&L_SET_UPVAL, &&L_GET_STATE, &&L_SET_STATE, &&L_CLOSE_UPVAL,
        &&L_ADD, &&L_SUB, &&L_MUL, &&L_DIV, &&L_MOD, &&L_MES,
        &&L_EQ, &&L_NEQ, &&L_LT, &&L_GT, &&L_LE, &&L_GE,
        &&L_NEG, &&L_NOT,
        &&L_JMP, &&L_JZ, &&L_JNZ, &&L_JZ_KEEP, &&L_JNZ_KEEP,
        &&L_CALL, &&L_RET, &&L_COMPOSE,
        &&L_BUILD_ARR, &&L_BUILD_TUPLE, &&L_BUILD_MAP, &&L_BUILD_RANGE,
        &&L_INDEX_GET, &&L_INDEX_SET, &&L_FIELD_GET, &&L_FIELD_SET, &&L_GET_METHOD, &&L_CALL_METHOD,
        &&L_CLOSURE, &&L_DEF_FORM, &&L_SET_FORM_METHOD,
        &&L_ITER_INIT, &&L_ITER_NEXT,
        &&L_EMIT, &&L_RECV,
        &&L_TRY, &&L_ENDTRY, &&L_THROW,
        &&L_DUP, &&L_POP, &&L_MATCH_CHECK_TUPLE, &&L_MATCH_RANGE, &&L_CHECK_DEFAULT,
        &&L_SAFEPOINT, &&L_RANGE_BOUNDS, &&L_HALT
    };
    QObjProto *p = cl->proto;
    int32_t *code = p->code;
    QVal *consts = p->consts;
    int fid = vm->frame_count - 1;
    int32_t *ip = code;

    #define CHECK_ERR() do { if (vm->has_err) goto L_UNWIND; } while (0)
    #define DISPATCH()  do { goto *dispatch[*ip++]; } while (0)

    DISPATCH();

L_CONST: *vm->sp++ = consts[*ip++]; DISPATCH();
L_NIL:   *vm->sp++ = Q_NIL; DISPATCH();
L_TRUE:  *vm->sp++ = Q_BOOL(1); DISPATCH();
L_FALSE: *vm->sp++ = Q_BOOL(0); DISPATCH();
L_LOAD:  *vm->sp++ = locals[*ip++]; DISPATCH();
L_STORE: locals[*ip++] = *--vm->sp; DISPATCH();
L_STORE_KEEP: locals[*ip++] = vm->sp[-1]; DISPATCH();

L_GET_GLOBAL: {
    int32_t pc_g = (int32_t)(ip - code) - 1;
    int32_t k = *ip++;
    if (p->global_ics && p->global_ics[pc_g].version != 0 && p->global_ics[pc_g].version == vm->globals->version) {
        *vm->sp++ = vm->globals->entries[p->global_ics[pc_g].entry_idx].val;
    } else {
        QVal gv = q_get_global_ic(vm, p, pc_g, k);
        CHECK_ERR();
        *vm->sp++ = gv;
    }
    DISPATCH();
}
L_SET_GLOBAL: q_exec_complex_op(vm, cl, QOP_SET_GLOBAL, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_DEF_GLOBAL: q_exec_complex_op(vm, cl, QOP_DEF_GLOBAL, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_DEF_GLOBAL_CONST: q_exec_complex_op(vm, cl, QOP_DEF_GLOBAL_CONST, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_GET_UPVAL: q_exec_complex_op(vm, cl, QOP_GET_UPVAL, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_SET_UPVAL: q_exec_complex_op(vm, cl, QOP_SET_UPVAL, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_GET_STATE: q_exec_complex_op(vm, cl, QOP_GET_STATE, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_SET_STATE: q_exec_complex_op(vm, cl, QOP_SET_STATE, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_CLOSE_UPVAL: q_close_upvalues(vm, &locals[*ip++]); DISPATCH();

L_ADD: { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1].as.i = a.as.i + b.as.i; else { vm->sp[-1] = q_bin_op(vm, QOP_ADD, a, b); CHECK_ERR(); } DISPATCH(); }
L_SUB: { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1].as.i = a.as.i - b.as.i; else { vm->sp[-1] = q_bin_op(vm, QOP_SUB, a, b); CHECK_ERR(); } DISPATCH(); }
L_MUL: { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1].as.i = a.as.i * b.as.i; else { vm->sp[-1] = q_bin_op(vm, QOP_MUL, a, b); CHECK_ERR(); } DISPATCH(); }
L_DIV: { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1].as.i = b.as.i ? a.as.i / b.as.i : 0; else { vm->sp[-1] = q_bin_op(vm, QOP_DIV, a, b); CHECK_ERR(); } DISPATCH(); }
L_MOD: { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1].as.i = b.as.i ? a.as.i % b.as.i : 0; else { vm->sp[-1] = q_bin_op(vm, QOP_MOD, a, b); CHECK_ERR(); } DISPATCH(); }
L_MES: { QVal b = *--vm->sp, a = vm->sp[-1]; vm->sp[-1] = q_bin_op(vm, QOP_MES, a, b); CHECK_ERR(); DISPATCH(); }
L_EQ:  { QVal b = *--vm->sp, a = vm->sp[-1]; vm->sp[-1] = Q_BOOL(q_val_equal(a, b)); DISPATCH(); }
L_NEQ: { QVal b = *--vm->sp, a = vm->sp[-1]; vm->sp[-1] = Q_BOOL(!q_val_equal(a, b)); DISPATCH(); }
L_LT:  { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1] = Q_BOOL(a.as.i < b.as.i); else { vm->sp[-1] = q_bin_op(vm, QOP_LT, a, b); CHECK_ERR(); } DISPATCH(); }
L_GT:  { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1] = Q_BOOL(a.as.i > b.as.i); else { vm->sp[-1] = q_bin_op(vm, QOP_GT, a, b); CHECK_ERR(); } DISPATCH(); }
L_LE:  { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1] = Q_BOOL(a.as.i <= b.as.i); else { vm->sp[-1] = q_bin_op(vm, QOP_LE, a, b); CHECK_ERR(); } DISPATCH(); }
L_GE:  { QVal b = *--vm->sp, a = vm->sp[-1]; if (Q_IS_INT(a) && Q_IS_INT(b)) vm->sp[-1] = Q_BOOL(a.as.i >= b.as.i); else { vm->sp[-1] = q_bin_op(vm, QOP_GE, a, b); CHECK_ERR(); } DISPATCH(); }
L_NEG: { QVal a = vm->sp[-1]; vm->sp[-1] = q_neg_op(vm, a); CHECK_ERR(); DISPATCH(); }
L_NOT: { vm->sp[-1] = Q_BOOL(!q_val_truthy(vm->sp[-1])); DISPATCH(); }

L_JMP: ip = code + *ip; DISPATCH();
L_JZ:  { int32_t t = *ip++; if (!q_val_truthy(*--vm->sp)) ip = code + t; DISPATCH(); }
L_JNZ: { int32_t t = *ip++; if (q_val_truthy(*--vm->sp)) ip = code + t; DISPATCH(); }
L_JZ_KEEP:  { int32_t t = *ip++; if (!q_val_truthy(vm->sp[-1])) ip = code + t; DISPATCH(); }
L_JNZ_KEEP: { int32_t t = *ip++; if (q_val_truthy(vm->sp[-1])) ip = code + t; DISPATCH(); }

L_CALL: {
    int32_t argc = *ip++;
    int32_t off = (int32_t)(ip - code) - 2;
    if (p->locs && off >= 0 && off < p->code_len) {
        vm->cur_line = p->locs[off].line; vm->cur_col = p->locs[off].col; vm->cur_file_id = p->locs[off].file_id;
    }
    q_exec_complex_op(vm, cl, QOP_CALL, argc, 0, 0, 0);
    CHECK_ERR();
    DISPATCH();
}
L_RET: return *--vm->sp;
L_COMPOSE: q_exec_complex_op(vm, cl, QOP_COMPOSE, 0, 0, 0, 0); DISPATCH();
L_BUILD_ARR: q_exec_complex_op(vm, cl, QOP_BUILD_ARR, *ip++, 0, 0, 0); DISPATCH();
L_BUILD_TUPLE: q_exec_complex_op(vm, cl, QOP_BUILD_TUPLE, *ip++, 0, 0, 0); DISPATCH();
L_BUILD_MAP: q_exec_complex_op(vm, cl, QOP_BUILD_MAP, *ip++, 0, 0, 0); DISPATCH();
L_BUILD_RANGE: q_exec_complex_op(vm, cl, QOP_BUILD_RANGE, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_INDEX_GET: q_exec_complex_op(vm, cl, QOP_INDEX_GET, 0, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_INDEX_SET: q_exec_complex_op(vm, cl, QOP_INDEX_SET, 0, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_FIELD_GET: {
    int32_t pc_f = (int32_t)(ip - code) - 1;
    int32_t k = *ip++;
    QVal obj = *--vm->sp;
    if (p->field_ics && p->field_ics[pc_f].def != NULL &&
        Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE) &&
        ((QObjInstance *)obj.as.o)->def == p->field_ics[pc_f].def) {
        *vm->sp++ = ((QObjInstance *)obj.as.o)->fields[p->field_ics[pc_f].slot];
    } else {
        QVal rv = q_field_get_ic(vm, p, pc_f, k, obj, 0);
        CHECK_ERR();
        *vm->sp++ = rv;
    }
    DISPATCH();
}
L_FIELD_SET: {
    int32_t pc_f = (int32_t)(ip - code) - 1;
    int32_t k = *ip++;
    QVal val = *--vm->sp, obj = *--vm->sp;
    if (p->field_ics && p->field_ics[pc_f].def != NULL &&
        Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE) &&
        ((QObjInstance *)obj.as.o)->def == p->field_ics[pc_f].def &&
        (p->field_ics[pc_f].type_tag == QTYPE_ANY ||
         (p->field_ics[pc_f].type_tag == QTYPE_INT && Q_IS_INT(val)) ||
         (p->field_ics[pc_f].type_tag == QTYPE_FLOAT && Q_IS_FLOAT(val)) ||
         (p->field_ics[pc_f].type_tag == QTYPE_BOOL && Q_IS_BOOL(val)))) {
        ((QObjInstance *)obj.as.o)->fields[p->field_ics[pc_f].slot] = val;
    } else {
        q_field_set_ic(vm, p, pc_f, k, obj, val);
        CHECK_ERR();
    }
    DISPATCH();
}
L_GET_METHOD: {
    int32_t pc_f = (int32_t)(ip - code) - 1;
    int32_t k = *ip++;
    QVal obj = *--vm->sp;
    if (p->field_ics && p->field_ics[pc_f].def != NULL &&
        Q_IS_OBJ_TYPE(obj, QOBJ_INSTANCE) &&
        ((QObjInstance *)obj.as.o)->def == p->field_ics[pc_f].def) {
        *vm->sp++ = ((QObjInstance *)obj.as.o)->fields[p->field_ics[pc_f].slot];
    } else {
        QVal rv = q_field_get_ic(vm, p, pc_f, k, obj, 1);
        CHECK_ERR();
        *vm->sp++ = rv;
    }
    DISPATCH();
}
L_CALL_METHOD: { int32_t k = *ip++, a = *ip++; q_exec_complex_op(vm, cl, QOP_CALL_METHOD, k, a, 0, 0); CHECK_ERR(); DISPATCH(); }
L_CLOSURE: { int32_t c = *ip++, s = *ip++; q_exec_complex_op(vm, cl, QOP_CLOSURE, c, s, 0, 0); DISPATCH(); }
L_DEF_FORM: q_exec_complex_op(vm, cl, QOP_DEF_FORM, *ip++, 0, 0, 0); DISPATCH();
L_SET_FORM_METHOD: q_exec_complex_op(vm, cl, QOP_SET_FORM_METHOD, 0, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_ITER_INIT: q_exec_complex_op(vm, cl, QOP_ITER_INIT, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_ITER_NEXT: {
    int32_t is = *ip++, idx_s = *ip++, val_s = *ip++, end_ip = *ip++;
    if (!q_iter_next_slot(vm, &locals[is], &locals[idx_s], &locals[val_s])) ip = code + end_ip;
    DISPATCH();
}
L_EMIT: q_exec_complex_op(vm, cl, QOP_EMIT, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_RECV: q_exec_complex_op(vm, cl, QOP_RECV, *ip++, 0, 0, 0); CHECK_ERR(); DISPATCH();
L_TRY: {
    int32_t catch_off = *ip++;
    if (vm->try_sp < Q_MAX_TRY) {
        vm->try_stack[vm->try_sp++] = (QTryHandler){ code + catch_off, NULL, vm->sp, fid, vm->pure_depth };
    }
    DISPATCH();
}
L_ENDTRY:
    if (vm->try_sp > 0 && vm->try_stack[vm->try_sp - 1].frame_id == fid) vm->try_sp--;
    DISPATCH();
L_THROW:
    q_exec_complex_op(vm, cl, QOP_THROW, 0, 0, 0, 0);
    goto L_UNWIND;
L_DUP: { QVal v = vm->sp[-1]; *vm->sp++ = v; DISPATCH(); }
L_POP: vm->sp--; DISPATCH();
L_MATCH_CHECK_TUPLE: q_exec_complex_op(vm, cl, QOP_MATCH_CHECK_TUPLE, *ip++, 0, 0, 0); DISPATCH();
L_MATCH_RANGE: q_exec_complex_op(vm, cl, QOP_MATCH_RANGE, 0, 0, 0, 0); DISPATCH();
L_CHECK_DEFAULT: {
    int32_t param = *ip++, jmp = *ip++;
    if (vm->frame_argc[fid] > param) ip = code + jmp;
    DISPATCH();
}
L_SAFEPOINT: q_gc_safepoint(vm); DISPATCH();
L_RANGE_BOUNDS: {
    QVal ev = vm->sp[-1], sv = vm->sp[-2];
    if (!Q_IS_NUM(sv) || !Q_IS_NUM(ev)) {
        q_vm_raise_str(vm, "Type error: range bounds must be integers");
        CHECK_ERR();
    }
    vm->sp[-2] = Q_INT(Q_IS_INT(sv) ? sv.as.i : (int64_t)sv.as.f);
    vm->sp[-1] = Q_INT(Q_IS_INT(ev) ? ev.as.i : (int64_t)ev.as.f);
    DISPATCH();
}
L_HALT: return Q_NIL;

L_UNWIND:
    if (vm->try_sp > 0 && vm->try_stack[vm->try_sp - 1].frame_id == fid) {
        QTryHandler h = vm->try_stack[--vm->try_sp];
        vm->has_err = 0;
        vm->sp = h.sp;
        vm->pure_depth = h.pure_depth;
        *vm->sp++ = vm->err_val;
        ip = h.catch_ip;
        DISPATCH();
    }
    return Q_NIL;
}

static QVal q_vm_run_closure(QVM *vm, QObjClosure *cl, int argc, QVal *args) {
    return q_call_closure(vm, cl, argc, args);
}

/* JIT runtime helpers */
static void q_jit_push_try(QVM *vm, int frame_id, void *catch_jit) {
    if (vm->try_sp < Q_MAX_TRY) {
        vm->try_stack[vm->try_sp++] = (QTryHandler){ NULL, catch_jit, vm->sp, frame_id, vm->pure_depth };
    }
}
static void q_jit_pop_try(QVM *vm) {
    if (vm->try_sp > 0) vm->try_sp--;
}
static int q_jit_unwind(QVM *vm, int frame_id, void **out_catch_jit, QVal **out_sp) {
    if (vm->try_sp > 0 && vm->try_stack[vm->try_sp - 1].frame_id == frame_id &&
        vm->try_stack[vm->try_sp - 1].catch_jit != NULL) {
        QTryHandler h = vm->try_stack[--vm->try_sp];
        vm->has_err = 0;
        vm->pure_depth = h.pure_depth;
        *out_catch_jit = h.catch_jit;
        *out_sp = h.sp;
        return 1;
    }
    return 0;
}
static void q_jit_set_loc(QVM *vm, int line, int col, int file_id) {
    vm->cur_line = line; vm->cur_col = col; vm->cur_file_id = file_id;
}

static void q_vm_init(QVM *vm) {
    memset(vm, 0, sizeof(*vm));
    vm->stack = (QVal *)malloc((size_t)Q_MAX_STACK * sizeof(QVal));
    if (!vm->stack) { perror("malloc"); exit(1); }
    for (int i = 0; i < Q_MAX_STACK; i++) vm->stack[i] = Q_NIL;
    vm->sp = vm->stack;
    vm->start_ms = q_raw_time_ms();
    vm->gc_next = 2u * 1024u * 1024u;
    vm->use_jit = 1;
    vm->err_val = Q_NIL;

    vm->globals = q_map_new(vm);
    vm->global_consts = q_map_new(vm);
    vm->forms = q_map_new(vm);

    vm->rt.bin_op = q_bin_op;
    vm->rt.neg_op = q_neg_op;
    vm->rt.not_op = q_not_op;
    vm->rt.truthy = q_val_truthy;
    vm->rt.safepoint = q_gc_safepoint;
    vm->rt.exec_op = q_vm_exec_op;
    vm->rt.push_try = q_jit_push_try;
    vm->rt.pop_try = q_jit_pop_try;
    vm->rt.jit_unwind = q_jit_unwind;
    vm->rt.set_loc = q_jit_set_loc;

    q_register_builtins(vm);
    q_register_thread_builtins(vm);
    q_register_ffi_builtins(vm);
    q_register_net_builtins(vm);
    q_register_sys_builtins(vm);
    q_register_zip_builtins(vm);
    q_register_media_builtins(vm);
    q_register_tensor_builtins(vm);
    q_register_cv_builtins(vm);
    q_def_bi(vm, "fmt_code", qbi_fmt_code, 1);
}

static void q_vm_free(QVM *vm) {
    QObj *o = vm->gc_head;
    while (o) {
        QObj *nx = o->next;
        q_gc_free_obj(o);
        o = nx;
    }
    vm->gc_head = NULL;
    free(vm->stack);
    free(vm->protos);
    for (int i = 0; i < vm->file_count; i++) {
        free(vm->files[i].path);
        free(vm->files[i].content);
    }
    if (vm->vfs) {
        for (int i = 0; i < vm->vfs->count; i++) {
            free(vm->vfs->entries[i].path);
            free(vm->vfs->entries[i].data);
        }
        free(vm->vfs->entries);
        free(vm->vfs);
    }
}

static void q_print_profile_report(QVM *vm) {
    int n = 0;
    QObjProto **list = (QObjProto **)malloc((size_t)(vm->proto_count + 1) * sizeof(QObjProto *));
    if (!list) return;
    uint64_t total_self = 0;
    for (int i = 0; i < vm->proto_count; i++) {
        QObjProto *p = vm->protos[i];
        if (p && p->prof_calls > 0) {
            list[n++] = p;
            total_self += p->prof_self_ns;
        }
    }
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (list[j]->prof_self_ns > list[i]->prof_self_ns) {
                QObjProto *t = list[i]; list[i] = list[j]; list[j] = t;
            }
        }
    }
    printf("\n=== Q'otro Profiler Report ===\n");
    printf("%-28s %10s %10s %10s %10s %6s %s\n",
           "Function", "Calls", "Self(ms)", "Total(ms)", "Avg(us)", "Self%", "Tier");
    for (int i = 0; i < n; i++) {
        QObjProto *p = list[i];
        const char *nm = (p->name && p->name->data[0]) ? p->name->data : "<main>";
        double self_ms = (double)p->prof_self_ns / 1e6;
        double tot_ms = (double)p->prof_total_ns / 1e6;
        double avg_us = (double)p->prof_total_ns / (double)p->prof_calls / 1e3;
        double pct = total_self > 0 ? (100.0 * (double)p->prof_self_ns / (double)total_self) : 0.0;
        const char *tier = p->jit_code ? "JIT" : "VM";
        printf("%-28.28s %10llu %10.3f %10.3f %10.2f %5.1f%% %s\n",
               nm, (unsigned long long)p->prof_calls, self_ms, tot_ms, avg_us, pct, tier);
    }
    free(list);
}
