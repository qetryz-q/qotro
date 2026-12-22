/* ===== MULTI-FILE QVFS STANDALONE BUNDLER (qotro build) ===== */

static const char Q_VF_MAGIC[8] = { 'Q', 'O', 'T', 'R', 'O', 'V', 'F', '1' };

static int q_get_self_path(const char *argv0, char *out, size_t cap) {
#ifdef _WIN32
    (void)argv0;
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    return (n > 0 && n < (DWORD)cap) ? 1 : 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n > 0) { out[n] = '\0'; return 1; }
    snprintf(out, cap, "%s", argv0 ? argv0 : "qotro");
    return 1;
#endif
}

static QVfs *q_load_embedded_vfs(const char *argv0) {
    char self_path[1024];
    if (!q_get_self_path(argv0, self_path, sizeof(self_path))) return NULL;
    FILE *f = fopen(self_path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long fsz = ftell(f);
    if (fsz < 12) { fclose(f); return NULL; }
    fseek(f, fsz - 12, SEEK_SET);
    unsigned char tail[12];
    if (fread(tail, 1, 12, f) != 12) { fclose(f); return NULL; }
    if (memcmp(tail + 4, Q_VF_MAGIC, 8) != 0) { fclose(f); return NULL; }
    uint32_t blob_sz = (uint32_t)tail[0] | ((uint32_t)tail[1] << 8) |
                       ((uint32_t)tail[2] << 16) | ((uint32_t)tail[3] << 24);
    if (blob_sz < 4 || (long)blob_sz > fsz - 12 || blob_sz > 67108864u) { fclose(f); return NULL; }
    unsigned char *blob = (unsigned char *)malloc(blob_sz);
    if (!blob) { fclose(f); return NULL; }
    fseek(f, fsz - 12 - (long)blob_sz, SEEK_SET);
    if (fread(blob, 1, blob_sz, f) != blob_sz) { free(blob); fclose(f); return NULL; }
    fclose(f);

    uint32_t pos = 0;
    uint32_t cnt = (uint32_t)blob[0] | ((uint32_t)blob[1] << 8) | ((uint32_t)blob[2] << 16) | ((uint32_t)blob[3] << 24);
    pos += 4;
    if (cnt > 4096) { free(blob); return NULL; }
    QVfs *vfs = (QVfs *)calloc(1, sizeof(QVfs));
    vfs->entries = (QVfsEntry *)calloc(cnt, sizeof(QVfsEntry));
    vfs->count = (int)cnt;
    for (uint32_t i = 0; i < cnt; i++) {
        if (pos + 4 > blob_sz) break;
        uint32_t plen = (uint32_t)blob[pos] | ((uint32_t)blob[pos + 1] << 8) | ((uint32_t)blob[pos + 2] << 16) | ((uint32_t)blob[pos + 3] << 24);
        pos += 4;
        if (pos + plen + 4 > blob_sz) break;
        vfs->entries[i].path = (char *)malloc(plen + 1);
        memcpy(vfs->entries[i].path, blob + pos, plen);
        vfs->entries[i].path[plen] = '\0';
        pos += plen;
        uint32_t dlen = (uint32_t)blob[pos] | ((uint32_t)blob[pos + 1] << 8) | ((uint32_t)blob[pos + 2] << 16) | ((uint32_t)blob[pos + 3] << 24);
        pos += 4;
        if (pos + dlen > blob_sz) break;
        vfs->entries[i].data = (unsigned char *)malloc(dlen + 1);
        if (dlen > 0) memcpy(vfs->entries[i].data, blob + pos, dlen);
        vfs->entries[i].data[dlen] = '\0';
        vfs->entries[i].len = dlen;
        pos += dlen;
    }
    free(blob);
    return vfs;
}

typedef struct {
    char **keys;
    unsigned char **data;
    size_t *lens;
    int count;
    int cap;
} QBundleSet;

static int qbundle_has(QBundleSet *bs, const char *key) {
    for (int i = 0; i < bs->count; i++) if (strcmp(bs->keys[i], key) == 0) return 1;
    return 0;
}

static void qbundle_add(QBundleSet *bs, const char *key, const unsigned char *data, size_t len) {
    if (qbundle_has(bs, key)) return;
    if (bs->count >= bs->cap) {
        int nc = bs->cap < 16 ? 16 : bs->cap * 2;
        bs->keys = (char **)realloc(bs->keys, (size_t)nc * sizeof(char *));
        bs->data = (unsigned char **)realloc(bs->data, (size_t)nc * sizeof(unsigned char *));
        bs->lens = (size_t *)realloc(bs->lens, (size_t)nc * sizeof(size_t));
        bs->cap = nc;
    }
    bs->keys[bs->count] = strdup(key);
    bs->data[bs->count] = (unsigned char *)malloc(len + 1);
    if (len > 0) memcpy(bs->data[bs->count], data, len);
    bs->data[bs->count][len] = '\0';
    bs->lens[bs->count] = len;
    bs->count++;
}

static void qbundle_put_u32(unsigned char **buf, size_t *len, size_t *cap, uint32_t v) {
    if (*len + 4 > *cap) { *cap = (*cap < 256 ? 256 : *cap * 2) + 4; *buf = (unsigned char *)realloc(*buf, *cap); }
    (*buf)[(*len)++] = (unsigned char)(v & 255u);
    (*buf)[(*len)++] = (unsigned char)((v >> 8) & 255u);
    (*buf)[(*len)++] = (unsigned char)((v >> 16) & 255u);
    (*buf)[(*len)++] = (unsigned char)((v >> 24) & 255u);
}

static void qbundle_put_bytes(unsigned char **buf, size_t *len, size_t *cap, const void *p, size_t n) {
    if (*len + n > *cap) { while (*len + n > *cap) *cap = (*cap < 256 ? 256 : *cap * 2); *buf = (unsigned char *)realloc(*buf, *cap); }
    if (n > 0) memcpy(*buf + *len, p, n);
    *len += n;
}

static void qbundle_collect_links(QAstList *stmts, QBundleSet *bs) {
    for (int i = 0; i < stmts->len; i++) {
        QAst *s = stmts->items[i];
        if (s->kind == QAST_LINK) {
            const char *lp = s->as.link.path;
            size_t flen = 0;
            FILE *f = fopen(lp, "rb");
            if (f) {
                fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
                if (sz >= 0) {
                    unsigned char *d = (unsigned char *)malloc((size_t)sz + 1);
                    flen = fread(d, 1, (size_t)sz, f);
                    qbundle_add(bs, lp, d, flen);
                    /* Also register under relative std/... name if present so standalone works anywhere */
                    const char *std_pos = strstr(lp, "std/");
                    if (std_pos) qbundle_add(bs, std_pos, d, flen);
                    free(d);
                }
                fclose(f);
            }
            qbundle_collect_links(&s->as.link.linked_stmts, bs);
        }
    }
}

static void qbundle_dir_of(const char *path, char *out, size_t cap) {
    const char *sl = strrchr(path, '/');
    const char *bs = strrchr(path, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (!sl) { snprintf(out, cap, "."); return; }
    size_t dl = (size_t)(sl - path);
    if (dl >= cap) dl = cap - 1;
    memcpy(out, path, dl); out[dl] = '\0';
}

static int q_cmd_build(const char *argv0, int argc, char **argv) {
    const char *in_path = argv[2];
    const char *out_arg = NULL;
    QBundleSet bs = { NULL, NULL, NULL, 0, 0 };

    for (int i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) { out_arg = argv[++i]; }
        else if (!strcmp(argv[i], "--asset") && i + 1 < argc) {
            const char *ap = argv[++i];
            FILE *af = fopen(ap, "rb");
            if (!af) { fprintf(stderr, "Error: cannot open asset '%s'\n", ap); return 1; }
            fseek(af, 0, SEEK_END); long sz = ftell(af); fseek(af, 0, SEEK_SET);
            unsigned char *d = (unsigned char *)malloc((size_t)sz + 1);
            size_t nr = fread(d, 1, (size_t)sz, af); fclose(af);
            qbundle_add(&bs, ap, d, nr);
            free(d);
        }
    }

    size_t main_len = 0;
    FILE *sf = fopen(in_path, "rb");
    if (!sf) { fprintf(stderr, "Error: cannot open '%s'\n", in_path); return 1; }
    fseek(sf, 0, SEEK_END); long ssz = ftell(sf); fseek(sf, 0, SEEK_SET);
    if (ssz <= 0 || ssz > 16777216L) { fclose(sf); fprintf(stderr, "Error: invalid script size\n"); return 1; }
    char *sbuf = (char *)malloc((size_t)ssz + 1);
    main_len = fread(sbuf, 1, (size_t)ssz, sf);
    sbuf[main_len] = '\0';
    fclose(sf);

    /* Parse & compile to validate everything and collect all linked modules */
    QVM vm; q_vm_init(&vm);
    int fid = q_register_source(&vm, in_path, sbuf, main_len);
    QLexer lx; qlex_init(&lx, &vm, sbuf, fid);
    QArena arena = { NULL };
    QParser ps; memset(&ps, 0, sizeof(ps));
    ps.vm = &vm; ps.arena = &arena; ps.lx = &lx;
    qbundle_dir_of(in_path, ps.cur_dir, sizeof(ps.cur_dir));
    qparse_mark_linked(&ps, in_path);
    QAstList prog = qparse_program(&ps);
    qbundle_add(&bs, "__main__.qo", (const unsigned char *)sbuf, main_len);
    qbundle_collect_links(&prog, &bs);
    q_compile_program(&vm, &prog, in_path);
    qarena_free(&arena);
    for (int i = 0; i < ps.linked_len; i++) free(ps.linked[i]);
    free(ps.linked);
    q_vm_free(&vm);
    free(sbuf);

    /* Serialize QVFS blob */
    unsigned char *blob = NULL; size_t blen = 0, bcap = 0;
    qbundle_put_u32(&blob, &blen, &bcap, (uint32_t)bs.count);
    for (int i = 0; i < bs.count; i++) {
        uint32_t kl = (uint32_t)strlen(bs.keys[i]);
        qbundle_put_u32(&blob, &blen, &bcap, kl);
        qbundle_put_bytes(&blob, &blen, &bcap, bs.keys[i], kl);
        qbundle_put_u32(&blob, &blen, &bcap, (uint32_t)bs.lens[i]);
        qbundle_put_bytes(&blob, &blen, &bcap, bs.data[i], bs.lens[i]);
        free(bs.keys[i]); free(bs.data[i]);
    }
    free(bs.keys); free(bs.data); free(bs.lens);

    char out_path[1024];
    if (out_arg && out_arg[0]) snprintf(out_path, sizeof(out_path), "%s", out_arg);
    else {
        const char *base = in_path;
        const char *sl = strrchr(in_path, '/'), *bsl = strrchr(in_path, '\\');
        if (sl && sl + 1 > base) base = sl + 1;
        if (bsl && bsl + 1 > base) base = bsl + 1;
        char stem[512]; snprintf(stem, sizeof(stem), "%s", base);
        char *dot = strrchr(stem, '.'); if (dot) *dot = '\0';
#ifdef _WIN32
        snprintf(out_path, sizeof(out_path), "%s.exe", stem);
#else
        snprintf(out_path, sizeof(out_path), "%s", stem);
#endif
    }

    char self_path[1024];
    if (!q_get_self_path(argv0, self_path, sizeof(self_path))) { free(blob); fprintf(stderr, "Error: cannot locate qotro binary\n"); return 1; }
    FILE *ef = fopen(self_path, "rb");
    if (!ef) { free(blob); fprintf(stderr, "Error: cannot read qotro binary\n"); return 1; }
    fseek(ef, 0, SEEK_END); long esz = ftell(ef); fseek(ef, 0, SEEK_SET);
    FILE *of = fopen(out_path, "wb");
    if (!of) { fclose(ef); free(blob); fprintf(stderr, "Error: cannot create '%s'\n", out_path); return 1; }

    unsigned char chunk[8192]; long rem = esz;
    while (rem > 0) {
        size_t want = rem > (long)sizeof(chunk) ? sizeof(chunk) : (size_t)rem;
        size_t got = fread(chunk, 1, want, ef);
        if (got == 0) break;
        fwrite(chunk, 1, got, of);
        rem -= (long)got;
    }
    fclose(ef);

    fwrite(blob, 1, blen, of);
    uint32_t ulen = (uint32_t)blen;
    unsigned char tail[12];
    tail[0] = (unsigned char)(ulen & 255u);
    tail[1] = (unsigned char)((ulen >> 8) & 255u);
    tail[2] = (unsigned char)((ulen >> 16) & 255u);
    tail[3] = (unsigned char)((ulen >> 24) & 255u);
    memcpy(tail + 4, Q_VF_MAGIC, 8);
    fwrite(tail, 1, 12, of);
    fclose(of);
    free(blob);
#ifndef _WIN32
    chmod(out_path, 0755);
#endif
    printf("Built standalone executable: %s (%ld bytes, %d file(s) bundled)\n",
           out_path, esz + (long)blen + 12, bs.count);
    return 0;
}
