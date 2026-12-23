/* ===== SYSTEM: SUBPROCESSES WITH PIPES, TIME, COMPACT NFA REGEX (Q'otro v1.2.0) ===== */

#define Q_MAX_PROCS 64

typedef struct {
    int used;
    int stdin_open;
    int stdout_open;
    int stderr_open;
    int waited;
    int exit_code;
#ifdef _WIN32
    HANDLE h_proc;
    HANDLE h_in;
    HANDLE h_out;
    HANDLE h_err;
#else
    pid_t  pid;
    int    fd_in;
    int    fd_out;
    int    fd_err;
#endif
} QSubProc;

static QSubProc q_procs[Q_MAX_PROCS];

static int q_proc_valid(int id) {
    return id > 0 && id < Q_MAX_PROCS && q_procs[id].used;
}

static int q_proc_spawn_impl(QVM *vm, QVal cmd_val) {
    int slot = -1;
    for (int i = 1; i < Q_MAX_PROCS; i++) if (!q_procs[i].used) { slot = i; break; }
    if (slot < 0) return -1;

#ifdef _WIN32
    QSB cmd_sb;
    qsb_init(&cmd_sb);
    if (Q_IS_OBJ_TYPE(cmd_val, QOBJ_ARR)) {
        QObjArr *a = (QObjArr *)cmd_val.as.o;
        for (int64_t i = 0; i < a->len; i++) {
            if (i > 0) qsb_add(&cmd_sb, " ", 1);
            QObjStr *s = q_val_to_str(vm, a->data[i], 0);
            int need_q = (strchr(s->data, ' ') != NULL || strchr(s->data, '\t') != NULL || s->len == 0);
            if (need_q) qsb_add(&cmd_sb, "\"", 1);
            qsb_add(&cmd_sb, s->data, (size_t)s->len);
            if (need_q) qsb_add(&cmd_sb, "\"", 1);
        }
    } else {
        QObjStr *s = q_val_to_str(vm, cmd_val, 0);
        qsb_adds(&cmd_sb, "cmd.exe /C ");
        qsb_add(&cmd_sb, s->data, (size_t)s->len);
    }

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE in_r = NULL, in_w = NULL, out_r = NULL, out_w = NULL, err_r = NULL, err_w = NULL;
    if (!CreatePipe(&in_r, &in_w, &sa, 0) ||
        !CreatePipe(&out_r, &out_w, &sa, 0) ||
        !CreatePipe(&err_r, &err_w, &sa, 0)) {
        free(cmd_sb.buf);
        return -1;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_r;
    si.hStdOutput = out_w;
    si.hStdError = err_w;

    BOOL ok = CreateProcessA(NULL, cmd_sb.buf, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmd_sb.buf);
    CloseHandle(in_r); CloseHandle(out_w); CloseHandle(err_w);
    if (!ok) {
        CloseHandle(in_w); CloseHandle(out_r); CloseHandle(err_r);
        return -1;
    }
    CloseHandle(pi.hThread);
    q_procs[slot].used = 1;
    q_procs[slot].stdin_open = 1;
    q_procs[slot].stdout_open = 1;
    q_procs[slot].stderr_open = 1;
    q_procs[slot].waited = 0;
    q_procs[slot].exit_code = 0;
    q_procs[slot].h_proc = pi.hProcess;
    q_procs[slot].h_in = in_w;
    q_procs[slot].h_out = out_r;
    q_procs[slot].h_err = err_r;
    return slot;
#else
    int p_in[2], p_out[2], p_err[2];
    if (pipe(p_in) != 0) return -1;
    if (pipe(p_out) != 0) { close(p_in[0]); close(p_in[1]); return -1; }
    if (pipe(p_err) != 0) { close(p_in[0]); close(p_in[1]); close(p_out[0]); close(p_out[1]); return -1; }

    char **argv_exec = NULL;
    int is_arr = Q_IS_OBJ_TYPE(cmd_val, QOBJ_ARR);
    int argc_exec = 0;
    if (is_arr) {
        QObjArr *a = (QObjArr *)cmd_val.as.o;
        argc_exec = (int)a->len;
        argv_exec = (char **)calloc((size_t)argc_exec + 1, sizeof(char *));
        for (int i = 0; i < argc_exec; i++) {
            QObjStr *s = q_val_to_str(vm, a->data[i], 0);
            argv_exec[i] = strdup(s->data);
        }
    } else {
        QObjStr *s = q_val_to_str(vm, cmd_val, 0);
        argc_exec = 3;
        argv_exec = (char **)calloc(4, sizeof(char *));
        argv_exec[0] = strdup("/bin/sh");
        argv_exec[1] = strdup("-c");
        argv_exec[2] = strdup(s->data);
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(p_in[0]); close(p_in[1]); close(p_out[0]); close(p_out[1]); close(p_err[0]); close(p_err[1]);
        for (int i = 0; i < argc_exec; i++) free(argv_exec[i]);
        free(argv_exec);
        return -1;
    }
    if (pid == 0) {
        dup2(p_in[0], STDIN_FILENO);
        dup2(p_out[1], STDOUT_FILENO);
        dup2(p_err[1], STDERR_FILENO);
        close(p_in[0]); close(p_in[1]);
        close(p_out[0]); close(p_out[1]);
        close(p_err[0]); close(p_err[1]);
        if (is_arr) execvp(argv_exec[0], argv_exec);
        else {
            execv("/bin/sh", argv_exec);
            execvp("sh", argv_exec);
        }
        _exit(127);
    }
    for (int i = 0; i < argc_exec; i++) free(argv_exec[i]);
    free(argv_exec);
    close(p_in[0]);
    close(p_out[1]);
    close(p_err[1]);

    q_procs[slot].used = 1;
    q_procs[slot].stdin_open = 1;
    q_procs[slot].stdout_open = 1;
    q_procs[slot].stderr_open = 1;
    q_procs[slot].waited = 0;
    q_procs[slot].exit_code = 0;
    q_procs[slot].pid = pid;
    q_procs[slot].fd_in = p_in[1];
    q_procs[slot].fd_out = p_out[0];
    q_procs[slot].fd_err = p_err[0];
    return slot;
#endif
}

static QVal qbi_proc_spawn(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_spawn")) return Q_INT(-1);
    if (argc < 1) return Q_INT(-1);
    return Q_INT(q_proc_spawn_impl(vm, args[0]));
}

static QVal qbi_proc_write(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_write")) return Q_INT(-1);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id) || !q_procs[id].stdin_open || argc < 2) return Q_INT(-1);
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[1], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[1], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
#ifdef _WIN32
    DWORD written = 0;
    if (!WriteFile(q_procs[id].h_in, buf, (DWORD)len, &written, NULL)) return Q_INT(-1);
    return Q_INT((int64_t)written);
#else
    ssize_t n = write(q_procs[id].fd_in, buf, (size_t)len);
    return Q_INT((int64_t)n);
#endif
}

static QVal qbi_proc_close_stdin(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_close_stdin")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id) || !q_procs[id].stdin_open) return Q_BOOL(0);
#ifdef _WIN32
    CloseHandle(q_procs[id].h_in);
    q_procs[id].h_in = NULL;
#else
    close(q_procs[id].fd_in);
    q_procs[id].fd_in = -1;
#endif
    q_procs[id].stdin_open = 0;
    return Q_BOOL(1);
}

static QObjStr *q_proc_read_pipe(QVM *vm, int id, int is_err, int64_t max_bytes) {
    QSB sb;
    qsb_init(&sb);
    char chunk[4096];
    int open_flag = is_err ? q_procs[id].stderr_open : q_procs[id].stdout_open;
    if (!open_flag) {
        QObjStr *r = q_str_cstr(vm, "");
        free(sb.buf);
        return r;
    }
    if (max_bytes > 0) {
        size_t want = (size_t)max_bytes;
        if (want > sizeof(chunk)) want = sizeof(chunk);
#ifdef _WIN32
        DWORD nr = 0;
        HANDLE h = is_err ? q_procs[id].h_err : q_procs[id].h_out;
        if (ReadFile(h, chunk, (DWORD)want, &nr, NULL) && nr > 0) qsb_add(&sb, chunk, (size_t)nr);
#else
        int fd = is_err ? q_procs[id].fd_err : q_procs[id].fd_out;
        ssize_t nr = read(fd, chunk, want);
        if (nr > 0) qsb_add(&sb, chunk, (size_t)nr);
#endif
    } else {
        for (;;) {
#ifdef _WIN32
            DWORD nr = 0;
            HANDLE h = is_err ? q_procs[id].h_err : q_procs[id].h_out;
            if (!ReadFile(h, chunk, sizeof(chunk), &nr, NULL) || nr == 0) break;
            qsb_add(&sb, chunk, (size_t)nr);
#else
            int fd = is_err ? q_procs[id].fd_err : q_procs[id].fd_out;
            ssize_t nr = read(fd, chunk, sizeof(chunk));
            if (nr <= 0) break;
            qsb_add(&sb, chunk, (size_t)nr);
#endif
        }
    }
    QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return r;
}

static QVal qbi_proc_read_stdout(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_read_stdout")) return Q_OBJ(q_str_cstr(vm, ""));
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id)) return Q_OBJ(q_str_cstr(vm, ""));
    int64_t max_b = argc >= 2 ? q_arg_i(argc, args, 1, 0) : 0;
    return Q_OBJ(q_proc_read_pipe(vm, id, 0, max_b));
}

