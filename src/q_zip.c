/* ===== PURE-C DEFLATE (RFC 1951), GZIP (RFC 1952), CRC32 & ZIP (Q'otro v1.2.0) ===== */

static uint32_t q_crc32_table[256];
static int q_crc32_ready = 0;

static uint32_t q_crc32_raw(const uint8_t *data, size_t len) {
    if (!q_crc32_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            q_crc32_table[i] = c;
        }
        q_crc32_ready = 1;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) c = q_crc32_table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} QByteBuf;

static void qbb_init(QByteBuf *b, size_t cap) {
    b->cap = cap < 64 ? 64 : cap;
    b->len = 0;
    b->data = (uint8_t *)malloc(b->cap);
}
static void qbb_reserve(QByteBuf *b, size_t add) {
    if (b->len + add <= b->cap) return;
    while (b->len + add > b->cap) b->cap *= 2;
    b->data = (uint8_t *)realloc(b->data, b->cap);
}
static void qbb_push(QByteBuf *b, uint8_t v) {
    qbb_reserve(b, 1);
    b->data[b->len++] = v;
}
static void qbb_append(QByteBuf *b, const uint8_t *src, size_t n) {
    if (n == 0) return;
    qbb_reserve(b, n);
    memcpy(b->data + b->len, src, n);
    b->len += n;
}
static void qbb_u16(QByteBuf *b, uint16_t v) {
    qbb_push(b, (uint8_t)(v & 0xFF));
    qbb_push(b, (uint8_t)((v >> 8) & 0xFF));
}
static void qbb_u32(QByteBuf *b, uint32_t v) {
    qbb_push(b, (uint8_t)(v & 0xFF));
    qbb_push(b, (uint8_t)((v >> 8) & 0xFF));
    qbb_push(b, (uint8_t)((v >> 16) & 0xFF));
    qbb_push(b, (uint8_t)((v >> 24) & 0xFF));
}

/* --- RFC 1951 Inflate (Stored + Fixed Huffman + Dynamic Huffman) --- */

typedef struct {
    const uint8_t *src;
    size_t         len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
    int            err;
} QBitReader;

static uint32_t qbr_bits(QBitReader *r, int n) {
    while (r->bitcnt < n) {
        if (r->pos >= r->len) { r->err = 1; return 0; }
        r->bitbuf |= (uint32_t)r->src[r->pos++] << r->bitcnt;
        r->bitcnt += 8;
    }
    uint32_t v = r->bitbuf & ((1u << n) - 1u);
    r->bitbuf >>= n;
    r->bitcnt -= n;
    return v;
}

static void qbr_align(QBitReader *r) {
    int drop = r->bitcnt & 7;
    r->bitbuf >>= drop;
    r->bitcnt -= drop;
}

typedef struct {
    int count[16];
    int symbol[288];
} QHuff;

static int qhuff_build(QHuff *h, const uint8_t *lens, int n) {
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < n; i++) {
        if (lens[i] > 15) return 0;
        h->count[lens[i]]++;
    }
    int offs[16];
    offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (int i = 0; i < n; i++) {
        if (lens[i] != 0) h->symbol[offs[lens[i]]++] = i;
    }
    return 1;
}

static int qhuff_decode(QBitReader *r, const QHuff *h) {
    int code = 0, first = 0, idx = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)qbr_bits(r, 1);
        if (r->err) return -1;
        int cnt = h->count[len];
        if (code - cnt < first) return h->symbol[idx + (code - first)];
        idx += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    r->err = 1;
    return -1;
}

static const uint16_t q_len_base[29] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint8_t q_len_extra[29] = {
    0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
};
static const uint16_t q_dist_base[30] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
    1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
};
static const uint8_t q_dist_extra[30] = {
    0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
};

