/* ===== C FFI (dlopen / LoadLibrary, Zero External Dependencies) ===== */

#ifdef _WIN32
static void *q_dl_open(const char *path, char *err_buf, size_t err_cap) {
    HMODULE h = (path && path[0]) ? LoadLibraryA(path) : GetModuleHandleA(NULL);
    if (!h && err_buf && err_cap > 0) {
        snprintf(err_buf, err_cap, "LoadLibraryA failed (code %lu)", (unsigned long)GetLastError());
    }
    return (void *)h;
}
static void *q_dl_sym(void *handle, const char *name) {
    if (!handle || !name) return NULL;
    return (void *)GetProcAddress((HMODULE)handle, name);
}
static void q_dl_close(void *handle, int is_self) {
    if (handle && !is_self) FreeLibrary((HMODULE)handle);
}
#else
static void *q_dl_open(const char *path, char *err_buf, size_t err_cap) {
    void *h = dlopen((path && path[0]) ? path : NULL, RTLD_LAZY);
    if (!h && err_buf && err_cap > 0) {
        const char *e = dlerror();
        snprintf(err_buf, err_cap, "%s", e ? e : "dlopen failed");
    }
    return h;
}
static void *q_dl_sym(void *handle, const char *name) {
    if (!handle || !name) return NULL;
    return dlsym(handle, name);
}
static void q_dl_close(void *handle, int is_self) {
    if (handle && !is_self) dlclose(handle);
}
#endif

static void q_ffi_lib_free_handle(QObjFfiLib *lib) {
    if (lib && !lib->closed && lib->handle) {
        q_dl_close(lib->handle, lib->is_self);
        lib->handle = NULL;
        lib->closed = 1;
    }
}

static QObjFfiLib *q_ffi_lib_new(QVM *vm, void *handle, QObjStr *path, int is_self) {
    q_push_root(vm, (QObj *)path);
    QObjFfiLib *lib = (QObjFfiLib *)q_gc_alloc(vm, sizeof(QObjFfiLib), QOBJ_FFI_LIB);
    lib->handle = handle;
    lib->path = path;
    lib->closed = 0;
    lib->is_self = is_self;
    q_pop_roots(vm, 1);
    return lib;
}

static QObjFfiFn *q_ffi_fn_new(QVM *vm, QObjFfiLib *lib, QObjStr *name, void *sym,
                               char ret_type, int argc, const char *arg_types) {
    q_push_root(vm, (QObj *)lib);
    q_push_root(vm, (QObj *)name);
    QObjFfiFn *fn = (QObjFfiFn *)q_gc_alloc(vm, sizeof(QObjFfiFn), QOBJ_FFI_FN);
    fn->lib = lib;
    fn->name = name;
    fn->sym = sym;
    fn->ret_type = ret_type;
    fn->argc = argc;
    for (int i = 0; i < argc && i < 8; i++) fn->arg_types[i] = arg_types[i];
    q_pop_roots(vm, 2);
    return fn;
}

/* Type codes:
 * 'v' = void
 * 'i' = i32, 'u' = u32
 * 'I' = i64, 'U' = u64
 * 'f' = f32, 'd' = f64
 * 'p' = ptr (int/nil/Bytes/str)
 * 's' = cstr (str/Bytes/nil/int; returns str or nil)
 */
static char q_ffi_parse_type(const char *s) {
    if (!s || !s[0]) return 0;
    if (!strcmp(s, "void")) return 'v';
    if (!strcmp(s, "i32") || !strcmp(s, "int32") || !strcmp(s, "c_int")) return 'i';
    if (!strcmp(s, "u32") || !strcmp(s, "uint32") || !strcmp(s, "c_uint")) return 'u';
    if (!strcmp(s, "i64") || !strcmp(s, "int") || !strcmp(s, "int64") || !strcmp(s, "size_t") || !strcmp(s, "ssize_t")) return 'I';
    if (!strcmp(s, "u64") || !strcmp(s, "uint64") || !strcmp(s, "usize")) return 'U';
    if (!strcmp(s, "f32") || !strcmp(s, "float32")) return 'f';
    if (!strcmp(s, "f64") || !strcmp(s, "double") || !strcmp(s, "float")) return 'd';
    if (!strcmp(s, "ptr") || !strcmp(s, "pointer")) return 'p';
    if (!strcmp(s, "str") || !strcmp(s, "cstr")) return 's';
    return 0;
}

