/* ===== RUNTIME, PURE-C MATH, JSON, ATTRIBUTED I/O, HTTP SOCKETS & STDLIB ===== */

static void q_vm_raise(QVM *vm, QVal err) {
    vm->has_err = 1;
    vm->err_val = err;
}

static void q_vm_raise_str(QVM *vm, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    QObjStr *s = q_str_cstr(vm, buf);
    q_vm_raise(vm, Q_OBJ(s));
}

static int q_check_pure(QVM *vm, const char *what) {
    if (vm->pure_depth > 0) {
        q_vm_raise_str(vm, "Purity violation: '%s' is forbidden inside a <pure> function", what);
        return 0;
    }
    return 1;
}

/* ===== VFS ACCESS ===== */

static const unsigned char *q_vfs_lookup(QVfs *vfs, const char *path, size_t *out_len) {
    if (!vfs || !path) return NULL;
    const char *norm = path;
    if (norm[0] == '.' && norm[1] == '/') norm += 2;
    for (int i = 0; i < vfs->count; i++) {
        const char *ep = vfs->entries[i].path;
        if (ep[0] == '.' && ep[1] == '/') ep += 2;
        if (strcmp(ep, norm) == 0 || strcmp(vfs->entries[i].path, path) == 0) {
            if (out_len) *out_len = vfs->entries[i].len;
            return vfs->entries[i].data;
        }
    }
    return NULL;
}

static char *q_read_text_disk_or_vfs(QVM *vm, const char *path, size_t *out_len) {
#ifndef _WIN32
    {
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return NULL;
    }
#endif
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 0) { fclose(f); return NULL; }
        char *buf = (char *)malloc((size_t)sz + 1);
        if (!buf) { fclose(f); return NULL; }
        size_t n = fread(buf, 1, (size_t)sz, f);
        buf[n] = '\0';
        fclose(f);
        if (out_len) *out_len = n;
        return buf;
    }
    if (vm && vm->vfs) {
        size_t vlen = 0;
        const unsigned char *vd = q_vfs_lookup(vm->vfs, path, &vlen);
        if (vd) {
            char *buf = (char *)malloc(vlen + 1);
            if (!buf) return NULL;
            memcpy(buf, vd, vlen);
            buf[vlen] = '\0';
            if (out_len) *out_len = vlen;
            return buf;
        }
    }
    return NULL;
}

/* ===== PURE-C 64-BIT DOUBLE MATH (NO -lm) ===== */

static const double Q_PI      = 3.14159265358979323846;
static const double Q_HALF_PI = 1.57079632679489661923;
static const double Q_TWO_PI  = 6.28318530717958647692;
static const double Q_LN2     = 0.69314718055994530942;
static const double Q_INV_LN2 = 1.44269504088896340736;

static double q_dabs(double x) { return x < 0.0 ? -x : x; }

static double q_dsqrt(double x) {
    if (x <= 0.0) return 0.0;
    double r = x > 1.0 ? x : 1.0;
    for (int i = 0; i < 64; i++) {
        double nr = 0.5 * (r + x / r);
        if (q_dabs(nr - r) <= r * 1e-15) { r = nr; break; }
        r = nr;
    }
    return r;
}

static double q_dsin(double x) {
    int64_t k = (int64_t)(x / Q_TWO_PI);
    x -= (double)k * Q_TWO_PI;
    if (x > Q_PI) x -= Q_TWO_PI;
    if (x < -Q_PI) x += Q_TWO_PI;
    if (x > Q_HALF_PI) x = Q_PI - x;
    if (x < -Q_HALF_PI) x = -Q_PI - x;
    double x2 = x * x, term = x, sum = x;
    for (int i = 1; i <= 12; i++) {
        term *= -x2 / ((double)(2 * i) * (double)(2 * i + 1));
        sum += term;
    }
    return sum;
}

static double q_dcos(double x) { return q_dsin(x + Q_HALF_PI); }
static double q_dtan(double x) {
    double c = q_dcos(x);
    return q_dabs(c) < 1e-15 ? 0.0 : q_dsin(x) / c;
}

static double q_datan_unit(double z) {
    if (z > 0.41421356237309505) {
        return 0.7853981633974483 + q_datan_unit((z - 1.0) / (z + 1.0));
    }
    double z2 = z * z, term = z, sum = z;
    for (int i = 1; i <= 18; i++) {
        term *= -z2;
        sum += term / (double)(2 * i + 1);
    }
    return sum;
}

static double q_datan2(double y, double x) {
    if (x == 0.0) {
        if (y > 0.0) return Q_HALF_PI;
        if (y < 0.0) return -Q_HALF_PI;
        return 0.0;
    }
    double ay = q_dabs(y), ax = q_dabs(x);
    double a = (ay <= ax) ? q_datan_unit(ay / ax) : (Q_HALF_PI - q_datan_unit(ax / ay));
    if (x < 0.0) a = Q_PI - a;
    return y < 0.0 ? -a : a;
}

static double q_dlog(double x) {
    if (x <= 0.0) return 0.0;
    int e = 0;
    while (x >= 2.0) { x *= 0.5; e++; }
    while (x < 1.0) { x *= 2.0; e--; }
    double y = (x - 1.0) / (x + 1.0), y2 = y * y, term = y, sum = y;
    for (int i = 1; i <= 20; i++) {
        term *= y2;
        sum += term / (double)(2 * i + 1);
    }
    return 2.0 * sum + (double)e * Q_LN2;
}

static double q_dexp(double x) {
    if (x > 709.0) x = 709.0;
    if (x < -709.0) return 0.0;
    int k = (int)(x * Q_INV_LN2 + (x >= 0.0 ? 0.5 : -0.5));
    double r = x - (double)k * Q_LN2;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 18; i++) { term *= r / (double)i; sum += term; }
    if (k >= 0) { while (k-- > 0) sum *= 2.0; }
    else { while (k++ < 0) sum *= 0.5; }
    return sum;
}

static double q_dpow(double base, double ex) {
    if (ex == 0.0) return 1.0;
    int64_t ie = (int64_t)ex;
    if ((double)ie == ex && ie >= -1024 && ie <= 1024) {
        double res = 1.0, b = base;
        int64_t n = ie < 0 ? -ie : ie;
        while (n > 0) {
            if (n & 1) res *= b;
            b *= b;
            n >>= 1;
        }
        return ie < 0 ? (res == 0.0 ? 0.0 : 1.0 / res) : res;
    }
    if (base <= 0.0) return 0.0;
    return q_dexp(ex * q_dlog(base));
}

static int64_t q_dfloor(double x) { int64_t i = (int64_t)x; return (x < (double)i) ? i - 1 : i; }
static int64_t q_dceil(double x)  { int64_t i = (int64_t)x; return (x > (double)i) ? i + 1 : i; }
static int64_t q_dround(double x) { return (int64_t)(x >= 0.0 ? x + 0.5 : x - 0.5); }

/* ===== JSON PARSER & SERIALIZER ===== */

static void q_json_esc_into(QSB *sb, const char *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '"') qsb_adds(sb, "\\\"");
        else if (c == '\\') qsb_adds(sb, "\\\\");
        else if (c == '\n') qsb_adds(sb, "\\n");
        else if (c == '\r') qsb_adds(sb, "\\r");
        else if (c == '\t') qsb_adds(sb, "\\t");
        else if (c < 0x20) { char u[8]; snprintf(u, sizeof(u), "\\u%04x", c); qsb_adds(sb, u); }
        else qsb_add(sb, (const char *)&c, 1);
    }
}

static void q_json_ser(QSB *sb, QVal v, int depth) {
    if (depth > 32) { qsb_adds(sb, "null"); return; }
    char tmp[64];
    switch (v.tag) {
        case QVAL_NIL:   qsb_adds(sb, "null"); break;
        case QVAL_BOOL:  qsb_adds(sb, v.as.b ? "true" : "false"); break;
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
        case QVAL_OBJ: {
            QObj *o = v.as.o;
            if (!o) { qsb_adds(sb, "null"); break; }
            if (o->type == QOBJ_STR) {
                QObjStr *s = (QObjStr *)o;
                qsb_add(sb, "\"", 1);
                q_json_esc_into(sb, s->data, (size_t)s->len);
                qsb_add(sb, "\"", 1);
            } else if (o->type == QOBJ_ARR) {
                QObjArr *a = (QObjArr *)o;
                qsb_add(sb, "[", 1);
                for (int64_t i = 0; i < a->len; i++) {
                    if (i > 0) qsb_add(sb, ",", 1);
                    q_json_ser(sb, a->data[i], depth + 1);
                }
                qsb_add(sb, "]", 1);
            } else if (o->type == QOBJ_TUPLE) {
                QObjTuple *t = (QObjTuple *)o;
                qsb_add(sb, "[", 1);
                for (int64_t i = 0; i < t->len; i++) {
                    if (i > 0) qsb_add(sb, ",", 1);
                    q_json_ser(sb, t->items[i], depth + 1);
                }
                qsb_add(sb, "]", 1);
            } else if (o->type == QOBJ_MAP) {
                QObjMap *m = (QObjMap *)o;
                qsb_add(sb, "{", 1);
                int first = 1;
                for (int64_t i = 0; i < m->cap; i++) {
                    if (!m->entries[i].used || m->entries[i].tomb) continue;
                    if (!first) qsb_add(sb, ",", 1);
                    first = 0;
                    qsb_add(sb, "\"", 1);
                    q_json_esc_into(sb, m->entries[i].key->data, (size_t)m->entries[i].key->len);
                    qsb_adds(sb, "\":");
                    q_json_ser(sb, m->entries[i].val, depth + 1);
                }
                qsb_add(sb, "}", 1);
            } else if (o->type == QOBJ_INSTANCE) {
                QObjInstance *in = (QObjInstance *)o;
                qsb_add(sb, "{", 1);
                for (int i = 0; i < in->def->fcount; i++) {
                    if (i > 0) qsb_add(sb, ",", 1);
                    qsb_add(sb, "\"", 1);
                    q_json_esc_into(sb, in->def->fields[i].name->data, (size_t)in->def->fields[i].name->len);
                    qsb_adds(sb, "\":");
                    q_json_ser(sb, in->fields[i], depth + 1);
                }
                qsb_add(sb, "}", 1);
            } else {
                qsb_adds(sb, "null");
            }
            break;
        }
    }
}

static QObjStr *q_json_stringify_val(QVM *vm, QVal v) {
    QSB sb;
    qsb_init(&sb);
    q_json_ser(&sb, v, 0);
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return r;
}

typedef struct { QVM *vm; const char *p; const char *end; } QJP;

static void qjp_ws(QJP *j) {
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n')) j->p++;
}

static QObjStr *qjp_str(QJP *j) {
    if (j->p >= j->end || *j->p != '"') return q_str_cstr(j->vm, "");
    j->p++;
    QSB sb; qsb_init(&sb);
    while (j->p < j->end && *j->p != '"') {
        char c = *j->p++;
        if (c == '\\' && j->p < j->end) {
            char e = *j->p++;
            if (e == 'n') c = '\n';
            else if (e == 't') c = '\t';
            else if (e == 'r') c = '\r';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'u' && j->p + 4 <= j->end) {
                char hx[5]; memcpy(hx, j->p, 4); hx[4] = '\0'; j->p += 4;
                unsigned long cp = strtoul(hx, NULL, 16);
                if (cp < 0x80) c = (char)cp;
                else if (cp < 0x800) {
                    char u[2] = { (char)(0xC0 | (cp >> 6)), (char)(0x80 | (cp & 0x3F)) };
                    qsb_add(&sb, u, 2); continue;
                } else {
                    char u[3] = { (char)(0xE0 | (cp >> 12)), (char)(0x80 | ((cp >> 6) & 0x3F)), (char)(0x80 | (cp & 0x3F)) };
                    qsb_add(&sb, u, 3); continue;
                }
            } else c = e;
        }
        qsb_add(&sb, &c, 1);
    }
    if (j->p < j->end && *j->p == '"') j->p++;
    QObjStr *r = q_str_new(j->vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return r;
}

static QVal qjp_val(QJP *j, int depth) {
    if (depth > 48) return Q_NIL;
    qjp_ws(j);
    if (j->p >= j->end) return Q_NIL;
    char c = *j->p;
    if (c == '"') return Q_OBJ(qjp_str(j));
    if (c == '{') {
        j->p++;
        QObjMap *m = q_map_new(j->vm);
        q_push_root(j->vm, (QObj *)m);
        qjp_ws(j);
        if (j->p < j->end && *j->p == '}') { j->p++; q_pop_roots(j->vm, 1); return Q_OBJ(m); }
        while (j->p < j->end) {
            qjp_ws(j);
            if (*j->p != '"') break;
            QObjStr *k = qjp_str(j);
            q_push_root(j->vm, (QObj *)k);
            qjp_ws(j);
            if (j->p < j->end && *j->p == ':') j->p++;
            QVal v = qjp_val(j, depth + 1);
            q_map_set(j->vm, m, k, v);
            q_pop_roots(j->vm, 1);
            qjp_ws(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == '}') { j->p++; break; }
            break;
        }
        q_pop_roots(j->vm, 1);
        return Q_OBJ(m);
    }
    if (c == '[') {
        j->p++;
        QObjArr *a = q_arr_new(j->vm, 0);
        q_push_root(j->vm, (QObj *)a);
        qjp_ws(j);
        if (j->p < j->end && *j->p == ']') { j->p++; q_pop_roots(j->vm, 1); return Q_OBJ(a); }
        while (j->p < j->end) {
            QVal v = qjp_val(j, depth + 1);
            q_arr_push(j->vm, a, v);
            qjp_ws(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == ']') { j->p++; break; }
            break;
        }
        q_pop_roots(j->vm, 1);
        return Q_OBJ(a);
    }
    if (j->end - j->p >= 4 && !memcmp(j->p, "true", 4)) { j->p += 4; return Q_BOOL(1); }
    if (j->end - j->p >= 5 && !memcmp(j->p, "false", 5)) { j->p += 5; return Q_BOOL(0); }
    if (j->end - j->p >= 4 && !memcmp(j->p, "null", 4)) { j->p += 4; return Q_NIL; }
    if (c == '-' || isdigit((unsigned char)c)) {
        const char *ns = j->p;
        int is_f = 0;
        if (*j->p == '-') j->p++;
        while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++;
        if (j->p < j->end && *j->p == '.') { is_f = 1; j->p++; while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++; }
        if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
            is_f = 1; j->p++;
            if (j->p < j->end && (*j->p == '+' || *j->p == '-')) j->p++;
            while (j->p < j->end && isdigit((unsigned char)*j->p)) j->p++;
        }
        if (is_f) return Q_FLOAT(strtod(ns, NULL));
        return Q_INT((int64_t)strtoll(ns, NULL, 10));
    }
    return Q_NIL;
}

static QVal q_json_parse_str(QVM *vm, const char *s, size_t len) {
    QJP j = { vm, s, s + len };
    return qjp_val(&j, 0);
}

static QVal q_json_path_lookup(QVM *vm, const char *js, size_t jlen, const char *path) {
    QVal cur = q_json_parse_str(vm, js, jlen);
    const char *kp = path;
    while (*kp) {
        const char *dot = strchr(kp, '.');
        size_t kl = dot ? (size_t)(dot - kp) : strlen(kp);
        if (Q_IS_OBJ_TYPE(cur, QOBJ_MAP)) {
            QObjStr *k = q_str_new(vm, kp, (int64_t)kl);
            QVal next = Q_NIL;
            if (!q_map_get((QObjMap *)cur.as.o, k, &next)) return Q_NIL;
            cur = next;
        } else if (Q_IS_OBJ_TYPE(cur, QOBJ_ARR)) {
            int64_t idx = (int64_t)strtoll(kp, NULL, 10);
            QObjArr *a = (QObjArr *)cur.as.o;
            if (idx < 0 || idx >= a->len) return Q_NIL;
            cur = a->data[idx];
        } else {
            return Q_NIL;
        }
        if (!dot) break;
        kp = dot + 1;
    }
    return cur;
}

/* ===== ATTRIBUTED SIGNAL I/O (~>> and <<~) ===== */

static const char *q_ansi_code(const char *name) {
    if (!strcmp(name, "red")) return "\033[31m";
    if (!strcmp(name, "green")) return "\033[32m";
    if (!strcmp(name, "yellow")) return "\033[33m";
    if (!strcmp(name, "blue")) return "\033[34m";
    if (!strcmp(name, "magenta")) return "\033[35m";
    if (!strcmp(name, "cyan")) return "\033[36m";
    if (!strcmp(name, "white")) return "\033[37m";
    if (!strcmp(name, "gray")) return "\033[90m";
    if (!strcmp(name, "bold")) return "\033[1m";
    return NULL;
}