static QVal qbi_proc_read_stderr(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_read_stderr")) return Q_OBJ(q_str_cstr(vm, ""));
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id)) return Q_OBJ(q_str_cstr(vm, ""));
    int64_t max_b = argc >= 2 ? q_arg_i(argc, args, 1, 0) : 0;
    return Q_OBJ(q_proc_read_pipe(vm, id, 1, max_b));
}

static QVal qbi_proc_wait(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_wait")) return Q_INT(-1);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id)) return Q_INT(-1);
    QSubProc *p = &q_procs[id];
#ifdef _WIN32
    if (p->stdin_open)  { CloseHandle(p->h_in);  p->stdin_open = 0; }
    if (p->stdout_open) { CloseHandle(p->h_out); p->stdout_open = 0; }
    if (p->stderr_open) { CloseHandle(p->h_err); p->stderr_open = 0; }
    WaitForSingleObject(p->h_proc, INFINITE);
    DWORD ec = 0;
    GetExitCodeProcess(p->h_proc, &ec);
    CloseHandle(p->h_proc);
    p->exit_code = (int)ec;
#else
    if (p->stdin_open)  { close(p->fd_in);  p->stdin_open = 0; }
    if (p->stdout_open) { close(p->fd_out); p->stdout_open = 0; }
    if (p->stderr_open) { close(p->fd_err); p->stderr_open = 0; }
    int st = 0;
    waitpid(p->pid, &st, 0);
    p->exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
    int code = p->exit_code;
    p->used = 0;
    return Q_INT(code);
}

