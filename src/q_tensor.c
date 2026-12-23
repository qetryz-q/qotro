/* ===== NATIVE C TENSOR ENGINE (Q'otro v1.3.0 — NumPy / SciPy / ML Core) ===== */


static double q_tensor_num(QVM *vm, QVal v, const char *ctx) {
    if (Q_IS_INT(v)) return (double)v.as.i;
    if (Q_IS_FLOAT(v)) return v.as.f;
    q_vm_raise_str(vm, "Type error: %s expects a number (got '%s')", ctx, q_val_typeof(v));
    return 0.0;
}

static double q_dtanh(double x) {
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    double e2 = q_dexp(2.0 * x);
    return (e2 - 1.0) / (e2 + 1.0);
}

static int64_t q_dceil_i64(double x) {
    int64_t i = (int64_t)x;
    return ((double)i < x) ? (i + 1) : i;
}

static QObjTensor *q_tensor_alloc(QVM *vm, int ndim, const int64_t *shape) {
    if (ndim < 1) ndim = 1;
    if (ndim > 8) ndim = 8;
    int64_t total = 1;
    for (int i = 0; i < ndim; i++) {
        int64_t d = shape[i] < 0 ? 0 : shape[i];
        if (d > 0 && total > INT64_MAX / d) q_vm_raise_str(vm, "tensor shape overflow");
        total *= d;
    }
    QObjTensor *t = (QObjTensor *)q_gc_alloc(vm, sizeof(QObjTensor), QOBJ_TENSOR);
    t->ndim = ndim;
    t->size = total;
    for (int i = 0; i < ndim; i++) t->shape[i] = shape[i] < 0 ? 0 : shape[i];
    for (int i = ndim; i < 8; i++) t->shape[i] = 0;
    t->data = (double *)calloc((size_t)(total > 0 ? total : 1), sizeof(double));
    if (!t->data) { perror("calloc"); exit(1); }
    vm->gc_bytes += (size_t)(total > 0 ? total : 1) * sizeof(double);
    return t;
}

static QObjTensor *q_expect_tensor(QVM *vm, int argc, QVal *args, int idx, const char *fn) {
    if (idx >= argc || !Q_IS_OBJ_TYPE(args[idx], QOBJ_TENSOR))
        q_vm_raise_str(vm, "%s: argument %d must be a tensor", fn, idx + 1);
    return (QObjTensor *)args[idx].as.o;
}

static int q_parse_shape_arg(QVM *vm, QVal v, int64_t out_shape[8]) {
    if (Q_IS_INT(v)) {
        out_shape[0] = v.as.i < 0 ? 0 : v.as.i;
        return 1;
    }
    if (Q_IS_OBJ_TYPE(v, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)v.as.o;
        int n = (int)(a->len > 8 ? 8 : a->len);
        if (n < 1) { out_shape[0] = 0; return 1; }
        for (int i = 0; i < n; i++) {
            double d = q_tensor_num(vm, a->data[i], "tensor shape");
            out_shape[i] = d < 0 ? 0 : (int64_t)d;
        }
        return n;
    }
    if (Q_IS_OBJ_TYPE(v, QOBJ_TUPLE)) {
        QObjTuple *tp = (QObjTuple *)v.as.o;
        int n = (int)(tp->len > 8 ? 8 : tp->len);
        if (n < 1) { out_shape[0] = 0; return 1; }
        for (int i = 0; i < n; i++) {
            double d = q_tensor_num(vm, tp->items[i], "tensor shape");
            out_shape[i] = d < 0 ? 0 : (int64_t)d;
        }
        return n;
    }
    q_vm_raise_str(vm, "tensor shape must be int, array, or tuple");
    return 0;
}

static void q_infer_arr_shape(QVal v, int depth, int *max_ndim, int64_t shape[8]) {
    if (depth >= 8 || !Q_IS_OBJ_TYPE(v, QOBJ_ARR)) return;
    QObjArr *a = (QObjArr *)v.as.o;
    if (depth + 1 > *max_ndim) *max_ndim = depth + 1;
    if (shape[depth] == -1) shape[depth] = a->len;
    if (a->len > 0) q_infer_arr_shape(a->data[0], depth + 1, max_ndim, shape);
}

static void q_fill_from_arr(QVM *vm, QVal v, double *dst, int64_t *pos, int64_t cap) {
    if (Q_IS_OBJ_TYPE(v, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)v.as.o;
        for (int64_t i = 0; i < a->len; i++) q_fill_from_arr(vm, a->data[i], dst, pos, cap);
    } else {
        if (*pos < cap) dst[(*pos)++] = q_tensor_num(vm, v, "tensor");
    }
}