static int q_inflate_codes(QBitReader *r, const QHuff *lit, const QHuff *dist, QByteBuf *out) {
    for (;;) {
        int sym = qhuff_decode(r, lit);
        if (sym < 0 || r->err) return 0;
        if (sym < 256) {
            qbb_push(out, (uint8_t)sym);
        } else if (sym == 256) {
            return 1;
        } else {
            int li = sym - 257;
            if (li < 0 || li >= 29) return 0;
            size_t mlen = q_len_base[li] + qbr_bits(r, q_len_extra[li]);
            int dsym = qhuff_decode(r, dist);
            if (dsym < 0 || dsym >= 30 || r->err) return 0;
            size_t mdist = q_dist_base[dsym] + qbr_bits(r, q_dist_extra[dsym]);
            if (mdist == 0 || mdist > out->len) return 0;
            qbb_reserve(out, mlen);
            for (size_t i = 0; i < mlen; i++) {
                out->data[out->len] = out->data[out->len - mdist];
                out->len++;
            }
        }
    }
}

static int q_inflate_raw(const uint8_t *src, size_t len, QByteBuf *out) {
    QBitReader r = { src, len, 0, 0, 0, 0 };
    int bfinal = 0;
    do {
        bfinal = (int)qbr_bits(&r, 1);
        int btype = (int)qbr_bits(&r, 2);
        if (r.err) return 0;
        if (btype == 0) {
            qbr_align(&r);
            uint32_t blen = qbr_bits(&r, 16);
            uint32_t nlen = qbr_bits(&r, 16);
            if (r.err || (blen != ((~nlen) & 0xFFFFu)) || r.pos + blen > r.len) return 0;
            qbb_append(out, r.src + r.pos, blen);
            r.pos += blen;
        } else if (btype == 1) {
            uint8_t ll[288], dl[32];
            for (int i = 0; i <= 143; i++) ll[i] = 8;
            for (int i = 144; i <= 255; i++) ll[i] = 9;
            for (int i = 256; i <= 279; i++) ll[i] = 7;
            for (int i = 280; i <= 287; i++) ll[i] = 8;
            for (int i = 0; i < 32; i++) dl[i] = 5;
            QHuff lh, dh;
            qhuff_build(&lh, ll, 288);
            qhuff_build(&dh, dl, 32);
            if (!q_inflate_codes(&r, &lh, &dh, out)) return 0;
        } else if (btype == 2) {
            static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            int hlit  = (int)qbr_bits(&r, 5) + 257;
            int hdist = (int)qbr_bits(&r, 5) + 1;
            int hclen = (int)qbr_bits(&r, 4) + 4;
            if (r.err || hlit > 286 || hdist > 30) return 0;
            uint8_t clens[19];
            memset(clens, 0, sizeof(clens));
            for (int i = 0; i < hclen; i++) clens[order[i]] = (uint8_t)qbr_bits(&r, 3);
            QHuff ch;
            if (!qhuff_build(&ch, clens, 19)) return 0;
            uint8_t lengths[320];
            memset(lengths, 0, sizeof(lengths));
            int total = hlit + hdist;
            int idx = 0;
            while (idx < total) {
                int s = qhuff_decode(&r, &ch);
                if (s < 0 || r.err) return 0;
                if (s < 16) {
                    lengths[idx++] = (uint8_t)s;
                } else {
                    int rep = 0;
                    uint8_t val = 0;
                    if (s == 16) {
                        if (idx == 0) return 0;
                        val = lengths[idx - 1];
                        rep = 3 + (int)qbr_bits(&r, 2);
                    } else if (s == 17) {
                        rep = 3 + (int)qbr_bits(&r, 3);
                    } else if (s == 18) {
                        rep = 11 + (int)qbr_bits(&r, 7);
                    } else return 0;
                    if (idx + rep > total) return 0;
                    while (rep--) lengths[idx++] = val;
                }
            }
            QHuff lh, dh;
            if (!qhuff_build(&lh, lengths, hlit) || !qhuff_build(&dh, lengths + hlit, hdist)) return 0;
            if (!q_inflate_codes(&r, &lh, &dh, out)) return 0;
        } else {
            return 0;
        }
    } while (!bfinal);
    return 1;
}

