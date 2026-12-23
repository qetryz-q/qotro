/*
 * q_cv.c — Native Pure-C Image Processing, Computer Vision & QR Code Generator
 * Zero external libraries. Works directly on Q'otro RGBA image maps { w, h, pixels }.
 */

static inline unsigned char q_cv_clamp_u8(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return (unsigned char)v;
}

static QVal qbi_img_resize(QVM *vm, int argc, QVal *args) {
    if (argc < 3) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int dw = (int)q_arg_i(argc, args, 1, sw);
    int dh = (int)q_arg_i(argc, args, 2, sh);
    if (dw < 1) dw = 1;
    if (dw > 4096) dw = 4096;
    if (dh < 1) dh = 1;
    if (dh > 4096) dh = 4096;

    QObjBytes *dpix = q_bytes_new(vm, (int64_t)dw * (int64_t)dh * 4);
    for (int y = 0; y < dh; y++) {
        double gy = (dh > 1) ? ((double)y * (double)(sh - 1) / (double)(dh - 1)) : 0.0;
        int y0 = (int)gy;
        int y1 = (y0 + 1 < sh) ? y0 + 1 : y0;
        double fy = gy - (double)y0;
        for (int x = 0; x < dw; x++) {
            double gx = (dw > 1) ? ((double)x * (double)(sw - 1) / (double)(dw - 1)) : 0.0;
            int x0 = (int)gx;
            int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;
            double fx = gx - (double)x0;
            const unsigned char *p00 = spix->data + ((size_t)y0 * (size_t)sw + (size_t)x0) * 4;
            const unsigned char *p10 = spix->data + ((size_t)y0 * (size_t)sw + (size_t)x1) * 4;
            const unsigned char *p01 = spix->data + ((size_t)y1 * (size_t)sw + (size_t)x0) * 4;
            const unsigned char *p11 = spix->data + ((size_t)y1 * (size_t)sw + (size_t)x1) * 4;
            unsigned char *dst = dpix->data + ((size_t)y * (size_t)dw + (size_t)x) * 4;
            for (int c = 0; c < 4; c++) {
                double top = p00[c] * (1.0 - fx) + p10[c] * fx;
                double bot = p01[c] * (1.0 - fx) + p11[c] * fx;
                dst[c] = q_cv_clamp_u8((int)(top * (1.0 - fy) + bot * fy + 0.5));
            }
        }
    }
    return Q_OBJ(q_img_make_map(vm, dw, dh, dpix));
}

static QVal qbi_img_crop(QVM *vm, int argc, QVal *args) {
    if (argc < 5) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int cx = (int)q_arg_i(argc, args, 1, 0);
    int cy = (int)q_arg_i(argc, args, 2, 0);
    int cw = (int)q_arg_i(argc, args, 3, sw);
    int ch = (int)q_arg_i(argc, args, 4, sh);
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= sw) cx = sw - 1;
    if (cy >= sh) cy = sh - 1;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    if (cx + cw > sw) cw = sw - cx;
    if (cy + ch > sh) ch = sh - cy;

    QObjBytes *dpix = q_bytes_new(vm, (int64_t)cw * (int64_t)ch * 4);
    for (int y = 0; y < ch; y++) {
        memcpy(dpix->data + (size_t)y * (size_t)cw * 4,
               spix->data + ((size_t)(cy + y) * (size_t)sw + (size_t)cx) * 4,
               (size_t)cw * 4);
    }
    return Q_OBJ(q_img_make_map(vm, cw, ch, dpix));
}