static QVal qbi_tensor(QVM *vm, int argc, QVal *args) {
    if (argc < 1) {
        int64_t sh[8] = {0};
        return Q_OBJ(q_tensor_alloc(vm, 1, sh));
    }
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_TENSOR)) {
        QObjTensor *src = (QObjTensor *)args[0].as.o;
        QObjTensor *cp = q_tensor_alloc(vm, src->ndim, src->shape);
        memcpy(cp->data, src->data, (size_t)src->size * sizeof(double));
        return Q_OBJ(cp);
    }
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) {
        int ndim = 0;
        int64_t sh[8];
        for (int i = 0; i < 8; i++) sh[i] = -1;
        q_infer_arr_shape(args[0], 0, &ndim, sh);
        if (ndim < 1) { ndim = 1; sh[0] = 0; }
        for (int i = 0; i < ndim; i++) if (sh[i] < 0) sh[i] = 0;
        QObjTensor *t = q_tensor_alloc(vm, ndim, sh);
        int64_t pos = 0;
        q_fill_from_arr(vm, args[0], t->data, &pos, t->size);
        return Q_OBJ(t);
    }
    double val = q_tensor_num(vm, args[0], "tensor");
    int64_t sh[8] = {1};
    QObjTensor *t = q_tensor_alloc(vm, 1, sh);
    t->data[0] = val;
    return Q_OBJ(t);
}

static QVal qbi_tensor_zeros(QVM *vm, int argc, QVal *args) {
    int64_t sh[8] = {0};
    int nd = argc > 0 ? q_parse_shape_arg(vm, args[0], sh) : 1;
    return Q_OBJ(q_tensor_alloc(vm, nd, sh));
}

static QVal qbi_tensor_ones(QVM *vm, int argc, QVal *args) {
    int64_t sh[8] = {0};
    int nd = argc > 0 ? q_parse_shape_arg(vm, args[0], sh) : 1;
    QObjTensor *t = q_tensor_alloc(vm, nd, sh);
    for (int64_t i = 0; i < t->size; i++) t->data[i] = 1.0;
    return Q_OBJ(t);
}

static QVal qbi_tensor_full(QVM *vm, int argc, QVal *args) {
    int64_t sh[8] = {0};
    int nd = argc > 0 ? q_parse_shape_arg(vm, args[0], sh) : 1;
    double v = q_arg_f(argc, args, 1, 0.0);
    QObjTensor *t = q_tensor_alloc(vm, nd, sh);
    for (int64_t i = 0; i < t->size; i++) t->data[i] = v;
    return Q_OBJ(t);
}

static QVal qbi_tensor_arange(QVM *vm, int argc, QVal *args) {
    double start = 0.0, stop = 0.0, step = 1.0;
    if (argc == 1) { stop = q_arg_f(argc, args, 0, 0.0); }
    else {
        start = q_arg_f(argc, args, 0, 0.0);
        stop = q_arg_f(argc, args, 1, 0.0);
        step = q_arg_f(argc, args, 2, 1.0);
    }
    if (step == 0.0) q_vm_raise_str(vm, "tensor_arange: step cannot be 0");
    int64_t n = 0;
    if ((step > 0 && stop > start) || (step < 0 && stop < start))
        n = q_dceil_i64((stop - start) / step);
    if (n < 0) n = 0;
    int64_t sh[8] = {n};
    QObjTensor *t = q_tensor_alloc(vm, 1, sh);
    for (int64_t i = 0; i < n; i++) t->data[i] = start + (double)i * step;
    return Q_OBJ(t);
}

static QVal qbi_tensor_linspace(QVM *vm, int argc, QVal *args) {
    double start = q_arg_f(argc, args, 0, 0.0);
    double stop = q_arg_f(argc, args, 1, 1.0);
    int64_t n = q_arg_i(argc, args, 2, 50);
    if (n < 0) n = 0;
    int64_t sh[8] = {n};
    QObjTensor *t = q_tensor_alloc(vm, 1, sh);
    if (n == 1) t->data[0] = start;
    else if (n > 1) {
        double step = (stop - start) / (double)(n - 1);
        for (int64_t i = 0; i < n; i++) t->data[i] = start + (double)i * step;
        t->data[n - 1] = stop;
    }
    return Q_OBJ(t);
}

static QVal qbi_tensor_eye(QVM *vm, int argc, QVal *args) {
    int64_t n = q_arg_i(argc, args, 0, 1);
    if (n < 0) n = 0;
    int64_t sh[8] = {n, n};
    QObjTensor *t = q_tensor_alloc(vm, 2, sh);
    for (int64_t i = 0; i < n; i++) t->data[i * n + i] = 1.0;
    return Q_OBJ(t);
}

static double q_tensor_rand01(void) {
    return ((double)rand() + 0.5) / ((double)RAND_MAX + 1.0);
}