static QVal qbi_proc_kill(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_kill")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_proc_valid(id)) return Q_BOOL(0);
#ifdef _WIN32
    TerminateProcess(q_procs[id].h_proc, 1);
#else
    kill(q_procs[id].pid, SIGKILL);
#endif
    return Q_BOOL(1);
}

static QVal qbi_proc_run(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "proc_run")) return Q_NIL;
    if (argc < 1) return Q_NIL;
    int id = q_proc_spawn_impl(vm, args[0]);
    if (id < 0) return Q_NIL;
    if (argc >= 2 && !Q_IS_NIL(args[1])) {
        QVal wa[2] = { Q_INT(id), args[1] };
        qbi_proc_write(vm, 2, wa);
    }
    QVal ca[1] = { Q_INT(id) };
    qbi_proc_close_stdin(vm, 1, ca);
    QObjStr *out = q_proc_read_pipe(vm, id, 0, 0);
    q_push_root(vm, (QObj *)out);
    QObjStr *err = q_proc_read_pipe(vm, id, 1, 0);
    q_push_root(vm, (QObj *)err);
    QVal code = qbi_proc_wait(vm, 1, ca);
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_map_set(vm, m, q_str_cstr(vm, "code"), code);
    q_map_set(vm, m, q_str_cstr(vm, "stdout"), Q_OBJ(out));
    q_map_set(vm, m, q_str_cstr(vm, "stderr"), Q_OBJ(err));
    q_pop_roots(vm, 3);
    return Q_OBJ(m);
}

/* --- High-Resolution & Calendar Time Builtins --- */

static QVal qbi_time_unix(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_INT((int64_t)time(NULL));
}