static int q_ffi_is_fp(char t) {
    return t == 'd' || t == 'f';
}

static uintptr_t q_ffi_val_to_intptr(QVM *vm, QVal v, char t) {
    switch (t) {
        case 'i': return (uintptr_t)(intptr_t)(int32_t)(Q_IS_INT(v) ? v.as.i : (Q_IS_FLOAT(v) ? (int64_t)v.as.f : (Q_IS_BOOL(v) ? v.as.b : 0)));
        case 'u': return (uintptr_t)(uint32_t)(Q_IS_INT(v) ? v.as.i : (Q_IS_FLOAT(v) ? (int64_t)v.as.f : (Q_IS_BOOL(v) ? v.as.b : 0)));
        case 'I': return (uintptr_t)(intptr_t)(Q_IS_INT(v) ? v.as.i : (Q_IS_FLOAT(v) ? (int64_t)v.as.f : (Q_IS_BOOL(v) ? v.as.b : 0)));
        case 'U': return (uintptr_t)(uint64_t)(Q_IS_INT(v) ? v.as.i : (Q_IS_FLOAT(v) ? (int64_t)v.as.f : (Q_IS_BOOL(v) ? v.as.b : 0)));
        case 'p':
        case 's':
            if (Q_IS_NIL(v)) return 0;
            if (Q_IS_INT(v)) return (uintptr_t)(uint64_t)v.as.i;
            if (Q_IS_OBJ_TYPE(v, QOBJ_BYTES)) return (uintptr_t)((QObjBytes *)v.as.o)->data;
            if (Q_IS_OBJ_TYPE(v, QOBJ_STR)) return (uintptr_t)((QObjStr *)v.as.o)->data;
            q_vm_raise_str(vm, "FFI error: expected ptr/bytes/str/int/nil, got '%s'", q_val_typeof(v));
            return 0;
        default:
            return 0;
    }
}

static double q_ffi_val_to_double(QVal v) {
    if (Q_IS_FLOAT(v)) return v.as.f;
    if (Q_IS_INT(v)) return (double)v.as.i;
    return 0.0;
}

static QVal q_ffi_ret_to_val(QVM *vm, char ret_type, uintptr_t iret, double dret) {
    switch (ret_type) {
        case 'v': return Q_NIL;
        case 'i': return Q_INT((int64_t)(int32_t)(uint32_t)iret);
        case 'u': return Q_INT((int64_t)(uint32_t)iret);
        case 'I': return Q_INT((int64_t)(intptr_t)iret);
        case 'U': return Q_INT((int64_t)(uint64_t)iret);
        case 'p': return Q_INT((int64_t)(uintptr_t)iret);
        case 'f':
        case 'd': return Q_FLOAT(dret);
        case 's': {
            const char *cs = (const char *)(uintptr_t)iret;
            if (!cs) return Q_NIL;
            return Q_OBJ(q_str_cstr(vm, cs));
        }
        default: return Q_NIL;
    }
}

