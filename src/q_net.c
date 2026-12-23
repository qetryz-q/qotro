/* ===== NETWORKING: TCP, UDP, DYNAMIC TLS, WEBSOCKET RFC 6455 (Q'otro v1.2.0) ===== */

#define Q_MAX_NET_SOCKS 256
#define Q_MAX_TLS_CONNS 128
#define Q_MAX_WS_CONNS  128

static int q_sock_set_timeout_ms(q_sock_t fd, int64_t ms) {
    if (fd == Q_BAD_SOCK || ms < 0) return 0;
#ifdef _WIN32
    DWORD tv = (DWORD)ms;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
#else
    struct timeval tv;
    tv.tv_sec = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)((ms % 1000) * 1000);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    return 1;
}

static const uint8_t *q_val_as_bytes_view(QVal v, int64_t *out_len) {
    if (Q_IS_OBJ_TYPE(v, QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)v.as.o;
        *out_len = b->len;
        return b->data;
    }
    if (Q_IS_OBJ_TYPE(v, QOBJ_STR)) {
        QObjStr *s = (QObjStr *)v.as.o;
        *out_len = s->len;
        return (const uint8_t *)s->data;
    }
    *out_len = 0;
    return NULL;
}

/* --- Raw TCP & UDP Socket Table --- */

typedef struct {
    q_sock_t fd;
    int      used;
    int      is_udp;
    char     peer[128];
} QNetSock;

static QNetSock q_net_socks[Q_MAX_NET_SOCKS];

static int q_net_alloc_slot(q_sock_t fd, int is_udp, const char *peer) {
    for (int i = 1; i < Q_MAX_NET_SOCKS; i++) {
        if (!q_net_socks[i].used) {
            q_net_socks[i].fd = fd;
            q_net_socks[i].used = 1;
            q_net_socks[i].is_udp = is_udp;
            snprintf(q_net_socks[i].peer, sizeof(q_net_socks[i].peer), "%s", peer ? peer : "");
            return i;
        }
    }
    return -1;
}

static int q_net_valid(int id, int expect_udp) {
    return id > 0 && id < Q_MAX_NET_SOCKS && q_net_socks[id].used &&
           (expect_udp < 0 || q_net_socks[id].is_udp == expect_udp);
}

static q_sock_t q_net_bind_listen(const char *host, int port, int *out_port) {
    q_net_init();
    q_sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == Q_BAD_SOCK) return Q_BAD_SOCK;
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (!host || !host[0] || !strcmp(host, "0.0.0.0") || !strcmp(host, "*")) {
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        inet_pton(AF_INET, host, &sa.sin_addr);
    }
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 64) != 0) {
        q_close_sock(fd);
        return Q_BAD_SOCK;
    }
    if (out_port) {
        socklen_t sl = sizeof(sa);
        if (getsockname(fd, (struct sockaddr *)&sa, &sl) == 0) *out_port = (int)ntohs(sa.sin_port);
    }
    return fd;
}

static QVal qbi_tcp_listen(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_listen")) return Q_INT(-1);
    const char *host = "0.0.0.0";
    int port = 0;
    if (argc == 1) {
        port = (int)q_arg_i(argc, args, 0, 0);
    } else if (argc >= 2) {
        host = q_arg_s(vm, argc, args, 0)->data;
        port = (int)q_arg_i(argc, args, 1, 0);
    }
    int actual_port = port;
    q_sock_t fd = q_net_bind_listen(host, port, &actual_port);
    if (fd == Q_BAD_SOCK) return Q_INT(-1);
    char peer[128];
    snprintf(peer, sizeof(peer), "%s:%d", host, actual_port);
    int id = q_net_alloc_slot(fd, 0, peer);
    if (id < 0) { q_close_sock(fd); return Q_INT(-1); }
    return Q_INT(id);
}

static QVal qbi_tcp_accept(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_accept")) return Q_INT(-1);
    int sid = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(sid, 0)) return Q_INT(-1);
    struct sockaddr_in ca;
    socklen_t cl = sizeof(ca);
    q_sock_t cfd = accept(q_net_socks[sid].fd, (struct sockaddr *)&ca, &cl);
    if (cfd == Q_BAD_SOCK) return Q_INT(-1);
    char ip[64] = {0}, peer[128] = {0};
    inet_ntop(AF_INET, &ca.sin_addr, ip, sizeof(ip));
    snprintf(peer, sizeof(peer), "%s:%d", ip, (int)ntohs(ca.sin_port));
    int cid = q_net_alloc_slot(cfd, 0, peer);
    if (cid < 0) { q_close_sock(cfd); return Q_INT(-1); }
    return Q_INT(cid);
}