static void q_emit_val(QVM *vm, QVal val, int attr_count, QVal *attrs) {
    if (!q_check_pure(vm, "~>>")) return;
    const char *tag = NULL, *color = NULL, *end_s = "\n", *sep = NULL, *to = "out";
    int show_time = 0, as_json = 0;
    int64_t repeat = 1, pad = 0;

    for (int i = 0; i < attr_count; i++) {
        QVal kv = attrs[i * 2], vv = attrs[i * 2 + 1];
        if (!Q_IS_OBJ_TYPE(kv, QOBJ_STR)) continue;
        const char *k = ((QObjStr *)kv.as.o)->data;
        if (!strcmp(k, "tag")) tag = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "color")) color = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "end")) end_s = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "sep")) sep = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "to")) to = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "time")) show_time = q_val_truthy(vv);
        else if (!strcmp(k, "json")) as_json = q_val_truthy(vv);
        else if (!strcmp(k, "repeat")) repeat = Q_IS_INT(vv) ? vv.as.i : (int64_t)q_as_double(vv);
        else if (!strcmp(k, "pad")) pad = Q_IS_INT(vv) ? vv.as.i : (int64_t)q_as_double(vv);
    }
    if (repeat < 0) repeat = 0;
    if (repeat > 100000) repeat = 100000;

    QSB body; qsb_init(&body);
    if (as_json) {
        QObjStr *js = q_json_stringify_val(vm, val);
        qsb_add(&body, js->data, (size_t)js->len);
    } else if (sep != NULL && Q_IS_OBJ_TYPE(val, QOBJ_TUPLE)) {
        QObjTuple *t = (QObjTuple *)val.as.o;
        for (int64_t i = 0; i < t->len; i++) {
            if (i > 0) qsb_adds(&body, sep);
            qsb_fmt_val(&body, t->items[i], 0, 0);
        }
    } else {
        qsb_fmt_val(&body, val, 0, 0);
    }

    QSB full; qsb_init(&full);
    if (show_time) {
        char tb[48];
        snprintf(tb, sizeof(tb), "[+%" PRId64 "ms] ", q_raw_time_ms() - vm->start_ms);
        qsb_adds(&full, tb);
    }
    if (tag && tag[0]) {
        qsb_add(&full, "[", 1);
        qsb_adds(&full, tag);
        qsb_adds(&full, "] ");
    }
    const char *ansi = color ? q_ansi_code(color) : NULL;
    if (ansi) qsb_adds(&full, ansi);

    int64_t abs_pad = pad < 0 ? -pad : pad;
    int64_t pad_n = (abs_pad > (int64_t)body.len) ? abs_pad - (int64_t)body.len : 0;
    if (pad > 0) { for (int64_t i = 0; i < pad_n; i++) qsb_add(&full, " ", 1); }
    for (int64_t r = 0; r < repeat; r++) qsb_add(&full, body.buf, body.len);
    if (pad < 0) { for (int64_t i = 0; i < pad_n; i++) qsb_add(&full, " ", 1); }

    if (ansi) qsb_adds(&full, "\033[0m");
    qsb_adds(&full, end_s);

    if (!strcmp(to, "err")) {
        fwrite(full.buf, 1, full.len, stderr);
        fflush(stderr);
    } else if (!strncmp(to, "file!:", 6)) {
        FILE *f = fopen(to + 6, "wb");
        if (f) { fwrite(full.buf, 1, full.len, f); fclose(f); }
    } else if (!strncmp(to, "file:", 5)) {
        FILE *f = fopen(to + 5, "ab");
        if (f) { fwrite(full.buf, 1, full.len, f); fclose(f); }
    } else {
        fwrite(full.buf, 1, full.len, stdout);
        fflush(stdout);
    }
    free(body.buf);
    free(full.buf);
}

static QVal q_recv_val(QVM *vm, int attr_count, QVal *attrs) {
    if (!q_check_pure(vm, "<<~")) return Q_NIL;
    const char *prompt = NULL, *as_type = "str";
    int has_def = 0;
    QVal def_val = Q_NIL;

    for (int i = 0; i < attr_count; i++) {
        QVal kv = attrs[i * 2], vv = attrs[i * 2 + 1];
        if (!Q_IS_OBJ_TYPE(kv, QOBJ_STR)) continue;
        const char *k = ((QObjStr *)kv.as.o)->data;
        if (!strcmp(k, "prompt")) prompt = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "as")) as_type = q_val_to_str(vm, vv, 0)->data;
        else if (!strcmp(k, "default")) { has_def = 1; def_val = vv; }
    }
    if (prompt) { fputs(prompt, stdout); fflush(stdout); }
    char buf[8192];
    if (!fgets(buf, sizeof(buf), stdin)) {
        return has_def ? def_val : Q_OBJ(q_str_cstr(vm, ""));
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
    if (len == 0 && has_def) return def_val;
    if (!strcmp(as_type, "int")) return Q_INT((int64_t)strtoll(buf, NULL, 10));
    if (!strcmp(as_type, "float")) return Q_FLOAT(strtod(buf, NULL));
    return Q_OBJ(q_str_new(vm, buf, (int64_t)len));
}

/* ===== PURE-C HTTP/1.1 CLIENT + OPTIONAL DYNAMIC TLS ===== */

static void q_net_init(void) {
#ifdef _WIN32
    static int done = 0;
    if (!done) { WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa); done = 1; }
#else
    static int done = 0;
    if (!done) { signal(SIGPIPE, SIG_IGN); done = 1; }
#endif
}

typedef struct {
    int is_https;
    char host[256];
    char port[16];
    char path[2048];
} QParsedUrl;

static int q_parse_url(const char *url, QParsedUrl *u) {
    memset(u, 0, sizeof(*u));
    const char *p = url;
    if (!strncmp(p, "http://", 7)) { u->is_https = 0; p += 7; strcpy(u->port, "80"); }
    else if (!strncmp(p, "https://", 8)) { u->is_https = 1; p += 8; strcpy(u->port, "443"); }
    else return 0;

    const char *sl = strchr(p, '/');
    size_t hlen = sl ? (size_t)(sl - p) : strlen(p);
    const char *col = memchr(p, ':', hlen);
    if (col) {
        size_t nl = (size_t)(col - p);
        if (nl >= sizeof(u->host)) nl = sizeof(u->host) - 1;
        memcpy(u->host, p, nl); u->host[nl] = '\0';
        size_t pl = hlen - nl - 1;
        if (pl >= sizeof(u->port)) pl = sizeof(u->port) - 1;
        memcpy(u->port, col + 1, pl); u->port[pl] = '\0';
    } else {
        if (hlen >= sizeof(u->host)) hlen = sizeof(u->host) - 1;
        memcpy(u->host, p, hlen); u->host[hlen] = '\0';
    }
    if (sl) snprintf(u->path, sizeof(u->path), "%s", sl);
    else strcpy(u->path, "/");
    return u->host[0] != '\0';
}

static q_sock_t q_tcp_connect(const char *host, const char *port) {
    q_net_init();
    struct addrinfo hints, *res = NULL, *it = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) return Q_BAD_SOCK;
    q_sock_t fd = Q_BAD_SOCK;
    for (it = res; it; it = it->ai_next) {
        fd = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (fd == Q_BAD_SOCK) continue;
#ifdef _WIN32
        DWORD tv = 10000;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
#else
        struct timeval tv = { 10, 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
        if (connect(fd, it->ai_addr, (int)it->ai_addrlen) == 0) break;
        q_close_sock(fd);
        fd = Q_BAD_SOCK;
    }
    freeaddrinfo(res);
    return fd;
}

static char *q_decode_chunked(const char *src, size_t len, size_t *out_len) {
    QSB out; qsb_init(&out);
    const char *p = src, *end = src + len;
    while (p < end) {
        const char *rn = strstr(p, "\r\n");
        if (!rn || rn >= end) break;
        unsigned long chunk_sz = strtoul(p, NULL, 16);
        p = rn + 2;
        if (chunk_sz == 0) break;
        if (p + chunk_sz > end) chunk_sz = (unsigned long)(end - p);
        qsb_add(&out, p, chunk_sz);
        p += chunk_sz;
        if (p + 2 <= end && p[0] == '\r' && p[1] == '\n') p += 2;
    }
    *out_len = out.len;
    return out.buf;
}

static int q_http_parse_response(const char *raw, size_t raw_len, int *out_status, char **out_body, size_t *out_blen, char *out_loc, size_t loc_cap) {
    *out_status = 0;
    *out_body = NULL;
    *out_blen = 0;
    if (out_loc && loc_cap > 0) out_loc[0] = '\0';
    const char *sep = NULL;
    for (size_t i = 0; i + 3 < raw_len; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            sep = raw + i; break;
        }
    }
    if (!sep) return 0;
    sscanf(raw, "HTTP/%*s %d", out_status);
    int chunked = 0;
    const char *p = raw;
    while (p < sep) {
        const char *nl = strstr(p, "\r\n");
        if (!nl || nl > sep) nl = sep;
        if (!strncasecmp(p, "Transfer-Encoding:", 18) && strstr(p, "chunked") && strstr(p, "chunked") < nl)
            chunked = 1;
        if (out_loc && !strncasecmp(p, "Location:", 9)) {
            const char *lp = p + 9;
            while (lp < nl && (*lp == ' ' || *lp == '\t')) lp++;
            size_t ll = (size_t)(nl - lp);
            if (ll >= loc_cap) ll = loc_cap - 1;
            memcpy(out_loc, lp, ll); out_loc[ll] = '\0';
        }
        p = nl + 2;
    }
    const char *bp = sep + 4;
    size_t blen = raw_len - (size_t)(bp - raw);
    if (chunked) {
        *out_body = q_decode_chunked(bp, blen, out_blen);
    } else {
        *out_body = (char *)malloc(blen + 1);
        memcpy(*out_body, bp, blen);
        (*out_body)[blen] = '\0';
        *out_blen = blen;
    }
    return 1;
}

#ifndef _WIN32
/* Optional dynamic OpenSSL TLS for https:// without compile-time -lssl */
typedef void *(*ssl_fn_ctx_new)(const void *);
typedef const void *(*ssl_fn_method)(void);
typedef void (*ssl_fn_ctx_free)(void *);
typedef void *(*ssl_fn_new)(void *);
typedef void (*ssl_fn_free)(void *);
typedef int (*ssl_fn_set_fd)(void *, int);
typedef int (*ssl_fn_connect)(void *);
typedef int (*ssl_fn_write)(void *, const void *, int);
typedef int (*ssl_fn_read)(void *, void *, int);
typedef long (*ssl_fn_ctrl)(void *, int, long, void *);

static int q_https_exchange(const QParsedUrl *u, const char *req, size_t req_len, char **out_raw, size_t *out_len) {
    static void *lib = NULL;
    static int tried = 0;
    static ssl_fn_method f_method = NULL;
    static ssl_fn_ctx_new f_ctx_new = NULL;
    static ssl_fn_ctx_free f_ctx_free = NULL;
    static ssl_fn_new f_new = NULL;
    static ssl_fn_free f_free = NULL;
    static ssl_fn_set_fd f_set_fd = NULL;
    static ssl_fn_connect f_connect = NULL;
    static ssl_fn_write f_write = NULL;
    static ssl_fn_read f_read = NULL;
    static ssl_fn_ctrl f_ctrl = NULL;
    if (!tried) {
        tried = 1;
        const char *cands[] = { "libssl.so.4", "libssl.so.3", "libssl.so.1.1", "libssl.so", "libssl.dylib", NULL };
        for (int i = 0; cands[i] && !lib; i++) lib = dlopen(cands[i], RTLD_LAZY);
        if (lib) {
            f_method = (ssl_fn_method)dlsym(lib, "TLS_client_method");
            f_ctx_new = (ssl_fn_ctx_new)dlsym(lib, "SSL_CTX_new");
            f_ctx_free = (ssl_fn_ctx_free)dlsym(lib, "SSL_CTX_free");
            f_new = (ssl_fn_new)dlsym(lib, "SSL_new");
            f_free = (ssl_fn_free)dlsym(lib, "SSL_free");
            f_set_fd = (ssl_fn_set_fd)dlsym(lib, "SSL_set_fd");
            f_connect = (ssl_fn_connect)dlsym(lib, "SSL_connect");
            f_write = (ssl_fn_write)dlsym(lib, "SSL_write");
            f_read = (ssl_fn_read)dlsym(lib, "SSL_read");
            f_ctrl = (ssl_fn_ctrl)dlsym(lib, "SSL_ctrl");
        }
    }
    if (!lib || !f_method || !f_ctx_new || !f_new || !f_set_fd || !f_connect || !f_write || !f_read)
        return 0;

    q_sock_t fd = q_tcp_connect(u->host, u->port);
    if (fd == Q_BAD_SOCK) return 0;
    void *ctx = f_ctx_new(f_method());
    if (!ctx) { q_close_sock(fd); return 0; }
    void *ssl = f_new(ctx);
    if (!ssl) { f_ctx_free(ctx); q_close_sock(fd); return 0; }
    if (f_ctrl) f_ctrl(ssl, 55 /* SSL_CTRL_SET_TLSEXT_HOSTNAME */, 0 /* TLSEXT_NAMETYPE_host_name */, (void *)u->host);
    f_set_fd(ssl, fd);
    if (f_connect(ssl) != 1) {
        f_free(ssl); f_ctx_free(ctx); q_close_sock(fd); return 0;
    }
    size_t sent = 0;
    while (sent < req_len) {
        int n = f_write(ssl, req + sent, (int)(req_len - sent));
        if (n <= 0) break;
        sent += (size_t)n;
    }
    QSB resp; qsb_init(&resp);
    char tmp[4096];
    int n;
    while ((n = f_read(ssl, tmp, sizeof(tmp))) > 0) qsb_add(&resp, tmp, (size_t)n);
    f_free(ssl);
    f_ctx_free(ctx);
    q_close_sock(fd);
    *out_raw = resp.buf;
    *out_len = resp.len;
    return 1;
}
#endif

#ifdef _WIN32
/* Dynamic WinHTTP loader for zero-dependency native HTTPS on Windows */
typedef void *QHINTERNET;
typedef unsigned short QINTERNET_PORT;
typedef QHINTERNET (WINAPI *q_wh_open_fn)(const wchar_t *, DWORD, const wchar_t *, const wchar_t *, DWORD);
typedef QHINTERNET (WINAPI *q_wh_conn_fn)(QHINTERNET, const wchar_t *, QINTERNET_PORT, DWORD);
typedef QHINTERNET (WINAPI *q_wh_oreq_fn)(QHINTERNET, const wchar_t *, const wchar_t *, const wchar_t *, const wchar_t *, const wchar_t **, DWORD);
typedef BOOL (WINAPI *q_wh_ahdr_fn)(QHINTERNET, const wchar_t *, DWORD, DWORD);
typedef BOOL (WINAPI *q_wh_send_fn)(QHINTERNET, const wchar_t *, DWORD, void *, DWORD, DWORD, DWORD_PTR);
typedef BOOL (WINAPI *q_wh_recv_fn)(QHINTERNET, void *);
typedef BOOL (WINAPI *q_wh_qhdr_fn)(QHINTERNET, DWORD, const wchar_t *, void *, DWORD *, DWORD *);
typedef BOOL (WINAPI *q_wh_qava_fn)(QHINTERNET, DWORD *);
typedef BOOL (WINAPI *q_wh_read_fn)(QHINTERNET, void *, DWORD, DWORD *);
typedef BOOL (WINAPI *q_wh_clos_fn)(QHINTERNET);

static wchar_t *q_utf8_to_wide(const char *s) {
    if (!s) s = "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static int q_winhttp_do(QVM *vm, const char *method, const QParsedUrl *u,
                        const char *body, size_t blen, QObjMap *headers,
                        int *out_status, char **out_body, size_t *out_blen) {
    static HMODULE hwh = NULL;
    static int tried = 0;
    static q_wh_open_fn f_open = NULL;
    static q_wh_conn_fn f_conn = NULL;
    static q_wh_oreq_fn f_oreq = NULL;
    static q_wh_ahdr_fn f_ahdr = NULL;
    static q_wh_send_fn f_send = NULL;
    static q_wh_recv_fn f_recv = NULL;
    static q_wh_qhdr_fn f_qhdr = NULL;
    static q_wh_qava_fn f_qava = NULL;
    static q_wh_read_fn f_read = NULL;
    static q_wh_clos_fn f_clos = NULL;
    if (!tried) {
        tried = 1;
        hwh = LoadLibraryA("winhttp.dll");
        if (hwh) {
            f_open = (q_wh_open_fn)GetProcAddress(hwh, "WinHttpOpen");
            f_conn = (q_wh_conn_fn)GetProcAddress(hwh, "WinHttpConnect");
            f_oreq = (q_wh_oreq_fn)GetProcAddress(hwh, "WinHttpOpenRequest");
            f_ahdr = (q_wh_ahdr_fn)GetProcAddress(hwh, "WinHttpAddRequestHeaders");
            f_send = (q_wh_send_fn)GetProcAddress(hwh, "WinHttpSendRequest");
            f_recv = (q_wh_recv_fn)GetProcAddress(hwh, "WinHttpReceiveResponse");
            f_qhdr = (q_wh_qhdr_fn)GetProcAddress(hwh, "WinHttpQueryHeaders");
            f_qava = (q_wh_qava_fn)GetProcAddress(hwh, "WinHttpQueryDataAvailable");
            f_read = (q_wh_read_fn)GetProcAddress(hwh, "WinHttpReadData");
            f_clos = (q_wh_clos_fn)GetProcAddress(hwh, "WinHttpCloseHandle");
        }
    }
    if (!hwh || !f_open || !f_conn || !f_oreq || !f_send || !f_recv || !f_qhdr || !f_qava || !f_read || !f_clos)
        return 0;

    wchar_t *whost = q_utf8_to_wide(u->host);
    wchar_t *wpath = q_utf8_to_wide(u->path);
    wchar_t *wmeth = q_utf8_to_wide(method);
    QINTERNET_PORT port = (QINTERNET_PORT)atoi(u->port);
    if (!port) port = u->is_https ? 443 : 80;

    QHINTERNET hses = f_open(L"Q'otro/1.1", 0 /* WINHTTP_ACCESS_TYPE_DEFAULT_PROXY */, NULL, NULL, 0);
    QHINTERNET hcon = hses ? f_conn(hses, whost, port, 0) : NULL;
    DWORD flags = u->is_https ? 0x00800000u /* WINHTTP_FLAG_SECURE */ : 0;
    QHINTERNET hreq = hcon ? f_oreq(hcon, wmeth, wpath, NULL, NULL, NULL, flags) : NULL;
    free(whost); free(wpath); free(wmeth);
    if (!hreq) {
        if (hcon) f_clos(hcon);
        if (hses) f_clos(hses);
        return 0;
    }

    if (headers && f_ahdr) {
        for (int64_t i = 0; i < headers->cap; i++) {
            if (!headers->entries[i].used || headers->entries[i].tomb) continue;
            QObjStr *hv = q_val_to_str(vm, headers->entries[i].val, 0);
            size_t hlen = (size_t)headers->entries[i].key->len + (size_t)hv->len + 8;
            char *hl = (char *)malloc(hlen);
            snprintf(hl, hlen, "%s: %s\r\n", headers->entries[i].key->data, hv->data);
            wchar_t *whl = q_utf8_to_wide(hl);
            if (whl) { f_ahdr(hreq, whl, (DWORD)-1, 0x20000000u /* WINHTTP_ADDREQ_FLAG_ADD */); free(whl); }
            free(hl);
        }
    }
    BOOL ok = f_send(hreq, NULL, 0, blen > 0 ? (void *)body : NULL, (DWORD)blen, (DWORD)blen, 0);
    if (ok) ok = f_recv(hreq, NULL);
    if (!ok) { f_clos(hreq); f_clos(hcon); f_clos(hses); return 0; }

    DWORD status = 0, st_sz = sizeof(status);
    f_qhdr(hreq, 0x20000000u | 19u /* WINHTTP_QUERY_FLAG_NUMBER | WINHTTP_QUERY_STATUS_CODE */,
           NULL, &status, &st_sz, NULL);
    *out_status = (int)status;

    QSB resp; qsb_init(&resp);
    for (;;) {
        DWORD avail = 0;
        if (!f_qava(hreq, &avail) || avail == 0) break;
        char *tmp = (char *)malloc(avail);
        DWORD read_n = 0;
        if (f_read(hreq, tmp, avail, &read_n) && read_n > 0) qsb_add(&resp, tmp, (size_t)read_n);
        free(tmp);
        if (read_n == 0) break;
    }
    f_clos(hreq); f_clos(hcon); f_clos(hses);
    *out_body = resp.buf;
    *out_blen = resp.len;
    return 1;
}
#endif