static QVal q_ffi_call_fn(QVM *vm, QObjFfiFn *fn, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi")) return Q_NIL;
    if (!fn || !fn->sym) {
        q_vm_raise_str(vm, "FFI error: null symbol");
        return Q_NIL;
    }
    if (fn->lib && fn->lib->closed) {
        q_vm_raise_str(vm, "FFI error: library '%s' is closed", fn->lib->path ? fn->lib->path->data : "");
        return Q_NIL;
    }
    if (argc != fn->argc) {
        q_vm_raise_str(vm, "FFI error: '%s' expects %d argument(s), got %d",
                       fn->name ? fn->name->data : "fn", fn->argc, argc);
        return Q_NIL;
    }

    uintptr_t ia[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double    da[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    unsigned  fp_mask = 0;

    for (int i = 0; i < argc; i++) {
        if (q_ffi_is_fp(fn->arg_types[i])) {
            da[i] = q_ffi_val_to_double(args[i]);
            fp_mask |= (1u << i);
        } else {
            ia[i] = q_ffi_val_to_intptr(vm, args[i], fn->arg_types[i]);
            if (vm->has_err) return Q_NIL;
        }
    }

    int ret_is_f32 = (fn->ret_type == 'f');
    int ret_is_f64 = (fn->ret_type == 'd');
    uintptr_t iret = 0;
    double dret = 0.0;
    void *sym = fn->sym;

    /* Fast path: all integer / pointer arguments (0..8) */
    if (fp_mask == 0) {
        if (ret_is_f64) {
            switch (argc) {
                case 0: dret = ((double (*)(void))sym)(); break;
                case 1: dret = ((double (*)(uintptr_t))sym)(ia[0]); break;
                case 2: dret = ((double (*)(uintptr_t, uintptr_t))sym)(ia[0], ia[1]); break;
                case 3: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2]); break;
                case 4: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3]); break;
                case 5: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4]); break;
                case 6: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5]); break;
                case 7: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6]); break;
                case 8: dret = ((double (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6], ia[7]); break;
            }
        } else if (ret_is_f32) {
            switch (argc) {
                case 0: dret = (double)((float (*)(void))sym)(); break;
                case 1: dret = (double)((float (*)(uintptr_t))sym)(ia[0]); break;
                case 2: dret = (double)((float (*)(uintptr_t, uintptr_t))sym)(ia[0], ia[1]); break;
                case 3: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2]); break;
                case 4: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3]); break;
                case 5: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4]); break;
                case 6: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5]); break;
                case 7: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6]); break;
                case 8: dret = (double)((float (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6], ia[7]); break;
            }
        } else {
            switch (argc) {
                case 0: iret = ((uintptr_t (*)(void))sym)(); break;
                case 1: iret = ((uintptr_t (*)(uintptr_t))sym)(ia[0]); break;
                case 2: iret = ((uintptr_t (*)(uintptr_t, uintptr_t))sym)(ia[0], ia[1]); break;
                case 3: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2]); break;
                case 4: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3]); break;
                case 5: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4]); break;
                case 6: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5]); break;
                case 7: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6]); break;
                case 8: iret = ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t))sym)(ia[0], ia[1], ia[2], ia[3], ia[4], ia[5], ia[6], ia[7]); break;
            }
        }
        return q_ffi_ret_to_val(vm, fn->ret_type, iret, dret);
    }

    /* Floating-point / mixed int+double dispatch (arities 1..4) */
    if (argc > 4) {
        q_vm_raise_str(vm, "FFI error: floating-point arguments are supported for up to 4 parameters");
        return Q_NIL;
    }

    #define Q_FFI_CALL1(R, T0, A0) \
        do { if (ret_is_f64) dret = ((double (*)(T0))sym)(A0); \
             else if (ret_is_f32) dret = (double)((float (*)(T0))sym)(A0); \
             else iret = ((uintptr_t (*)(T0))sym)(A0); } while (0)
    #define Q_FFI_CALL2(T0, A0, T1, A1) \
        do { if (ret_is_f64) dret = ((double (*)(T0, T1))sym)(A0, A1); \
             else if (ret_is_f32) dret = (double)((float (*)(T0, T1))sym)(A0, A1); \
             else iret = ((uintptr_t (*)(T0, T1))sym)(A0, A1); } while (0)
    #define Q_FFI_CALL3(T0, A0, T1, A1, T2, A2) \
        do { if (ret_is_f64) dret = ((double (*)(T0, T1, T2))sym)(A0, A1, A2); \
             else if (ret_is_f32) dret = (double)((float (*)(T0, T1, T2))sym)(A0, A1, A2); \
             else iret = ((uintptr_t (*)(T0, T1, T2))sym)(A0, A1, A2); } while (0)
    #define Q_FFI_CALL4(T0, A0, T1, A1, T2, A2, T3, A3) \
        do { if (ret_is_f64) dret = ((double (*)(T0, T1, T2, T3))sym)(A0, A1, A2, A3); \
             else if (ret_is_f32) dret = (double)((float (*)(T0, T1, T2, T3))sym)(A0, A1, A2, A3); \
             else iret = ((uintptr_t (*)(T0, T1, T2, T3))sym)(A0, A1, A2, A3); } while (0)

    if (argc == 1) {
        if (fn->arg_types[0] == 'f') { Q_FFI_CALL1(0, float, (float)da[0]); }
        else { Q_FFI_CALL1(0, double, da[0]); }
    } else if (argc == 2) {
        switch (fp_mask) {
            case 1: Q_FFI_CALL2(double, da[0], uintptr_t, ia[1]); break;
            case 2: Q_FFI_CALL2(uintptr_t, ia[0], double, da[1]); break;
            case 3: Q_FFI_CALL2(double, da[0], double, da[1]); break;
        }
    } else if (argc == 3) {
        switch (fp_mask) {
            case 1: Q_FFI_CALL3(double, da[0], uintptr_t, ia[1], uintptr_t, ia[2]); break;
            case 2: Q_FFI_CALL3(uintptr_t, ia[0], double, da[1], uintptr_t, ia[2]); break;
            case 3: Q_FFI_CALL3(double, da[0], double, da[1], uintptr_t, ia[2]); break;
            case 4: Q_FFI_CALL3(uintptr_t, ia[0], uintptr_t, ia[1], double, da[2]); break;
            case 5: Q_FFI_CALL3(double, da[0], uintptr_t, ia[1], double, da[2]); break;
            case 6: Q_FFI_CALL3(uintptr_t, ia[0], double, da[1], double, da[2]); break;
            case 7: Q_FFI_CALL3(double, da[0], double, da[1], double, da[2]); break;
        }
    } else if (argc == 4) {
        switch (fp_mask) {
            case 1:  Q_FFI_CALL4(double, da[0], uintptr_t, ia[1], uintptr_t, ia[2], uintptr_t, ia[3]); break;
            case 2:  Q_FFI_CALL4(uintptr_t, ia[0], double, da[1], uintptr_t, ia[2], uintptr_t, ia[3]); break;
            case 3:  Q_FFI_CALL4(double, da[0], double, da[1], uintptr_t, ia[2], uintptr_t, ia[3]); break;
            case 4:  Q_FFI_CALL4(uintptr_t, ia[0], uintptr_t, ia[1], double, da[2], uintptr_t, ia[3]); break;
            case 5:  Q_FFI_CALL4(double, da[0], uintptr_t, ia[1], double, da[2], uintptr_t, ia[3]); break;
            case 6:  Q_FFI_CALL4(uintptr_t, ia[0], double, da[1], double, da[2], uintptr_t, ia[3]); break;
            case 7:  Q_FFI_CALL4(double, da[0], double, da[1], double, da[2], uintptr_t, ia[3]); break;
            case 8:  Q_FFI_CALL4(uintptr_t, ia[0], uintptr_t, ia[1], uintptr_t, ia[2], double, da[3]); break;
            case 9:  Q_FFI_CALL4(double, da[0], uintptr_t, ia[1], uintptr_t, ia[2], double, da[3]); break;
            case 10: Q_FFI_CALL4(uintptr_t, ia[0], double, da[1], uintptr_t, ia[2], double, da[3]); break;
            case 11: Q_FFI_CALL4(double, da[0], double, da[1], uintptr_t, ia[2], double, da[3]); break;
            case 12: Q_FFI_CALL4(uintptr_t, ia[0], uintptr_t, ia[1], double, da[2], double, da[3]); break;
            case 13: Q_FFI_CALL4(double, da[0], uintptr_t, ia[1], double, da[2], double, da[3]); break;
            case 14: Q_FFI_CALL4(uintptr_t, ia[0], double, da[1], double, da[2], double, da[3]); break;
            case 15: Q_FFI_CALL4(double, da[0], double, da[1], double, da[2], double, da[3]); break;
        }
    }

    #undef Q_FFI_CALL1
    #undef Q_FFI_CALL2
    #undef Q_FFI_CALL3
    #undef Q_FFI_CALL4

    return q_ffi_ret_to_val(vm, fn->ret_type, iret, dret);
}