static QVal qbi_img_rotate(QVM *vm, int argc, QVal *args) {
    if (argc < 2) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int deg = ((int)q_arg_i(argc, args, 1, 90) % 360 + 360) % 360;
    if (deg == 90 || deg == 270) {
        int dw = sh, dh = sw;
        QObjBytes *dpix = q_bytes_new(vm, (int64_t)dw * (int64_t)dh * 4);
        for (int y = 0; y < sh; y++) {
            for (int x = 0; x < sw; x++) {
                int dx = (deg == 90) ? (sh - 1 - y) : y;
                int dy = (deg == 90) ? x : (sw - 1 - x);
                memcpy(dpix->data + ((size_t)dy * (size_t)dw + (size_t)dx) * 4,
                       spix->data + ((size_t)y * (size_t)sw + (size_t)x) * 4, 4);
            }
        }
        return Q_OBJ(q_img_make_map(vm, dw, dh, dpix));
    }
    QObjBytes *dpix = q_bytes_new(vm, (int64_t)sw * (int64_t)sh * 4);
    if (deg == 180) {
        for (int y = 0; y < sh; y++) {
            for (int x = 0; x < sw; x++) {
                memcpy(dpix->data + ((size_t)(sh - 1 - y) * (size_t)sw + (size_t)(sw - 1 - x)) * 4,
                       spix->data + ((size_t)y * (size_t)sw + (size_t)x) * 4, 4);
            }
        }
    } else {
        memcpy(dpix->data, spix->data, (size_t)sw * (size_t)sh * 4);
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_flip(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int horiz = (argc >= 2) ? q_val_truthy(args[1]) : 1;
    QObjBytes *dpix = q_bytes_new(vm, (int64_t)sw * (int64_t)sh * 4);
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            int dx = horiz ? (sw - 1 - x) : x;
            int dy = horiz ? y : (sh - 1 - y);
            memcpy(dpix->data + ((size_t)dy * (size_t)sw + (size_t)dx) * 4,
                   spix->data + ((size_t)y * (size_t)sw + (size_t)x) * 4, 4);
        }
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_grayscale(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int64_t n = (int64_t)sw * (int64_t)sh;
    QObjBytes *dpix = q_bytes_new(vm, n * 4);
    for (int64_t i = 0; i < n; i++) {
        unsigned char r = spix->data[i * 4 + 0];
        unsigned char g = spix->data[i * 4 + 1];
        unsigned char b = spix->data[i * 4 + 2];
        unsigned char y = (unsigned char)((77 * r + 150 * g + 29 * b) >> 8);
        dpix->data[i * 4 + 0] = y;
        dpix->data[i * 4 + 1] = y;
        dpix->data[i * 4 + 2] = y;
        dpix->data[i * 4 + 3] = spix->data[i * 4 + 3];
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_invert(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int64_t n = (int64_t)sw * (int64_t)sh;
    QObjBytes *dpix = q_bytes_new(vm, n * 4);
    for (int64_t i = 0; i < n; i++) {
        dpix->data[i * 4 + 0] = (unsigned char)(255 - spix->data[i * 4 + 0]);
        dpix->data[i * 4 + 1] = (unsigned char)(255 - spix->data[i * 4 + 1]);
        dpix->data[i * 4 + 2] = (unsigned char)(255 - spix->data[i * 4 + 2]);
        dpix->data[i * 4 + 3] = spix->data[i * 4 + 3];
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_threshold(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int thresh = (int)q_arg_i(argc, args, 1, 128);
    int64_t n = (int64_t)sw * (int64_t)sh;
    QObjBytes *dpix = q_bytes_new(vm, n * 4);
    for (int64_t i = 0; i < n; i++) {
        int y = (77 * spix->data[i * 4 + 0] + 150 * spix->data[i * 4 + 1] + 29 * spix->data[i * 4 + 2]) >> 8;
        unsigned char v = (y >= thresh) ? 255 : 0;
        dpix->data[i * 4 + 0] = v;
        dpix->data[i * 4 + 1] = v;
        dpix->data[i * 4 + 2] = v;
        dpix->data[i * 4 + 3] = spix->data[i * 4 + 3];
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_blur(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    int rad = (int)q_arg_i(argc, args, 1, 1);
    if (rad < 1) rad = 1;
    if (rad > 16) rad = 16;
    QObjBytes *dpix = q_bytes_new(vm, (int64_t)sw * (int64_t)sh * 4);
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            int sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
            for (int dy = -rad; dy <= rad; dy++) {
                int ny = y + dy;
                if (ny < 0) ny = 0;
                if (ny >= sh) ny = sh - 1;
                for (int dx = -rad; dx <= rad; dx++) {
                    int nx = x + dx;
                    if (nx < 0) nx = 0;
                    if (nx >= sw) nx = sw - 1;
                    const unsigned char *p = spix->data + ((size_t)ny * (size_t)sw + (size_t)nx) * 4;
                    sr += p[0]; sg += p[1]; sb += p[2]; sa += p[3]; cnt++;
                }
            }
            unsigned char *d = dpix->data + ((size_t)y * (size_t)sw + (size_t)x) * 4;
            d[0] = (unsigned char)(sr / cnt);
            d[1] = (unsigned char)(sg / cnt);
            d[2] = (unsigned char)(sb / cnt);
            d[3] = (unsigned char)(sa / cnt);
        }
    }
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

static QVal qbi_img_edges(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int sw = 0, sh = 0;
    QObjBytes *spix = NULL;
    if (!q_img_extract(vm, args[0], &sw, &sh, &spix)) return Q_NIL;
    size_t n = (size_t)sw * (size_t)sh;
    unsigned char *gray = (unsigned char *)malloc(n);
    if (!gray) { perror("malloc"); exit(1); }
    for (size_t i = 0; i < n; i++) {
        gray[i] = (unsigned char)((77 * spix->data[i * 4 + 0] + 150 * spix->data[i * 4 + 1] + 29 * spix->data[i * 4 + 2]) >> 8);
    }
    QObjBytes *dpix = q_bytes_new(vm, (int64_t)n * 4);
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            int gx = 0, gy = 0;
            if (x > 0 && x < sw - 1 && y > 0 && y < sh - 1) {
                int p00 = gray[(y - 1) * sw + (x - 1)];
                int p01 = gray[(y - 1) * sw + x];
                int p02 = gray[(y - 1) * sw + (x + 1)];
                int p10 = gray[y * sw + (x - 1)];
                int p12 = gray[y * sw + (x + 1)];
                int p20 = gray[(y + 1) * sw + (x - 1)];
                int p21 = gray[(y + 1) * sw + x];
                int p22 = gray[(y + 1) * sw + (x + 1)];
                gx = -p00 + p02 - 2 * p10 + 2 * p12 - p20 + p22;
                gy = -p00 - 2 * p01 - p02 + p20 + 2 * p21 + p22;
            }
            int mag = (int)q_dsqrt((double)(gx * gx + gy * gy));
            unsigned char v = q_cv_clamp_u8(mag);
            unsigned char *d = dpix->data + ((size_t)y * (size_t)sw + (size_t)x) * 4;
            d[0] = v; d[1] = v; d[2] = v; d[3] = 255;
        }
    }
    free(gray);
    return Q_OBJ(q_img_make_map(vm, sw, sh, dpix));
}

/* --- Pure-C ISO/IEC 18004 QR Code Generator (Versions 1..4, Byte Mode, ECC-L, Mask 0) --- */

static unsigned char q_gf_mul(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) r ^= a;
        int hi = a & 0x80;
        a <<= 1;
        if (hi) a ^= 0x1D; /* primitive poly 0x11D */
        b >>= 1;
    }
    return r;
}

static void q_qr_rs_encode(const unsigned char *data, int data_len, int ec_len, unsigned char *ec_out) {
    unsigned char gen[32];
    memset(gen, 0, sizeof(gen));
    gen[0] = 1;
    unsigned char root = 1;
    for (int i = 0; i < ec_len; i++) {
        for (int j = i + 1; j >= 1; j--) {
            gen[j] = gen[j - 1] ^ q_gf_mul(gen[j], root);
        }
        gen[0] = q_gf_mul(gen[0], root);
        root = q_gf_mul(root, 2);
    }
    /* gen is stored low-to-high; reverse for polynomial division */
    unsigned char rem[32];
    memset(rem, 0, sizeof(rem));
    for (int i = 0; i < data_len; i++) {
        unsigned char factor = data[i] ^ rem[0];
        memmove(rem, rem + 1, (size_t)(ec_len - 1));
        rem[ec_len - 1] = 0;
        for (int j = 0; j < ec_len; j++) {
            rem[j] ^= q_gf_mul(gen[ec_len - 1 - j], factor);
        }
    }
    memcpy(ec_out, rem, (size_t)ec_len);
}

static void q_qr_set_func(unsigned char *grid, unsigned char *is_func, int sz, int r, int c, int dark) {
    if (r < 0 || c < 0 || r >= sz || c >= sz) return;
    grid[r * sz + c] = dark ? 1 : 0;
    is_func[r * sz + c] = 1;
}

static void q_qr_draw_finder(unsigned char *grid, unsigned char *is_func, int sz, int tr, int tc) {
    for (int dr = -1; dr <= 7; dr++) {
        for (int dc = -1; dc <= 7; dc++) {
            int r = tr + dr, c = tc + dc;
            if (r < 0 || c < 0 || r >= sz || c >= sz) continue;
            int dark = 0;
            if (dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6) {
                if (dr == 0 || dr == 6 || dc == 0 || dc == 6 || (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4))
                    dark = 1;
            }
            q_qr_set_func(grid, is_func, sz, r, c, dark);
        }
    }
}

static void q_qr_draw_align(unsigned char *grid, unsigned char *is_func, int sz, int cr, int cc) {
    for (int dr = -2; dr <= 2; dr++) {
        for (int dc = -2; dc <= 2; dc++) {
            int dark = (dr == -2 || dr == 2 || dc == -2 || dc == 2 || (dr == 0 && dc == 0)) ? 1 : 0;
            q_qr_set_func(grid, is_func, sz, cr + dr, cc + dc, dark);
        }
    }
}

static QVal qbi_img_qr(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    QObjStr *text = q_arg_s(vm, argc, args, 0);
    int scale = (int)q_arg_i(argc, args, 1, 6);
    if (scale < 1) scale = 1;
    if (scale > 32) scale = 32;

    /* Version 1..4 ECC-L single-block specs */
    static const int v_size[4]  = { 21, 25, 29, 33 };
    static const int v_dcap[4]  = { 19, 34, 55, 80 };
    static const int v_ec[4]    = { 7,  10, 15, 20 };
    static const int v_align[4] = { 0,  18, 22, 26 };

    int slen = (int)text->len;
    int ver = -1;
    for (int v = 0; v < 4; v++) {
        if (slen + 2 <= v_dcap[v]) { ver = v; break; }
    }
    if (ver < 0) {
        q_vm_raise_str(vm, "img_qr: text too long (max 78 bytes for versions 1-4)");
        return Q_NIL;
    }

    int sz = v_size[ver];
    int dcap = v_dcap[ver];
    int eclen = v_ec[ver];
    unsigned char cw[128];
    memset(cw, 0, sizeof(cw));

    /* Bitstream: 4-bit mode (0100 = Byte), 8-bit length, payload bytes, 4-bit terminator */
    int bitpos = 0;
    #define QR_PUT_BITS(val, nbits) do { \
        for (int _b = (nbits) - 1; _b >= 0; _b--) { \
            if (((val) >> _b) & 1) cw[bitpos >> 3] |= (unsigned char)(1 << (7 - (bitpos & 7))); \
            bitpos++; \
        } \
    } while (0)
    QR_PUT_BITS(4, 4);
    QR_PUT_BITS(slen, 8);
    for (int i = 0; i < slen; i++) QR_PUT_BITS((unsigned char)text->data[i], 8);
    int term = dcap * 8 - bitpos;
    if (term > 4) term = 4;
    if (term > 0) QR_PUT_BITS(0, term);
    while (bitpos & 7) bitpos++;
    int byte_i = bitpos >> 3;
    int pad_i = 0;
    while (byte_i < dcap) {
        cw[byte_i++] = (pad_i & 1) ? 0x11 : 0xEC;
        pad_i++;
    }
    #undef QR_PUT_BITS

    q_qr_rs_encode(cw, dcap, eclen, cw + dcap);
    int total_bits = (dcap + eclen) * 8;

    unsigned char grid[33 * 33];
    unsigned char is_func[33 * 33];
    memset(grid, 0, sizeof(grid));
    memset(is_func, 0, sizeof(is_func));

    /* Finder patterns */
    q_qr_draw_finder(grid, is_func, sz, 0, 0);
    q_qr_draw_finder(grid, is_func, sz, 0, sz - 7);
    q_qr_draw_finder(grid, is_func, sz, sz - 7, 0);

    /* Alignment pattern (versions 2..4) */
    if (v_align[ver] > 0) {
        q_qr_draw_align(grid, is_func, sz, v_align[ver], v_align[ver]);
    }

    /* Timing patterns */
    for (int i = 8; i < sz - 8; i++) {
        q_qr_set_func(grid, is_func, sz, 6, i, (i & 1) == 0);
        q_qr_set_func(grid, is_func, sz, i, 6, (i & 1) == 0);
    }

    /* Format info for ECC-L (01) + Mask 0 (000) -> 15-bit BCH code 0x77C4 */
    unsigned int fmt = 0x77C4u;
    for (int i = 0; i < 6; i++) q_qr_set_func(grid, is_func, sz, 8, i, (fmt >> (14 - i)) & 1);
    q_qr_set_func(grid, is_func, sz, 8, 7, (fmt >> 8) & 1);
    q_qr_set_func(grid, is_func, sz, 8, 8, (fmt >> 7) & 1);
    q_qr_set_func(grid, is_func, sz, 7, 8, (fmt >> 6) & 1);
    for (int i = 0; i < 6; i++) q_qr_set_func(grid, is_func, sz, 5 - i, 8, (fmt >> (5 - i)) & 1);

    for (int i = 0; i < 7; i++) q_qr_set_func(grid, is_func, sz, sz - 1 - i, 8, (fmt >> (14 - i)) & 1);
    q_qr_set_func(grid, is_func, sz, sz - 8, 8, 1); /* dark module */
    for (int i = 0; i < 8; i++) q_qr_set_func(grid, is_func, sz, 8, sz - 8 + i, (fmt >> (7 - i)) & 1);

    /* Zig-zag data placement with Mask 0: ((r + c) & 1) == 0 */
    int bi = 0;
    int upward = 1;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < sz; step++) {
            int r = upward ? (sz - 1 - step) : step;
            for (int k = 0; k < 2; k++) {
                int c = right - k;
                if (is_func[r * sz + c]) continue;
                int bit = 0;
                if (bi < total_bits) {
                    bit = (cw[bi >> 3] >> (7 - (bi & 7))) & 1;
                    bi++;
                }
                if (((r + c) & 1) == 0) bit ^= 1;
                grid[r * sz + c] = (unsigned char)bit;
            }
        }
        upward = !upward;
    }

    int quiet = 4;
    int total_mod = sz + quiet * 2;
    int iw = total_mod * scale;
    int ih = total_mod * scale;
    QObjBytes *pix = q_bytes_new(vm, (int64_t)iw * (int64_t)ih * 4);
    for (int y = 0; y < ih; y++) {
        int mr = y / scale - quiet;
        for (int x = 0; x < iw; x++) {
            int mc = x / scale - quiet;
            int dark = (mr >= 0 && mr < sz && mc >= 0 && mc < sz) ? grid[mr * sz + mc] : 0;
            unsigned char v = dark ? 0 : 255;
            unsigned char *d = pix->data + ((size_t)y * (size_t)iw + (size_t)x) * 4;
            d[0] = v; d[1] = v; d[2] = v; d[3] = 255;
        }
    }
    return Q_OBJ(q_img_make_map(vm, iw, ih, pix));
}

static void q_register_cv_builtins(QVM *vm) {
    q_def_bi(vm, "img_resize", qbi_img_resize, 1);
    q_def_bi(vm, "img_crop", qbi_img_crop, 1);
    q_def_bi(vm, "img_rotate", qbi_img_rotate, 1);
    q_def_bi(vm, "img_flip", qbi_img_flip, 1);
    q_def_bi(vm, "img_grayscale", qbi_img_grayscale, 1);
    q_def_bi(vm, "img_invert", qbi_img_invert, 1);
    q_def_bi(vm, "img_threshold", qbi_img_threshold, 1);
    q_def_bi(vm, "img_blur", qbi_img_blur, 1);
    q_def_bi(vm, "img_edges", qbi_img_edges, 1);
    q_def_bi(vm, "img_qr", qbi_img_qr, 1);
}