static QVal q_http_do(QVM *vm, const char *method, const char *url, const char *body, size_t blen, QObjMap *headers) {
    char cur_url[2300];
    snprintf(cur_url, sizeof(cur_url), "%s", url);

    int status = 0;
    char *rbody = NULL;
    size_t rblen = 0;

    for (int redir = 0; redir < 5; redir++) {
        QParsedUrl u;
        if (!q_parse_url(cur_url, &u)) break;

        QSB req; qsb_init(&req);
        qsb_adds(&req, method); qsb_add(&req, " ", 1);
        qsb_adds(&req, u.path); qsb_adds(&req, " HTTP/1.1\r\nHost: ");
        qsb_adds(&req, u.host); qsb_adds(&req, "\r\nUser-Agent: Q'otro/1.0\r\nConnection: close\r\n");
        int has_ct = 0;
        if (headers) {
            for (int64_t i = 0; i < headers->cap; i++) {
                if (!headers->entries[i].used || headers->entries[i].tomb) continue;
                const char *hk = headers->entries[i].key->data;
                if (!strncasecmp(hk, "Content-Type", 12)) has_ct = 1;
                QObjStr *hv = q_val_to_str(vm, headers->entries[i].val, 0);
                qsb_adds(&req, hk); qsb_adds(&req, ": ");
                qsb_add(&req, hv->data, (size_t)hv->len); qsb_adds(&req, "\r\n");
            }
        }
        if (blen > 0) {
            if (!has_ct) qsb_adds(&req, "Content-Type: application/json\r\n");
            char cl[48]; snprintf(cl, sizeof(cl), "Content-Length: %zu\r\n", blen);
            qsb_adds(&req, cl);
        }
        qsb_adds(&req, "\r\n");
        if (blen > 0) qsb_add(&req, body, blen);

        char *raw = NULL; size_t raw_len = 0;
        int ok = 0;
        if (u.is_https) {
#ifndef _WIN32
            ok = q_https_exchange(&u, req.buf, req.len, &raw, &raw_len);
#else
            free(req.buf);
            if (q_winhttp_do(vm, method, &u, body, blen, headers, &status, &rbody, &rblen)) break;
            break;
#endif
        } else {
            q_sock_t fd = q_tcp_connect(u.host, u.port);
            if (fd != Q_BAD_SOCK) {
                size_t sent = 0;
                while (sent < req.len) {
#ifdef _WIN32
                    int n = send(fd, req.buf + sent, (int)(req.len - sent), 0);
#else
                    ssize_t n = send(fd, req.buf + sent, req.len - sent, 0);
#endif
                    if (n <= 0) break;
                    sent += (size_t)n;
                }
                QSB resp; qsb_init(&resp);
                char tmp[4096];
                for (;;) {
#ifdef _WIN32
                    int n = recv(fd, tmp, (int)sizeof(tmp), 0);
#else
                    ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
#endif
                    if (n <= 0) break;
                    qsb_add(&resp, tmp, (size_t)n);
                }
                q_close_sock(fd);
                raw = resp.buf; raw_len = resp.len; ok = 1;
            }
        }
        free(req.buf);
        if (!ok || !raw) { free(raw); break; }

        char loc[2048];
        free(rbody); rbody = NULL; rblen = 0;
        q_http_parse_response(raw, raw_len, &status, &rbody, &rblen, loc, sizeof(loc));
        free(raw);
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && loc[0]) {
            if (loc[0] == '/')
                snprintf(cur_url, sizeof(cur_url), "%s://%s%s", u.is_https ? "https" : "http", u.host, loc);
            else
                snprintf(cur_url, sizeof(cur_url), "%s", loc);
            continue;
        }
        break;
    }

    QObjMap *res = q_map_new(vm);
    q_push_root(vm, (QObj *)res);
    q_map_set(vm, res, q_str_cstr(vm, "status"), Q_INT(status));
    q_map_set(vm, res, q_str_cstr(vm, "body"), Q_OBJ(q_str_new(vm, rbody ? rbody : "", (int64_t)rblen)));
    q_pop_roots(vm, 1);
    free(rbody);
    return Q_OBJ(res);
}

/* ===== BUILT-IN HTTP SERVER ===== */

#define Q_MAX_SRVS 32
#define Q_MAX_REQS 64
static q_sock_t q_srvs[Q_MAX_SRVS];
static int q_srv_count = 0;
typedef struct { q_sock_t fd; int open; char method[16]; char path[1024]; char *body; size_t blen; } QHttpReq;
static QHttpReq q_reqs[Q_MAX_REQS];
static int q_req_cur = 0;

static const char *q_http_status_text(int st) {
    switch (st) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
        default:  return "OK";
    }
}

/* ===== PERSISTENT KV DATABASE (QKV1) ===== */

static void q_kv_flush(QVM *vm, int id) {
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return;
    QObjMap *m = vm->kvs[id].map;
    FILE *f = fopen(vm->kvs[id].path, "wb");
    if (!f) return;
    fwrite("QKV1", 1, 4, f);
    uint32_t cnt = (uint32_t)m->len;
    fwrite(&cnt, 4, 1, f);
    for (int64_t i = 0; i < m->cap; i++) {
        if (!m->entries[i].used || m->entries[i].tomb) continue;
        QObjStr *ks = m->entries[i].key;
        QObjStr *vs = q_val_to_str(vm, m->entries[i].val, 0);
        uint32_t kl = (uint32_t)ks->len, vl = (uint32_t)vs->len;
        fwrite(&kl, 4, 1, f); fwrite(ks->data, 1, kl, f);
        fwrite(&vl, 4, 1, f); fwrite(vs->data, 1, vl, f);
    }
    fclose(f);
}

/* ===== 2D GRAPHICS & FRAMEBUFFER ===== */

static uint32_t *q_win_fb = NULL;
static int q_win_w = 0, q_win_h = 0;
static uint32_t q_win_col = 0xFFFFFFu;
static int q_win_is_open = 0;
static unsigned char q_keys[256];
static unsigned char q_keys_prev[256];
static int q_mx = 0, q_my = 0, q_mdown = 0;
static unsigned char q_mouse_btns[3];
static unsigned char q_mouse_btns_prev[3];
static int q_mouse_wheel_delta = 0;
static int q_last_char = 0;
static int q_clip_on = 0, q_clip_x0 = 0, q_clip_y0 = 0, q_clip_x1 = 0, q_clip_y1 = 0;

static int q_key_name_to_vk(const char *k) {
    if (!k || !k[0]) return 0;
    if (!k[1]) return toupper((unsigned char)k[0]);
    if (!strcmp(k, "up")) return 0x26;
    if (!strcmp(k, "down")) return 0x28;
    if (!strcmp(k, "left")) return 0x25;
    if (!strcmp(k, "right")) return 0x27;
    if (!strcmp(k, "space")) return 0x20;
    if (!strcmp(k, "enter")) return 0x0D;
    if (!strcmp(k, "esc")) return 0x1B;
    if (!strcmp(k, "shift")) return 0x10;
    if (!strcmp(k, "ctrl")) return 0x11;
    if (!strcmp(k, "alt")) return 0x12;
    if (!strcmp(k, "tab")) return 0x09;
    if (!strcmp(k, "backspace")) return 0x08;
    if (!strcmp(k, "delete")) return 0x2E;
    if (k[0] == 'f' || k[0] == 'F') {
        int n = atoi(k + 1);
        if (n >= 1 && n <= 12) return 0x6F + n;
    }
    return 0;
}

static const unsigned char q_font5x7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40}
};

#ifdef _WIN32
static HWND q_hwnd = NULL;
static int q_win_reg = 0;
static void q_win_blit(HDC hdc) {
    if (!q_win_fb) return;
    BITMAPINFO bmi; memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = q_win_w; bmi.bmiHeader.biHeight = -q_win_h;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(hdc, 0, 0, q_win_w, q_win_h, 0, 0, q_win_w, q_win_h, q_win_fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
}
static LRESULT CALLBACK q_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CLOSE: case WM_DESTROY: q_win_is_open = 0; PostQuitMessage(0); return 0;
        case WM_KEYDOWN: if (wp < 256) q_keys[wp] = 1; if (wp == VK_ESCAPE) { q_win_is_open = 0; DestroyWindow(hwnd); } return 0;
        case WM_KEYUP: if (wp < 256) q_keys[wp] = 0; return 0;
        case WM_MOUSEMOVE: q_mx = (int)(short)LOWORD(lp); q_my = (int)(short)HIWORD(lp); return 0;
        case WM_LBUTTONDOWN: q_mdown = 1; q_mouse_btns[0] = 1; return 0;
        case WM_LBUTTONUP: q_mdown = 0; q_mouse_btns[0] = 0; return 0;
        case WM_RBUTTONDOWN: q_mouse_btns[1] = 1; return 0;
        case WM_RBUTTONUP: q_mouse_btns[1] = 0; return 0;
        case WM_MBUTTONDOWN: q_mouse_btns[2] = 1; return 0;
        case WM_MBUTTONUP: q_mouse_btns[2] = 0; return 0;
        case WM_MOUSEWHEEL: q_mouse_wheel_delta += (int)(short)HIWORD(wp) / 120; return 0;
        case WM_CHAR: q_last_char = (int)(wp & 0xFF); return 0;
        case WM_PAINT: { PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps); q_win_blit(hdc); EndPaint(hwnd, &ps); return 0; }
        default: return DefWindowProcA(hwnd, msg, wp, lp);
    }
}
#endif

static void q_win_put(int x, int y, uint32_t col) {
    if (!q_win_fb || x < 0 || y < 0 || x >= q_win_w || y >= q_win_h) return;
    if (q_clip_on && (x < q_clip_x0 || y < q_clip_y0 || x >= q_clip_x1 || y >= q_clip_y1)) return;
    q_win_fb[y * q_win_w + x] = col & 0xFFFFFFu;
}

static void q_win_rect_draw(int x, int y, int w, int h) {
    if (!q_win_fb || w <= 0 || h <= 0) return;
    int cx0 = q_clip_on ? q_clip_x0 : 0, cy0 = q_clip_on ? q_clip_y0 : 0;
    int cx1 = q_clip_on ? q_clip_x1 : q_win_w, cy1 = q_clip_on ? q_clip_y1 : q_win_h;
    int x0 = x < cx0 ? cx0 : x, y0 = y < cy0 ? cy0 : y;
    int x1 = x + w > cx1 ? cx1 : x + w, y1 = y + h > cy1 ? cy1 : y + h;
    uint32_t c = q_win_col & 0xFFFFFFu;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = q_win_fb + py * q_win_w;
        for (int px = x0; px < x1; px++) row[px] = c;
    }
}

/* ===== ASYNC OS THREADS ===== */

#define Q_MAX_TASKS 64
typedef struct {
    char cmd[1024];
    char *output;
    int out_len;
    volatile int done;
    int active;
#ifdef _WIN32
    HANDLE th;
#else
    pthread_t th;
#endif
} QTask;
static QTask q_tasks[Q_MAX_TASKS];
static int q_tcount = 0;

static void q_task_body(QTask *t) {
    FILE *p = popen(t->cmd, "r");
    size_t cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    if (p && buf) {
        size_t n;
        while ((n = fread(buf + len, 1, cap - len - 1, p)) > 0) {
            len += n;
            if (cap - len - 1 < 1024) { cap *= 2; buf = (char *)realloc(buf, cap); if (!buf) break; }
        }
        pclose(p);
    }
    if (buf) {
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) len--;
        buf[len] = '\0';
    }
    t->output = buf; t->out_len = (int)len; t->done = 1;
}

#ifdef _WIN32
static DWORD WINAPI q_task_win(LPVOID arg) { q_task_body((QTask *)arg); return 0; }
#else
static void *q_task_posix(void *arg) { q_task_body((QTask *)arg); return NULL; }
#endif

/* ===== STDLIB BUILTINS (FIRST-CLASS VALUES!) ===== */

static int64_t q_arg_i(int argc, QVal *args, int i, int64_t def) {
    if (i >= argc) return def;
    return Q_IS_INT(args[i]) ? args[i].as.i : (Q_IS_FLOAT(args[i]) ? (int64_t)args[i].as.f : def);
}

static double q_arg_f(int argc, QVal *args, int i, double def) {
    if (i >= argc) return def;
    return Q_IS_NUM(args[i]) ? q_as_double(args[i]) : def;
}

static QObjStr *q_arg_s(QVM *vm, int argc, QVal *args, int i) {
    if (i >= argc) return q_str_cstr(vm, "");
    return q_val_to_str(vm, args[i], 0);
}

static QVal qbi_typeof(QVM *vm, int argc, QVal *args) {
    return Q_OBJ(q_str_cstr(vm, argc > 0 ? q_val_typeof(args[0]) : "nil"));
}
static QVal qbi_str(QVM *vm, int argc, QVal *args) {
    return Q_OBJ(argc > 0 ? q_val_to_str(vm, args[0], 0) : q_str_cstr(vm, ""));
}
static QVal qbi_int(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc == 0) return Q_INT(0);
    if (Q_IS_INT(args[0])) return args[0];
    if (Q_IS_FLOAT(args[0])) return Q_INT((int64_t)args[0].as.f);
    if (Q_IS_BOOL(args[0])) return Q_INT(args[0].as.b);
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_STR)) return Q_INT((int64_t)strtoll(((QObjStr *)args[0].as.o)->data, NULL, 10));
    return Q_INT(0);
}
static QVal qbi_float(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc == 0) return Q_FLOAT(0.0);
    if (Q_IS_NUM(args[0])) return Q_FLOAT(q_as_double(args[0]));
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_STR)) return Q_FLOAT(strtod(((QObjStr *)args[0].as.o)->data, NULL));
    return Q_FLOAT(0.0);
}
static QVal qbi_bool(QVM *vm, int argc, QVal *args) {
    (void)vm;
    return Q_BOOL(argc > 0 && q_val_truthy(args[0]));
}