static QVal qbi_tcp_connect(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_connect")) return Q_INT(-1);
    if (argc < 2) return Q_INT(-1);
    QObjStr *host = q_arg_s(vm, argc, args, 0);
    int port = (int)q_arg_i(argc, args, 1, 80);
    int64_t timeout_ms = argc >= 3 ? q_arg_i(argc, args, 2, -1) : -1;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d", port);
    q_sock_t fd = q_tcp_connect(host->data, pstr);
    if (fd == Q_BAD_SOCK) return Q_INT(-1);
    if (timeout_ms >= 0) q_sock_set_timeout_ms(fd, timeout_ms);
    char peer[128];
    snprintf(peer, sizeof(peer), "%s:%d", host->data, port);
    int id = q_net_alloc_slot(fd, 0, peer);
    if (id < 0) { q_close_sock(fd); return Q_INT(-1); }
    return Q_INT(id);
}

static QVal qbi_tcp_send(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_send")) return Q_INT(-1);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(id, 0) || argc < 2) return Q_INT(-1);
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[1], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[1], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    int64_t sent = 0;
    while (sent < len) {
        int n = (int)send(q_net_socks[id].fd, (const char *)(buf + sent), (int)(len - sent), 0);
        if (n <= 0) return Q_INT(sent > 0 ? sent : -1);
        sent += n;
    }
    return Q_INT(sent);
}

static QVal qbi_tcp_recv(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_recv")) return Q_OBJ(q_bytes_new(vm, 0));
    int id = (int)q_arg_i(argc, args, 0, -1);
    int64_t max_len = argc >= 2 ? q_arg_i(argc, args, 1, 4096) : 4096;
    if (!q_net_valid(id, 0) || max_len <= 0) return Q_OBJ(q_bytes_new(vm, 0));
    if (max_len > 16 * 1024 * 1024) max_len = 16 * 1024 * 1024;
    QObjBytes *b = q_bytes_new(vm, max_len);
    int n = (int)recv(q_net_socks[id].fd, (char *)b->data, (int)max_len, 0);
    if (n <= 0) { b->len = 0; return Q_OBJ(b); }
    b->len = n;
    return Q_OBJ(b);
}

static QVal qbi_tcp_set_timeout(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_set_timeout")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    int64_t ms = q_arg_i(argc, args, 1, 5000);
    if (!q_net_valid(id, -1)) return Q_BOOL(0);
    return Q_BOOL(q_sock_set_timeout_ms(q_net_socks[id].fd, ms));
}

static QVal qbi_tcp_peer(QVM *vm, int argc, QVal *args) {
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(id, -1)) return Q_OBJ(q_str_cstr(vm, ""));
    return Q_OBJ(q_str_cstr(vm, q_net_socks[id].peer));
}

static QVal qbi_tcp_close(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tcp_close")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(id, -1)) return Q_BOOL(0);
    q_close_sock(q_net_socks[id].fd);
    q_net_socks[id].fd = Q_BAD_SOCK;
    q_net_socks[id].used = 0;
    return Q_BOOL(1);
}

/* --- UDP Sockets --- */

static QVal qbi_udp_open(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    if (!q_check_pure(vm, "udp_open")) return Q_INT(-1);
    q_net_init();
    q_sock_t fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == Q_BAD_SOCK) return Q_INT(-1);
    int id = q_net_alloc_slot(fd, 1, "udp");
    if (id < 0) { q_close_sock(fd); return Q_INT(-1); }
    return Q_INT(id);
}

static QVal qbi_udp_bind(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "udp_bind")) return Q_INT(-1);
    q_net_init();
    const char *host = "0.0.0.0";
    int port = 0;
    if (argc == 1) port = (int)q_arg_i(argc, args, 0, 0);
    else if (argc >= 2) { host = q_arg_s(vm, argc, args, 0)->data; port = (int)q_arg_i(argc, args, 1, 0); }
    q_sock_t fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == Q_BAD_SOCK) return Q_INT(-1);
    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (!host[0] || !strcmp(host, "0.0.0.0") || !strcmp(host, "*")) sa.sin_addr.s_addr = htonl(INADDR_ANY);
    else inet_pton(AF_INET, host, &sa.sin_addr);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { q_close_sock(fd); return Q_INT(-1); }
    socklen_t sl = sizeof(sa);
    int actual = port;
    if (getsockname(fd, (struct sockaddr *)&sa, &sl) == 0) actual = (int)ntohs(sa.sin_port);
    char peer[128];
    snprintf(peer, sizeof(peer), "%s:%d", host, actual);
    int id = q_net_alloc_slot(fd, 1, peer);
    if (id < 0) { q_close_sock(fd); return Q_INT(-1); }
    return Q_INT(id);
}