static QVal qbi_time_unix_ms(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    uint64_t t = (((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - 116444736000000000ULL;
    return Q_INT((int64_t)(t / 10000ULL));
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return Q_INT((int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL));
#endif
}

static QVal qbi_time_mono_ns(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER cnt;
    QueryPerformanceCounter(&cnt);
    return Q_INT((int64_t)((double)cnt.QuadPart * 1e9 / (double)freq.QuadPart));
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return Q_INT((int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec);
#endif
}

static QVal q_tm_to_map(QVM *vm, const struct tm *t) {
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_map_set(vm, m, q_str_cstr(vm, "year"), Q_INT(t->tm_year + 1900));
    q_map_set(vm, m, q_str_cstr(vm, "month"), Q_INT(t->tm_mon + 1));
    q_map_set(vm, m, q_str_cstr(vm, "day"), Q_INT(t->tm_mday));
    q_map_set(vm, m, q_str_cstr(vm, "hour"), Q_INT(t->tm_hour));
    q_map_set(vm, m, q_str_cstr(vm, "min"), Q_INT(t->tm_min));
    q_map_set(vm, m, q_str_cstr(vm, "sec"), Q_INT(t->tm_sec));
    q_map_set(vm, m, q_str_cstr(vm, "wday"), Q_INT(t->tm_wday));
    q_map_set(vm, m, q_str_cstr(vm, "yday"), Q_INT(t->tm_yday + 1));
    q_pop_roots(vm, 1);
    return Q_OBJ(m);
}

static QVal qbi_time_utc(QVM *vm, int argc, QVal *args) {
    time_t ts = argc >= 1 ? (time_t)q_arg_i(argc, args, 0, (int64_t)time(NULL)) : time(NULL);
    struct tm out;
#ifdef _WIN32
    gmtime_s(&out, &ts);
#else
    gmtime_r(&ts, &out);
#endif
    return q_tm_to_map(vm, &out);
}

static QVal qbi_time_local(QVM *vm, int argc, QVal *args) {
    time_t ts = argc >= 1 ? (time_t)q_arg_i(argc, args, 0, (int64_t)time(NULL)) : time(NULL);
    struct tm out;
#ifdef _WIN32
    localtime_s(&out, &ts);
#else
    localtime_r(&ts, &out);
#endif
    return q_tm_to_map(vm, &out);
}

static QVal qbi_time_format(QVM *vm, int argc, QVal *args) {
    time_t ts = argc >= 1 ? (time_t)q_arg_i(argc, args, 0, (int64_t)time(NULL)) : time(NULL);
    const char *fmt = argc >= 2 ? q_arg_s(vm, argc, args, 1)->data : "%Y-%m-%d %H:%M:%S";
    int is_utc = argc >= 3 ? q_val_truthy(args[2]) : 1;
    struct tm out;
#ifdef _WIN32
    if (is_utc) gmtime_s(&out, &ts); else localtime_s(&out, &ts);
#else
    if (is_utc) gmtime_r(&ts, &out); else localtime_r(&ts, &out);
#endif
    char buf[256];
    size_t n = strftime(buf, sizeof(buf), fmt, &out);
    return Q_OBJ(q_str_new(vm, buf, (int64_t)n));
}

/* --- Compact Thompson NFA Regex Engine (Linear-Time O(nm), Zero ReDoS) --- */

enum {
    QRX_LIT = 1,
    QRX_ANY,
    QRX_CLASS,
    QRX_BOL,
    QRX_EOL,
    QRX_SPLIT,
    QRX_MATCH
};

typedef struct {
    int     op;
    uint8_t ch;
    uint8_t cls[32]; /* 256-bit character class bitmap */
    int     out1;
    int     out2;
} QRxState;

#define Q_RX_MAX_STATES 512

typedef struct {
    QRxState st[Q_RX_MAX_STATES];
    int      n;
    const char *p;
    int      err;
} QRxComp;

static int qrx_add(QRxComp *c, int op, uint8_t ch, int o1, int o2) {
    if (c->n >= Q_RX_MAX_STATES) { c->err = 1; return 0; }
    int id = c->n++;
    memset(&c->st[id], 0, sizeof(QRxState));
    c->st[id].op = op;
    c->st[id].ch = ch;
    c->st[id].out1 = o1;
    c->st[id].out2 = o2;
    return id;
}

static inline void qrx_cls_set(uint8_t cls[32], uint8_t b) { cls[b >> 3] |= (uint8_t)(1u << (b & 7)); }
static inline int  qrx_cls_has(const uint8_t cls[32], uint8_t b) { return (cls[b >> 3] >> (b & 7)) & 1; }

static void qrx_cls_add_escape(uint8_t cls[32], char e) {
    for (int i = 0; i < 256; i++) {
        int m = 0;
        switch (e) {
            case 'd': m = (i >= '0' && i <= '9'); break;
            case 'D': m = !(i >= '0' && i <= '9'); break;
            case 'w': m = (isalnum(i) || i == '_'); break;
            case 'W': m = !(isalnum(i) || i == '_'); break;
            case 's': m = (i == ' ' || i == '\t' || i == '\n' || i == '\r' || i == '\f' || i == '\v'); break;
            case 'S': m = !(i == ' ' || i == '\t' || i == '\n' || i == '\r' || i == '\f' || i == '\v'); break;
        }
        if (m) qrx_cls_set(cls, (uint8_t)i);
    }
}

typedef struct {
    int start;
    int out_list[128];
    int out_cnt;
} QRxFrag;

static void qrx_patch(QRxComp *c, QRxFrag *f, int target) {
    for (int i = 0; i < f->out_cnt; i++) {
        int idx = f->out_list[i];
        int is_out2 = idx & 1;
        int sid = idx >> 1;
        if (is_out2) c->st[sid].out2 = target;
        else c->st[sid].out1 = target;
    }
}

static QRxFrag qrx_frag1(int start, int out_ref) {
    QRxFrag f; f.start = start; f.out_cnt = 1; f.out_list[0] = out_ref; return f;
}

static QRxFrag qrx_append_outs(QRxFrag a, QRxFrag b) {
    for (int i = 0; i < b.out_cnt && a.out_cnt < 128; i++) a.out_list[a.out_cnt++] = b.out_list[i];
    return a;
}

static QRxFrag qrx_parse_alt(QRxComp *c);

static QRxFrag qrx_parse_atom(QRxComp *c) {
    char ch = *c->p;
    if (ch == '(') {
        c->p++;
        QRxFrag f = qrx_parse_alt(c);
        if (*c->p == ')') c->p++;
        return f;
    }
    if (ch == '.') {
        c->p++;
        int s = qrx_add(c, QRX_ANY, 0, -1, -1);
        return qrx_frag1(s, s << 1);
    }
    if (ch == '^') {
        c->p++;
        int s = qrx_add(c, QRX_BOL, 0, -1, -1);
        return qrx_frag1(s, s << 1);
    }
    if (ch == '$') {
        c->p++;
        int s = qrx_add(c, QRX_EOL, 0, -1, -1);
        return qrx_frag1(s, s << 1);
    }
    if (ch == '[') {
        c->p++;
        int s = qrx_add(c, QRX_CLASS, 0, -1, -1);
        int neg = 0;
        if (*c->p == '^') { neg = 1; c->p++; }
        int first = 1;
        while (*c->p && (*c->p != ']' || first)) {
            first = 0;
            uint8_t a = (uint8_t)*c->p++;
            if (a == '\\' && *c->p) {
                char e = *c->p++;
                if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
                    qrx_cls_add_escape(c->st[s].cls, e);
                    continue;
                }
                if (e == 'n') a = '\n'; else if (e == 'r') a = '\r'; else if (e == 't') a = '\t';
                else a = (uint8_t)e;
            }
            if (*c->p == '-' && c->p[1] && c->p[1] != ']') {
                c->p++;
                uint8_t b = (uint8_t)*c->p++;
                if (b == '\\' && *c->p) b = (uint8_t)*c->p++;
                if (a <= b) for (int k = a; k <= b; k++) qrx_cls_set(c->st[s].cls, (uint8_t)k);
            } else {
                qrx_cls_set(c->st[s].cls, a);
            }
        }
        if (*c->p == ']') c->p++;
        if (neg) for (int i = 0; i < 32; i++) c->st[s].cls[i] = (uint8_t)(~c->st[s].cls[i]);
        return qrx_frag1(s, s << 1);
    }
    if (ch == '\\' && c->p[1]) {
        c->p++;
        char e = *c->p++;
        if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
            int s = qrx_add(c, QRX_CLASS, 0, -1, -1);
            qrx_cls_add_escape(c->st[s].cls, e);
            return qrx_frag1(s, s << 1);
        }
        uint8_t lit = (e == 'n') ? '\n' : (e == 'r') ? '\r' : (e == 't') ? '\t' : (uint8_t)e;
        int s = qrx_add(c, QRX_LIT, lit, -1, -1);
        return qrx_frag1(s, s << 1);
    }
    c->p++;
    int s = qrx_add(c, QRX_LIT, (uint8_t)ch, -1, -1);
    return qrx_frag1(s, s << 1);
}

static QRxFrag qrx_parse_quant(QRxComp *c) {
    QRxFrag f = qrx_parse_atom(c);
    while (*c->p == '*' || *c->p == '+' || *c->p == '?') {
        char q = *c->p++;
        if (q == '*') {
            int s = qrx_add(c, QRX_SPLIT, 0, f.start, -1);
            qrx_patch(c, &f, s);
            f = qrx_frag1(s, (s << 1) | 1);
        } else if (q == '+') {
            int s = qrx_add(c, QRX_SPLIT, 0, f.start, -1);
            qrx_patch(c, &f, s);
            f.out_cnt = 1;
            f.out_list[0] = (s << 1) | 1;
        } else if (q == '?') {
            int s = qrx_add(c, QRX_SPLIT, 0, f.start, -1);
            QRxFrag r = qrx_frag1(s, (s << 1) | 1);
            f = qrx_append_outs(r, f);
            f.start = s;
        }
    }
    return f;
}

static QRxFrag qrx_parse_concat(QRxComp *c) {
    int has = 0;
    QRxFrag acc;
    memset(&acc, 0, sizeof(acc));
    while (*c->p && *c->p != '|' && *c->p != ')') {
        QRxFrag f = qrx_parse_quant(c);
        if (!has) { acc = f; has = 1; }
        else {
            qrx_patch(c, &acc, f.start);
            acc.out_cnt = f.out_cnt;
            memcpy(acc.out_list, f.out_list, (size_t)f.out_cnt * sizeof(int));
        }
    }
    if (!has) {
        int s = qrx_add(c, QRX_SPLIT, 0, -1, -1);
        c->st[s].out2 = -1;
        return qrx_frag1(s, s << 1);
    }
    return acc;
}

static QRxFrag qrx_parse_alt(QRxComp *c) {
    QRxFrag left = qrx_parse_concat(c);
    while (*c->p == '|') {
        c->p++;
        QRxFrag right = qrx_parse_concat(c);
        int s = qrx_add(c, QRX_SPLIT, 0, left.start, right.start);
        QRxFrag combined = qrx_append_outs(left, right);
        combined.start = s;
        left = combined;
    }
    return left;
}

static int qrx_compile(QRxComp *c, const char *pat) {
    memset(c, 0, sizeof(*c));
    c->p = pat;
    QRxFrag root = qrx_parse_alt(c);
    int m = qrx_add(c, QRX_MATCH, 0, -1, -1);
    qrx_patch(c, &root, m);
    return c->err ? -1 : root.start;
}

static void qrx_add_state(QRxComp *c, int *list, int *cnt, int *gen_arr, int gen,
                          int sid, const char *text, size_t len, size_t pos) {
    if (sid < 0 || sid >= c->n || gen_arr[sid] == gen) return;
    gen_arr[sid] = gen;
    QRxState *s = &c->st[sid];
    if (s->op == QRX_SPLIT) {
        if (s->out1 >= 0) qrx_add_state(c, list, cnt, gen_arr, gen, s->out1, text, len, pos);
        if (s->out2 >= 0) qrx_add_state(c, list, cnt, gen_arr, gen, s->out2, text, len, pos);
        return;
    }
    if (s->op == QRX_BOL) {
        if (pos == 0 || text[pos - 1] == '\n') qrx_add_state(c, list, cnt, gen_arr, gen, s->out1, text, len, pos);
        return;
    }
    if (s->op == QRX_EOL) {
        if (pos == len || text[pos] == '\n') qrx_add_state(c, list, cnt, gen_arr, gen, s->out1, text, len, pos);
        return;
    }
    list[(*cnt)++] = sid;
}

/* Returns longest match end >= start_pos, or -1 if no match at start_pos */
static int64_t qrx_exec_at(QRxComp *c, int start_state, const char *text, size_t len, size_t start_pos) {
    int cur[Q_RX_MAX_STATES], nxt[Q_RX_MAX_STATES], gen_arr[Q_RX_MAX_STATES];
    memset(gen_arr, 0, sizeof(gen_arr));
    int gen = 1, cur_n = 0;
    qrx_add_state(c, cur, &cur_n, gen_arr, gen++, start_state, text, len, start_pos);

    int64_t best_end = -1;
    for (int i = 0; i < cur_n; i++) if (c->st[cur[i]].op == QRX_MATCH) { best_end = (int64_t)start_pos; break; }

    for (size_t pos = start_pos; pos < len && cur_n > 0; pos++) {
        uint8_t ch = (uint8_t)text[pos];
        int nxt_n = 0;
        int g = gen++;
        for (int i = 0; i < cur_n; i++) {
            QRxState *s = &c->st[cur[i]];
            int ok = 0;
            if (s->op == QRX_LIT) ok = (s->ch == ch);
            else if (s->op == QRX_ANY) ok = (ch != '\n');
            else if (s->op == QRX_CLASS) ok = qrx_cls_has(s->cls, ch);
            if (ok) qrx_add_state(c, nxt, &nxt_n, gen_arr, g, s->out1, text, len, pos + 1);
        }
        memcpy(cur, nxt, (size_t)nxt_n * sizeof(int));
        cur_n = nxt_n;
        for (int i = 0; i < cur_n; i++) if (c->st[cur[i]].op == QRX_MATCH) { best_end = (int64_t)(pos + 1); break; }
    }
    return best_end;
}

static int qrx_search(QRxComp *c, int start_state, const char *text, size_t len, size_t from,
                      int64_t *out_start, int64_t *out_end) {
    for (size_t pos = from; pos <= len; pos++) {
        int64_t end = qrx_exec_at(c, start_state, text, len, pos);
        if (end >= 0) {
            if (out_start) *out_start = (int64_t)pos;
            if (out_end) *out_end = end;
            return 1;
        }
    }
    return 0;
}

static QVal qbi_regex_match(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_BOOL(0);
    QObjStr *pat = q_arg_s(vm, argc, args, 0);
    QObjStr *txt = q_arg_s(vm, argc, args, 1);
    QRxComp c;
    int st = qrx_compile(&c, pat->data);
    if (st < 0) { q_vm_raise_str(vm, "Regex error: pattern too complex"); return Q_BOOL(0); }
    return Q_BOOL(qrx_search(&c, st, txt->data, (size_t)txt->len, 0, NULL, NULL));
}

static QVal qbi_regex_find(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_NIL;
    QObjStr *pat = q_arg_s(vm, argc, args, 0);
    QObjStr *txt = q_arg_s(vm, argc, args, 1);
    int64_t from = argc >= 3 ? q_arg_i(argc, args, 2, 0) : 0;
    if (from < 0) from = 0;
    if (from > txt->len) return Q_NIL;
    QRxComp c;
    int st = qrx_compile(&c, pat->data);
    if (st < 0) { q_vm_raise_str(vm, "Regex error: pattern too complex"); return Q_NIL; }
    int64_t ms = 0, me = 0;
    if (!qrx_search(&c, st, txt->data, (size_t)txt->len, (size_t)from, &ms, &me)) return Q_NIL;
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_map_set(vm, m, q_str_cstr(vm, "match"), Q_OBJ(q_str_new(vm, txt->data + ms, me - ms)));
    q_map_set(vm, m, q_str_cstr(vm, "start"), Q_INT(ms));
    q_map_set(vm, m, q_str_cstr(vm, "end"), Q_INT(me));
    q_pop_roots(vm, 1);
    return Q_OBJ(m);
}

static QVal qbi_regex_find_all(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 2) return Q_OBJ(out);
    QObjStr *pat = q_arg_s(vm, argc, args, 0);
    QObjStr *txt = q_arg_s(vm, argc, args, 1);
    QRxComp c;
    int st = qrx_compile(&c, pat->data);
    if (st < 0) { q_vm_raise_str(vm, "Regex error: pattern too complex"); return Q_OBJ(out); }
    q_push_root(vm, (QObj *)out);
    size_t pos = 0, len = (size_t)txt->len;
    while (pos <= len) {
        int64_t ms = 0, me = 0;
        if (!qrx_search(&c, st, txt->data, len, pos, &ms, &me)) break;
        q_arr_push(vm, out, Q_OBJ(q_str_new(vm, txt->data + ms, me - ms)));
        pos = (me > ms) ? (size_t)me : (size_t)(ms + 1);
    }
    q_pop_roots(vm, 1);
    return Q_OBJ(out);
}

static QVal qbi_regex_replace(QVM *vm, int argc, QVal *args) {
    if (argc < 3) return argc >= 2 ? args[1] : Q_OBJ(q_str_cstr(vm, ""));
    QObjStr *pat = q_arg_s(vm, argc, args, 0);
    QObjStr *txt = q_arg_s(vm, argc, args, 1);
    QObjStr *rep = q_arg_s(vm, argc, args, 2);
    QRxComp c;
    int st = qrx_compile(&c, pat->data);
    if (st < 0) { q_vm_raise_str(vm, "Regex error: pattern too complex"); return Q_OBJ(txt); }
    QSB sb;
    qsb_init(&sb);
    size_t pos = 0, len = (size_t)txt->len;
    while (pos <= len) {
        int64_t ms = 0, me = 0;
        if (!qrx_search(&c, st, txt->data, len, pos, &ms, &me)) {
            if (pos < len) qsb_add(&sb, txt->data + pos, len - pos);
            break;
        }
        if ((size_t)ms > pos) qsb_add(&sb, txt->data + pos, (size_t)ms - pos);
        qsb_add(&sb, rep->data, (size_t)rep->len);
        if (me > ms) {
            pos = (size_t)me;
        } else {
            if ((size_t)ms < len) qsb_add(&sb, txt->data + ms, 1);
            pos = (size_t)ms + 1;
        }
    }
    QObjStr *res = q_str_new(vm, sb.buf, (int64_t)sb.len);
    free(sb.buf);
    return Q_OBJ(res);
}

static QVal qbi_regex_split(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 2) return Q_OBJ(out);
    QObjStr *pat = q_arg_s(vm, argc, args, 0);
    QObjStr *txt = q_arg_s(vm, argc, args, 1);
    QRxComp c;
    int st = qrx_compile(&c, pat->data);
    if (st < 0) { q_vm_raise_str(vm, "Regex error: pattern too complex"); return Q_OBJ(out); }
    q_push_root(vm, (QObj *)out);
    size_t pos = 0, len = (size_t)txt->len;
    while (pos <= len) {
        int64_t ms = 0, me = 0;
        if (!qrx_search(&c, st, txt->data, len, pos, &ms, &me)) {
            q_arr_push(vm, out, Q_OBJ(q_str_new(vm, txt->data + pos, (int64_t)(len - pos))));
            break;
        }
        q_arr_push(vm, out, Q_OBJ(q_str_new(vm, txt->data + pos, ms - (int64_t)pos)));
        pos = (me > ms) ? (size_t)me : (size_t)(ms + 1);
        if (pos == len && me == (int64_t)len && me > ms) {
            q_arr_push(vm, out, Q_OBJ(q_str_cstr(vm, "")));
            break;
        }
    }
    q_pop_roots(vm, 1);
    return Q_OBJ(out);
}