/* Math */
static QVal qbi_abs(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc == 0) return Q_INT(0);
    if (Q_IS_INT(args[0])) return Q_INT(args[0].as.i < 0 ? -args[0].as.i : args[0].as.i);
    return Q_FLOAT(q_dabs(q_as_double(args[0])));
}
static QVal qbi_min(QVM *vm, int argc, QVal *args) {
    (void)vm; if (argc < 2) return argc ? args[0] : Q_INT(0);
    if (Q_IS_INT(args[0]) && Q_IS_INT(args[1])) return Q_INT(args[0].as.i < args[1].as.i ? args[0].as.i : args[1].as.i);
    double a = q_as_double(args[0]), b = q_as_double(args[1]);
    return Q_FLOAT(a < b ? a : b);
}
static QVal qbi_max(QVM *vm, int argc, QVal *args) {
    (void)vm; if (argc < 2) return argc ? args[0] : Q_INT(0);
    if (Q_IS_INT(args[0]) && Q_IS_INT(args[1])) return Q_INT(args[0].as.i > args[1].as.i ? args[0].as.i : args[1].as.i);
    double a = q_as_double(args[0]), b = q_as_double(args[1]);
    return Q_FLOAT(a > b ? a : b);
}
static QVal qbi_clamp(QVM *vm, int argc, QVal *args) {
    (void)vm; if (argc < 3) return argc ? args[0] : Q_INT(0);
    if (Q_IS_INT(args[0]) && Q_IS_INT(args[1]) && Q_IS_INT(args[2])) {
        int64_t x = args[0].as.i, lo = args[1].as.i, hi = args[2].as.i;
        return Q_INT(x < lo ? lo : (x > hi ? hi : x));
    }
    double x = q_as_double(args[0]), lo = q_as_double(args[1]), hi = q_as_double(args[2]);
    return Q_FLOAT(x < lo ? lo : (x > hi ? hi : x));
}
static QVal qbi_sqrt(QVM *vm, int argc, QVal *args)  { (void)vm; return Q_FLOAT(q_dsqrt(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_sin(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dsin(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_cos(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dcos(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_tan(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dtan(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_atan2(QVM *vm, int argc, QVal *args) { (void)vm; return Q_FLOAT(q_datan2(q_arg_f(argc, args, 0, 0.0), q_arg_f(argc, args, 1, 1.0))); }
static QVal qbi_pow(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dpow(q_arg_f(argc, args, 0, 0.0), q_arg_f(argc, args, 1, 1.0))); }
static QVal qbi_exp(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dexp(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_log(QVM *vm, int argc, QVal *args)   { (void)vm; return Q_FLOAT(q_dlog(q_arg_f(argc, args, 0, 1.0))); }
static QVal qbi_floor(QVM *vm, int argc, QVal *args) { (void)vm; return Q_INT(q_dfloor(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_ceil(QVM *vm, int argc, QVal *args)  { (void)vm; return Q_INT(q_dceil(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_round(QVM *vm, int argc, QVal *args) { (void)vm; return Q_INT(q_dround(q_arg_f(argc, args, 0, 0.0))); }
static QVal qbi_mes(QVM *vm, int argc, QVal *args) {
    (void)vm;
    double a = q_arg_f(argc, args, 0, 0.0), b = q_arg_f(argc, args, 1, 0.0), t = q_arg_f(argc, args, 2, 0.5);
    return Q_FLOAT(a + (b - a) * t);
}
static QVal qbi_ames(QVM *vm, int argc, QVal *args) {
    (void)vm;
    double a = q_arg_f(argc, args, 0, 0.0), b = q_arg_f(argc, args, 1, 1.0), x = q_arg_f(argc, args, 2, 0.0);
    return Q_FLOAT(b == a ? 0.0 : (x - a) / (b - a));
}
static QVal qbi_rand(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "rand")) return Q_INT(0);
    if (!vm->rng_init) { srand((unsigned int)(time(NULL) ^ q_raw_time_ms())); vm->rng_init = 1; }
    int64_t a = q_arg_i(argc, args, 0, 0), b = q_arg_i(argc, args, 1, 100);
    if (b < a) { int64_t t = a; a = b; b = t; }
    if (a == b) return Q_INT(a);
    return Q_INT(a + (rand() % (int)(b - a + 1)));
}

/* Collections & Higher-Order */
static QVal qbi_len(QVM *vm, int argc, QVal *args) {
    (void)vm; if (argc == 0 || !Q_IS_OBJ(args[0])) return Q_INT(0);
    QObj *o = args[0].as.o;
    if (o->type == QOBJ_ARR) return Q_INT(((QObjArr *)o)->len);
    if (o->type == QOBJ_TUPLE) return Q_INT(((QObjTuple *)o)->len);
    if (o->type == QOBJ_STR) return Q_INT(((QObjStr *)o)->len);
    if (o->type == QOBJ_MAP) return Q_INT(((QObjMap *)o)->len);
    if (o->type == QOBJ_BYTES) return Q_INT(((QObjBytes *)o)->len);
    if (o->type == QOBJ_TENSOR) return Q_INT(((QObjTensor *)o)->shape[0]);
    if (o->type == QOBJ_RANGE) {
        QObjRange *r = (QObjRange *)o;
        int64_t d = r->end - r->start + (r->inclusive ? 1 : 0);
        return Q_INT(d > 0 ? d : 0);
    }
    return Q_INT(0);
}

static QVal qbi_push(QVM *vm, int argc, QVal *args) {
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) return Q_INT(0);
    QObjArr *a = (QObjArr *)args[0].as.o;
    q_arr_push(vm, a, args[1]);
    return Q_INT(a->len);
}
static QVal qbi_pop(QVM *vm, int argc, QVal *args) {
    (void)vm; if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) return Q_NIL;
    QObjArr *a = (QObjArr *)args[0].as.o;
    if (a->len <= 0) return Q_NIL;
    return a->data[--a->len];
}
static QVal qbi_slice(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 1 || !Q_IS_OBJ(args[0])) return Q_OBJ(out);
    int64_t s = q_arg_i(argc, args, 1, 0), e = q_arg_i(argc, args, 2, 0);
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)args[0].as.o;
        if (argc < 3) e = a->len;
        if (s < 0) s = 0;
        if (e > a->len) e = a->len;
        for (int64_t i = s; i < e; i++) q_arr_push(vm, out, a->data[i]);
    } else if (Q_IS_OBJ_TYPE(args[0], QOBJ_STR)) {
        QObjStr *st = (QObjStr *)args[0].as.o;
        if (argc < 3) e = st->len;
        if (s < 0) s = 0;
        if (e > st->len) e = st->len;
        return Q_OBJ(e > s ? q_str_new(vm, st->data + s, e - s) : q_str_cstr(vm, ""));
    } else if (Q_IS_OBJ_TYPE(args[0], QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)args[0].as.o;
        if (argc < 3) e = b->len;
        if (s < 0) s = 0;
        if (e > b->len) e = b->len;
        return Q_OBJ(e > s ? q_bytes_from_data(vm, b->data + s, e - s) : q_bytes_new(vm, 0));
    }
    return Q_OBJ(out);
}
static QVal qbi_range(QVM *vm, int argc, QVal *args) {
    int64_t a = q_arg_i(argc, args, 0, 0), b = q_arg_i(argc, args, 1, 0);
    if (argc == 1) { b = a; a = 0; }
    return Q_OBJ(q_range_new(vm, a, b, 0));
}

static QObjArr *q_collect_iterable(QVM *vm, QVal it) {
    if (Q_IS_OBJ_TYPE(it, QOBJ_ARR)) return (QObjArr *)it.as.o;
    QObjArr *a = q_arr_new(vm, 0);
    q_push_root(vm, (QObj *)a);
    if (Q_IS_OBJ_TYPE(it, QOBJ_TUPLE)) {
        QObjTuple *t = (QObjTuple *)it.as.o;
        for (int64_t i = 0; i < t->len; i++) q_arr_push(vm, a, t->items[i]);
    } else if (Q_IS_OBJ_TYPE(it, QOBJ_RANGE)) {
        QObjRange *r = (QObjRange *)it.as.o;
        int64_t lim = r->inclusive ? r->end + 1 : r->end;
        for (int64_t i = r->start; i < lim && a->len < 1000000; i++) q_arr_push(vm, a, Q_INT(i));
    } else if (Q_IS_OBJ_TYPE(it, QOBJ_STR)) {
        QObjStr *s = (QObjStr *)it.as.o;
        for (int64_t i = 0; i < s->len; i++) q_arr_push(vm, a, Q_OBJ(q_str_new(vm, s->data + i, 1)));
    }
    q_pop_roots(vm, 1);
    return a;
}

static QVal qbi_map(QVM *vm, int argc, QVal *args) {
    if (argc == 0) return Q_OBJ(q_map_new(vm));
    if (argc < 2) return Q_OBJ(q_arr_new(vm, 0));
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    QObjArr *out = q_arr_new(vm, src->len);
    q_push_root(vm, (QObj *)out);
    QVal fn = args[1];
    for (int64_t i = 0; i < src->len; i++) {
        QVal r = q_call_val(vm, fn, 1, &src->data[i]);
        if (vm->has_err) { q_pop_roots(vm, 2); return Q_NIL; }
        q_arr_push(vm, out, r);
    }
    q_pop_roots(vm, 2);
    return Q_OBJ(out);
}
static QVal qbi_filter(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_OBJ(q_arr_new(vm, 0));
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    QObjArr *out = q_arr_new(vm, 0);
    q_push_root(vm, (QObj *)out);
    for (int64_t i = 0; i < src->len; i++) {
        QVal r = q_call_val(vm, args[1], 1, &src->data[i]);
        if (vm->has_err) { q_pop_roots(vm, 2); return Q_NIL; }
        if (q_val_truthy(r)) q_arr_push(vm, out, src->data[i]);
    }
    q_pop_roots(vm, 2);
    return Q_OBJ(out);
}
static QVal qbi_reduce(QVM *vm, int argc, QVal *args) {
    if (argc < 3) return argc > 1 ? args[1] : Q_NIL;
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    QVal acc = args[1];
    for (int64_t i = 0; i < src->len; i++) {
        QVal ca[2] = { acc, src->data[i] };
        acc = q_call_val(vm, args[2], 2, ca);
        if (vm->has_err) { q_pop_roots(vm, 1); return Q_NIL; }
    }
    q_pop_roots(vm, 1);
    return acc;
}
static QVal qbi_each(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_NIL;
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    for (int64_t i = 0; i < src->len; i++) {
        q_call_val(vm, args[1], 1, &src->data[i]);
        if (vm->has_err) break;
    }
    q_pop_roots(vm, 1);
    return Q_NIL;
}
static QVal qbi_any(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_BOOL(0);
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    for (int64_t i = 0; i < src->len; i++) {
        QVal r = q_call_val(vm, args[1], 1, &src->data[i]);
        if (vm->has_err) { q_pop_roots(vm, 1); return Q_NIL; }
        if (q_val_truthy(r)) { q_pop_roots(vm, 1); return Q_BOOL(1); }
    }
    q_pop_roots(vm, 1);
    return Q_BOOL(0);
}
static QVal qbi_all(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_BOOL(1);
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    for (int64_t i = 0; i < src->len; i++) {
        QVal r = q_call_val(vm, args[1], 1, &src->data[i]);
        if (vm->has_err) { q_pop_roots(vm, 1); return Q_NIL; }
        if (!q_val_truthy(r)) { q_pop_roots(vm, 1); return Q_BOOL(0); }
    }
    q_pop_roots(vm, 1);
    return Q_BOOL(1);
}
static QVal qbi_find(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_NIL;
    QObjArr *src = q_collect_iterable(vm, args[0]);
    q_push_root(vm, (QObj *)src);
    for (int64_t i = 0; i < src->len; i++) {
        QVal r = q_call_val(vm, args[1], 1, &src->data[i]);
        if (vm->has_err) { q_pop_roots(vm, 1); return Q_NIL; }
        if (q_val_truthy(r)) { q_pop_roots(vm, 1); return src->data[i]; }
    }
    q_pop_roots(vm, 1);
    return Q_NIL;
}
static QVal qbi_zip(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 2) return Q_OBJ(out);
    QObjArr *a = q_collect_iterable(vm, args[0]); q_push_root(vm, (QObj *)a);
    QObjArr *b = q_collect_iterable(vm, args[1]); q_push_root(vm, (QObj *)b);
    q_push_root(vm, (QObj *)out);
    int64_t n = a->len < b->len ? a->len : b->len;
    for (int64_t i = 0; i < n; i++) {
        QObjTuple *t = q_tuple_new(vm, 2);
        t->items[0] = a->data[i]; t->items[1] = b->data[i];
        q_arr_push(vm, out, Q_OBJ(t));
    }
    q_pop_roots(vm, 3);
    return Q_OBJ(out);
}
static int q_cmp_qval(const void *pa, const void *pb) {
    QVal a = *(const QVal *)pa, b = *(const QVal *)pb;
    if (Q_IS_NUM(a) && Q_IS_NUM(b)) {
        double da = q_as_double(a), db = q_as_double(b);
        return (da > db) - (da < db);
    }
    if (Q_IS_OBJ_TYPE(a, QOBJ_STR) && Q_IS_OBJ_TYPE(b, QOBJ_STR))
        return strcmp(((QObjStr *)a.as.o)->data, ((QObjStr *)b.as.o)->data);
    return (int)a.tag - (int)b.tag;
}
static QVal qbi_sort(QVM *vm, int argc, QVal *args) {
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) return argc ? args[0] : Q_NIL;
    QObjArr *a = (QObjArr *)args[0].as.o;
    if (argc >= 2) {
        /* Custom comparator insertion sort (stable, safe with VM calls) */
        for (int64_t i = 1; i < a->len; i++) {
            QVal key = a->data[i];
            int64_t j = i - 1;
            while (j >= 0) {
                QVal ca[2] = { key, a->data[j] };
                QVal r = q_call_val(vm, args[1], 2, ca);
                if (vm->has_err) return Q_OBJ(a);
                int less = Q_IS_BOOL(r) ? (r.as.b != 0) : (Q_IS_NUM(r) ? q_as_double(r) < 0.0 : 0);
                if (!less) break;
                a->data[j + 1] = a->data[j];
                j--;
            }
            a->data[j + 1] = key;
        }
    } else if (a->len > 1) {
        qsort(a->data, (size_t)a->len, sizeof(QVal), q_cmp_qval);
    }
    return Q_OBJ(a);
}

/* Maps */
static QVal qbi_mget(QVM *vm, int argc, QVal *args) {
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_NIL;
    QVal out = Q_NIL;
    if (q_map_get((QObjMap *)args[0].as.o, q_arg_s(vm, argc, args, 1), &out)) return out;
    return argc >= 3 ? args[2] : Q_NIL;
}
static QVal qbi_mset(QVM *vm, int argc, QVal *args) {
    if (argc < 3 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_NIL;
    q_map_set(vm, (QObjMap *)args[0].as.o, q_arg_s(vm, argc, args, 1), args[2]);
    return args[2];
}
static QVal qbi_mhas(QVM *vm, int argc, QVal *args) {
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_BOOL(0);
    return Q_BOOL(q_map_has((QObjMap *)args[0].as.o, q_arg_s(vm, argc, args, 1)));
}
static QVal qbi_mdel(QVM *vm, int argc, QVal *args) {
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_BOOL(0);
    return Q_BOOL(q_map_del((QObjMap *)args[0].as.o, q_arg_s(vm, argc, args, 1)));
}
static QVal qbi_mkeys(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_OBJ(out);
    QObjMap *m = (QObjMap *)args[0].as.o;
    q_push_root(vm, (QObj *)out);
    for (int64_t i = 0; i < m->cap; i++)
        if (m->entries[i].used && !m->entries[i].tomb) q_arr_push(vm, out, Q_OBJ(m->entries[i].key));
    q_pop_roots(vm, 1);
    return Q_OBJ(out);
}
static QVal qbi_mvals(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) return Q_OBJ(out);
    QObjMap *m = (QObjMap *)args[0].as.o;
    q_push_root(vm, (QObj *)out);
    for (int64_t i = 0; i < m->cap; i++)
        if (m->entries[i].used && !m->entries[i].tomb) q_arr_push(vm, out, m->entries[i].val);
    q_pop_roots(vm, 1);
    return Q_OBJ(out);
}

/* Strings */
static QVal qbi_slen(QVM *vm, int argc, QVal *args) { return Q_INT(q_arg_s(vm, argc, args, 0)->len); }
static QVal qbi_contains(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_BOOL(0);
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)args[0].as.o;
        for (int64_t i = 0; i < a->len; i++) if (q_val_equal(a->data[i], args[1])) return Q_BOOL(1);
        return Q_BOOL(0);
    }
    return Q_BOOL(strstr(q_arg_s(vm, argc, args, 0)->data, q_arg_s(vm, argc, args, 1)->data) != NULL);
}
static QVal qbi_replace(QVM *vm, int argc, QVal *args) {
    if (argc < 3) return Q_OBJ(q_arg_s(vm, argc, args, 0));
    QObjStr *s = q_arg_s(vm, argc, args, 0), *old_s = q_arg_s(vm, argc, args, 1), *rep_s = q_arg_s(vm, argc, args, 2);
    if (old_s->len == 0) return Q_OBJ(s);
    QSB sb; qsb_init(&sb);
    const char *p = s->data;
    while (*p) {
        const char *hit = strstr(p, old_s->data);
        if (!hit) { qsb_adds(&sb, p); break; }
        qsb_add(&sb, p, (size_t)(hit - p));
        qsb_add(&sb, rep_s->data, (size_t)rep_s->len);
        p = hit + old_s->len;
    }
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len); free(sb.buf);
    return Q_OBJ(r);
}
static QVal qbi_split(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 2) return Q_OBJ(out);
    QObjStr *s = q_arg_s(vm, argc, args, 0), *sep = q_arg_s(vm, argc, args, 1);
    q_push_root(vm, (QObj *)out);
    if (sep->len == 0) {
        for (int64_t i = 0; i < s->len; i++) q_arr_push(vm, out, Q_OBJ(q_str_new(vm, s->data + i, 1)));
    } else {
        const char *p = s->data;
        for (;;) {
            const char *hit = strstr(p, sep->data);
            if (!hit) { q_arr_push(vm, out, Q_OBJ(q_str_cstr(vm, p))); break; }
            q_arr_push(vm, out, Q_OBJ(q_str_new(vm, p, (int64_t)(hit - p))));
            p = hit + sep->len;
        }
    }
    q_pop_roots(vm, 1);
    return Q_OBJ(out);
}
static QVal qbi_join(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_str_cstr(vm, ""));
    QObjArr *a = q_collect_iterable(vm, args[0]);
    QObjStr *sep = q_arg_s(vm, argc, args, 1);
    QSB sb; qsb_init(&sb);
    for (int64_t i = 0; i < a->len; i++) {
        if (i > 0) qsb_add(&sb, sep->data, (size_t)sep->len);
        qsb_fmt_val(&sb, a->data[i], 0, 0);
    }
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len); free(sb.buf);
    return Q_OBJ(r);
}
static QVal qbi_substr(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    int64_t start = q_arg_i(argc, args, 1, 0), len = q_arg_i(argc, args, 2, s->len);
    if (start < 0) start = 0;
    if (start >= s->len || len <= 0) return Q_OBJ(q_str_cstr(vm, ""));
    if (start + len > s->len) len = s->len - start;
    return Q_OBJ(q_str_new(vm, s->data + start, len));
}
static QVal qbi_index_of(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_INT(-1);
    QObjStr *s = q_arg_s(vm, argc, args, 0), *sub = q_arg_s(vm, argc, args, 1);
    if (sub->len == 0) return Q_INT(0);
    const char *hit = strstr(s->data, sub->data);
    return Q_INT(hit ? (int64_t)(hit - s->data) : -1);
}
static QVal qbi_trim(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    int64_t a = 0, b = s->len;
    while (a < b && (s->data[a] == ' ' || s->data[a] == '\t' || s->data[a] == '\r' || s->data[a] == '\n')) a++;
    while (b > a && (s->data[b - 1] == ' ' || s->data[b - 1] == '\t' || s->data[b - 1] == '\r' || s->data[b - 1] == '\n')) b--;
    return Q_OBJ(q_str_new(vm, s->data + a, b - a));
}
static QVal qbi_lower(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    char *buf = (char *)malloc((size_t)s->len + 1);
    for (int64_t i = 0; i < s->len; i++) buf[i] = (char)tolower((unsigned char)s->data[i]);
    QObjStr *r = q_str_new(vm, buf, s->len); free(buf); return Q_OBJ(r);
}
static QVal qbi_upper(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    char *buf = (char *)malloc((size_t)s->len + 1);
    for (int64_t i = 0; i < s->len; i++) buf[i] = (char)toupper((unsigned char)s->data[i]);
    QObjStr *r = q_str_new(vm, buf, s->len); free(buf); return Q_OBJ(r);
}

/* JSON */
static QVal qbi_json_parse(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    return q_json_parse_str(vm, s->data, (size_t)s->len);
}
static QVal qbi_json_stringify(QVM *vm, int argc, QVal *args) {
    return Q_OBJ(q_json_stringify_val(vm, argc > 0 ? args[0] : Q_NIL));
}
static QVal qbi_json_esc(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    QSB sb; qsb_init(&sb);
    q_json_esc_into(&sb, s->data, (size_t)s->len);
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len); free(sb.buf); return Q_OBJ(r);
}
static QVal qbi_json_get(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_OBJ(q_str_cstr(vm, ""));
    QObjStr *js = q_arg_s(vm, argc, args, 0), *kp = q_arg_s(vm, argc, args, 1);
    QVal v = q_json_path_lookup(vm, js->data, (size_t)js->len, kp->data);
    return Q_OBJ(Q_IS_NIL(v) ? q_str_cstr(vm, "") : q_val_to_str(vm, v, 0));
}
static QVal qbi_json_num(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_INT(0);
    QObjStr *js = q_arg_s(vm, argc, args, 0), *kp = q_arg_s(vm, argc, args, 1);
    QVal v = q_json_path_lookup(vm, js->data, (size_t)js->len, kp->data);
    return Q_IS_NUM(v) ? Q_INT((int64_t)q_as_double(v)) : Q_INT(0);
}
static QVal qbi_json_float(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_FLOAT(0.0);
    QObjStr *js = q_arg_s(vm, argc, args, 0), *kp = q_arg_s(vm, argc, args, 1);
    QVal v = q_json_path_lookup(vm, js->data, (size_t)js->len, kp->data);
    return Q_IS_NUM(v) ? Q_FLOAT(q_as_double(v)) : Q_FLOAT(0.0);
}