static QVal qbi_udp_send_to(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "udp_send_to")) return Q_INT(-1);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(id, 1) || argc < 4) return Q_INT(-1);
    QObjStr *host = q_arg_s(vm, argc, args, 1);
    int port = (int)q_arg_i(argc, args, 2, 0);
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[3], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[3], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d", port);
    if (getaddrinfo(host->data, pstr, &hints, &res) != 0 || !res) return Q_INT(-1);
    int n = (int)sendto(q_net_socks[id].fd, (const char *)buf, (int)len, 0, res->ai_addr, (socklen_t)res->ai_addrlen);
    freeaddrinfo(res);
    return Q_INT(n);
}

static QVal qbi_udp_recv_from(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "udp_recv_from")) return Q_NIL;
    int id = (int)q_arg_i(argc, args, 0, -1);
    int64_t max_len = argc >= 2 ? q_arg_i(argc, args, 1, 4096) : 4096;
    if (!q_net_valid(id, 1) || max_len <= 0) return Q_NIL;
    if (max_len > 65536) max_len = 65536;
    QObjBytes *b = q_bytes_new(vm, max_len);
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    int n = (int)recvfrom(q_net_socks[id].fd, (char *)b->data, (int)max_len, 0, (struct sockaddr *)&from, &fl);
    if (n < 0) return Q_NIL;
    b->len = n;
    char ip[64] = {0};
    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
    QObjTuple *t = q_tuple_new(vm, 3);
    q_push_root(vm, (QObj *)t);
    q_push_root(vm, (QObj *)b);
    t->items[0] = Q_OBJ(b);
    t->items[1] = Q_OBJ(q_str_cstr(vm, ip));
    t->items[2] = Q_INT((int64_t)ntohs(from.sin_port));
    q_pop_roots(vm, 2);
    return Q_OBJ(t);
}

static QVal qbi_udp_close(QVM *vm, int argc, QVal *args) {
    return qbi_tcp_close(vm, argc, args);
}

/* --- Dynamic TLS via dlopen("libssl.so") / LoadLibrary (Zero Compile-Time Deps) --- */

typedef struct {
    int   loaded;
    int   attempted;
    void *handle;
    void *(*TLS_client_method)(void);
    void *(*SSL_CTX_new)(void *method);
    void  (*SSL_CTX_free)(void *ctx);
    void *(*SSL_new)(void *ctx);
    int   (*SSL_set_fd)(void *ssl, int fd);
    long  (*SSL_ctrl)(void *ssl, int cmd, long larg, void *parg);
    int   (*SSL_connect)(void *ssl);
    int   (*SSL_read)(void *ssl, void *buf, int num);
    int   (*SSL_write)(void *ssl, const void *buf, int num);
    int   (*SSL_shutdown)(void *ssl);
    void  (*SSL_free)(void *ssl);
} QOpenSSL;

static QOpenSSL q_ssl;

static int q_tls_load_lib(void) {
    if (q_ssl.attempted) return q_ssl.loaded;
    q_ssl.attempted = 1;
#ifdef _WIN32
    static const char *cands[] = { "libssl-3-x64.dll", "libssl-1_1-x64.dll", "ssleay32.dll", NULL };
#elif defined(__APPLE__)
    static const char *cands[] = { "libssl.3.dylib", "libssl.1.1.dylib", "libssl.dylib", NULL };
#else
    static const char *cands[] = { "libssl.so.3", "libssl.so.1.1", "libssl.so", NULL };
#endif
    void *h = NULL;
    for (int i = 0; cands[i] && !h; i++) {
        h = q_dl_open(cands[i], NULL, 0);
    }
    if (!h) return 0;
    q_ssl.handle = h;
    q_ssl.TLS_client_method = (void *(*)(void))q_dl_sym(h, "TLS_client_method");
    if (!q_ssl.TLS_client_method) q_ssl.TLS_client_method = (void *(*)(void))q_dl_sym(h, "SSLv23_client_method");
    q_ssl.SSL_CTX_new  = (void *(*)(void *))q_dl_sym(h, "SSL_CTX_new");
    q_ssl.SSL_CTX_free = (void (*)(void *))q_dl_sym(h, "SSL_CTX_free");
    q_ssl.SSL_new      = (void *(*)(void *))q_dl_sym(h, "SSL_new");
    q_ssl.SSL_set_fd   = (int (*)(void *, int))q_dl_sym(h, "SSL_set_fd");
    q_ssl.SSL_ctrl     = (long (*)(void *, int, long, void *))q_dl_sym(h, "SSL_ctrl");
    q_ssl.SSL_connect  = (int (*)(void *))q_dl_sym(h, "SSL_connect");
    q_ssl.SSL_read     = (int (*)(void *, void *, int))q_dl_sym(h, "SSL_read");
    q_ssl.SSL_write    = (int (*)(void *, const void *, int))q_dl_sym(h, "SSL_write");
    q_ssl.SSL_shutdown = (int (*)(void *))q_dl_sym(h, "SSL_shutdown");
    q_ssl.SSL_free     = (void (*)(void *))q_dl_sym(h, "SSL_free");
    if (q_ssl.TLS_client_method && q_ssl.SSL_CTX_new && q_ssl.SSL_new &&
        q_ssl.SSL_set_fd && q_ssl.SSL_connect && q_ssl.SSL_read && q_ssl.SSL_write &&
        q_ssl.SSL_free && q_ssl.SSL_CTX_free) {
        q_ssl.loaded = 1;
    }
    return q_ssl.loaded;
}