static QVal qbi_tensor_rand(QVM *vm, int argc, QVal *args) {
    int64_t sh[8] = {1};
    int nd = argc > 0 ? q_parse_shape_arg(vm, args[0], sh) : 1;
    QObjTensor *t = q_tensor_alloc(vm, nd, sh);
    for (int64_t i = 0; i < t->size; i++) t->data[i] = q_tensor_rand01();
    return Q_OBJ(t);
}

static QVal qbi_tensor_randn(QVM *vm, int argc, QVal *args) {
    int64_t sh[8] = {1};
    int nd = argc > 0 ? q_parse_shape_arg(vm, args[0], sh) : 1;
    QObjTensor *t = q_tensor_alloc(vm, nd, sh);
    for (int64_t i = 0; i < t->size; i += 2) {
        double u1 = q_tensor_rand01();
        double u2 = q_tensor_rand01();
        double r = q_dsqrt(-2.0 * q_dlog(u1));
        double theta = 6.28318530717958647692 * u2;
        t->data[i] = r * q_dcos(theta);
        if (i + 1 < t->size) t->data[i + 1] = r * q_dsin(theta);
    }
    return Q_OBJ(t);
}

static QVal qbi_tensor_shape(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_shape");
    QObjArr *a = q_arr_new(vm, t->ndim);
    for (int i = 0; i < t->ndim; i++) q_arr_push(vm, a, Q_INT(t->shape[i]));
    return Q_OBJ(a);
}

static QVal qbi_tensor_size(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_size");
    return Q_INT(t->size);
}

static QVal qbi_tensor_ndim(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_ndim");
    return Q_INT(t->ndim);
}

static QVal qbi_tensor_get(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_get");
    if (argc == 2) {
        int64_t idx = q_arg_i(argc, args, 1, 0);
        if (idx < 0) idx += t->size;
        if (idx < 0 || idx >= t->size) q_vm_raise_str(vm, "tensor_get: index %" PRId64 " out of bounds", idx);
        return Q_FLOAT(t->data[idx]);
    }
    if (argc >= 3 && t->ndim >= 2) {
        int64_t r = q_arg_i(argc, args, 1, 0);
        int64_t c = q_arg_i(argc, args, 2, 0);
        if (r < 0) r += t->shape[0];
        if (c < 0) c += t->shape[1];
        if (r < 0 || r >= t->shape[0] || c < 0 || c >= t->shape[1])
            q_vm_raise_str(vm, "tensor_get: (%" PRId64 ", %" PRId64 ") out of bounds", r, c);
        return Q_FLOAT(t->data[r * t->shape[1] + c]);
    }
    q_vm_raise_str(vm, "tensor_get: expected (t, i) or (t, r, c)");
    return Q_NIL;
}

static QVal qbi_tensor_set(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_set");
    if (argc == 3) {
        int64_t idx = q_arg_i(argc, args, 1, 0);
        double v = q_arg_f(argc, args, 2, 0.0);
        if (idx < 0) idx += t->size;
        if (idx < 0 || idx >= t->size) q_vm_raise_str(vm, "tensor_set: index %" PRId64 " out of bounds", idx);
        t->data[idx] = v;
        return Q_FLOAT(v);
    }
    if (argc >= 4 && t->ndim >= 2) {
        int64_t r = q_arg_i(argc, args, 1, 0);
        int64_t c = q_arg_i(argc, args, 2, 0);
        double v = q_arg_f(argc, args, 3, 0.0);
        if (r < 0) r += t->shape[0];
        if (c < 0) c += t->shape[1];
        if (r < 0 || r >= t->shape[0] || c < 0 || c >= t->shape[1])
            q_vm_raise_str(vm, "tensor_set: (%" PRId64 ", %" PRId64 ") out of bounds", r, c);
        t->data[r * t->shape[1] + c] = v;
        return Q_FLOAT(v);
    }
    q_vm_raise_str(vm, "tensor_set: expected (t, i, val) or (t, r, c, val)");
    return Q_NIL;
}

static QVal qbi_tensor_reshape(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_reshape");
    int64_t sh[8] = {0};
    int nd = q_parse_shape_arg(vm, args[1], sh);
    int64_t prod = 1;
    for (int i = 0; i < nd; i++) prod *= sh[i];
    if (prod != t->size) q_vm_raise_str(vm, "tensor_reshape: cannot reshape size %" PRId64 " to %" PRId64, t->size, prod);
    QObjTensor *out = q_tensor_alloc(vm, nd, sh);
    memcpy(out->data, t->data, (size_t)t->size * sizeof(double));
    return Q_OBJ(out);
}