/* --- FFI Builtins --- */

static QVal qbi_ffi_open(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi_open")) return Q_NIL;
    const char *path = "";
    int is_self = 1;
    if (argc >= 1 && !Q_IS_NIL(args[0])) {
        QObjStr *ps = q_arg_s(vm, argc, args, 0);
        path = ps->data;
        is_self = (path[0] == '\0');
    }
    char err[256] = {0};
    void *h = q_dl_open(path, err, sizeof(err));
    if (!h) {
        q_vm_raise_str(vm, "FFI error: cannot open '%s': %s", path[0] ? path : "<self>", err[0] ? err : "not found");
        return Q_NIL;
    }
    QObjStr *pstr = q_str_cstr(vm, path[0] ? path : "<self>");
    return Q_OBJ(q_ffi_lib_new(vm, h, pstr, is_self));
}

static QVal qbi_ffi_close(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi_close")) return Q_BOOL(0);
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_FFI_LIB)) return Q_BOOL(0);
    QObjFfiLib *lib = (QObjFfiLib *)args[0].as.o;
    if (lib->closed) return Q_BOOL(0);
    q_ffi_lib_free_handle(lib);
    return Q_BOOL(1);
}

static QVal qbi_ffi_sym(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi_sym")) return Q_INT(0);
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_FFI_LIB)) {
        q_vm_raise_str(vm, "Type error: ffi_sym() expects (ffi_lib, name)");
        return Q_INT(0);
    }
    QObjFfiLib *lib = (QObjFfiLib *)args[0].as.o;
    if (lib->closed || !lib->handle) return Q_INT(0);
    QObjStr *nm = q_arg_s(vm, argc, args, 1);
    void *sym = q_dl_sym(lib->handle, nm->data);
    return Q_INT((int64_t)(uintptr_t)sym);
}