static void q_register_sys_builtins(QVM *vm) {
    q_def_bi(vm, "proc_spawn", qbi_proc_spawn, 0);
    q_def_bi(vm, "proc_write", qbi_proc_write, 0);
    q_def_bi(vm, "proc_close_stdin", qbi_proc_close_stdin, 0);
    q_def_bi(vm, "proc_read_stdout", qbi_proc_read_stdout, 0);
    q_def_bi(vm, "proc_read_stderr", qbi_proc_read_stderr, 0);
    q_def_bi(vm, "proc_wait", qbi_proc_wait, 0);
    q_def_bi(vm, "proc_kill", qbi_proc_kill, 0);
    q_def_bi(vm, "proc_run", qbi_proc_run, 0);

    q_def_bi(vm, "time_unix", qbi_time_unix, 0);
    q_def_bi(vm, "time_unix_ms", qbi_time_unix_ms, 0);
    q_def_bi(vm, "time_mono_ns", qbi_time_mono_ns, 0);
    q_def_bi(vm, "time_utc", qbi_time_utc, 1);
    q_def_bi(vm, "time_local", qbi_time_local, 1);
    q_def_bi(vm, "time_format", qbi_time_format, 1);

    q_def_bi(vm, "regex_match", qbi_regex_match, 1);
    q_def_bi(vm, "regex_find", qbi_regex_find, 1);
    q_def_bi(vm, "regex_find_all", qbi_regex_find_all, 1);
    q_def_bi(vm, "regex_replace", qbi_regex_replace, 1);
    q_def_bi(vm, "regex_split", qbi_regex_split, 1);
}