static QVal qbi_tensor_transpose(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_transpose");
    if (t->ndim == 1) {
        QObjTensor *cp = q_tensor_alloc(vm, 1, t->shape);
        memcpy(cp->data, t->data, (size_t)t->size * sizeof(double));
        return Q_OBJ(cp);
    }
    if (t->ndim != 2) q_vm_raise_str(vm, "tensor_transpose: supports 1D or 2D tensors");
    int64_t r = t->shape[0], c = t->shape[1];
    int64_t sh[8] = {c, r};
    QObjTensor *out = q_tensor_alloc(vm, 2, sh);
    for (int64_t i = 0; i < r; i++)
        for (int64_t j = 0; j < c; j++)
            out->data[j * r + i] = t->data[i * c + j];
    return Q_OBJ(out);
}

static QVal qbi_tensor_clone(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_clone");
    QObjTensor *cp = q_tensor_alloc(vm, t->ndim, t->shape);
    memcpy(cp->data, t->data, (size_t)t->size * sizeof(double));
    return Q_OBJ(cp);
}

static QVal q_tensor_to_arr_rec(QVM *vm, const QObjTensor *t, int dim, int64_t offset) {
    int64_t n = t->shape[dim];
    QObjArr *a = q_arr_new(vm, n);
    if (dim == t->ndim - 1) {
        for (int64_t i = 0; i < n; i++) q_arr_push(vm, a, Q_FLOAT(t->data[offset + i]));
    } else {
        int64_t stride = 1;
        for (int k = dim + 1; k < t->ndim; k++) stride *= t->shape[k];
        for (int64_t i = 0; i < n; i++)
            q_arr_push(vm, a, q_tensor_to_arr_rec(vm, t, dim + 1, offset + i * stride));
    }
    return Q_OBJ(a);
}

static QVal qbi_tensor_to_arr(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_to_arr");
    return q_tensor_to_arr_rec(vm, t, 0, 0);
}

static QVal qbi_tensor_row(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_row");
    if (t->ndim != 2) q_vm_raise_str(vm, "tensor_row: requires 2D tensor");
    int64_t r = q_arg_i(argc, args, 1, 0);
    if (r < 0) r += t->shape[0];
    if (r < 0 || r >= t->shape[0]) q_vm_raise_str(vm, "tensor_row: row out of bounds");
    int64_t c = t->shape[1];
    int64_t sh[8] = {c};
    QObjTensor *out = q_tensor_alloc(vm, 1, sh);
    memcpy(out->data, t->data + r * c, (size_t)c * sizeof(double));
    return Q_OBJ(out);
}

static QVal qbi_tensor_slice(QVM *vm, int argc, QVal *args) {
    QObjTensor *t = q_expect_tensor(vm, argc, args, 0, "tensor_slice");
    int64_t s = q_arg_i(argc, args, 1, 0);
    int64_t e = q_arg_i(argc, args, 2, t->size);
    if (s < 0) s += t->size;
    if (e < 0) e += t->size;
    if (s < 0) s = 0;
    if (e > t->size) e = t->size;
    int64_t n = e > s ? e - s : 0;
    int64_t sh[8] = {n};
    QObjTensor *out = q_tensor_alloc(vm, 1, sh);
    if (n > 0) memcpy(out->data, t->data + s, (size_t)n * sizeof(double));
    return Q_OBJ(out);
}

/* Binary elementwise ops: supports (T, T), (T, scalar), and 2D + 1D row-bias broadcast */
static QVal q_tensor_binop(QVM *vm, int argc, QVal *args, int op, const char *name) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, name);
    if (argc < 2) q_vm_raise_str(vm, "%s: expected 2 arguments", name);
    QObjTensor *out = q_tensor_alloc(vm, a->ndim, a->shape);
    if (Q_IS_INT(args[1]) || Q_IS_FLOAT(args[1])) {
        double s = q_tensor_num(vm, args[1], name);
        for (int64_t i = 0; i < a->size; i++) {
            double x = a->data[i];
            if (op == 0) out->data[i] = x + s;
            else if (op == 1) out->data[i] = x - s;
            else if (op == 2) out->data[i] = x * s;
            else if (op == 3) out->data[i] = x / s;
            else out->data[i] = q_dpow(x, s);
        }
        return Q_OBJ(out);
    }
    QObjTensor *b = q_expect_tensor(vm, argc, args, 1, name);
    if (a->size == b->size) {
        for (int64_t i = 0; i < a->size; i++) {
            double x = a->data[i], y = b->data[i];
            if (op == 0) out->data[i] = x + y;
            else if (op == 1) out->data[i] = x - y;
            else if (op == 2) out->data[i] = x * y;
            else if (op == 3) out->data[i] = x / y;
            else out->data[i] = q_dpow(x, y);
        }
        return Q_OBJ(out);
    }
    if (a->ndim == 2 && b->ndim == 1 && a->shape[1] == b->shape[0]) {
        int64_t rows = a->shape[0], cols = a->shape[1];
        for (int64_t r = 0; r < rows; r++) {
            for (int64_t c = 0; c < cols; c++) {
                double x = a->data[r * cols + c], y = b->data[c];
                if (op == 0) out->data[r * cols + c] = x + y;
                else if (op == 1) out->data[r * cols + c] = x - y;
                else if (op == 2) out->data[r * cols + c] = x * y;
                else if (op == 3) out->data[r * cols + c] = x / y;
                else out->data[r * cols + c] = q_dpow(x, y);
            }
        }
        return Q_OBJ(out);
    }
    q_vm_raise_str(vm, "%s: incompatible tensor shapes (%" PRId64 " vs %" PRId64 ")", name, a->size, b->size);
    return Q_NIL;
}