/* --- RFC 1951 Deflate (LZ77 + Fixed Huffman Encoder) --- */

typedef struct {
    QByteBuf *out;
    uint32_t  bitbuf;
    int       bitcnt;
} QBitWriter;

static void qbw_bits(QBitWriter *w, uint32_t val, int n) {
    w->bitbuf |= (val << w->bitcnt);
    w->bitcnt += n;
    while (w->bitcnt >= 8) {
        qbb_push(w->out, (uint8_t)(w->bitbuf & 0xFF));
        w->bitbuf >>= 8;
        w->bitcnt -= 8;
    }
}

static void qbw_bits_rev(QBitWriter *w, uint32_t code, int n) {
    uint32_t rev = 0;
    for (int i = 0; i < n; i++) { rev = (rev << 1) | (code & 1); code >>= 1; }
    qbw_bits(w, rev, n);
}

static void qbw_flush(QBitWriter *w) {
    if (w->bitcnt > 0) {
        qbb_push(w->out, (uint8_t)(w->bitbuf & 0xFF));
        w->bitbuf = 0;
        w->bitcnt = 0;
    }
}

static void q_deflate_emit_lit(QBitWriter *w, int sym) {
    if (sym <= 143)      qbw_bits_rev(w, (uint32_t)(0x30 + sym), 8);
    else if (sym <= 255) qbw_bits_rev(w, (uint32_t)(0x190 + (sym - 144)), 9);
    else if (sym <= 279) qbw_bits_rev(w, (uint32_t)(sym - 256), 7);
    else                 qbw_bits_rev(w, (uint32_t)(0xC0 + (sym - 280)), 8);
}

static void q_deflate_raw(const uint8_t *src, size_t len, QByteBuf *out) {
    QBitWriter w = { out, 0, 0 };
    qbw_bits(&w, 1, 1); /* BFINAL = 1 */
    qbw_bits(&w, 1, 2); /* BTYPE  = 1 (Fixed Huffman) */

    int *head = (int *)malloc(32768 * sizeof(int));
    for (int i = 0; i < 32768; i++) head[i] = -1;

    size_t pos = 0;
    while (pos < len) {
        int best_len = 0, best_dist = 0;
        if (pos + 3 <= len) {
            uint32_t h = (((uint32_t)src[pos] << 10) ^ ((uint32_t)src[pos + 1] << 5) ^ src[pos + 2]) & 32767u;
            int prev = head[h];
            head[h] = (int)pos;
            if (prev >= 0 && (size_t)(pos - (size_t)prev) <= 32768 && (size_t)(pos - (size_t)prev) > 0) {
                size_t dist = pos - (size_t)prev;
                size_t maxl = len - pos;
                if (maxl > 258) maxl = 258;
                size_t ml = 0;
                while (ml < maxl && src[(size_t)prev + ml] == src[pos + ml]) ml++;
                if (ml >= 3) { best_len = (int)ml; best_dist = (int)dist; }
            }
        }
        if (best_len >= 3) {
            int li = 0;
            while (li < 28 && q_len_base[li + 1] <= best_len) li++;
            q_deflate_emit_lit(&w, 257 + li);
            if (q_len_extra[li] > 0) qbw_bits(&w, (uint32_t)(best_len - q_len_base[li]), q_len_extra[li]);

            int di = 0;
            while (di < 29 && q_dist_base[di + 1] <= best_dist) di++;
            qbw_bits_rev(&w, (uint32_t)di, 5);
            if (q_dist_extra[di] > 0) qbw_bits(&w, (uint32_t)(best_dist - q_dist_base[di]), q_dist_extra[di]);

            pos += (size_t)best_len;
        } else {
            q_deflate_emit_lit(&w, src[pos]);
            pos++;
        }
    }
    q_deflate_emit_lit(&w, 256); /* EOB */
    qbw_flush(&w);
    free(head);
}

/* --- Builtins: CRC32, Deflate, Gzip, ZIP --- */