typedef struct {
    int      used;
    q_sock_t fd;
    void    *ctx;
    void    *ssl;
} QTlsConn;

static QTlsConn q_tls_conns[Q_MAX_TLS_CONNS];

static int q_tls_connect_raw(const char *host, int port, int64_t timeout_ms) {
    if (!q_tls_load_lib()) return -1;
    char pstr[16];
    snprintf(pstr, sizeof(pstr), "%d", port);
    q_sock_t fd = q_tcp_connect(host, pstr);
    if (fd == Q_BAD_SOCK) return -1;
    if (timeout_ms >= 0) q_sock_set_timeout_ms(fd, timeout_ms);
    void *ctx = q_ssl.SSL_CTX_new(q_ssl.TLS_client_method());
    if (!ctx) { q_close_sock(fd); return -1; }
    void *ssl = q_ssl.SSL_new(ctx);
    if (!ssl) { q_ssl.SSL_CTX_free(ctx); q_close_sock(fd); return -1; }
    q_ssl.SSL_set_fd(ssl, (int)fd);
    /* SSL_CTRL_SET_TLSEXT_HOSTNAME = 55, TLSEXT_NAMETYPE_host_name = 0 */
    if (q_ssl.SSL_ctrl) q_ssl.SSL_ctrl(ssl, 55, 0, (void *)host);
    if (q_ssl.SSL_connect(ssl) != 1) {
        q_ssl.SSL_free(ssl);
        q_ssl.SSL_CTX_free(ctx);
        q_close_sock(fd);
        return -1;
    }
    for (int i = 1; i < Q_MAX_TLS_CONNS; i++) {
        if (!q_tls_conns[i].used) {
            q_tls_conns[i].used = 1;
            q_tls_conns[i].fd = fd;
            q_tls_conns[i].ctx = ctx;
            q_tls_conns[i].ssl = ssl;
            return i;
        }
    }
    q_ssl.SSL_shutdown(ssl);
    q_ssl.SSL_free(ssl);
    q_ssl.SSL_CTX_free(ctx);
    q_close_sock(fd);
    return -1;
}

static int q_tls_write_raw(int id, const uint8_t *buf, int64_t len) {
    if (id <= 0 || id >= Q_MAX_TLS_CONNS || !q_tls_conns[id].used) return -1;
    int64_t sent = 0;
    while (sent < len) {
        int n = q_ssl.SSL_write(q_tls_conns[id].ssl, buf + sent, (int)(len - sent));
        if (n <= 0) return sent > 0 ? (int)sent : -1;
        sent += n;
    }
    return (int)sent;
}

static int q_tls_read_raw(int id, uint8_t *buf, int max_len) {
    if (id <= 0 || id >= Q_MAX_TLS_CONNS || !q_tls_conns[id].used) return -1;
    return q_ssl.SSL_read(q_tls_conns[id].ssl, buf, max_len);
}

static void q_tls_close_raw(int id) {
    if (id <= 0 || id >= Q_MAX_TLS_CONNS || !q_tls_conns[id].used) return;
    if (q_ssl.SSL_shutdown) q_ssl.SSL_shutdown(q_tls_conns[id].ssl);
    q_ssl.SSL_free(q_tls_conns[id].ssl);
    q_ssl.SSL_CTX_free(q_tls_conns[id].ctx);
    q_close_sock(q_tls_conns[id].fd);
    q_tls_conns[id].used = 0;
}