static QVal qbi_tensor_add(QVM *vm, int argc, QVal *args) { return q_tensor_binop(vm, argc, args, 0, "tensor_add"); }
static QVal qbi_tensor_sub(QVM *vm, int argc, QVal *args) { return q_tensor_binop(vm, argc, args, 1, "tensor_sub"); }
static QVal qbi_tensor_mul(QVM *vm, int argc, QVal *args) { return q_tensor_binop(vm, argc, args, 2, "tensor_mul"); }
static QVal qbi_tensor_div(QVM *vm, int argc, QVal *args) { return q_tensor_binop(vm, argc, args, 3, "tensor_div"); }
static QVal qbi_tensor_pow(QVM *vm, int argc, QVal *args) { return q_tensor_binop(vm, argc, args, 4, "tensor_pow"); }

static QVal q_tensor_unop(QVM *vm, int argc, QVal *args, int op, const char *name) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, name);
    QObjTensor *out = q_tensor_alloc(vm, a->ndim, a->shape);
    for (int64_t i = 0; i < a->size; i++) {
        double x = a->data[i];
        switch (op) {
            case 0: out->data[i] = q_dexp(x); break;
            case 1: out->data[i] = q_dlog(x); break;
            case 2: out->data[i] = q_dsqrt(x); break;
            case 3: out->data[i] = q_dabs(x); break;
            case 4: out->data[i] = q_dtanh(x); break;
            case 5: out->data[i] = 1.0 / (1.0 + q_dexp(-x)); break;
            case 6: out->data[i] = x > 0.0 ? x : 0.0; break;
            default: out->data[i] = -x; break;
        }
    }
    return Q_OBJ(out);
}

static QVal qbi_tensor_exp(QVM *vm, int argc, QVal *args)     { return q_tensor_unop(vm, argc, args, 0, "tensor_exp"); }
static QVal qbi_tensor_log(QVM *vm, int argc, QVal *args)     { return q_tensor_unop(vm, argc, args, 1, "tensor_log"); }
static QVal qbi_tensor_sqrt(QVM *vm, int argc, QVal *args)    { return q_tensor_unop(vm, argc, args, 2, "tensor_sqrt"); }
static QVal qbi_tensor_abs(QVM *vm, int argc, QVal *args)     { return q_tensor_unop(vm, argc, args, 3, "tensor_abs"); }
static QVal qbi_tensor_tanh(QVM *vm, int argc, QVal *args)    { return q_tensor_unop(vm, argc, args, 4, "tensor_tanh"); }
static QVal qbi_tensor_sigmoid(QVM *vm, int argc, QVal *args) { return q_tensor_unop(vm, argc, args, 5, "tensor_sigmoid"); }
static QVal qbi_tensor_relu(QVM *vm, int argc, QVal *args)    { return q_tensor_unop(vm, argc, args, 6, "tensor_relu"); }
static QVal qbi_tensor_neg(QVM *vm, int argc, QVal *args)     { return q_tensor_unop(vm, argc, args, 7, "tensor_neg"); }

static QVal qbi_tensor_clip(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_clip");
    double lo = q_arg_f(argc, args, 1, 0.0);
    double hi = q_arg_f(argc, args, 2, 1.0);
    QObjTensor *out = q_tensor_alloc(vm, a->ndim, a->shape);
    for (int64_t i = 0; i < a->size; i++) {
        double x = a->data[i];
        if (x < lo) x = lo;
        if (x > hi) x = hi;
        out->data[i] = x;
    }
    return Q_OBJ(out);
}

static QVal qbi_tensor_dot(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_dot");
    QObjTensor *b = q_expect_tensor(vm, argc, args, 1, "tensor_dot");
    if (a->size != b->size) q_vm_raise_str(vm, "tensor_dot: size mismatch (%" PRId64 " vs %" PRId64 ")", a->size, b->size);
    double s = 0.0;
    for (int64_t i = 0; i < a->size; i++) s += a->data[i] * b->data[i];
    return Q_FLOAT(s);
}