/* Files & FS (VFS-aware for reads) */
static QVal qbi_read_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "read_file")) return Q_NIL;
    size_t len = 0;
    char *buf = q_read_text_disk_or_vfs(vm, q_arg_s(vm, argc, args, 0)->data, &len);
    if (!buf) return Q_OBJ(q_str_cstr(vm, ""));
    QObjStr *r = q_str_new(vm, buf, (int64_t)len); free(buf); return Q_OBJ(r);
}
static QVal qbi_write_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "write_file")) return Q_INT(-1);
    if (argc < 2) return Q_INT(-1);
    QObjStr *p = q_arg_s(vm, argc, args, 0), *d = q_arg_s(vm, argc, args, 1);
    FILE *f = fopen(p->data, "wb"); if (!f) return Q_INT(-1);
    size_t n = fwrite(d->data, 1, (size_t)d->len, f); fclose(f); return Q_INT((int64_t)n);
}
static QVal qbi_append_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "append_file")) return Q_INT(-1);
    if (argc < 2) return Q_INT(-1);
    QObjStr *p = q_arg_s(vm, argc, args, 0), *d = q_arg_s(vm, argc, args, 1);
    FILE *f = fopen(p->data, "ab"); if (!f) return Q_INT(-1);
    size_t n = fwrite(d->data, 1, (size_t)d->len, f); fclose(f); return Q_INT((int64_t)n);
}
static QVal qbi_file_exists(QVM *vm, int argc, QVal *args) {
    const char *p = q_arg_s(vm, argc, args, 0)->data;
    FILE *f = fopen(p, "rb");
    if (f) { fclose(f); return Q_BOOL(1); }
    if (vm->vfs && q_vfs_lookup(vm->vfs, p, NULL)) return Q_BOOL(1);
    return Q_BOOL(0);
}
static QVal qbi_read_bytes(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "read_bytes")) return Q_NIL;
    const char *p = q_arg_s(vm, argc, args, 0)->data;
    QObjArr *a = q_arr_new(vm, 0);
    q_push_root(vm, (QObj *)a);
    FILE *f = fopen(p, "rb");
    if (f) {
        unsigned char buf[4096]; size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
            for (size_t i = 0; i < n; i++) q_arr_push(vm, a, Q_INT(buf[i]));
        fclose(f);
    } else if (vm->vfs) {
        size_t vl = 0; const unsigned char *vd = q_vfs_lookup(vm->vfs, p, &vl);
        if (vd) for (size_t i = 0; i < vl; i++) q_arr_push(vm, a, Q_INT(vd[i]));
    }
    q_pop_roots(vm, 1);
    return Q_OBJ(a);
}
static QVal qbi_write_bytes(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "write_bytes")) return Q_BOOL(0);
    if (argc < 2) return Q_BOOL(0);
    if (Q_IS_OBJ_TYPE(args[1], QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)args[1].as.o;
        FILE *f = fopen(q_arg_s(vm, argc, args, 0)->data, "wb"); if (!f) return Q_BOOL(0);
        if (b->len > 0) fwrite(b->data, 1, (size_t)b->len, f);
        fclose(f); return Q_BOOL(1);
    }
    if (!Q_IS_OBJ_TYPE(args[1], QOBJ_ARR)) return Q_BOOL(0);
    FILE *f = fopen(q_arg_s(vm, argc, args, 0)->data, "wb"); if (!f) return Q_BOOL(0);
    QObjArr *a = (QObjArr *)args[1].as.o;
    unsigned char buf[4096]; int64_t i = 0;
    while (i < a->len) {
        int64_t c = a->len - i; if (c > 4096) c = 4096;
        for (int64_t k = 0; k < c; k++) buf[k] = (unsigned char)(Q_IS_INT(a->data[i + k]) ? (a->data[i + k].as.i & 255) : 0);
        fwrite(buf, 1, (size_t)c, f); i += c;
    }
    fclose(f); return Q_BOOL(1);
}
static QVal qbi_list_dir(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "list_dir")) return Q_NIL;
    const char *path = argc ? q_arg_s(vm, argc, args, 0)->data : ".";
    if (!path[0]) path = ".";
    QObjArr *a = q_arr_new(vm, 0);
    q_push_root(vm, (QObj *)a);
#ifdef _WIN32
    char pat[1024]; snprintf(pat, sizeof(pat), "%s\\*", path);
    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, ".."))
                q_arr_push(vm, a, Q_OBJ(q_str_cstr(vm, fd.cFileName)));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *dp = opendir(path);
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            if (strcmp(de->d_name, ".") && strcmp(de->d_name, ".."))
                q_arr_push(vm, a, Q_OBJ(q_str_cstr(vm, de->d_name)));
        }
        closedir(dp);
    }
#endif
    q_pop_roots(vm, 1);
    return Q_OBJ(a);
}
static QVal qbi_mkdir(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "mkdir")) return Q_BOOL(0);
    const char *p = q_arg_s(vm, argc, args, 0)->data;
#ifdef _WIN32
    return Q_BOOL(CreateDirectoryA(p, NULL) != 0);
#else
    return Q_BOOL(mkdir(p, 0755) == 0);
#endif
}
static QVal qbi_rm(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "rm")) return Q_BOOL(0);
    const char *p = q_arg_s(vm, argc, args, 0)->data;
#ifdef _WIN32
    return Q_BOOL(DeleteFileA(p) || RemoveDirectoryA(p));
#else
    return Q_BOOL(remove(p) == 0);
#endif
}
static QVal qbi_is_dir(QVM *vm, int argc, QVal *args) {
    const char *p = q_arg_s(vm, argc, args, 0)->data;
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(p);
    return Q_BOOL(attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st;
    return Q_BOOL(stat(p, &st) == 0 && S_ISDIR(st.st_mode));
#endif
}

/* HTTP Client & Server */
static QVal qbi_http_get(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_get")) return Q_NIL;
    QVal res = q_http_do(vm, "GET", q_arg_s(vm, argc, args, 0)->data, "", 0, NULL);
    QVal body = Q_OBJ(q_str_cstr(vm, ""));
    q_map_get((QObjMap *)res.as.o, q_str_cstr(vm, "body"), &body);
    return body;
}
static QVal qbi_http_post(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_post")) return Q_NIL;
    QObjStr *url = q_arg_s(vm, argc, args, 0);
    QObjStr *body = q_arg_s(vm, argc, args, 1);
    QVal res = q_http_do(vm, "POST", url->data, body->data, (size_t)body->len, NULL);
    QVal rb = Q_OBJ(q_str_cstr(vm, ""));
    q_map_get((QObjMap *)res.as.o, q_str_cstr(vm, "body"), &rb);
    return rb;
}
static QVal qbi_http_req(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_req")) return Q_NIL;
    QObjStr *m = q_arg_s(vm, argc, args, 0);
    QObjStr *url = q_arg_s(vm, argc, args, 1);
    QObjStr *body = argc >= 3 ? q_arg_s(vm, argc, args, 2) : q_str_cstr(vm, "");
    QObjMap *hdrs = (argc >= 4 && Q_IS_OBJ_TYPE(args[3], QOBJ_MAP)) ? (QObjMap *)args[3].as.o : NULL;
    return q_http_do(vm, m->data, url->data, body->data, (size_t)body->len, hdrs);
}
static QVal qbi_http_listen(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_listen")) return Q_INT(-1);
    q_net_init();
    if (q_srv_count >= Q_MAX_SRVS) return Q_INT(-1);
    int port = (int)q_arg_i(argc, args, 0, 8080);
    q_sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == Q_BAD_SOCK) return Q_INT(-1);
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 16) < 0) {
        q_close_sock(fd); return Q_INT(-1);
    }
    int sid = q_srv_count++;
    q_srvs[sid] = fd;
    return Q_INT(sid);
}
static QVal qbi_http_accept(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_accept")) return Q_INT(-1);
    int sid = (int)q_arg_i(argc, args, 0, -1);
    if (sid < 0 || sid >= q_srv_count) return Q_INT(-1);
    q_sock_t cfd = accept(q_srvs[sid], NULL, NULL);
    if (cfd == Q_BAD_SOCK) return Q_INT(-1);
    size_t cap = 8192, len = 0, hdr_end = 0; long content_len = 0;
    char *buf = (char *)malloc(cap);
    for (;;) {
        if (len + 2048 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
#ifdef _WIN32
        int n = recv(cfd, buf + len, (int)(cap - len - 1), 0);
#else
        ssize_t n = recv(cfd, buf + len, cap - len - 1, 0);
#endif
        if (n <= 0) break;
        len += (size_t)n; buf[len] = '\0';
        if (!hdr_end) {
            char *sep = strstr(buf, "\r\n\r\n");
            if (sep) {
                hdr_end = (size_t)(sep - buf) + 4;
                const char *p = buf;
                while (p < sep) {
                    if (!strncasecmp(p, "Content-Length:", 15)) { content_len = atol(p + 15); break; }
                    const char *nl = strstr(p, "\r\n"); if (!nl) break; p = nl + 2;
                }
            }
        }
        if (hdr_end && (long)(len - hdr_end) >= content_len) break;
    }
    int rid = q_req_cur; q_req_cur = (q_req_cur + 1) % Q_MAX_REQS;
    free(q_reqs[rid].body);
    q_reqs[rid].fd = cfd; q_reqs[rid].open = 1;
    strcpy(q_reqs[rid].method, "GET"); strcpy(q_reqs[rid].path, "/");
    if (len > 0) sscanf(buf, "%15s %1023s", q_reqs[rid].method, q_reqs[rid].path);
    char *qm = strchr(q_reqs[rid].path, '?'); if (qm) *qm = '\0';
    if (hdr_end && len > hdr_end) {
        size_t bl = len - hdr_end;
        q_reqs[rid].body = (char *)malloc(bl + 1);
        memcpy(q_reqs[rid].body, buf + hdr_end, bl); q_reqs[rid].body[bl] = '\0';
        q_reqs[rid].blen = bl;
    } else {
        q_reqs[rid].body = strdup(""); q_reqs[rid].blen = 0;
    }
    free(buf);
    return Q_INT(rid);
}
static QVal qbi_http_method(QVM *vm, int argc, QVal *args) {
    int r = (int)q_arg_i(argc, args, 0, -1);
    return Q_OBJ(q_str_cstr(vm, (r >= 0 && r < Q_MAX_REQS) ? q_reqs[r].method : ""));
}
static QVal qbi_http_path(QVM *vm, int argc, QVal *args) {
    int r = (int)q_arg_i(argc, args, 0, -1);
    return Q_OBJ(q_str_cstr(vm, (r >= 0 && r < Q_MAX_REQS) ? q_reqs[r].path : ""));
}
static QVal qbi_http_body(QVM *vm, int argc, QVal *args) {
    int r = (int)q_arg_i(argc, args, 0, -1);
    return Q_OBJ((r >= 0 && r < Q_MAX_REQS && q_reqs[r].body) ? q_str_new(vm, q_reqs[r].body, (int64_t)q_reqs[r].blen) : q_str_cstr(vm, ""));
}
static QVal q_send_http_resp(int rid, int status, const char *ct, const char *body, size_t blen) {
    if (rid < 0 || rid >= Q_MAX_REQS || !q_reqs[rid].open) return Q_INT(-1);
    q_sock_t fd = q_reqs[rid].fd;
    char hdr[512];
    const char *cs = (strncmp(ct, "text/", 5) == 0 || strcmp(ct, "application/json") == 0) ? "; charset=utf-8" : "";
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s%s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        status, q_http_status_text(status), ct, cs, blen);
    size_t sent = 0;
    while (sent < (size_t)hlen) {
#ifdef _WIN32
        int n = send(fd, hdr + sent, (int)((size_t)hlen - sent), 0);
#else
        ssize_t n = send(fd, hdr + sent, (size_t)hlen - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
    sent = 0;
    while (sent < blen) {
#ifdef _WIN32
        int n = send(fd, body + sent, (int)(blen - sent), 0);
#else
        ssize_t n = send(fd, body + sent, blen - sent, 0);
#endif
        if (n <= 0) break;
        sent += (size_t)n;
    }
    q_close_sock(fd);
    q_reqs[rid].open = 0;
    return Q_INT((int64_t)blen);
}
static QVal qbi_http_send(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_send")) return Q_INT(-1);
    int rid = (int)q_arg_i(argc, args, 0, -1);
    QObjStr *ct = q_arg_s(vm, argc, args, 1), *b = q_arg_s(vm, argc, args, 2);
    return q_send_http_resp(rid, 200, ct->data, b->data, (size_t)b->len);
}
static QVal qbi_http_send_status(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "http_send_status")) return Q_INT(-1);
    int rid = (int)q_arg_i(argc, args, 0, -1), st = (int)q_arg_i(argc, args, 1, 200);
    QObjStr *ct = q_arg_s(vm, argc, args, 2), *b = q_arg_s(vm, argc, args, 3);
    return q_send_http_resp(rid, st, ct->data, b->data, (size_t)b->len);
}