static QVal qbi_crc32(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_INT(0);
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[0], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    return Q_INT((int64_t)q_crc32_raw(buf ? buf : (const uint8_t *)"", (size_t)len));
}

static QVal qbi_deflate_compress(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[0], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    QByteBuf out;
    qbb_init(&out, (size_t)len + 64);
    q_deflate_raw(buf ? buf : (const uint8_t *)"", (size_t)len, &out);
    QObjBytes *r = q_bytes_from_data(vm, out.data, (int64_t)out.len);
    free(out.data);
    return Q_OBJ(r);
}

static QVal qbi_deflate_decompress(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf || len <= 0) return Q_OBJ(q_bytes_new(vm, 0));
    QByteBuf out;
    qbb_init(&out, (size_t)len * 2 + 64);
    if (!q_inflate_raw(buf, (size_t)len, &out)) {
        free(out.data);
        q_vm_raise_str(vm, "Deflate error: invalid compressed stream");
        return Q_NIL;
    }
    QObjBytes *r = q_bytes_from_data(vm, out.data, (int64_t)out.len);
    free(out.data);
    return Q_OBJ(r);
}

static QVal qbi_gzip_compress(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf && len == 0) {
        QObjStr *s = q_val_to_str(vm, args[0], 0);
        buf = (const uint8_t *)s->data;
        len = s->len;
    }
    QByteBuf out;
    qbb_init(&out, (size_t)len + 64);
    static const uint8_t ghdr[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 255 };
    qbb_append(&out, ghdr, 10);
    q_deflate_raw(buf ? buf : (const uint8_t *)"", (size_t)len, &out);
    uint32_t crc = q_crc32_raw(buf ? buf : (const uint8_t *)"", (size_t)len);
    qbb_u32(&out, crc);
    qbb_u32(&out, (uint32_t)len);
    QObjBytes *r = q_bytes_from_data(vm, out.data, (int64_t)out.len);
    free(out.data);
    return Q_OBJ(r);
}

static QVal qbi_gzip_decompress(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t len = 0;
    const uint8_t *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf || len < 18 || buf[0] != 0x1F || buf[1] != 0x8B || buf[2] != 8) {
        q_vm_raise_str(vm, "Gzip error: invalid gzip header");
        return Q_NIL;
    }
    uint8_t flg = buf[3];
    size_t pos = 10;
    if (flg & 4) {
        if (pos + 2 > (size_t)len) { q_vm_raise_str(vm, "Gzip error: truncated extra"); return Q_NIL; }
        uint16_t xlen = (uint16_t)(buf[pos] | ((uint16_t)buf[pos + 1] << 8));
        pos += 2 + xlen;
    }
    if (flg & 8)  { while (pos < (size_t)len && buf[pos] != 0) pos++; pos++; }
    if (flg & 16) { while (pos < (size_t)len && buf[pos] != 0) pos++; pos++; }
    if (flg & 2)  pos += 2;
    if (pos + 8 > (size_t)len) { q_vm_raise_str(vm, "Gzip error: truncated stream"); return Q_NIL; }

    QByteBuf out;
    qbb_init(&out, (size_t)len * 2 + 64);
    if (!q_inflate_raw(buf + pos, (size_t)len - pos - 8, &out)) {
        free(out.data);
        q_vm_raise_str(vm, "Gzip error: inflate failed");
        return Q_NIL;
    }
    QObjBytes *r = q_bytes_from_data(vm, out.data, (int64_t)out.len);
    free(out.data);
    return Q_OBJ(r);
}

/* --- ZIP Archive Reader & Writer --- */