static QVal qbi_tensor_matmul(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_matmul");
    QObjTensor *b = q_expect_tensor(vm, argc, args, 1, "tensor_matmul");
    if (a->ndim != 2 || b->ndim != 2) q_vm_raise_str(vm, "tensor_matmul: requires two 2D tensors");
    int64_t m = a->shape[0], k = a->shape[1], n = b->shape[1];
    if (b->shape[0] != k) q_vm_raise_str(vm, "tensor_matmul: inner dim mismatch (%" PRId64 " vs %" PRId64 ")", k, b->shape[0]);
    int64_t sh[8] = {m, n};
    QObjTensor *out = q_tensor_alloc(vm, 2, sh);
    for (int64_t i = 0; i < m; i++) {
        const double *arow = a->data + i * k;
        double *crow = out->data + i * n;
        for (int64_t p = 0; p < k; p++) {
            double aik = arow[p];
            const double *brow = b->data + p * n;
            for (int64_t j = 0; j < n; j++) crow[j] += aik * brow[j];
        }
    }
    return Q_OBJ(out);
}

static QVal qbi_tensor_sum(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_sum");
    double s = 0.0;
    for (int64_t i = 0; i < a->size; i++) s += a->data[i];
    return Q_FLOAT(s);
}

static QVal qbi_tensor_sum_axis0(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_sum_axis0");
    if (a->ndim != 2) q_vm_raise_str(vm, "tensor_sum_axis0: requires 2D tensor");
    int64_t rows = a->shape[0], cols = a->shape[1];
    int64_t sh[8] = {cols};
    QObjTensor *out = q_tensor_alloc(vm, 1, sh);
    for (int64_t r = 0; r < rows; r++)
        for (int64_t c = 0; c < cols; c++)
            out->data[c] += a->data[r * cols + c];
    return Q_OBJ(out);
}

static QVal qbi_tensor_mean(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_mean");
    if (a->size == 0) return Q_FLOAT(0.0);
    double s = 0.0;
    for (int64_t i = 0; i < a->size; i++) s += a->data[i];
    return Q_FLOAT(s / (double)a->size);
}

static QVal qbi_tensor_var(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_var");
    if (a->size == 0) return Q_FLOAT(0.0);
    double s = 0.0;
    for (int64_t i = 0; i < a->size; i++) s += a->data[i];
    double m = s / (double)a->size, v = 0.0;
    for (int64_t i = 0; i < a->size; i++) { double d = a->data[i] - m; v += d * d; }
    return Q_FLOAT(v / (double)a->size);
}

static QVal qbi_tensor_std(QVM *vm, int argc, QVal *args) {
    QVal v = qbi_tensor_var(vm, argc, args);
    return Q_FLOAT(q_dsqrt(v.as.f));
}

static QVal qbi_tensor_min(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_min");
    if (a->size == 0) q_vm_raise_str(vm, "tensor_min: empty tensor");
    double m = a->data[0];
    for (int64_t i = 1; i < a->size; i++) if (a->data[i] < m) m = a->data[i];
    return Q_FLOAT(m);
}

static QVal qbi_tensor_max(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_max");
    if (a->size == 0) q_vm_raise_str(vm, "tensor_max: empty tensor");
    double m = a->data[0];
    for (int64_t i = 1; i < a->size; i++) if (a->data[i] > m) m = a->data[i];
    return Q_FLOAT(m);
}

static QVal qbi_tensor_argmax(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_argmax");
    if (a->size == 0) q_vm_raise_str(vm, "tensor_argmax: empty tensor");
    int64_t best = 0;
    for (int64_t i = 1; i < a->size; i++) if (a->data[i] > a->data[best]) best = i;
    return Q_INT(best);
}

static QVal qbi_tensor_argmin(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_argmin");
    if (a->size == 0) q_vm_raise_str(vm, "tensor_argmin: empty tensor");
    int64_t best = 0;
    for (int64_t i = 1; i < a->size; i++) if (a->data[i] < a->data[best]) best = i;
    return Q_INT(best);
}

static QVal qbi_tensor_softmax(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_softmax");
    QObjTensor *out = q_tensor_alloc(vm, a->ndim, a->shape);
    if (a->size == 0) return Q_OBJ(out);
    int64_t rows = (a->ndim == 2) ? a->shape[0] : 1;
    int64_t cols = (a->ndim == 2) ? a->shape[1] : a->size;
    for (int64_t r = 0; r < rows; r++) {
        const double *src = a->data + r * cols;
        double *dst = out->data + r * cols;
        double mx = src[0];
        for (int64_t c = 1; c < cols; c++) if (src[c] > mx) mx = src[c];
        double sum = 0.0;
        for (int64_t c = 0; c < cols; c++) { dst[c] = q_dexp(src[c] - mx); sum += dst[c]; }
        for (int64_t c = 0; c < cols; c++) dst[c] /= sum;
    }
    return Q_OBJ(out);
}