/* KV DB */
static QVal qbi_kv_open(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "kv_open")) return Q_INT(-1);
    if (vm->kv_count >= Q_MAX_KVS) return Q_INT(-1);
    const char *p = q_arg_s(vm, argc, args, 0)->data;
    int id = vm->kv_count++;
    snprintf(vm->kvs[id].path, sizeof(vm->kvs[id].path), "%s", p);
    vm->kvs[id].map = q_map_new(vm);
    vm->kvs[id].active = 1;
    FILE *f = fopen(p, "rb");
    if (f) {
        char magic[4]; uint32_t cnt = 0;
        if (fread(magic, 1, 4, f) == 4 && !memcmp(magic, "QKV1", 4) && fread(&cnt, 4, 1, f) == 1) {
            for (uint32_t i = 0; i < cnt && i < 65536; i++) {
                uint32_t kl = 0, vl = 0;
                if (fread(&kl, 4, 1, f) != 1 || kl > 1048576) break;
                char *kb = (char *)malloc((size_t)kl + 1);
                if (!kb || fread(kb, 1, kl, f) != kl) { free(kb); break; }
                kb[kl] = '\0';
                if (fread(&vl, 4, 1, f) != 1 || vl > 16777216) { free(kb); break; }
                char *vb = (char *)malloc((size_t)vl + 1);
                if (!vb || fread(vb, 1, vl, f) != vl) { free(kb); free(vb); break; }
                vb[vl] = '\0';
                q_map_set(vm, vm->kvs[id].map, q_str_new(vm, kb, kl), Q_OBJ(q_str_new(vm, vb, vl)));
                free(kb); free(vb);
            }
        }
        fclose(f);
    }
    return Q_INT(id);
}
static QVal qbi_kv_set(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "kv_set")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return Q_BOOL(0);
    q_map_set(vm, vm->kvs[id].map, q_arg_s(vm, argc, args, 1), Q_OBJ(q_arg_s(vm, argc, args, 2)));
    q_kv_flush(vm, id); return Q_BOOL(1);
}
static QVal qbi_kv_get(QVM *vm, int argc, QVal *args) {
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return Q_OBJ(q_str_cstr(vm, ""));
    QVal out = Q_OBJ(q_str_cstr(vm, ""));
    q_map_get(vm->kvs[id].map, q_arg_s(vm, argc, args, 1), &out);
    return out;
}
static QVal qbi_kv_has(QVM *vm, int argc, QVal *args) {
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return Q_BOOL(0);
    return Q_BOOL(q_map_has(vm->kvs[id].map, q_arg_s(vm, argc, args, 1)));
}
static QVal qbi_kv_del(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "kv_del")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return Q_BOOL(0);
    int r = q_map_del(vm->kvs[id].map, q_arg_s(vm, argc, args, 1));
    if (r) q_kv_flush(vm, id);
    return Q_BOOL(r);
}
static QVal qbi_kv_keys(QVM *vm, int argc, QVal *args) {
    int id = (int)q_arg_i(argc, args, 0, -1);
    QObjArr *a = q_arr_new(vm, 0);
    if (id < 0 || id >= vm->kv_count || !vm->kvs[id].active) return Q_OBJ(a);
    QObjMap *m = vm->kvs[id].map;
    for (int64_t i = 0; i < m->cap; i++)
        if (m->entries[i].used && !m->entries[i].tomb) q_arr_push(vm, a, Q_OBJ(m->entries[i].key));
    return Q_OBJ(a);
}

/* 2D Graphics */
#ifdef _WIN32
static void q_hires_timer_enable(void);
static void q_hires_timer_disable(void);
#endif
static QVal qbi_rgb(QVM *vm, int argc, QVal *args) {
    (void)vm;
    int64_t r = q_arg_i(argc, args, 0, 0) & 255;
    int64_t g = q_arg_i(argc, args, 1, 0) & 255;
    int64_t b = q_arg_i(argc, args, 2, 0) & 255;
    return Q_INT((r << 16) | (g << 8) | b);
}
static QVal qbi_win_open(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "win_open")) return Q_BOOL(0);
    int w = (int)q_arg_i(argc, args, 0, 640), h = (int)q_arg_i(argc, args, 1, 480);
    const char *title = q_arg_s(vm, argc, args, 2)->data;
    if (w < 16) w = 16;
    if (w > 2560) w = 2560;
    if (h < 16) h = 16;
    if (h > 1440) h = 1440;
    free(q_win_fb); q_win_fb = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    q_win_w = w; q_win_h = h;
    memset(q_keys, 0, sizeof(q_keys)); memset(q_keys_prev, 0, sizeof(q_keys_prev));
    memset(q_mouse_btns, 0, sizeof(q_mouse_btns)); memset(q_mouse_btns_prev, 0, sizeof(q_mouse_btns_prev));
    q_mx = q_my = q_mdown = q_mouse_wheel_delta = q_last_char = q_clip_on = 0;
    q_win_is_open = 1;
#ifdef _WIN32
    HINSTANCE hi = GetModuleHandleA(NULL);
    if (!q_win_reg) {
        WNDCLASSA wc; memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = q_wnd_proc; wc.hInstance = hi;
        wc.lpszClassName = "QotroWinClass"; wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
        RegisterClassA(&wc); q_win_reg = 1;
    }
    if (q_hwnd) { DestroyWindow(q_hwnd); q_hwnd = NULL; }
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, w, h }; AdjustWindowRect(&rc, st, FALSE);
    q_hwnd = CreateWindowExA(0, "QotroWinClass", title, st, CW_USEDEFAULT, CW_USEDEFAULT,
                             rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, hi, NULL);
    if (q_hwnd) { ShowWindow(q_hwnd, SW_SHOW); UpdateWindow(q_hwnd); }
    q_hires_timer_enable();
#else
    (void)title;
#endif
    return Q_BOOL(1);
}
static QVal qbi_win_poll(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    memcpy(q_keys_prev, q_keys, sizeof(q_keys));
    memcpy(q_mouse_btns_prev, q_mouse_btns, sizeof(q_mouse_btns));
    q_mouse_wheel_delta = 0;
    q_last_char = 0;
#ifdef _WIN32
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) q_win_is_open = 0;
        TranslateMessage(&msg); DispatchMessageA(&msg);
    }
#endif
    return Q_INT(q_win_is_open);
}
static QVal qbi_win_clear(QVM *vm, int argc, QVal *args) {
    (void)vm; if (!q_win_fb) return Q_NIL;
    uint32_t c = (uint32_t)q_arg_i(argc, args, 0, 0) & 0xFFFFFFu;
    int total = q_win_w * q_win_h;
    for (int i = 0; i < total; i++) q_win_fb[i] = c;
    return Q_NIL;
}
static QVal qbi_win_color(QVM *vm, int argc, QVal *args) { (void)vm; q_win_col = (uint32_t)q_arg_i(argc, args, 0, 0xFFFFFF); return Q_NIL; }
static QVal qbi_win_pixel(QVM *vm, int argc, QVal *args) { (void)vm; q_win_put((int)q_arg_f(argc, args, 0, 0), (int)q_arg_f(argc, args, 1, 0), q_win_col); return Q_NIL; }
static QVal qbi_win_rect(QVM *vm, int argc, QVal *args) { (void)vm; q_win_rect_draw((int)q_arg_f(argc, args, 0, 0), (int)q_arg_f(argc, args, 1, 0), (int)q_arg_f(argc, args, 2, 0), (int)q_arg_f(argc, args, 3, 0)); return Q_NIL; }
static QVal qbi_win_circle(QVM *vm, int argc, QVal *args) {
    (void)vm; if (!q_win_fb) return Q_NIL;
    int cx = (int)q_arg_f(argc, args, 0, 0), cy = (int)q_arg_f(argc, args, 1, 0), r = (int)q_arg_f(argc, args, 2, 0);
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r2) q_win_put(cx + dx, cy + dy, q_win_col);
    return Q_NIL;
}
static QVal qbi_win_line(QVM *vm, int argc, QVal *args) {
    (void)vm; if (!q_win_fb) return Q_NIL;
    int x0 = (int)q_arg_f(argc, args, 0, 0), y0 = (int)q_arg_f(argc, args, 1, 0);
    int x1 = (int)q_arg_f(argc, args, 2, 0), y1 = (int)q_arg_f(argc, args, 3, 0);
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        q_win_put(x0, y0, q_win_col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
    return Q_NIL;
}
static QVal qbi_win_text(QVM *vm, int argc, QVal *args) {
    if (!q_win_fb) return Q_NIL;
    int cx = (int)q_arg_f(argc, args, 0, 0), y = (int)q_arg_f(argc, args, 1, 0);
    const char *s = q_arg_s(vm, argc, args, 2)->data;
    int scale = (int)q_arg_i(argc, args, 3, 2);
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;
    for (; *s; s++) {
        int ch = (unsigned char)*s;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 32 || ch > 95) ch = '?';
        const unsigned char *g = q_font5x7[ch - 32];
        for (int col = 0; col < 5; col++)
            for (int row = 0; row < 7; row++)
                if (g[col] & (1u << row)) q_win_rect_draw(cx + col * scale, y + row * scale, scale, scale);
        cx += 6 * scale;
    }
    return Q_NIL;
}
static QVal qbi_win_present(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
#ifdef _WIN32
    if (q_hwnd) { HDC hdc = GetDC(q_hwnd); if (hdc) { q_win_blit(hdc); ReleaseDC(q_hwnd, hdc); } }
#endif
    return Q_NIL;
}
static QVal qbi_win_save(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "win_save")) return Q_BOOL(0);
    if (!q_win_fb) return Q_BOOL(0);
    FILE *f = fopen(q_arg_s(vm, argc, args, 0)->data, "wb"); if (!f) return Q_BOOL(0);
    int stride = (q_win_w * 3 + 3) & ~3, fsz = 54 + stride * q_win_h;
    unsigned char hdr[54]; memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = fsz & 255; hdr[3] = (fsz >> 8) & 255; hdr[4] = (fsz >> 16) & 255; hdr[5] = (fsz >> 24) & 255;
    hdr[10] = 54; hdr[14] = 40;
    hdr[18] = q_win_w & 255; hdr[19] = (q_win_w >> 8) & 255;
    hdr[22] = q_win_h & 255; hdr[23] = (q_win_h >> 8) & 255;
    hdr[26] = 1; hdr[28] = 24;
    fwrite(hdr, 1, 54, f);
    unsigned char *row = (unsigned char *)calloc((size_t)stride, 1);
    for (int y = q_win_h - 1; y >= 0; y--) {
        uint32_t *sr = q_win_fb + y * q_win_w;
        for (int x = 0; x < q_win_w; x++) {
            row[x * 3 + 0] = sr[x] & 255; row[x * 3 + 1] = (sr[x] >> 8) & 255; row[x * 3 + 2] = (sr[x] >> 16) & 255;
        }
        fwrite(row, 1, (size_t)stride, f);
    }
    free(row); fclose(f); return Q_BOOL(1);
}
static QVal qbi_key_down(QVM *vm, int argc, QVal *args) {
    int vk = q_key_name_to_vk(q_arg_s(vm, argc, args, 0)->data);
    if (vk <= 0 || vk >= 256) return Q_BOOL(0);
#ifdef _WIN32
    if (GetAsyncKeyState(vk) & 0x8000) return Q_BOOL(1);
#endif
    return Q_BOOL(q_keys[vk] != 0);
}
static QVal qbi_mouse_x(QVM *vm, int argc, QVal *args) { (void)vm; (void)argc; (void)args; return Q_INT(q_mx); }
static QVal qbi_mouse_y(QVM *vm, int argc, QVal *args) { (void)vm; (void)argc; (void)args; return Q_INT(q_my); }
static QVal qbi_mouse_down(QVM *vm, int argc, QVal *args) {
    (void)vm;
    if (argc == 0) return Q_BOOL(q_mdown != 0 || q_mouse_btns[0] != 0);
    int b = 0;
    if (Q_IS_INT(args[0])) b = (int)args[0].as.i;
    else if (Q_IS_OBJ_TYPE(args[0], QOBJ_STR)) {
        const char *s = ((QObjStr *)args[0].as.o)->data;
        if (!strcmp(s, "right") || !strcmp(s, "r")) b = 1;
        else if (!strcmp(s, "middle") || !strcmp(s, "m")) b = 2;
    }
    if (b < 0 || b > 2) return Q_BOOL(0);
    return Q_BOOL(q_mouse_btns[b] != 0 || (b == 0 && q_mdown != 0));
}
static QVal qbi_app_window(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "app_window")) return Q_BOOL(0);
    const char *url = q_arg_s(vm, argc, args, 0)->data;
    int w = (int)q_arg_i(argc, args, 1, 960), h = (int)q_arg_i(argc, args, 2, 640);
    char cmd[1024];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "start \"\" msedge --app=\"%s\" --window-size=%d,%d 2>nul || start \"\" chrome --app=\"%s\" --window-size=%d,%d 2>nul || start \"\" \"%s\"", url, w, h, url, w, h, url);
#else
    (void)w; (void)h;
    snprintf(cmd, sizeof(cmd), "(termux-open-url \"%s\" || xdg-open \"%s\") >/dev/null 2>&1 &", url, url);
#endif
    return Q_BOOL(system(cmd) == 0);
}

/* System, Async, GC */
static QVal qbi_exec(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "exec")) return Q_OBJ(q_str_cstr(vm, ""));
    FILE *p = popen(q_arg_s(vm, argc, args, 0)->data, "r");
    if (!p) return Q_OBJ(q_str_cstr(vm, ""));
    QSB sb; qsb_init(&sb); char tmp[512]; size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), p)) > 0) qsb_add(&sb, tmp, n);
    pclose(p);
    while (sb.len > 0 && (sb.buf[sb.len - 1] == '\n' || sb.buf[sb.len - 1] == '\r')) sb.buf[--sb.len] = '\0';
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len); free(sb.buf); return Q_OBJ(r);
}
static QVal qbi_spawn(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "spawn")) return Q_INT(-1);
    if (q_tcount >= Q_MAX_TASKS) return Q_INT(-1);
    int id = q_tcount++;
    QTask *t = &q_tasks[id]; memset(t, 0, sizeof(*t));
    snprintf(t->cmd, sizeof(t->cmd), "%s", q_arg_s(vm, argc, args, 0)->data);
    t->active = 1;
#ifdef _WIN32
    t->th = CreateThread(NULL, 0, q_task_win, t, 0, NULL);
    if (!t->th) { t->active = 0; t->done = 1; return Q_INT(-1); }
#else
    if (pthread_create(&t->th, NULL, q_task_posix, t) != 0) { t->active = 0; t->done = 1; return Q_INT(-1); }
#endif
    return Q_INT(id);
}
static QVal qbi_task_done(QVM *vm, int argc, QVal *args) {
    (void)vm; int id = (int)q_arg_i(argc, args, 0, -1);
    return Q_BOOL(id < 0 || id >= q_tcount || q_tasks[id].done);
}
static QVal qbi_task_wait(QVM *vm, int argc, QVal *args) {
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id < 0 || id >= q_tcount) return Q_OBJ(q_str_cstr(vm, ""));
    QTask *t = &q_tasks[id];
    if (t->active) {
#ifdef _WIN32
        WaitForSingleObject(t->th, INFINITE); CloseHandle(t->th);
#else
        pthread_join(t->th, NULL);
#endif
        t->active = 0;
    }
    QObjStr *r = t->output ? q_str_new(vm, t->output, t->out_len) : q_str_cstr(vm, "");
    free(t->output); t->output = NULL; t->out_len = 0;
    return Q_OBJ(r);
}
static QVal qbi_args(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    QObjArr *a = q_arr_new(vm, vm->script_argc);
    q_push_root(vm, (QObj *)a);
    for (int i = 0; i < vm->script_argc; i++) q_arr_push(vm, a, Q_OBJ(q_str_cstr(vm, vm->script_argv[i])));
    q_pop_roots(vm, 1);
    return Q_OBJ(a);
}
static QVal qbi_env(QVM *vm, int argc, QVal *args) {
    const char *v = getenv(q_arg_s(vm, argc, args, 0)->data);
    return Q_OBJ(q_str_cstr(vm, v ? v : ""));
}
static QVal qbi_time_ms(QVM *vm, int argc, QVal *args) { (void)argc; (void)args; return Q_INT(q_raw_time_ms() - vm->start_ms); }
static QVal qbi_sleep(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "sleep")) return Q_NIL;
    int64_t ms = q_arg_i(argc, args, 0, 0);
    if (ms > 0) {
#ifdef _WIN32
        Sleep((DWORD)ms);
#else
        struct timespec ts = { (time_t)(ms / 1000), (long)((ms % 1000) * 1000000LL) };
        nanosleep(&ts, NULL);
#endif
    }
    return Q_NIL;
}
static QVal qbi_gc_collect(QVM *vm, int argc, QVal *args) { (void)argc; (void)args; q_gc_collect(vm); return Q_INT((int64_t)vm->gc_bytes); }
static QVal qbi_gc_stats(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_map_set(vm, m, q_str_cstr(vm, "bytes"), Q_INT((int64_t)vm->gc_bytes));
    q_map_set(vm, m, q_str_cstr(vm, "next"), Q_INT((int64_t)vm->gc_next));
    q_map_set(vm, m, q_str_cstr(vm, "collections"), Q_INT((int64_t)vm->gc_collections));
    q_pop_roots(vm, 1);
    return Q_OBJ(m);
}

static void q_def_bi(QVM *vm, const char *name, QBuiltinFn fn, int is_pure) {
    QObjBuiltin *bi = q_builtin_new(vm, name, fn, is_pure);
    q_push_root(vm, (QObj *)bi);
    q_map_set(vm, vm->globals, q_str_cstr(vm, name), Q_OBJ(bi));
    q_pop_roots(vm, 1);
}