static uint16_t q_rd16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t q_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static QObjBytes *q_zip_build_from_map(QVM *vm, QObjMap *m) {
    QByteBuf zip, cd;
    qbb_init(&zip, 1024);
    qbb_init(&cd, 512);
    uint16_t count = 0;

    for (int64_t i = 0; i < m->cap; i++) {
        if (!m->entries[i].used || m->entries[i].tomb) continue;
        QObjStr *name = m->entries[i].key;
        int64_t dlen = 0;
        const uint8_t *dptr = q_val_as_bytes_view(m->entries[i].val, &dlen);
        QObjStr *tmp_s = NULL;
        if (!dptr && dlen == 0) {
            tmp_s = q_val_to_str(vm, m->entries[i].val, 0);
            dptr = (const uint8_t *)tmp_s->data;
            dlen = tmp_s->len;
        }
        uint32_t crc = q_crc32_raw(dptr ? dptr : (const uint8_t *)"", (size_t)dlen);
        QByteBuf comp;
        qbb_init(&comp, (size_t)dlen + 64);
        q_deflate_raw(dptr ? dptr : (const uint8_t *)"", (size_t)dlen, &comp);

        uint16_t method = 8;
        const uint8_t *payload = comp.data;
        size_t plen = comp.len;
        if (plen >= (size_t)dlen) {
            method = 0;
            payload = dptr ? dptr : (const uint8_t *)"";
            plen = (size_t)dlen;
        }

        uint32_t lfh_off = (uint32_t)zip.len;
        uint16_t nlen = (uint16_t)name->len;

        /* Local file header */
        qbb_u32(&zip, 0x04034B50u);
        qbb_u16(&zip, 20);
        qbb_u16(&zip, 0);
        qbb_u16(&zip, method);
        qbb_u16(&zip, 0);
        qbb_u16(&zip, 0);
        qbb_u32(&zip, crc);
        qbb_u32(&zip, (uint32_t)plen);
        qbb_u32(&zip, (uint32_t)dlen);
        qbb_u16(&zip, nlen);
        qbb_u16(&zip, 0);
        qbb_append(&zip, (const uint8_t *)name->data, nlen);
        qbb_append(&zip, payload, plen);

        /* Central directory header */
        qbb_u32(&cd, 0x02014B50u);
        qbb_u16(&cd, 20);
        qbb_u16(&cd, 20);
        qbb_u16(&cd, 0);
        qbb_u16(&cd, method);
        qbb_u16(&cd, 0);
        qbb_u16(&cd, 0);
        qbb_u32(&cd, crc);
        qbb_u32(&cd, (uint32_t)plen);
        qbb_u32(&cd, (uint32_t)dlen);
        qbb_u16(&cd, nlen);
        qbb_u16(&cd, 0);
        qbb_u16(&cd, 0);
        qbb_u16(&cd, 0);
        qbb_u16(&cd, 0);
        qbb_u32(&cd, 0);
        qbb_u32(&cd, lfh_off);
        qbb_append(&cd, (const uint8_t *)name->data, nlen);

        free(comp.data);
        count++;
    }

    uint32_t cd_off = (uint32_t)zip.len;
    qbb_append(&zip, cd.data, cd.len);
    /* End of central directory */
    qbb_u32(&zip, 0x06054B50u);
    qbb_u16(&zip, 0);
    qbb_u16(&zip, 0);
    qbb_u16(&zip, count);
    qbb_u16(&zip, count);
    qbb_u32(&zip, (uint32_t)cd.len);
    qbb_u32(&zip, cd_off);
    qbb_u16(&zip, 0);

    free(cd.data);
    QObjBytes *res = q_bytes_from_data(vm, zip.data, (int64_t)zip.len);
    free(zip.data);
    return res;
}

static const uint8_t *q_zip_load_input(QVM *vm, QVal v, size_t *out_len, uint8_t **out_owned) {
    *out_owned = NULL;
    if (Q_IS_OBJ_TYPE(v, QOBJ_BYTES)) {
        QObjBytes *b = (QObjBytes *)v.as.o;
        *out_len = (size_t)b->len;
        return b->data;
    }
    if (Q_IS_OBJ_TYPE(v, QOBJ_STR)) {
        const char *path = ((QObjStr *)v.as.o)->data;
        FILE *f = fopen(path, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (sz > 0) {
                uint8_t *buf = (uint8_t *)malloc((size_t)sz);
                size_t nr = fread(buf, 1, (size_t)sz, f);
                fclose(f);
                *out_len = nr;
                *out_owned = buf;
                return buf;
            }
            fclose(f);
        } else if (vm->vfs) {
            size_t vl = 0;
            const unsigned char *vd = q_vfs_lookup(vm->vfs, path, &vl);
            if (vd) { *out_len = vl; return vd; }
        }
    }
    *out_len = 0;
    return NULL;
}