/* Solve Ax = b via Gaussian elimination with partial pivoting */
static QVal qbi_tensor_solve(QVM *vm, int argc, QVal *args) {
    QObjTensor *A = q_expect_tensor(vm, argc, args, 0, "tensor_solve");
    QObjTensor *b = q_expect_tensor(vm, argc, args, 1, "tensor_solve");
    if (A->ndim != 2 || A->shape[0] != A->shape[1]) q_vm_raise_str(vm, "tensor_solve: A must be square 2D");
    int64_t n = A->shape[0];
    if (b->size != n) q_vm_raise_str(vm, "tensor_solve: b length mismatch");
    double *M = (double *)malloc((size_t)(n * (n + 1)) * sizeof(double));
    if (!M) { perror("malloc"); exit(1); }
    for (int64_t i = 0; i < n; i++) {
        for (int64_t j = 0; j < n; j++) M[i * (n + 1) + j] = A->data[i * n + j];
        M[i * (n + 1) + n] = b->data[i];
    }
    for (int64_t col = 0; col < n; col++) {
        int64_t piv = col;
        double best = q_dabs(M[col * (n + 1) + col]);
        for (int64_t r = col + 1; r < n; r++) {
            double v = q_dabs(M[r * (n + 1) + col]);
            if (v > best) { best = v; piv = r; }
        }
        if (best < 1e-14) { free(M); q_vm_raise_str(vm, "tensor_solve: singular matrix"); return Q_NIL; }
        if (piv != col) {
            for (int64_t j = col; j <= n; j++) {
                double tmp = M[col * (n + 1) + j];
                M[col * (n + 1) + j] = M[piv * (n + 1) + j];
                M[piv * (n + 1) + j] = tmp;
            }
        }
        double diag = M[col * (n + 1) + col];
        for (int64_t r = col + 1; r < n; r++) {
            double f = M[r * (n + 1) + col] / diag;
            for (int64_t j = col; j <= n; j++) M[r * (n + 1) + j] -= f * M[col * (n + 1) + j];
        }
    }
    int64_t sh[8] = {n};
    QObjTensor *x = q_tensor_alloc(vm, 1, sh);
    for (int64_t i = n - 1; i >= 0; i--) {
        double s = M[i * (n + 1) + n];
        for (int64_t j = i + 1; j < n; j++) s -= M[i * (n + 1) + j] * x->data[j];
        x->data[i] = s / M[i * (n + 1) + i];
    }
    free(M);
    return Q_OBJ(x);
}

/* 1D Discrete Fourier Transform (Cooley-Tukey radix-2 for powers of 2, direct DFT otherwise) */
static QVal qbi_tensor_fft(QVM *vm, int argc, QVal *args) {
    QObjTensor *a = q_expect_tensor(vm, argc, args, 0, "tensor_fft");
    int64_t n = a->size;
    int64_t sh[8] = {n};
    QObjTensor *re = q_tensor_alloc(vm, 1, sh);
    QObjTensor *im = q_tensor_alloc(vm, 1, sh);
    if (n > 0 && (n & (n - 1)) == 0) {
        for (int64_t i = 0; i < n; i++) re->data[i] = a->data[i];
        int64_t j = 0;
        for (int64_t i = 1; i < n; i++) {
            int64_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                double tr = re->data[i]; re->data[i] = re->data[j]; re->data[j] = tr;
            }
        }
        for (int64_t len = 2; len <= n; len <<= 1) {
            double ang = -6.28318530717958647692 / (double)len;
            double wlen_r = q_dcos(ang), wlen_i = q_dsin(ang);
            for (int64_t i = 0; i < n; i += len) {
                double wr = 1.0, wi = 0.0;
                for (int64_t k = 0; k < len / 2; k++) {
                    int64_t u = i + k, v = i + k + len / 2;
                    double vr = re->data[v] * wr - im->data[v] * wi;
                    double vi = re->data[v] * wi + im->data[v] * wr;
                    double ur = re->data[u], ui = im->data[u];
                    re->data[u] = ur + vr; im->data[u] = ui + vi;
                    re->data[v] = ur - vr; im->data[v] = ui - vi;
                    double nwr = wr * wlen_r - wi * wlen_i;
                    wi = wr * wlen_i + wi * wlen_r;
                    wr = nwr;
                }
            }
        }
    } else {
        for (int64_t k = 0; k < n; k++) {
            double sr = 0.0, si = 0.0;
            for (int64_t t = 0; t < n; t++) {
                double ang = -6.28318530717958647692 * (double)k * (double)t / (double)n;
                sr += a->data[t] * q_dcos(ang);
                si += a->data[t] * q_dsin(ang);
            }
            re->data[k] = sr;
            im->data[k] = si;
        }
    }
    QObjArr *pair = q_arr_new(vm, 2);
    q_arr_push(vm, pair, Q_OBJ(re));
    q_arr_push(vm, pair, Q_OBJ(im));
    return Q_OBJ(pair);
}