static QVal qbi_tls_available(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_BOOL(q_tls_load_lib() != 0);
}

static QVal qbi_tls_connect(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tls_connect")) return Q_INT(-1);
    if (argc < 1) return Q_INT(-1);
    QObjStr *host = q_arg_s(vm, argc, args, 0);
    int port = (int)q_arg_i(argc, args, 1, 443);
    int64_t timeout_ms = argc >= 3 ? q_arg_i(argc, args, 2, 10000) : 10000;
    return Q_INT(q_tls_connect_raw(host->data, port, timeout_ms));
}

static QVal qbi_tls_send(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tls_send")) return Q_INT(-1);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (argc < 2) return Q_INT(-1);
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[1], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[1], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    return Q_INT(q_tls_write_raw(id, buf, len));
}

static QVal qbi_tls_recv(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tls_recv")) return Q_OBJ(q_bytes_new(vm, 0));
    int id = (int)q_arg_i(argc, args, 0, -1);
    int64_t max_len = argc >= 2 ? q_arg_i(argc, args, 1, 4096) : 4096;
    if (max_len <= 0) return Q_OBJ(q_bytes_new(vm, 0));
    if (max_len > 4 * 1024 * 1024) max_len = 4 * 1024 * 1024;
    QObjBytes *b = q_bytes_new(vm, max_len);
    int n = q_tls_read_raw(id, b->data, (int)max_len);
    b->len = n > 0 ? n : 0;
    return Q_OBJ(b);
}

static QVal qbi_tls_close(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "tls_close")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    q_tls_close_raw(id);
    return Q_BOOL(1);
}

/* --- Pure-C SHA-1 & Base64 for RFC 6455 WebSocket Handshake --- */

static uint32_t q_rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void q_sha1(const uint8_t *data, size_t len, uint8_t out[20]) {
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    size_t ml = len + 1 + ((len + 9) % 64 ? (64 - ((len + 9) % 64)) : 0) + 8;
    uint8_t *msg = (uint8_t *)calloc(ml, 1);
    if (len > 0) memcpy(msg, data, len);
    msg[len] = 0x80;
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; i++) msg[ml - 1 - i] = (uint8_t)((bits >> (i * 8)) & 0xFF);
    for (size_t off = 0; off < ml; off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)msg[off + i * 4] << 24) | ((uint32_t)msg[off + i * 4 + 1] << 16) |
                   ((uint32_t)msg[off + i * 4 + 2] << 8) | (uint32_t)msg[off + i * 4 + 3];
        }
        for (int i = 16; i < 80; i++) w[i] = q_rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d;            k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else             { f = b ^ c ^ d;            k = 0xCA62C1D6u; }
            uint32_t tmp = q_rol32(a, 5) + f + e + k + w[i];
            e = d; d = c; c = q_rol32(b, 30); b = a; a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    free(msg);
    uint32_t hs[5] = { h0, h1, h2, h3, h4 };
    for (int i = 0; i < 5; i++) {
        out[i * 4]     = (uint8_t)((hs[i] >> 24) & 0xFF);
        out[i * 4 + 1] = (uint8_t)((hs[i] >> 16) & 0xFF);
        out[i * 4 + 2] = (uint8_t)((hs[i] >> 8) & 0xFF);
        out[i * 4 + 3] = (uint8_t)(hs[i] & 0xFF);
    }
}

static size_t q_b64_encode(const uint8_t *in, size_t len, char *out) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     (i + 1 < len ? ((uint32_t)in[i + 1] << 8) : 0) |
                     (i + 2 < len ? (uint32_t)in[i + 2] : 0);
        out[j++] = tbl[(v >> 18) & 63];
        out[j++] = tbl[(v >> 12) & 63];
        out[j++] = (i + 1 < len) ? tbl[(v >> 6) & 63] : '=';
        out[j++] = (i + 2 < len) ? tbl[v & 63] : '=';
    }
    out[j] = '\0';
    return j;
}

/* --- WebSocket Client & Server (RFC 6455) --- */

typedef struct {
    int      used;
    int      is_client;
    int      tls_id;  /* > 0 for wss://, 0 for plain ws:// */
    q_sock_t fd;
} QWsConn;

static QWsConn q_ws_conns[Q_MAX_WS_CONNS];