static QVal qbi_zip_create(QVM *vm, int argc, QVal *args) {
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_MAP)) {
        q_vm_raise_str(vm, "Type error: zip_create() expects a map of filename -> bytes/str");
        return Q_NIL;
    }
    return Q_OBJ(q_zip_build_from_map(vm, (QObjMap *)args[0].as.o));
}

static QVal qbi_zip_write_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "zip_write_file")) return Q_BOOL(0);
    if (argc < 2 || !Q_IS_OBJ_TYPE(args[1], QOBJ_MAP)) return Q_BOOL(0);
    QObjBytes *z = q_zip_build_from_map(vm, (QObjMap *)args[1].as.o);
    FILE *f = fopen(q_arg_s(vm, argc, args, 0)->data, "wb");
    if (!f) return Q_BOOL(0);
    if (z->len > 0) fwrite(z->data, 1, (size_t)z->len, f);
    fclose(f);
    return Q_BOOL(1);
}

static int q_zip_find_eocd(const uint8_t *data, size_t len, size_t *out_cd_off, uint16_t *out_cnt) {
    if (!data || len < 22) return 0;
    size_t min_pos = len > 65557 ? len - 65557 : 0;
    for (size_t i = len - 22; ; i--) {
        if (q_rd32(data + i) == 0x06054B50u) {
            *out_cnt = q_rd16(data + i + 10);
            *out_cd_off = (size_t)q_rd32(data + i + 16);
            return 1;
        }
        if (i == min_pos) break;
    }
    return 0;
}

static QVal qbi_zip_list(QVM *vm, int argc, QVal *args) {
    QObjArr *out = q_arr_new(vm, 0);
    if (argc < 1) return Q_OBJ(out);
    size_t len = 0; uint8_t *owned = NULL;
    const uint8_t *data = q_zip_load_input(vm, args[0], &len, &owned);
    size_t cd_off = 0; uint16_t cnt = 0;
    if (!q_zip_find_eocd(data, len, &cd_off, &cnt)) { free(owned); return Q_OBJ(out); }
    q_push_root(vm, (QObj *)out);
    size_t pos = cd_off;
    for (uint16_t i = 0; i < cnt && pos + 46 <= len; i++) {
        if (q_rd32(data + pos) != 0x02014B50u) break;
        uint16_t nlen = q_rd16(data + pos + 28);
        uint16_t elen = q_rd16(data + pos + 30);
        uint16_t clen = q_rd16(data + pos + 32);
        if (pos + 46 + nlen > len) break;
        q_arr_push(vm, out, Q_OBJ(q_str_new(vm, (const char *)(data + pos + 46), nlen)));
        pos += 46 + nlen + elen + clen;
    }
    q_pop_roots(vm, 1);
    free(owned);
    return Q_OBJ(out);
}

static QObjBytes *q_zip_extract_entry(QVM *vm, const uint8_t *data, size_t len, size_t cd_pos) {
    uint16_t method = q_rd16(data + cd_pos + 10);
    uint32_t csize  = q_rd32(data + cd_pos + 20);
    uint32_t lfh    = q_rd32(data + cd_pos + 42);
    if ((size_t)lfh + 30 > len || q_rd32(data + lfh) != 0x04034B50u) return NULL;
    uint16_t lnlen = q_rd16(data + lfh + 26);
    uint16_t lelen = q_rd16(data + lfh + 28);
    size_t doff = (size_t)lfh + 30 + lnlen + lelen;
    if (doff + csize > len) return NULL;
    if (method == 0) {
        return q_bytes_from_data(vm, data + doff, (int64_t)csize);
    }
    if (method == 8) {
        QByteBuf out;
        qbb_init(&out, csize * 2 + 64);
        if (!q_inflate_raw(data + doff, csize, &out)) { free(out.data); return NULL; }
        QObjBytes *b = q_bytes_from_data(vm, out.data, (int64_t)out.len);
        free(out.data);
        return b;
    }
    return NULL;
}