static void q_register_tensor_builtins(QVM *vm) {
    q_def_bi(vm, "tensor", qbi_tensor, 1);
    q_def_bi(vm, "tensor_zeros", qbi_tensor_zeros, 1);
    q_def_bi(vm, "tensor_ones", qbi_tensor_ones, 1);
    q_def_bi(vm, "tensor_full", qbi_tensor_full, 1);
    q_def_bi(vm, "tensor_arange", qbi_tensor_arange, 1);
    q_def_bi(vm, "tensor_linspace", qbi_tensor_linspace, 1);
    q_def_bi(vm, "tensor_eye", qbi_tensor_eye, 1);
    q_def_bi(vm, "tensor_rand", qbi_tensor_rand, 0);
    q_def_bi(vm, "tensor_randn", qbi_tensor_randn, 0);
    q_def_bi(vm, "tensor_shape", qbi_tensor_shape, 1);
    q_def_bi(vm, "tensor_size", qbi_tensor_size, 1);
    q_def_bi(vm, "tensor_ndim", qbi_tensor_ndim, 1);
    q_def_bi(vm, "tensor_get", qbi_tensor_get, 1);
    q_def_bi(vm, "tensor_set", qbi_tensor_set, 1);
    q_def_bi(vm, "tensor_reshape", qbi_tensor_reshape, 1);
    q_def_bi(vm, "tensor_transpose", qbi_tensor_transpose, 1);
    q_def_bi(vm, "tensor_clone", qbi_tensor_clone, 1);
    q_def_bi(vm, "tensor_to_arr", qbi_tensor_to_arr, 1);
    q_def_bi(vm, "tensor_row", qbi_tensor_row, 1);
    q_def_bi(vm, "tensor_slice", qbi_tensor_slice, 1);
    q_def_bi(vm, "tensor_add", qbi_tensor_add, 1);
    q_def_bi(vm, "tensor_sub", qbi_tensor_sub, 1);
    q_def_bi(vm, "tensor_mul", qbi_tensor_mul, 1);
    q_def_bi(vm, "tensor_div", qbi_tensor_div, 1);
    q_def_bi(vm, "tensor_pow", qbi_tensor_pow, 1);
    q_def_bi(vm, "tensor_exp", qbi_tensor_exp, 1);
    q_def_bi(vm, "tensor_log", qbi_tensor_log, 1);
    q_def_bi(vm, "tensor_sqrt", qbi_tensor_sqrt, 1);
    q_def_bi(vm, "tensor_abs", qbi_tensor_abs, 1);
    q_def_bi(vm, "tensor_tanh", qbi_tensor_tanh, 1);
    q_def_bi(vm, "tensor_sigmoid", qbi_tensor_sigmoid, 1);
    q_def_bi(vm, "tensor_relu", qbi_tensor_relu, 1);
    q_def_bi(vm, "tensor_neg", qbi_tensor_neg, 1);
    q_def_bi(vm, "tensor_clip", qbi_tensor_clip, 1);
    q_def_bi(vm, "tensor_dot", qbi_tensor_dot, 1);
    q_def_bi(vm, "tensor_matmul", qbi_tensor_matmul, 1);
    q_def_bi(vm, "tensor_sum", qbi_tensor_sum, 1);
    q_def_bi(vm, "tensor_sum_axis0", qbi_tensor_sum_axis0, 1);
    q_def_bi(vm, "tensor_mean", qbi_tensor_mean, 1);
    q_def_bi(vm, "tensor_var", qbi_tensor_var, 1);
    q_def_bi(vm, "tensor_std", qbi_tensor_std, 1);
    q_def_bi(vm, "tensor_min", qbi_tensor_min, 1);
    q_def_bi(vm, "tensor_max", qbi_tensor_max, 1);
    q_def_bi(vm, "tensor_argmax", qbi_tensor_argmax, 1);
    q_def_bi(vm, "tensor_argmin", qbi_tensor_argmin, 1);
    q_def_bi(vm, "tensor_softmax", qbi_tensor_softmax, 1);
    q_def_bi(vm, "tensor_solve", qbi_tensor_solve, 1);
    q_def_bi(vm, "tensor_fft", qbi_tensor_fft, 1);
}