/* Bitwise operations (pure builtins for crypto & systems code) */
static QVal qbi_bit_and(QVM *vm, int argc, QVal *args) { (void)vm; return Q_INT((int64_t)((uint64_t)q_arg_i(argc, args, 0, 0) & (uint64_t)q_arg_i(argc, args, 1, 0))); }
static QVal qbi_bit_or(QVM *vm, int argc, QVal *args)  { (void)vm; return Q_INT((int64_t)((uint64_t)q_arg_i(argc, args, 0, 0) | (uint64_t)q_arg_i(argc, args, 1, 0))); }
static QVal qbi_bit_xor(QVM *vm, int argc, QVal *args) { (void)vm; return Q_INT((int64_t)((uint64_t)q_arg_i(argc, args, 0, 0) ^ (uint64_t)q_arg_i(argc, args, 1, 0))); }
static QVal qbi_bit_not(QVM *vm, int argc, QVal *args) { (void)vm; return Q_INT((int64_t)(~(uint64_t)q_arg_i(argc, args, 0, 0))); }
static QVal qbi_bit_shl(QVM *vm, int argc, QVal *args) { (void)vm; int64_t sh = q_arg_i(argc, args, 1, 0); return Q_INT((sh >= 0 && sh < 64) ? (int64_t)((uint64_t)q_arg_i(argc, args, 0, 0) << sh) : 0); }
static QVal qbi_bit_shr(QVM *vm, int argc, QVal *args) { (void)vm; int64_t sh = q_arg_i(argc, args, 1, 0); return Q_INT((sh >= 0 && sh < 64) ? (int64_t)((uint64_t)q_arg_i(argc, args, 0, 0) >> sh) : 0); }
static QVal qbi_ord(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    return Q_INT(s->len > 0 ? (unsigned char)s->data[0] : 0);
}
static QVal qbi_chr(QVM *vm, int argc, QVal *args) {
    char c = (char)(q_arg_i(argc, args, 0, 0) & 255);
    return Q_OBJ(q_str_new(vm, &c, 1));
}
static QVal qbi_str_bytes(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    QObjArr *a = q_arr_new(vm, s->len);
    for (int64_t i = 0; i < s->len; i++) q_arr_push(vm, a, Q_INT((unsigned char)s->data[i]));
    return Q_OBJ(a);
}
static QVal qbi_bytes_str(QVM *vm, int argc, QVal *args) {
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) return Q_OBJ(q_str_cstr(vm, ""));
    QObjArr *a = (QObjArr *)args[0].as.o;
    char *buf = (char *)malloc((size_t)a->len + 1);
    for (int64_t i = 0; i < a->len; i++) buf[i] = (char)(Q_IS_INT(a->data[i]) ? (a->data[i].as.i & 255) : 0);
    buf[a->len] = '\0';
    QObjStr *s = q_str_new(vm, buf, a->len);
    free(buf);
    return Q_OBJ(s);
}


/* Mutable Bytes & Raw Pointer Builtins (v1.2.0 Stage 1) */
static QVal qbi_bytes(QVM *vm, int argc, QVal *args) {
    if (argc == 0 || Q_IS_NIL(args[0])) return Q_OBJ(q_bytes_new(vm, 0));
    if (Q_IS_INT(args[0])) {
        int64_t n = args[0].as.i;
        if (n < 0) n = 0;
        return Q_OBJ(q_bytes_new(vm, n));
    }
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_STR)) {
        QObjStr *s = (QObjStr *)args[0].as.o;
        return Q_OBJ(q_bytes_from_data(vm, (const uint8_t *)s->data, s->len));
    }
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)args[0].as.o;
        return Q_OBJ(q_bytes_from_data(vm, b->data, b->len));
    }
    if (Q_IS_OBJ_TYPE(args[0], QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)args[0].as.o;
        QObjBytes *b = q_bytes_new(vm, a->len);
        for (int64_t i = 0; i < a->len; i++) {
            b->data[i] = (uint8_t)(Q_IS_INT(a->data[i]) ? (a->data[i].as.i & 0xFF) : 0);
        }
        return Q_OBJ(b);
    }
    q_vm_raise_str(vm, "Type error: bytes() expects int, str, arr, or bytes (got '%s')", q_val_typeof(args[0]));
    return Q_NIL;
}

static QObjBytes *q_expect_bytes(QVM *vm, int argc, QVal *args, int idx, const char *fn) {
    if (idx >= argc || !Q_IS_OBJ_TYPE(args[idx], QOBJ_BYTES)) {
        q_vm_raise_str(vm, "Type error: %s() expects bytes argument %d", fn, idx + 1);
        return NULL;
    }
    return (QObjBytes *)args[idx].as.o;
}

static QVal qbi_bytes_len(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_len");
    return b ? Q_INT(b->len) : Q_INT(0);
}
static QVal qbi_bytes_cap(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_cap");
    return b ? Q_INT(b->cap) : Q_INT(0);
}
static QVal qbi_bytes_push(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_push");
    if (!b) return Q_INT(0);
    if (b->external) { q_vm_raise_str(vm, "Error: cannot resize external pointer bytes view"); return Q_INT(b->len); }
    q_bytes_push(vm, b, (uint8_t)(q_arg_i(argc, args, 1, 0) & 0xFF));
    return Q_INT(b->len);
}
static QVal qbi_bytes_append(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_append");
    if (!b || argc < 2) return Q_INT(b ? b->len : 0);
    if (b->external) { q_vm_raise_str(vm, "Error: cannot append to external pointer bytes view"); return Q_INT(b->len); }
    if (Q_IS_OBJ_TYPE(args[1], QOBJ_BYTES)) {
        QObjBytes *s = (QObjBytes *)args[1].as.o;
        if (s == b) {
            int64_t n = b->len;
            q_bytes_reserve(vm, b, n * 2);
            if (n > 0) memcpy(b->data + n, b->data, (size_t)n);
            b->len = n * 2;
        } else {
            q_bytes_append_raw(vm, b, s->data, s->len);
        }
    } else if (Q_IS_OBJ_TYPE(args[1], QOBJ_STR)) {
        QObjStr *s = (QObjStr *)args[1].as.o;
        q_bytes_append_raw(vm, b, (const uint8_t *)s->data, s->len);
    } else if (Q_IS_OBJ_TYPE(args[1], QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)args[1].as.o;
        q_bytes_reserve(vm, b, b->len + a->len);
        for (int64_t i = 0; i < a->len; i++) {
            b->data[b->len++] = (uint8_t)(Q_IS_INT(a->data[i]) ? (a->data[i].as.i & 0xFF) : 0);
        }
    } else if (Q_IS_INT(args[1])) {
        q_bytes_push(vm, b, (uint8_t)(args[1].as.i & 0xFF));
    }
    return Q_INT(b->len);
}
static QVal qbi_bytes_resize(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_resize");
    if (!b) return Q_INT(0);
    if (b->external) { q_vm_raise_str(vm, "Error: cannot resize external pointer bytes view"); return Q_INT(b->len); }
    int64_t n = q_arg_i(argc, args, 1, 0);
    if (n < 0) n = 0;
    if (n > b->len) {
        q_bytes_reserve(vm, b, n);
        memset(b->data + b->len, 0, (size_t)(n - b->len));
    }
    b->len = n;
    return Q_INT(b->len);
}
static QVal qbi_bytes_clear(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_clear");
    if (!b) return Q_NIL;
    if (!b->external) b->len = 0;
    return Q_NIL;
}
static QVal qbi_bytes_fill(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_fill");
    if (!b) return Q_NIL;
    uint8_t val = (uint8_t)(q_arg_i(argc, args, 1, 0) & 0xFF);
    int64_t start = q_arg_i(argc, args, 2, 0);
    int64_t count = argc >= 4 ? q_arg_i(argc, args, 3, b->len - start) : (b->len - start);
    if (start < 0) start = 0;
    if (start >= b->len || count <= 0) return Q_OBJ(b);
    if (start + count > b->len) count = b->len - start;
    memset(b->data + start, val, (size_t)count);
    return Q_OBJ(b);
}
static QVal qbi_bytes_copy(QVM *vm, int argc, QVal *args) {
    QObjBytes *dst = q_expect_bytes(vm, argc, args, 0, "bytes_copy");
    if (!dst || argc < 5) return Q_INT(0);
    int64_t doff = q_arg_i(argc, args, 1, 0);
    const uint8_t *sptr = NULL; int64_t slen = 0;
    if (Q_IS_OBJ_TYPE(args[2], QOBJ_BYTES)) {
        QObjBytes *src = (QObjBytes *)args[2].as.o;
        sptr = src->data; slen = src->len;
    } else if (Q_IS_OBJ_TYPE(args[2], QOBJ_STR)) {
        QObjStr *src = (QObjStr *)args[2].as.o;
        sptr = (const uint8_t *)src->data; slen = src->len;
    } else {
        q_vm_raise_str(vm, "Type error: bytes_copy() source must be bytes or str");
        return Q_INT(0);
    }
    int64_t soff = q_arg_i(argc, args, 3, 0);
    int64_t cnt = q_arg_i(argc, args, 4, 0);
    if (doff < 0 || soff < 0 || cnt <= 0 || doff >= dst->len || soff >= slen) return Q_INT(0);
    if (doff + cnt > dst->len) cnt = dst->len - doff;
    if (soff + cnt > slen) cnt = slen - soff;
    memmove(dst->data + doff, sptr + soff, (size_t)cnt);
    return Q_INT(cnt);
}
static QVal qbi_bytes_slice(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_slice");
    if (!b) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t s = q_arg_i(argc, args, 1, 0);
    int64_t e = argc >= 3 ? q_arg_i(argc, args, 2, b->len) : b->len;
    if (s < 0) s += b->len;
    if (e < 0) e += b->len;
    if (s < 0) s = 0;
    if (e > b->len) e = b->len;
    if (e <= s) return Q_OBJ(q_bytes_new(vm, 0));
    return Q_OBJ(q_bytes_from_data(vm, b->data + s, e - s));
}
static QVal qbi_bytes_find(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_find");
    if (!b || argc < 2) return Q_INT(-1);
    int64_t start = q_arg_i(argc, args, 2, 0);
    if (start < 0) start = 0;
    if (start >= b->len) return Q_INT(-1);
    if (Q_IS_INT(args[1])) {
        uint8_t needle = (uint8_t)(args[1].as.i & 0xFF);
        for (int64_t i = start; i < b->len; i++) if (b->data[i] == needle) return Q_INT(i);
        return Q_INT(-1);
    }
    const uint8_t *np = NULL; int64_t nl = 0;
    if (Q_IS_OBJ_TYPE(args[1], QOBJ_BYTES)) { np = ((QObjBytes *)args[1].as.o)->data; nl = ((QObjBytes *)args[1].as.o)->len; }
    else if (Q_IS_OBJ_TYPE(args[1], QOBJ_STR)) { np = (const uint8_t *)((QObjStr *)args[1].as.o)->data; nl = ((QObjStr *)args[1].as.o)->len; }
    if (nl <= 0) return Q_INT(start);
    if (nl > b->len - start) return Q_INT(-1);
    for (int64_t i = start; i <= b->len - nl; i++) {
        if (memcmp(b->data + i, np, (size_t)nl) == 0) return Q_INT(i);
    }
    return Q_INT(-1);
}
static QVal qbi_bytes_to_str(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_to_str");
    if (!b) return Q_OBJ(q_str_cstr(vm, ""));
    return Q_OBJ(q_str_new(vm, (const char *)b->data, b->len));
}
static QVal qbi_bytes_to_arr(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_to_arr");
    if (!b) return Q_OBJ(q_arr_new(vm, 0));
    QObjArr *a = q_arr_new(vm, b->len);
    for (int64_t i = 0; i < b->len; i++) q_arr_push(vm, a, Q_INT((int64_t)b->data[i]));
    return Q_OBJ(a);
}
static QVal qbi_bytes_to_hex(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_to_hex");
    if (!b || b->len == 0) return Q_OBJ(q_str_cstr(vm, ""));
    static const char hex[] = "0123456789abcdef";
    char *buf = (char *)malloc((size_t)b->len * 2 + 1);
    for (int64_t i = 0; i < b->len; i++) {
        buf[i * 2] = hex[(b->data[i] >> 4) & 0xF];
        buf[i * 2 + 1] = hex[b->data[i] & 0xF];
    }
    buf[b->len * 2] = '\0';
    QObjStr *r = q_str_new(vm, buf, b->len * 2);
    free(buf);
    return Q_OBJ(r);
}
static int q_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static QVal qbi_bytes_from_hex(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    QObjBytes *b = q_bytes_new(vm, 0);
    q_push_root(vm, (QObj *)b);
    int hi = -1;
    for (int64_t i = 0; i < s->len; i++) {
        int nib = q_hex_nibble(s->data[i]);
        if (nib < 0) continue;
        if (hi < 0) hi = nib;
        else { q_bytes_push(vm, b, (uint8_t)((hi << 4) | nib)); hi = -1; }
    }
    q_pop_roots(vm, 1);
    return Q_OBJ(b);
}

static QVal qbi_bytes_read_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "bytes_read_file")) return Q_NIL;
    const char *p = q_arg_s(vm, argc, args, 0)->data;
    FILE *f = fopen(p, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 0) sz = 0;
        QObjBytes *b = q_bytes_new(vm, (int64_t)sz);
        if (sz > 0) {
            size_t nr = fread(b->data, 1, (size_t)sz, f);
            b->len = (int64_t)nr;
        }
        fclose(f);
        return Q_OBJ(b);
    }
    if (vm->vfs) {
        size_t vl = 0;
        const unsigned char *vd = q_vfs_lookup(vm->vfs, p, &vl);
        if (vd) return Q_OBJ(q_bytes_from_data(vm, vd, (int64_t)vl));
    }
    return Q_OBJ(q_bytes_new(vm, 0));
}
static QVal qbi_bytes_write_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "bytes_write_file")) return Q_BOOL(0);
    QObjBytes *b = q_expect_bytes(vm, argc, args, 1, "bytes_write_file");
    if (!b) return Q_BOOL(0);
    FILE *f = fopen(q_arg_s(vm, argc, args, 0)->data, "wb");
    if (!f) return Q_BOOL(0);
    if (b->len > 0) fwrite(b->data, 1, (size_t)b->len, f);
    fclose(f);
    return Q_BOOL(1);
}

/* Typed Little-Endian / Big-Endian Accessors */
static int q_bytes_check_range(QVM *vm, QObjBytes *b, int64_t off, int64_t sz, const char *fn) {
    if (off < 0 || off + sz > b->len) {
        q_vm_raise_str(vm, "Index error: %s offset %" PRId64 " (+%" PRId64 ") out of bounds (len %" PRId64 ")", fn, off, sz, b->len);
        return 0;
    }
    return 1;
}
static QVal qbi_bytes_get_u8(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_u8");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 1, "bytes_get_u8")) return Q_INT(0);
    return Q_INT((int64_t)b->data[off]);
}
static QVal qbi_bytes_set_u8(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_u8");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 1, "bytes_set_u8")) return Q_NIL;
    b->data[off] = (uint8_t)(q_arg_i(argc, args, 2, 0) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_get_u16_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_u16_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 2, "bytes_get_u16_le")) return Q_INT(0);
    uint16_t v = (uint16_t)b->data[off] | ((uint16_t)b->data[off + 1] << 8);
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_get_u16_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_u16_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 2, "bytes_get_u16_be")) return Q_INT(0);
    uint16_t v = ((uint16_t)b->data[off] << 8) | (uint16_t)b->data[off + 1];
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_set_u16_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_u16_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 2, "bytes_set_u16_le")) return Q_NIL;
    uint16_t v = (uint16_t)q_arg_i(argc, args, 2, 0);
    b->data[off] = (uint8_t)(v & 0xFF);
    b->data[off + 1] = (uint8_t)((v >> 8) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_set_u16_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_u16_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 2, "bytes_set_u16_be")) return Q_NIL;
    uint16_t v = (uint16_t)q_arg_i(argc, args, 2, 0);
    b->data[off] = (uint8_t)((v >> 8) & 0xFF);
    b->data[off + 1] = (uint8_t)(v & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_get_u32_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_u32_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 4, "bytes_get_u32_le")) return Q_INT(0);
    uint32_t v = (uint32_t)b->data[off] | ((uint32_t)b->data[off + 1] << 8) |
                 ((uint32_t)b->data[off + 2] << 16) | ((uint32_t)b->data[off + 3] << 24);
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_get_u32_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_u32_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 4, "bytes_get_u32_be")) return Q_INT(0);
    uint32_t v = ((uint32_t)b->data[off] << 24) | ((uint32_t)b->data[off + 1] << 16) |
                 ((uint32_t)b->data[off + 2] << 8) | (uint32_t)b->data[off + 3];
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_get_i32_le(QVM *vm, int argc, QVal *args) {
    QVal r = qbi_bytes_get_u32_le(vm, argc, args);
    return Q_INT((int64_t)(int32_t)(uint32_t)r.as.i);
}
static QVal qbi_bytes_get_i32_be(QVM *vm, int argc, QVal *args) {
    QVal r = qbi_bytes_get_u32_be(vm, argc, args);
    return Q_INT((int64_t)(int32_t)(uint32_t)r.as.i);
}
static QVal qbi_bytes_set_u32_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_u32_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 4, "bytes_set_u32_le")) return Q_NIL;
    uint32_t v = (uint32_t)q_arg_i(argc, args, 2, 0);
    b->data[off] = (uint8_t)(v & 0xFF);
    b->data[off + 1] = (uint8_t)((v >> 8) & 0xFF);
    b->data[off + 2] = (uint8_t)((v >> 16) & 0xFF);
    b->data[off + 3] = (uint8_t)((v >> 24) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_set_u32_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_u32_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 4, "bytes_set_u32_be")) return Q_NIL;
    uint32_t v = (uint32_t)q_arg_i(argc, args, 2, 0);
    b->data[off] = (uint8_t)((v >> 24) & 0xFF);
    b->data[off + 1] = (uint8_t)((v >> 16) & 0xFF);
    b->data[off + 2] = (uint8_t)((v >> 8) & 0xFF);
    b->data[off + 3] = (uint8_t)(v & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_get_i64_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_i64_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 8, "bytes_get_i64_le")) return Q_INT(0);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)b->data[off + i] << (i * 8));
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_get_i64_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_get_i64_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 8, "bytes_get_i64_be")) return Q_INT(0);
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | (uint64_t)b->data[off + i];
    return Q_INT((int64_t)v);
}
static QVal qbi_bytes_set_i64_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_i64_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 8, "bytes_set_i64_le")) return Q_NIL;
    uint64_t v = (uint64_t)q_arg_i(argc, args, 2, 0);
    for (int i = 0; i < 8; i++) b->data[off + i] = (uint8_t)((v >> (i * 8)) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_set_i64_be(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_i64_be");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 8, "bytes_set_i64_be")) return Q_NIL;
    uint64_t v = (uint64_t)q_arg_i(argc, args, 2, 0);
    for (int i = 0; i < 8; i++) b->data[off + i] = (uint8_t)((v >> ((7 - i) * 8)) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_get_f32_le(QVM *vm, int argc, QVal *args) {
    QVal r = qbi_bytes_get_u32_le(vm, argc, args);
    if (vm->has_err) return Q_FLOAT(0.0);
    uint32_t bits = (uint32_t)r.as.i;
    float f = 0.0f;
    memcpy(&f, &bits, 4);
    return Q_FLOAT((double)f);
}
static QVal qbi_bytes_set_f32_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_f32_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 4, "bytes_set_f32_le")) return Q_NIL;
    float f = (float)q_arg_f(argc, args, 2, 0.0);
    uint32_t bits = 0;
    memcpy(&bits, &f, 4);
    b->data[off] = (uint8_t)(bits & 0xFF);
    b->data[off + 1] = (uint8_t)((bits >> 8) & 0xFF);
    b->data[off + 2] = (uint8_t)((bits >> 16) & 0xFF);
    b->data[off + 3] = (uint8_t)((bits >> 24) & 0xFF);
    return Q_NIL;
}
static QVal qbi_bytes_get_f64_le(QVM *vm, int argc, QVal *args) {
    QVal r = qbi_bytes_get_i64_le(vm, argc, args);
    if (vm->has_err) return Q_FLOAT(0.0);
    uint64_t bits = (uint64_t)r.as.i;
    double d = 0.0;
    memcpy(&d, &bits, 8);
    return Q_FLOAT(d);
}
static QVal qbi_bytes_set_f64_le(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_set_f64_le");
    int64_t off = q_arg_i(argc, args, 1, 0);
    if (!b || !q_bytes_check_range(vm, b, off, 8, "bytes_set_f64_le")) return Q_NIL;
    double d = q_arg_f(argc, args, 2, 0.0);
    uint64_t bits = 0;
    memcpy(&bits, &d, 8);
    for (int i = 0; i < 8; i++) b->data[off + i] = (uint8_t)((bits >> (i * 8)) & 0xFF);
    return Q_NIL;
}