static QVal qbi_zip_extract(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_NIL;
    QObjStr *want = q_arg_s(vm, argc, args, 1);
    size_t len = 0; uint8_t *owned = NULL;
    const uint8_t *data = q_zip_load_input(vm, args[0], &len, &owned);
    size_t cd_off = 0; uint16_t cnt = 0;
    if (!q_zip_find_eocd(data, len, &cd_off, &cnt)) { free(owned); return Q_NIL; }
    size_t pos = cd_off;
    QVal res = Q_NIL;
    for (uint16_t i = 0; i < cnt && pos + 46 <= len; i++) {
        if (q_rd32(data + pos) != 0x02014B50u) break;
        uint16_t nlen = q_rd16(data + pos + 28);
        uint16_t elen = q_rd16(data + pos + 30);
        uint16_t clen = q_rd16(data + pos + 32);
        if (pos + 46 + nlen > len) break;
        if (nlen == want->len && memcmp(data + pos + 46, want->data, nlen) == 0) {
            QObjBytes *b = q_zip_extract_entry(vm, data, len, pos);
            if (b) res = Q_OBJ(b);
            break;
        }
        pos += 46 + nlen + elen + clen;
    }
    free(owned);
    return res;
}

static QVal qbi_zip_extract_all(QVM *vm, int argc, QVal *args) {
    QObjMap *m = q_map_new(vm);
    if (argc < 1) return Q_OBJ(m);
    size_t len = 0; uint8_t *owned = NULL;
    const uint8_t *data = q_zip_load_input(vm, args[0], &len, &owned);
    size_t cd_off = 0; uint16_t cnt = 0;
    if (!q_zip_find_eocd(data, len, &cd_off, &cnt)) { free(owned); return Q_OBJ(m); }
    q_push_root(vm, (QObj *)m);
    size_t pos = cd_off;
    for (uint16_t i = 0; i < cnt && pos + 46 <= len; i++) {
        if (q_rd32(data + pos) != 0x02014B50u) break;
        uint16_t nlen = q_rd16(data + pos + 28);
        uint16_t elen = q_rd16(data + pos + 30);
        uint16_t clen = q_rd16(data + pos + 32);
        if (pos + 46 + nlen > len) break;
        QObjStr *nm = q_str_new(vm, (const char *)(data + pos + 46), nlen);
        q_push_root(vm, (QObj *)nm);
        QObjBytes *b = q_zip_extract_entry(vm, data, len, pos);
        if (b) q_map_set(vm, m, nm, Q_OBJ(b));
        q_pop_roots(vm, 1);
        pos += 46 + nlen + elen + clen;
    }
    q_pop_roots(vm, 1);
    free(owned);
    return Q_OBJ(m);
}

static void q_register_zip_builtins(QVM *vm) {
    q_def_bi(vm, "crc32", qbi_crc32, 1);
    q_def_bi(vm, "deflate_compress", qbi_deflate_compress, 1);
    q_def_bi(vm, "deflate_decompress", qbi_deflate_decompress, 1);
    q_def_bi(vm, "gzip_compress", qbi_gzip_compress, 1);
    q_def_bi(vm, "gzip_decompress", qbi_gzip_decompress, 1);
    q_def_bi(vm, "zip_create", qbi_zip_create, 1);
    q_def_bi(vm, "zip_write_file", qbi_zip_write_file, 0);
    q_def_bi(vm, "zip_list", qbi_zip_list, 1);
    q_def_bi(vm, "zip_extract", qbi_zip_extract, 1);
    q_def_bi(vm, "zip_extract_all", qbi_zip_extract_all, 1);
}