static int q_ws_raw_write(QWsConn *w, const uint8_t *buf, size_t len) {
    if (w->tls_id > 0) return q_tls_write_raw(w->tls_id, buf, (int64_t)len);
    size_t sent = 0;
    while (sent < len) {
        int n = (int)send(w->fd, (const char *)(buf + sent), (int)(len - sent), 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return (int)sent;
}

static int q_ws_raw_read_exact(QWsConn *w, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        int n = w->tls_id > 0
                ? q_tls_read_raw(w->tls_id, buf + got, (int)(len - got))
                : (int)recv(w->fd, (char *)(buf + got), (int)(len - got), 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return (int)got;
}

static int q_ws_send_frame(QWsConn *w, uint8_t opcode, const uint8_t *payload, size_t len) {
    uint8_t hdr[14];
    size_t hlen = 0;
    hdr[hlen++] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    uint8_t mask_bit = w->is_client ? 0x80u : 0x00u;
    if (len < 126) {
        hdr[hlen++] = (uint8_t)(mask_bit | len);
    } else if (len <= 65535) {
        hdr[hlen++] = (uint8_t)(mask_bit | 126);
        hdr[hlen++] = (uint8_t)((len >> 8) & 0xFF);
        hdr[hlen++] = (uint8_t)(len & 0xFF);
    } else {
        hdr[hlen++] = (uint8_t)(mask_bit | 127);
        uint64_t l64 = (uint64_t)len;
        for (int i = 7; i >= 0; i--) hdr[hlen++] = (uint8_t)((l64 >> (i * 8)) & 0xFF);
    }
    uint8_t mask[4] = {0, 0, 0, 0};
    if (w->is_client) {
        uint32_t r = (uint32_t)rand() ^ (uint32_t)q_raw_time_ms();
        mask[0] = (uint8_t)(r & 0xFF);
        mask[1] = (uint8_t)((r >> 8) & 0xFF);
        mask[2] = (uint8_t)((r >> 16) & 0xFF);
        mask[3] = (uint8_t)((r >> 24) & 0xFF);
        memcpy(hdr + hlen, mask, 4);
        hlen += 4;
    }
    if (q_ws_raw_write(w, hdr, hlen) < 0) return -1;
    if (len == 0) return 0;
    if (w->is_client) {
        uint8_t *tmp = (uint8_t *)malloc(len);
        for (size_t i = 0; i < len; i++) tmp[i] = payload[i] ^ mask[i & 3];
        int rc = q_ws_raw_write(w, tmp, len);
        free(tmp);
        return rc;
    }
    return q_ws_raw_write(w, payload, len);
}

static QVal qbi_ws_listen(QVM *vm, int argc, QVal *args) {
    return qbi_tcp_listen(vm, argc, args);
}

static QVal qbi_ws_accept(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ws_accept")) return Q_INT(-1);
    int sid = (int)q_arg_i(argc, args, 0, -1);
    if (!q_net_valid(sid, 0)) return Q_INT(-1);
    q_sock_t cfd = accept(q_net_socks[sid].fd, NULL, NULL);
    if (cfd == Q_BAD_SOCK) return Q_INT(-1);

    /* Read HTTP upgrade request */
    char req[4096];
    size_t rlen = 0;
    while (rlen < sizeof(req) - 1) {
        int n = (int)recv(cfd, req + rlen, (int)(sizeof(req) - 1 - rlen), 0);
        if (n <= 0) { q_close_sock(cfd); return Q_INT(-1); }
        rlen += (size_t)n;
        req[rlen] = '\0';
        if (strstr(req, "\r\n\r\n")) break;
    }

    /* Extract Sec-WebSocket-Key */
    char key[128] = {0};
    const char *p = req;
    while (*p) {
        if (strncasecmp(p, "Sec-WebSocket-Key:", 18) == 0) {
            p += 18;
            while (*p == ' ' || *p == '\t') p++;
            size_t k = 0;
            while (*p && *p != '\r' && *p != '\n' && k < sizeof(key) - 1) key[k++] = *p++;
            key[k] = '\0';
            break;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    if (!key[0]) { q_close_sock(cfd); return Q_INT(-1); }

    char concat[256];
    snprintf(concat, sizeof(concat), "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    uint8_t digest[20];
    q_sha1((const uint8_t *)concat, strlen(concat), digest);
    char accept_b64[64];
    q_b64_encode(digest, 20, accept_b64);

    char resp[512];
    int rn = snprintf(resp, sizeof(resp),
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n\r\n", accept_b64);
    send(cfd, resp, rn, 0);

    for (int i = 1; i < Q_MAX_WS_CONNS; i++) {
        if (!q_ws_conns[i].used) {
            q_ws_conns[i].used = 1;
            q_ws_conns[i].is_client = 0;
            q_ws_conns[i].tls_id = 0;
            q_ws_conns[i].fd = cfd;
            return Q_INT(i);
        }
    }
    q_close_sock(cfd);
    return Q_INT(-1);
}

static QVal qbi_ws_connect(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ws_connect")) return Q_INT(-1);
    if (argc < 1) return Q_INT(-1);
    QObjStr *url = q_arg_s(vm, argc, args, 0);
    int64_t timeout_ms = argc >= 2 ? q_arg_i(argc, args, 1, 10000) : 10000;
    const char *u = url->data;
    int is_wss = 0;
    if (strncmp(u, "wss://", 6) == 0) { is_wss = 1; u += 6; }
    else if (strncmp(u, "ws://", 5) == 0) { is_wss = 0; u += 5; }

    char host[256] = {0}, path[1024] = "/";
    int port = is_wss ? 443 : 80;
    const char *slash = strchr(u, '/');
    const char *host_end = slash ? slash : u + strlen(u);
    if (slash) snprintf(path, sizeof(path), "%s", slash);
    const char *colon = NULL;
    for (const char *q = u; q < host_end; q++) if (*q == ':') colon = q;
    if (colon) {
        size_t hl = (size_t)(colon - u);
        if (hl >= sizeof(host)) hl = sizeof(host) - 1;
        memcpy(host, u, hl); host[hl] = '\0';
        port = atoi(colon + 1);
    } else {
        size_t hl = (size_t)(host_end - u);
        if (hl >= sizeof(host)) hl = sizeof(host) - 1;
        memcpy(host, u, hl); host[hl] = '\0';
    }

    QWsConn tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.is_client = 1;
    tmp.fd = Q_BAD_SOCK;
    if (is_wss) {
        tmp.tls_id = q_tls_connect_raw(host, port, timeout_ms);
        if (tmp.tls_id < 0) return Q_INT(-1);
    } else {
        char pstr[16];
        snprintf(pstr, sizeof(pstr), "%d", port);
        tmp.fd = q_tcp_connect(host, pstr);
        if (tmp.fd == Q_BAD_SOCK) return Q_INT(-1);
        q_sock_set_timeout_ms(tmp.fd, timeout_ms);
    }

    uint8_t nonce[16];
    for (int i = 0; i < 16; i++) nonce[i] = (uint8_t)((rand() ^ (int)q_raw_time_ms()) & 0xFF);
    char key_b64[64];
    q_b64_encode(nonce, 16, key_b64);

    char req[2048];
    int rn = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s:%d\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        path, host, port, key_b64);
    if (q_ws_raw_write(&tmp, (const uint8_t *)req, (size_t)rn) < 0) {
        if (tmp.tls_id > 0) q_tls_close_raw(tmp.tls_id);
        else q_close_sock(tmp.fd);
        return Q_INT(-1);
    }

    char resp[4096];
    size_t rlen = 0;
    while (rlen < sizeof(resp) - 1) {
        uint8_t ch = 0;
        if (q_ws_raw_read_exact(&tmp, &ch, 1) < 0) break;
        resp[rlen++] = (char)ch;
        resp[rlen] = '\0';
        if (rlen >= 4 && memcmp(resp + rlen - 4, "\r\n\r\n", 4) == 0) break;
    }
    if (!strstr(resp, "101")) {
        if (tmp.tls_id > 0) q_tls_close_raw(tmp.tls_id);
        else q_close_sock(tmp.fd);
        return Q_INT(-1);
    }

    for (int i = 1; i < Q_MAX_WS_CONNS; i++) {
        if (!q_ws_conns[i].used) {
            tmp.used = 1;
            q_ws_conns[i] = tmp;
            return Q_INT(i);
        }
    }
    if (tmp.tls_id > 0) q_tls_close_raw(tmp.tls_id);
    else q_close_sock(tmp.fd);
    return Q_INT(-1);
}

static QVal qbi_ws_send(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ws_send")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id <= 0 || id >= Q_MAX_WS_CONNS || !q_ws_conns[id].used || argc < 2) return Q_BOOL(0);
    uint8_t opcode = Q_IS_OBJ_TYPE(args[1], QOBJ_BYTES) ? 0x02 : 0x01;
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[1], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[1], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    return Q_BOOL(q_ws_send_frame(&q_ws_conns[id], opcode, buf, (size_t)len) >= 0);
}

static QVal qbi_ws_recv(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ws_recv")) return Q_NIL;
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id <= 0 || id >= Q_MAX_WS_CONNS || !q_ws_conns[id].used) return Q_NIL;
    QWsConn *w = &q_ws_conns[id];

    for (;;) {
        uint8_t hdr[2];
        if (q_ws_raw_read_exact(w, hdr, 2) < 0) return Q_NIL;
        uint8_t opcode = hdr[0] & 0x0Fu;
        int masked = (hdr[1] & 0x80u) != 0;
        uint64_t plen = hdr[1] & 0x7Fu;
        if (plen == 126) {
            uint8_t ext[2];
            if (q_ws_raw_read_exact(w, ext, 2) < 0) return Q_NIL;
            plen = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (plen == 127) {
            uint8_t ext[8];
            if (q_ws_raw_read_exact(w, ext, 8) < 0) return Q_NIL;
            plen = 0;
            for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
        }
        if (plen > 32 * 1024 * 1024) return Q_NIL;
        uint8_t mask[4] = {0, 0, 0, 0};
        if (masked && q_ws_raw_read_exact(w, mask, 4) < 0) return Q_NIL;
        uint8_t *buf = plen > 0 ? (uint8_t *)malloc((size_t)plen) : NULL;
        if (plen > 0 && q_ws_raw_read_exact(w, buf, (size_t)plen) < 0) { free(buf); return Q_NIL; }
        if (masked && buf) {
            for (size_t i = 0; i < (size_t)plen; i++) buf[i] ^= mask[i & 3];
        }
        if (opcode == 0x09) {
            /* Ping -> auto Pong */
            q_ws_send_frame(w, 0x0A, buf, (size_t)plen);
            free(buf);
            continue;
        }
        if (opcode == 0x0A) { free(buf); continue; }
        if (opcode == 0x08) {
            q_ws_send_frame(w, 0x08, NULL, 0);
            free(buf);
            return Q_NIL;
        }
        QVal out;
        if (opcode == 0x02) out = Q_OBJ(q_bytes_from_data(vm, buf, (int64_t)plen));
        else out = Q_OBJ(q_str_new(vm, buf ? (const char *)buf : "", (int64_t)plen));
        free(buf);
        return out;
    }
}

static QVal qbi_ws_close(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "ws_close")) return Q_BOOL(0);
    int id = (int)q_arg_i(argc, args, 0, -1);
    if (id <= 0 || id >= Q_MAX_WS_CONNS || !q_ws_conns[id].used) return Q_BOOL(0);
    q_ws_send_frame(&q_ws_conns[id], 0x08, NULL, 0);
    if (q_ws_conns[id].tls_id > 0) q_tls_close_raw(q_ws_conns[id].tls_id);
    else if (q_ws_conns[id].fd != Q_BAD_SOCK) q_close_sock(q_ws_conns[id].fd);
    q_ws_conns[id].used = 0;
    return Q_BOOL(1);
}

static void q_register_net_builtins(QVM *vm) {
    q_def_bi(vm, "tcp_listen", qbi_tcp_listen, 0);
    q_def_bi(vm, "tcp_accept", qbi_tcp_accept, 0);
    q_def_bi(vm, "tcp_connect", qbi_tcp_connect, 0);
    q_def_bi(vm, "tcp_send", qbi_tcp_send, 0);
    q_def_bi(vm, "tcp_recv", qbi_tcp_recv, 0);
    q_def_bi(vm, "tcp_set_timeout", qbi_tcp_set_timeout, 0);
    q_def_bi(vm, "tcp_peer", qbi_tcp_peer, 1);
    q_def_bi(vm, "tcp_close", qbi_tcp_close, 0);

    q_def_bi(vm, "udp_open", qbi_udp_open, 0);
    q_def_bi(vm, "udp_bind", qbi_udp_bind, 0);
    q_def_bi(vm, "udp_send_to", qbi_udp_send_to, 0);
    q_def_bi(vm, "udp_recv_from", qbi_udp_recv_from, 0);
    q_def_bi(vm, "udp_close", qbi_udp_close, 0);

    q_def_bi(vm, "tls_available", qbi_tls_available, 1);
    q_def_bi(vm, "tls_connect", qbi_tls_connect, 0);
    q_def_bi(vm, "tls_send", qbi_tls_send, 0);
    q_def_bi(vm, "tls_recv", qbi_tls_recv, 0);
    q_def_bi(vm, "tls_close", qbi_tls_close, 0);

    q_def_bi(vm, "ws_listen", qbi_ws_listen, 0);
    q_def_bi(vm, "ws_accept", qbi_ws_accept, 0);
    q_def_bi(vm, "ws_connect", qbi_ws_connect, 0);
    q_def_bi(vm, "ws_send", qbi_ws_send, 0);
    q_def_bi(vm, "ws_recv", qbi_ws_recv, 0);
    q_def_bi(vm, "ws_close", qbi_ws_close, 0);
}