static QVal qbi_ffi_bind(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi_bind")) return Q_NIL;
    if (argc < 3 || !Q_IS_OBJ_TYPE(args[0], QOBJ_FFI_LIB)) {
        q_vm_raise_str(vm, "Type error: ffi_bind() expects (ffi_lib, name, ret_type [, arg_types])");
        return Q_NIL;
    }
    QObjFfiLib *lib = (QObjFfiLib *)args[0].as.o;
    if (lib->closed || !lib->handle) {
        q_vm_raise_str(vm, "FFI error: library is closed");
        return Q_NIL;
    }
    QObjStr *nm = q_arg_s(vm, argc, args, 1);
    QObjStr *rt_s = q_arg_s(vm, argc, args, 2);
    char rt = q_ffi_parse_type(rt_s->data);
    if (!rt) {
        q_vm_raise_str(vm, "FFI error: unknown return type '%s'", rt_s->data);
        return Q_NIL;
    }
    void *sym = q_dl_sym(lib->handle, nm->data);
    if (!sym) {
        q_vm_raise_str(vm, "FFI error: symbol '%s' not found in '%s'", nm->data, lib->path ? lib->path->data : "");
        return Q_NIL;
    }
    char atypes[8] = {0};
    int ac = 0;
    if (argc >= 4 && Q_IS_OBJ_TYPE(args[3], QOBJ_ARR)) {
        QObjArr *arr = (QObjArr *)args[3].as.o;
        if (arr->len > 8) {
            q_vm_raise_str(vm, "FFI error: at most 8 parameters supported (got %" PRId64 ")", arr->len);
            return Q_NIL;
        }
        ac = (int)arr->len;
        for (int i = 0; i < ac; i++) {
            QObjStr *ts = q_val_to_str(vm, arr->data[i], 0);
            char c = q_ffi_parse_type(ts->data);
            if (!c || c == 'v') {
                q_vm_raise_str(vm, "FFI error: invalid parameter type '%s'", ts->data);
                return Q_NIL;
            }
            atypes[i] = c;
        }
    }
    return Q_OBJ(q_ffi_fn_new(vm, lib, nm, sym, rt, ac, atypes));
}

static QVal qbi_ffi_call(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ffi_call")) return Q_NIL;
    if (argc < 4) {
        q_vm_raise_str(vm, "Type error: ffi_call() expects (ffi_lib, name, ret_type, arg_types [, args])");
        return Q_NIL;
    }
    QVal fnv = qbi_ffi_bind(vm, 4, args);
    if (vm->has_err || !Q_IS_OBJ_TYPE(fnv, QOBJ_FFI_FN)) return Q_NIL;
    QObjFfiFn *fn = (QObjFfiFn *)fnv.as.o;
    if (argc >= 5 && Q_IS_OBJ_TYPE(args[4], QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)args[4].as.o;
        return q_ffi_call_fn(vm, fn, (int)a->len, a->data);
    }
    return q_ffi_call_fn(vm, fn, 0, NULL);
}

static void q_register_ffi_builtins(QVM *vm) {
    q_def_bi(vm, "ffi_open", qbi_ffi_open, 0);
    q_def_bi(vm, "ffi_close", qbi_ffi_close, 0);
    q_def_bi(vm, "ffi_sym", qbi_ffi_sym, 0);
    q_def_bi(vm, "ffi_bind", qbi_ffi_bind, 0);
    q_def_bi(vm, "ffi_call", qbi_ffi_call, 0);
}