/* Raw Pointer Interop */
static QVal qbi_bytes_ptr(QVM *vm, int argc, QVal *args) {
    QObjBytes *b = q_expect_bytes(vm, argc, args, 0, "bytes_ptr");
    if (!b || !b->data) return Q_INT(0);
    return Q_INT((int64_t)(uintptr_t)b->data);
}
static QVal qbi_bytes_from_ptr(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "bytes_from_ptr")) return Q_NIL;
    uintptr_t addr = (uintptr_t)(uint64_t)q_arg_i(argc, args, 0, 0);
    int64_t len = q_arg_i(argc, args, 1, 0);
    return Q_OBJ(q_bytes_from_ptr(vm, (uint8_t *)addr, len));
}
static QVal qbi_ptr_read_cstr(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ptr_read_cstr")) return Q_NIL;
    const char *p = (const char *)(uintptr_t)(uint64_t)q_arg_i(argc, args, 0, 0);
    if (!p) return Q_NIL;
    int64_t max_len = argc >= 2 ? q_arg_i(argc, args, 1, 65536) : 65536;
    if (max_len < 0) max_len = 0;
    int64_t n = 0;
    while (n < max_len && p[n] != '\0') n++;
    return Q_OBJ(q_str_new(vm, p, n));
}
static QVal qbi_ptr_read_bytes(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ptr_read_bytes")) return Q_NIL;
    const uint8_t *p = (const uint8_t *)(uintptr_t)(uint64_t)q_arg_i(argc, args, 0, 0);
    int64_t len = q_arg_i(argc, args, 1, 0);
    if (!p || len <= 0) return Q_OBJ(q_bytes_new(vm, 0));
    return Q_OBJ(q_bytes_from_data(vm, p, len));
}
static QVal qbi_ptr_write_bytes(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ptr_write_bytes")) return Q_INT(0);
    uint8_t *dst = (uint8_t *)(uintptr_t)(uint64_t)q_arg_i(argc, args, 0, 0);
    if (!dst || argc < 2) return Q_INT(0);
    const uint8_t *src = NULL; int64_t slen = 0;
    if (Q_IS_OBJ_TYPE(args[1], QOBJ_BYTES)) { src = ((QObjBytes *)args[1].as.o)->data; slen = ((QObjBytes *)args[1].as.o)->len; }
    else if (Q_IS_OBJ_TYPE(args[1], QOBJ_STR)) { src = (const uint8_t *)((QObjStr *)args[1].as.o)->data; slen = ((QObjStr *)args[1].as.o)->len; }
    else return Q_INT(0);
    int64_t n = argc >= 3 ? q_arg_i(argc, args, 2, slen) : slen;
    if (n > slen) n = slen;
    if (n <= 0) return Q_INT(0);
    memcpy(dst, src, (size_t)n);
    return Q_INT(n);
}
static QVal qbi_ptr_null(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_INT(0);
}

static void q_register_builtins(QVM *vm) {
    q_def_bi(vm, "typeof", qbi_typeof, 1);
    q_def_bi(vm, "str", qbi_str, 1);
    q_def_bi(vm, "int", qbi_int, 1);
    q_def_bi(vm, "float", qbi_float, 1);
    q_def_bi(vm, "bool", qbi_bool, 1);

    q_def_bi(vm, "abs", qbi_abs, 1);
    q_def_bi(vm, "min", qbi_min, 1);
    q_def_bi(vm, "max", qbi_max, 1);
    q_def_bi(vm, "clamp", qbi_clamp, 1);
    q_def_bi(vm, "sqrt", qbi_sqrt, 1);
    q_def_bi(vm, "sin", qbi_sin, 1);
    q_def_bi(vm, "cos", qbi_cos, 1);
    q_def_bi(vm, "tan", qbi_tan, 1);
    q_def_bi(vm, "atan2", qbi_atan2, 1);
    q_def_bi(vm, "pow", qbi_pow, 1);
    q_def_bi(vm, "exp", qbi_exp, 1);
    q_def_bi(vm, "log", qbi_log, 1);
    q_def_bi(vm, "floor", qbi_floor, 1);
    q_def_bi(vm, "ceil", qbi_ceil, 1);
    q_def_bi(vm, "round", qbi_round, 1);
    q_def_bi(vm, "mes", qbi_mes, 1);
    q_def_bi(vm, "ames", qbi_ames, 1);
    q_def_bi(vm, "rand", qbi_rand, 0);

    q_def_bi(vm, "len", qbi_len, 1);
    q_def_bi(vm, "push", qbi_push, 1);
    q_def_bi(vm, "pop", qbi_pop, 1);
    q_def_bi(vm, "slice", qbi_slice, 1);
    q_def_bi(vm, "range", qbi_range, 1);
    q_def_bi(vm, "map", qbi_map, 1);
    q_def_bi(vm, "filter", qbi_filter, 1);
    q_def_bi(vm, "reduce", qbi_reduce, 1);
    q_def_bi(vm, "each", qbi_each, 1);
    q_def_bi(vm, "any", qbi_any, 1);
    q_def_bi(vm, "all", qbi_all, 1);
    q_def_bi(vm, "find", qbi_find, 1);
    q_def_bi(vm, "zip", qbi_zip, 1);
    q_def_bi(vm, "sort", qbi_sort, 1);

    q_def_bi(vm, "mget", qbi_mget, 1);
    q_def_bi(vm, "mset", qbi_mset, 1);
    q_def_bi(vm, "mhas", qbi_mhas, 1);
    q_def_bi(vm, "mdel", qbi_mdel, 1);
    q_def_bi(vm, "mkeys", qbi_mkeys, 1);
    q_def_bi(vm, "mvals", qbi_mvals, 1);

    q_def_bi(vm, "slen", qbi_slen, 1);
    q_def_bi(vm, "contains", qbi_contains, 1);
    q_def_bi(vm, "replace", qbi_replace, 1);
    q_def_bi(vm, "split", qbi_split, 1);
    q_def_bi(vm, "join", qbi_join, 1);
    q_def_bi(vm, "substr", qbi_substr, 1);
    q_def_bi(vm, "index_of", qbi_index_of, 1);
    q_def_bi(vm, "trim", qbi_trim, 1);
    q_def_bi(vm, "lower", qbi_lower, 1);
    q_def_bi(vm, "upper", qbi_upper, 1);

    q_def_bi(vm, "json_parse", qbi_json_parse, 1);
    q_def_bi(vm, "json_stringify", qbi_json_stringify, 1);
    q_def_bi(vm, "json_esc", qbi_json_esc, 1);
    q_def_bi(vm, "json_get", qbi_json_get, 1);
    q_def_bi(vm, "json_num", qbi_json_num, 1);
    q_def_bi(vm, "json_float", qbi_json_float, 1);

    q_def_bi(vm, "read_file", qbi_read_file, 0);
    q_def_bi(vm, "write_file", qbi_write_file, 0);
    q_def_bi(vm, "append_file", qbi_append_file, 0);
    q_def_bi(vm, "file_exists", qbi_file_exists, 1);
    q_def_bi(vm, "read_bytes", qbi_read_bytes, 0);
    q_def_bi(vm, "write_bytes", qbi_write_bytes, 0);
    q_def_bi(vm, "list_dir", qbi_list_dir, 0);
    q_def_bi(vm, "mkdir", qbi_mkdir, 0);
    q_def_bi(vm, "rm", qbi_rm, 0);
    q_def_bi(vm, "is_dir", qbi_is_dir, 1);

    q_def_bi(vm, "http_get", qbi_http_get, 0);
    q_def_bi(vm, "http_post", qbi_http_post, 0);
    q_def_bi(vm, "http_req", qbi_http_req, 0);
    q_def_bi(vm, "http_listen", qbi_http_listen, 0);
    q_def_bi(vm, "http_accept", qbi_http_accept, 0);
    q_def_bi(vm, "http_method", qbi_http_method, 1);
    q_def_bi(vm, "http_path", qbi_http_path, 1);
    q_def_bi(vm, "http_body", qbi_http_body, 1);
    q_def_bi(vm, "http_send", qbi_http_send, 0);
    q_def_bi(vm, "http_send_status", qbi_http_send_status, 0);

    q_def_bi(vm, "kv_open", qbi_kv_open, 0);
    q_def_bi(vm, "kv_set", qbi_kv_set, 0);
    q_def_bi(vm, "kv_get", qbi_kv_get, 1);
    q_def_bi(vm, "kv_has", qbi_kv_has, 1);
    q_def_bi(vm, "kv_del", qbi_kv_del, 0);
    q_def_bi(vm, "kv_keys", qbi_kv_keys, 1);

    q_def_bi(vm, "rgb", qbi_rgb, 1);
    q_def_bi(vm, "win_open", qbi_win_open, 0);
    q_def_bi(vm, "win_poll", qbi_win_poll, 1);
    q_def_bi(vm, "win_clear", qbi_win_clear, 1);
    q_def_bi(vm, "win_color", qbi_win_color, 1);
    q_def_bi(vm, "win_pixel", qbi_win_pixel, 1);
    q_def_bi(vm, "win_rect", qbi_win_rect, 1);
    q_def_bi(vm, "win_circle", qbi_win_circle, 1);
    q_def_bi(vm, "win_line", qbi_win_line, 1);
    q_def_bi(vm, "win_text", qbi_win_text, 1);
    q_def_bi(vm, "win_present", qbi_win_present, 1);
    q_def_bi(vm, "win_save", qbi_win_save, 0);
    q_def_bi(vm, "key_down", qbi_key_down, 1);
    q_def_bi(vm, "mouse_x", qbi_mouse_x, 1);
    q_def_bi(vm, "mouse_y", qbi_mouse_y, 1);
    q_def_bi(vm, "mouse_down", qbi_mouse_down, 1);
    q_def_bi(vm, "app_window", qbi_app_window, 0);

    q_def_bi(vm, "exec", qbi_exec, 0);
    q_def_bi(vm, "spawn", qbi_spawn, 0);
    q_def_bi(vm, "task_done", qbi_task_done, 1);
    q_def_bi(vm, "task_wait", qbi_task_wait, 1);
    q_def_bi(vm, "args", qbi_args, 1);
    q_def_bi(vm, "env", qbi_env, 1);
    q_def_bi(vm, "time_ms", qbi_time_ms, 1);
    q_def_bi(vm, "sleep", qbi_sleep, 0);
    q_def_bi(vm, "gc_collect", qbi_gc_collect, 1);
    q_def_bi(vm, "gc_stats", qbi_gc_stats, 1);

    q_def_bi(vm, "bit_and", qbi_bit_and, 1);
    q_def_bi(vm, "bit_or", qbi_bit_or, 1);
    q_def_bi(vm, "bit_xor", qbi_bit_xor, 1);
    q_def_bi(vm, "bit_not", qbi_bit_not, 1);
    q_def_bi(vm, "bit_shl", qbi_bit_shl, 1);
    q_def_bi(vm, "bit_shr", qbi_bit_shr, 1);
    q_def_bi(vm, "ord", qbi_ord, 1);
    q_def_bi(vm, "chr", qbi_chr, 1);
    q_def_bi(vm, "str_bytes", qbi_str_bytes, 1);
    q_def_bi(vm, "bytes_str", qbi_bytes_str, 1);

    q_def_bi(vm, "bytes", qbi_bytes, 1);
    q_def_bi(vm, "bytes_len", qbi_bytes_len, 1);
    q_def_bi(vm, "bytes_cap", qbi_bytes_cap, 1);
    q_def_bi(vm, "bytes_push", qbi_bytes_push, 1);
    q_def_bi(vm, "bytes_append", qbi_bytes_append, 1);
    q_def_bi(vm, "bytes_resize", qbi_bytes_resize, 1);
    q_def_bi(vm, "bytes_clear", qbi_bytes_clear, 1);
    q_def_bi(vm, "bytes_fill", qbi_bytes_fill, 1);
    q_def_bi(vm, "bytes_copy", qbi_bytes_copy, 1);
    q_def_bi(vm, "bytes_slice", qbi_bytes_slice, 1);
    q_def_bi(vm, "bytes_find", qbi_bytes_find, 1);
    q_def_bi(vm, "bytes_to_str", qbi_bytes_to_str, 1);
    q_def_bi(vm, "bytes_to_arr", qbi_bytes_to_arr, 1);
    q_def_bi(vm, "bytes_to_hex", qbi_bytes_to_hex, 1);
    q_def_bi(vm, "bytes_from_hex", qbi_bytes_from_hex, 1);
    q_def_bi(vm, "bytes_read_file", qbi_bytes_read_file, 0);
    q_def_bi(vm, "bytes_write_file", qbi_bytes_write_file, 0);
    q_def_bi(vm, "bytes_get_u8", qbi_bytes_get_u8, 1);
    q_def_bi(vm, "bytes_set_u8", qbi_bytes_set_u8, 1);
    q_def_bi(vm, "bytes_get_u16_le", qbi_bytes_get_u16_le, 1);
    q_def_bi(vm, "bytes_get_u16_be", qbi_bytes_get_u16_be, 1);
    q_def_bi(vm, "bytes_set_u16_le", qbi_bytes_set_u16_le, 1);
    q_def_bi(vm, "bytes_set_u16_be", qbi_bytes_set_u16_be, 1);
    q_def_bi(vm, "bytes_get_u32_le", qbi_bytes_get_u32_le, 1);
    q_def_bi(vm, "bytes_get_u32_be", qbi_bytes_get_u32_be, 1);
    q_def_bi(vm, "bytes_get_i32_le", qbi_bytes_get_i32_le, 1);
    q_def_bi(vm, "bytes_get_i32_be", qbi_bytes_get_i32_be, 1);
    q_def_bi(vm, "bytes_set_u32_le", qbi_bytes_set_u32_le, 1);
    q_def_bi(vm, "bytes_set_u32_be", qbi_bytes_set_u32_be, 1);
    q_def_bi(vm, "bytes_get_i64_le", qbi_bytes_get_i64_le, 1);
    q_def_bi(vm, "bytes_get_i64_be", qbi_bytes_get_i64_be, 1);
    q_def_bi(vm, "bytes_set_i64_le", qbi_bytes_set_i64_le, 1);
    q_def_bi(vm, "bytes_set_i64_be", qbi_bytes_set_i64_be, 1);
    q_def_bi(vm, "bytes_get_f32_le", qbi_bytes_get_f32_le, 1);
    q_def_bi(vm, "bytes_set_f32_le", qbi_bytes_set_f32_le, 1);
    q_def_bi(vm, "bytes_get_f64_le", qbi_bytes_get_f64_le, 1);
    q_def_bi(vm, "bytes_set_f64_le", qbi_bytes_set_f64_le, 1);
    q_def_bi(vm, "bytes_ptr", qbi_bytes_ptr, 1);
    q_def_bi(vm, "bytes_from_ptr", qbi_bytes_from_ptr, 0);
    q_def_bi(vm, "ptr_read_cstr", qbi_ptr_read_cstr, 0);
    q_def_bi(vm, "ptr_read_bytes", qbi_ptr_read_bytes, 0);
    q_def_bi(vm, "ptr_write_bytes", qbi_ptr_write_bytes, 0);
    q_def_bi(vm, "ptr_null", qbi_ptr_null, 1);
}
