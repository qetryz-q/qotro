/* ===== STAGE 3: AUDIO, IMAGE CODECS (PNG/BMP), INPUT, FRAME LOOP & DESKTOP (Q'otro v1.2.0) ===== */

/* ===== MONOTONIC FRAME TIMING & FPS LOOP ===== */

static int64_t q_frame_last_ns = 0;
static double q_frame_dt = 0.0166666667;
static double q_frame_fps = 60.0;

#ifdef _WIN32
typedef UINT (WINAPI *q_time_period_fn)(UINT);
static void *q_timer_winmm = NULL;
static q_time_period_fn q_time_begin_period = NULL;
static q_time_period_fn q_time_end_period = NULL;
static int q_hires_timer_active = 0;
static int q_hires_timer_atexit_reg = 0;

static void q_hires_timer_disable(void) {
    if (q_hires_timer_active && q_time_end_period) {
        q_time_end_period(1);
        q_hires_timer_active = 0;
    }
}

static void q_hires_timer_enable(void) {
    if (q_hires_timer_active) return;
    if (!q_timer_winmm) {
        char err[64];
        q_timer_winmm = q_dl_open("winmm.dll", err, sizeof(err));
        if (!q_timer_winmm) return;
        q_time_begin_period = (q_time_period_fn)q_dl_sym(q_timer_winmm, "timeBeginPeriod");
        q_time_end_period = (q_time_period_fn)q_dl_sym(q_timer_winmm, "timeEndPeriod");
    }
    if (q_time_begin_period && q_time_end_period && q_time_begin_period(1) == 0) {
        q_hires_timer_active = 1;
        if (!q_hires_timer_atexit_reg) {
            atexit(q_hires_timer_disable);
            q_hires_timer_atexit_reg = 1;
        }
    }
}
#endif

static int64_t q_media_mono_ns(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = {0};
    LARGE_INTEGER now;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0) return (int64_t)GetTickCount64() * 1000000LL;
    return (int64_t)((double)now.QuadPart * 1000000000.0 / (double)freq.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
#endif
}

static void q_media_sleep_ms(int ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static QVal qbi_frame_begin(QVM *vm, int argc, QVal *args) {
    (void)vm;
    double target_fps = q_arg_f(argc, args, 0, 0.0);
    int64_t now = q_media_mono_ns();
    if (q_frame_last_ns == 0) {
        q_frame_last_ns = now;
        q_frame_dt = target_fps > 0.0 ? (1.0 / target_fps) : (1.0 / 60.0);
        q_frame_fps = target_fps > 0.0 ? target_fps : 60.0;
        return Q_FLOAT(q_frame_dt);
    }
    if (target_fps > 0.0) {
#ifdef _WIN32
        q_hires_timer_enable();
#endif
        int64_t target_ns = (int64_t)(1000000000.0 / target_fps);
        int64_t elapsed = now - q_frame_last_ns;
        if (elapsed < target_ns) {
            int64_t rem_ns = target_ns - elapsed;
            if (rem_ns > 1500000LL) q_media_sleep_ms((int)((rem_ns - 500000LL) / 1000000LL));
            while ((now = q_media_mono_ns()) - q_frame_last_ns < target_ns) {
                /* short spin for sub-ms accuracy */
            }
        }
    }
    double dt = (double)(now - q_frame_last_ns) / 1000000000.0;
    q_frame_last_ns = now;
    if (dt < 0.0001) dt = 0.0001;
    if (dt > 0.25) dt = 0.25;
    q_frame_dt = dt;
    double inst_fps = 1.0 / dt;
    q_frame_fps = q_frame_fps * 0.85 + inst_fps * 0.15;
    return Q_FLOAT(q_frame_dt);
}

static QVal qbi_delta_time(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_FLOAT(q_frame_dt);
}

static QVal qbi_fps(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_FLOAT(q_frame_fps);
}

/* ===== EXTENDED INPUT & WINDOW HELPERS ===== */

static int q_parse_mouse_btn(QVM *vm, int argc, QVal *args, int idx) {
    if (idx >= argc) return 0;
    if (Q_IS_INT(args[idx])) {
        int b = (int)args[idx].as.i;
        return (b >= 0 && b < 3) ? b : 0;
    }
    if (Q_IS_OBJ_TYPE(args[idx], QOBJ_STR)) {
        const char *s = ((QObjStr *)args[idx].as.o)->data;
        if (!strcmp(s, "right") || !strcmp(s, "r")) return 1;
        if (!strcmp(s, "middle") || !strcmp(s, "m")) return 2;
    }
    (void)vm;
    return 0;
}

static QVal qbi_key_pressed(QVM *vm, int argc, QVal *args) {
    int vk = q_key_name_to_vk(q_arg_s(vm, argc, args, 0)->data);
    if (vk <= 0 || vk >= 256) return Q_BOOL(0);
    return Q_BOOL(q_keys[vk] != 0 && q_keys_prev[vk] == 0);
}

static QVal qbi_key_released(QVM *vm, int argc, QVal *args) {
    int vk = q_key_name_to_vk(q_arg_s(vm, argc, args, 0)->data);
    if (vk <= 0 || vk >= 256) return Q_BOOL(0);
    return Q_BOOL(q_keys[vk] == 0 && q_keys_prev[vk] != 0);
}

static QVal qbi_key_char(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    if (q_last_char <= 0 || q_last_char > 127) return Q_OBJ(q_str_cstr(vm, ""));
    char c = (char)q_last_char;
    return Q_OBJ(q_str_new(vm, &c, 1));
}

static QVal qbi_mouse_pressed(QVM *vm, int argc, QVal *args) {
    int b = q_parse_mouse_btn(vm, argc, args, 0);
    return Q_BOOL(q_mouse_btns[b] != 0 && q_mouse_btns_prev[b] == 0);
}

static QVal qbi_mouse_released(QVM *vm, int argc, QVal *args) {
    int b = q_parse_mouse_btn(vm, argc, args, 0);
    return Q_BOOL(q_mouse_btns[b] == 0 && q_mouse_btns_prev[b] != 0);
}

static QVal qbi_mouse_wheel(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_INT(q_mouse_wheel_delta);
}

static QVal qbi_input_inject(QVM *vm, int argc, QVal *args) {
    const char *kind = q_arg_s(vm, argc, args, 0)->data;
    if (!strcmp(kind, "step")) {
        memcpy(q_keys_prev, q_keys, sizeof(q_keys));
        memcpy(q_mouse_btns_prev, q_mouse_btns, sizeof(q_mouse_btns));
        q_mouse_wheel_delta = 0;
        q_last_char = 0;
        return Q_BOOL(1);
    }
    if (!strcmp(kind, "mouse_move")) {
        q_mx = (int)q_arg_i(argc, args, 1, 0);
        q_my = (int)q_arg_i(argc, args, 2, 0);
        return Q_BOOL(1);
    }
    if (!strcmp(kind, "mouse_down")) {
        int b = q_parse_mouse_btn(vm, argc, args, 1);
        q_mouse_btns[b] = 1;
        if (b == 0) q_mdown = 1;
        return Q_BOOL(1);
    }
    if (!strcmp(kind, "mouse_up")) {
        int b = q_parse_mouse_btn(vm, argc, args, 1);
        q_mouse_btns[b] = 0;
        if (b == 0) q_mdown = 0;
        return Q_BOOL(1);
    }
    if (!strcmp(kind, "mouse_wheel")) {
        q_mouse_wheel_delta += (int)q_arg_i(argc, args, 1, 0);
        return Q_BOOL(1);
    }
    if (!strcmp(kind, "key_down")) {
        int vk = q_key_name_to_vk(q_arg_s(vm, argc, args, 1)->data);
        if (vk > 0 && vk < 256) q_keys[vk] = 1;
        return Q_BOOL(vk > 0 && vk < 256);
    }
    if (!strcmp(kind, "key_up")) {
        int vk = q_key_name_to_vk(q_arg_s(vm, argc, args, 1)->data);
        if (vk > 0 && vk < 256) q_keys[vk] = 0;
        return Q_BOOL(vk > 0 && vk < 256);
    }
    if (!strcmp(kind, "char")) {
        QObjStr *s = q_arg_s(vm, argc, args, 1);
        q_last_char = s->len > 0 ? (unsigned char)s->data[0] : 0;
        return Q_BOOL(1);
    }
    return Q_BOOL(0);
}

static QVal qbi_win_width(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_INT(q_win_w);
}

static QVal qbi_win_height(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_INT(q_win_h);
}

static QVal qbi_win_close(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    q_win_is_open = 0;
#ifdef _WIN32
    if (q_hwnd) { DestroyWindow(q_hwnd); q_hwnd = NULL; }
    q_hires_timer_disable();
#endif
    return Q_NIL;
}

static QVal qbi_win_set_title(QVM *vm, int argc, QVal *args) {
    const char *title = q_arg_s(vm, argc, args, 0)->data;
#ifdef _WIN32
    if (q_hwnd) SetWindowTextA(q_hwnd, title);
#else
    (void)title;
#endif
    return Q_NIL;
}

static QVal qbi_win_clip(QVM *vm, int argc, QVal *args) {
    (void)vm;
    int x = (int)q_arg_i(argc, args, 0, 0);
    int y = (int)q_arg_i(argc, args, 1, 0);
    int w = (int)q_arg_i(argc, args, 2, q_win_w);
    int h = (int)q_arg_i(argc, args, 3, q_win_h);
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    q_clip_on = 1;
    q_clip_x0 = x < 0 ? 0 : x;
    q_clip_y0 = y < 0 ? 0 : y;
    q_clip_x1 = x + w > q_win_w ? q_win_w : x + w;
    q_clip_y1 = y + h > q_win_h ? q_win_h : y + h;
    return Q_NIL;
}

static QVal qbi_win_clip_reset(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    q_clip_on = 0;
    return Q_NIL;
}

static QVal qbi_win_rect_outline(QVM *vm, int argc, QVal *args) {
    (void)vm;
    int x = (int)q_arg_f(argc, args, 0, 0);
    int y = (int)q_arg_f(argc, args, 1, 0);
    int w = (int)q_arg_f(argc, args, 2, 0);
    int h = (int)q_arg_f(argc, args, 3, 0);
    int t = (int)q_arg_i(argc, args, 4, 1);
    if (w <= 0 || h <= 0 || t <= 0) return Q_NIL;
    if (t * 2 >= w || t * 2 >= h) {
        q_win_rect_draw(x, y, w, h);
        return Q_NIL;
    }
    q_win_rect_draw(x, y, w, t);
    q_win_rect_draw(x, y + h - t, w, t);
    q_win_rect_draw(x, y + t, t, h - 2 * t);
    q_win_rect_draw(x + w - t, y + t, t, h - 2 * t);
    return Q_NIL;
}

static QVal qbi_win_measure_text(QVM *vm, int argc, QVal *args) {
    QObjStr *s = q_arg_s(vm, argc, args, 0);
    int scale = (int)q_arg_i(argc, args, 1, 2);
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;
    int64_t tw = s->len > 0 ? (s->len * 6 - 1) * scale : 0;
    int64_t th = 7 * scale;
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_map_set(vm, m, q_str_cstr(vm, "w"), Q_INT(tw));
    q_map_set(vm, m, q_str_cstr(vm, "h"), Q_INT(th));
    q_pop_roots(vm, 1);
    return Q_OBJ(m);
}

static QVal qbi_win_get_pixel(QVM *vm, int argc, QVal *args) {
    (void)vm;
    int x = (int)q_arg_i(argc, args, 0, 0);
    int y = (int)q_arg_i(argc, args, 1, 0);
    if (!q_win_fb || x < 0 || y < 0 || x >= q_win_w || y >= q_win_h) return Q_INT(0);
    return Q_INT((int64_t)(q_win_fb[y * q_win_w + x] & 0xFFFFFFu));
}

/* ===== IMAGE OBJECTS, PNG CODEC (RFC 2083) & BMP DECODER ===== */

static uint32_t q_be32_r(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void q_be32_w(QByteBuf *b, uint32_t v) {
    qbb_push(b, (unsigned char)((v >> 24) & 0xFF));
    qbb_push(b, (unsigned char)((v >> 16) & 0xFF));
    qbb_push(b, (unsigned char)((v >> 8) & 0xFF));
    qbb_push(b, (unsigned char)(v & 0xFF));
}

static uint32_t q_adler32(const unsigned char *data, size_t len) {
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < len; i++) {
        s1 = (s1 + data[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static QObjMap *q_img_make_map(QVM *vm, int w, int h, QObjBytes *pix) {
    QObjMap *m = q_map_new(vm);
    q_push_root(vm, (QObj *)m);
    q_push_root(vm, (QObj *)pix);
    q_map_set(vm, m, q_str_cstr(vm, "w"), Q_INT(w));
    q_map_set(vm, m, q_str_cstr(vm, "h"), Q_INT(h));
    q_map_set(vm, m, q_str_cstr(vm, "pixels"), Q_OBJ(pix));
    q_pop_roots(vm, 2);
    return m;
}

static int q_img_extract(QVM *vm, QVal img_val, int *out_w, int *out_h, QObjBytes **out_pix) {
    if (!Q_IS_OBJ_TYPE(img_val, QOBJ_MAP)) return 0;
    QObjMap *m = (QObjMap *)img_val.as.o;
    QVal vw = Q_NIL, vh = Q_NIL, vp = Q_NIL;
    if (!q_map_get(m, q_str_cstr(vm, "w"), &vw) || !Q_IS_INT(vw)) return 0;
    if (!q_map_get(m, q_str_cstr(vm, "h"), &vh) || !Q_IS_INT(vh)) return 0;
    if (!q_map_get(m, q_str_cstr(vm, "pixels"), &vp) || !Q_IS_OBJ_TYPE(vp, QOBJ_BYTES)) return 0;
    int w = (int)vw.as.i, h = (int)vh.as.i;
    QObjBytes *pix = (QObjBytes *)vp.as.o;
    if (w <= 0 || h <= 0 || pix->len < (int64_t)w * (int64_t)h * 4) return 0;
    *out_w = w; *out_h = h; *out_pix = pix;
    return 1;
}

static int q_png_paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

static QVal q_png_decode_buf(QVM *vm, const unsigned char *data, size_t len) {
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (len < 33 || memcmp(data, sig, 8) != 0) return Q_NIL;

    uint32_t w = 0, h = 0;
    int bit_depth = 0, color_type = 0, interlace = 0;
    int have_ihdr = 0;
    unsigned char plte[256 * 3];
    int plte_count = 0;
    unsigned char trns[256];
    int trns_count = 0;
    memset(trns, 255, sizeof(trns));

    QByteBuf idat;
    qbb_init(&idat, 1024);

    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = q_be32_r(data + pos);
        const unsigned char *ctype = data + pos + 4;
        if (pos + 12 + (size_t)clen > len) { free(idat.data); return Q_NIL; }
        const unsigned char *cdata = data + pos + 8;

        if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
            w = q_be32_r(cdata);
            h = q_be32_r(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
            have_ihdr = 1;
        } else if (memcmp(ctype, "PLTE", 4) == 0) {
            plte_count = (int)(clen / 3);
            if (plte_count > 256) plte_count = 256;
            memcpy(plte, cdata, (size_t)plte_count * 3);
        } else if (memcmp(ctype, "tRNS", 4) == 0) {
            trns_count = (int)clen;
            if (trns_count > 256) trns_count = 256;
            memcpy(trns, cdata, (size_t)trns_count);
        } else if (memcmp(ctype, "IDAT", 4) == 0) {
            qbb_append(&idat, cdata, clen);
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + (size_t)clen;
    }

    if (!have_ihdr || w == 0 || h == 0 || w > 8192 || h > 8192 || bit_depth != 8 || interlace != 0) {
        free(idat.data);
        return Q_NIL;
    }
    if (idat.len < 6) { free(idat.data); return Q_NIL; }
    unsigned char cmf = idat.data[0], flg = idat.data[1];
    if ((cmf & 0x0F) != 8 || (((uint32_t)cmf * 256u + flg) % 31u) != 0) {
        free(idat.data);
        return Q_NIL;
    }
    size_t zoff = 2;
    if (flg & 0x20) zoff += 4;
    if (zoff + 4 > idat.len) { free(idat.data); return Q_NIL; }

    QByteBuf raw; qbb_init(&raw, (size_t)w * (size_t)h * 4 + (size_t)h);
    if (!q_inflate_raw(idat.data + zoff, idat.len - zoff - 4, &raw)) {
        free(raw.data);
        free(idat.data);
        return Q_NIL;
    }
    free(idat.data);

    int bpp = 0;
    if (color_type == 0) bpp = 1;
    else if (color_type == 2) bpp = 3;
    else if (color_type == 3) bpp = 1;
    else if (color_type == 4) bpp = 2;
    else if (color_type == 6) bpp = 4;
    else { free(raw.data); return Q_NIL; }

    size_t stride = (size_t)w * (size_t)bpp;
    if (raw.len < (size_t)h * (stride + 1)) {
        free(raw.data);
        return Q_NIL;
    }

    unsigned char *recon = (unsigned char *)calloc((size_t)h * stride, 1);
    if (!recon) { free(raw.data); return Q_NIL; }

    for (uint32_t y = 0; y < h; y++) {
        const unsigned char *src = raw.data + (size_t)y * (stride + 1);
        unsigned char filter = src[0];
        const unsigned char *in_row = src + 1;
        unsigned char *out_row = recon + (size_t)y * stride;
        const unsigned char *prev_row = y > 0 ? (recon + (size_t)(y - 1) * stride) : NULL;

        for (size_t i = 0; i < stride; i++) {
            int a = (i >= (size_t)bpp) ? out_row[i - (size_t)bpp] : 0;
            int b = prev_row ? prev_row[i] : 0;
            int c = (prev_row && i >= (size_t)bpp) ? prev_row[i - (size_t)bpp] : 0;
            int val = in_row[i];
            switch (filter) {
                case 0: out_row[i] = (unsigned char)val; break;
                case 1: out_row[i] = (unsigned char)((val + a) & 0xFF); break;
                case 2: out_row[i] = (unsigned char)((val + b) & 0xFF); break;
                case 3: out_row[i] = (unsigned char)((val + ((a + b) >> 1)) & 0xFF); break;
                case 4: out_row[i] = (unsigned char)((val + q_png_paeth(a, b, c)) & 0xFF); break;
                default: free(recon); free(raw.data); return Q_NIL;
            }
        }
    }
    free(raw.data);

    QObjBytes *pix = q_bytes_new(vm, (int64_t)w * (int64_t)h * 4);
    for (uint32_t y = 0; y < h; y++) {
        const unsigned char *srow = recon + (size_t)y * stride;
        unsigned char *drow = pix->data + (size_t)y * (size_t)w * 4;
        for (uint32_t x = 0; x < w; x++) {
            unsigned char r = 0, g = 0, b = 0, a = 255;
            if (color_type == 0) {
                r = g = b = srow[x];
            } else if (color_type == 2) {
                r = srow[x * 3]; g = srow[x * 3 + 1]; b = srow[x * 3 + 2];
            } else if (color_type == 3) {
                int idx = srow[x];
                if (idx < plte_count) {
                    r = plte[idx * 3]; g = plte[idx * 3 + 1]; b = plte[idx * 3 + 2];
                }
                if (idx < trns_count) a = trns[idx];
            } else if (color_type == 4) {
                r = g = b = srow[x * 2]; a = srow[x * 2 + 1];
            } else if (color_type == 6) {
                r = srow[x * 4]; g = srow[x * 4 + 1]; b = srow[x * 4 + 2]; a = srow[x * 4 + 3];
            }
            drow[x * 4 + 0] = r;
            drow[x * 4 + 1] = g;
            drow[x * 4 + 2] = b;
            drow[x * 4 + 3] = a;
        }
    }
    free(recon);
    return Q_OBJ(q_img_make_map(vm, (int)w, (int)h, pix));
}

static void q_png_write_chunk(QByteBuf *out, const char type[4], const unsigned char *data, size_t len) {
    q_be32_w(out, (uint32_t)len);
    size_t start = out->len;
    qbb_append(out, (const uint8_t *)type, 4);
    if (len > 0) qbb_append(out, data, len);
    uint32_t crc = q_crc32_raw(out->data + start, 4 + len);
    q_be32_w(out, crc);
}

static QObjBytes *q_png_encode_rgba(QVM *vm, int w, int h, const unsigned char *rgba) {
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    size_t raw_len = (size_t)h * (1 + (size_t)w * 4);
    unsigned char *raw = (unsigned char *)malloc(raw_len);
    if (!raw) return q_bytes_new(vm, 0);
    for (int y = 0; y < h; y++) {
        unsigned char *dst = raw + (size_t)y * (1 + (size_t)w * 4);
        dst[0] = 0; /* filter: None */
        memcpy(dst + 1, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
    }

    QByteBuf def; qbb_init(&def, raw_len / 2 + 64);
    q_deflate_raw(raw, raw_len, &def);
    uint32_t adler = q_adler32(raw, raw_len);
    free(raw);

    QByteBuf zstream;
    qbb_init(&zstream, 1024);
    qbb_push(&zstream, 0x78);
    qbb_push(&zstream, 0x01);
    qbb_append(&zstream, def.data, def.len);
    free(def.data);
    q_be32_w(&zstream, adler);

    QByteBuf out;
    qbb_init(&out, 1024);
    qbb_append(&out, sig, 8);

    unsigned char ihdr[13];
    ihdr[0] = (unsigned char)((w >> 24) & 0xFF);
    ihdr[1] = (unsigned char)((w >> 16) & 0xFF);
    ihdr[2] = (unsigned char)((w >> 8) & 0xFF);
    ihdr[3] = (unsigned char)(w & 0xFF);
    ihdr[4] = (unsigned char)((h >> 24) & 0xFF);
    ihdr[5] = (unsigned char)((h >> 16) & 0xFF);
    ihdr[6] = (unsigned char)((h >> 8) & 0xFF);
    ihdr[7] = (unsigned char)(h & 0xFF);
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = 6; /* RGBA */
    ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    q_png_write_chunk(&out, "IHDR", ihdr, 13);
    q_png_write_chunk(&out, "IDAT", zstream.data, zstream.len);
    free(zstream.data);
    q_png_write_chunk(&out, "IEND", NULL, 0);

    QObjBytes *b = q_bytes_new(vm, (int64_t)out.len);
    if (out.len > 0) memcpy(b->data, out.data, out.len);
    free(out.data);
    return b;
}

static QVal qbi_img_new(QVM *vm, int argc, QVal *args) {
    int w = (int)q_arg_i(argc, args, 0, 16);
    int h = (int)q_arg_i(argc, args, 1, 16);
    uint32_t col = (uint32_t)q_arg_i(argc, args, 2, 0x000000FF);
    if (w < 1) w = 1;
    if (w > 4096) w = 4096;
    if (h < 1) h = 1;
    if (h > 4096) h = 4096;
    QObjBytes *pix = q_bytes_new(vm, (int64_t)w * (int64_t)h * 4);
    unsigned char r = (unsigned char)((col >> 24) & 0xFF);
    unsigned char g = (unsigned char)((col >> 16) & 0xFF);
    unsigned char b = (unsigned char)((col >> 8) & 0xFF);
    unsigned char a = (unsigned char)(col & 0xFF);
    for (int i = 0; i < w * h; i++) {
        pix->data[i * 4 + 0] = r;
        pix->data[i * 4 + 1] = g;
        pix->data[i * 4 + 2] = b;
        pix->data[i * 4 + 3] = a;
    }
    return Q_OBJ(q_img_make_map(vm, w, h, pix));
}

static QVal qbi_img_decode_png(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int64_t len = 0;
    const unsigned char *buf = q_val_as_bytes_view(args[0], &len);
    if (!buf || len <= 0) return Q_NIL;
    return q_png_decode_buf(vm, buf, (size_t)len);
}

static QVal qbi_img_encode_png(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_NIL;
    int w = 0, h = 0;
    QObjBytes *pix = NULL;
    if (!q_img_extract(vm, args[0], &w, &h, &pix)) return Q_NIL;
    return Q_OBJ(q_png_encode_rgba(vm, w, h, pix->data));
}

static QVal qbi_img_load_png(QVM *vm, int argc, QVal *args) {
    const char *path = q_arg_s(vm, argc, args, 0)->data;
    FILE *f = fopen(path, "rb");
    if (!f) {
        size_t vlen = 0;
        const unsigned char *vd = q_vfs_lookup(vm->vfs, path, &vlen);
        if (!vd) return Q_NIL;
        return q_png_decode_buf(vm, vd, vlen);
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024 * 1024) { fclose(f); return Q_NIL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return Q_NIL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    QVal res = q_png_decode_buf(vm, buf, n);
    free(buf);
    return res;
}

static QVal qbi_img_save_png(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "img_save_png")) return Q_BOOL(0);
    if (argc < 2) return Q_BOOL(0);
    const char *path = q_arg_s(vm, argc, args, 0)->data;
    int w = 0, h = 0;
    QObjBytes *pix = NULL;
    if (!q_img_extract(vm, args[1], &w, &h, &pix)) return Q_BOOL(0);
    QObjBytes *png = q_png_encode_rgba(vm, w, h, pix->data);
    FILE *f = fopen(path, "wb");
    if (!f) return Q_BOOL(0);
    size_t nw = fwrite(png->data, 1, (size_t)png->len, f);
    fclose(f);
    return Q_BOOL(nw == (size_t)png->len);
}

static QVal qbi_win_save_png(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "win_save_png")) return Q_BOOL(0);
    if (!q_win_fb || q_win_w <= 0 || q_win_h <= 0) return Q_BOOL(0);
    const char *path = q_arg_s(vm, argc, args, 0)->data;
    unsigned char *rgba = (unsigned char *)malloc((size_t)q_win_w * (size_t)q_win_h * 4);
    if (!rgba) return Q_BOOL(0);
    for (int i = 0; i < q_win_w * q_win_h; i++) {
        uint32_t c = q_win_fb[i];
        rgba[i * 4 + 0] = (unsigned char)((c >> 16) & 0xFF);
        rgba[i * 4 + 1] = (unsigned char)((c >> 8) & 0xFF);
        rgba[i * 4 + 2] = (unsigned char)(c & 0xFF);
        rgba[i * 4 + 3] = 255;
    }
    QObjBytes *png = q_png_encode_rgba(vm, q_win_w, q_win_h, rgba);
    free(rgba);
    FILE *f = fopen(path, "wb");
    if (!f) return Q_BOOL(0);
    size_t nw = fwrite(png->data, 1, (size_t)png->len, f);
    fclose(f);
    return Q_BOOL(nw == (size_t)png->len);
}

static QVal qbi_img_load_bmp(QVM *vm, int argc, QVal *args) {
    const char *path = q_arg_s(vm, argc, args, 0)->data;
    FILE *f = fopen(path, "rb");
    if (!f) return Q_NIL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 54 || sz > 64 * 1024 * 1024) { fclose(f); return Q_NIL; }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) { fclose(f); return Q_NIL; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n < 54 || buf[0] != 'B' || buf[1] != 'M') { free(buf); return Q_NIL; }

    uint32_t off = (uint32_t)buf[10] | ((uint32_t)buf[11] << 8) | ((uint32_t)buf[12] << 16) | ((uint32_t)buf[13] << 24);
    int32_t w = (int32_t)((uint32_t)buf[18] | ((uint32_t)buf[19] << 8) | ((uint32_t)buf[20] << 16) | ((uint32_t)buf[21] << 24));
    int32_t raw_h = (int32_t)((uint32_t)buf[22] | ((uint32_t)buf[23] << 8) | ((uint32_t)buf[24] << 16) | ((uint32_t)buf[25] << 24));
    int bpp = (int)((uint16_t)buf[28] | ((uint16_t)buf[29] << 8));
    uint32_t comp = (uint32_t)buf[30] | ((uint32_t)buf[31] << 8) | ((uint32_t)buf[32] << 16) | ((uint32_t)buf[33] << 24);
    int top_down = raw_h < 0;
    int h = top_down ? -raw_h : raw_h;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || comp != 0 || (bpp != 24 && bpp != 32)) {
        free(buf);
        return Q_NIL;
    }
    int bytes_pp = bpp / 8;
    size_t stride = (((size_t)w * (size_t)bytes_pp) + 3u) & ~3u;
    if ((size_t)off + (size_t)h * stride > n) { free(buf); return Q_NIL; }

    QObjBytes *pix = q_bytes_new(vm, (int64_t)w * (int64_t)h * 4);
    for (int y = 0; y < h; y++) {
        int sy = top_down ? y : (h - 1 - y);
        const unsigned char *srow = buf + off + (size_t)sy * stride;
        unsigned char *drow = pix->data + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++) {
            drow[x * 4 + 0] = srow[x * bytes_pp + 2];
            drow[x * 4 + 1] = srow[x * bytes_pp + 1];
            drow[x * 4 + 2] = srow[x * bytes_pp + 0];
            drow[x * 4 + 3] = (bytes_pp == 4) ? srow[x * bytes_pp + 3] : 255;
        }
    }
    free(buf);
    return Q_OBJ(q_img_make_map(vm, w, h, pix));
}

static QVal qbi_win_blit(QVM *vm, int argc, QVal *args) {
    if (!q_win_fb || argc < 3) return Q_NIL;
    int iw = 0, ih = 0;
    QObjBytes *pix = NULL;
    if (!q_img_extract(vm, args[0], &iw, &ih, &pix)) return Q_NIL;
    int dx = (int)q_arg_f(argc, args, 1, 0);
    int dy = (int)q_arg_f(argc, args, 2, 0);
    int scale = (int)q_arg_i(argc, args, 3, 1);
    if (scale < 1) scale = 1;
    if (scale > 16) scale = 16;

    int cx0 = q_clip_on ? q_clip_x0 : 0;
    int cy0 = q_clip_on ? q_clip_y0 : 0;
    int cx1 = q_clip_on ? q_clip_x1 : q_win_w;
    int cy1 = q_clip_on ? q_clip_y1 : q_win_h;

    for (int sy = 0; sy < ih; sy++) {
        for (int sx = 0; sx < iw; sx++) {
            const unsigned char *sp = pix->data + ((size_t)sy * (size_t)iw + (size_t)sx) * 4;
            unsigned int a = sp[3];
            if (a == 0) continue;
            unsigned int sr = sp[0], sg = sp[1], sb = sp[2];
            for (int oy = 0; oy < scale; oy++) {
                int py = dy + sy * scale + oy;
                if (py < cy0 || py >= cy1) continue;
                uint32_t *drow = q_win_fb + py * q_win_w;
                for (int ox = 0; ox < scale; ox++) {
                    int px = dx + sx * scale + ox;
                    if (px < cx0 || px >= cx1) continue;
                    if (a == 255) {
                        drow[px] = (sr << 16) | (sg << 8) | sb;
                    } else {
                        uint32_t dst = drow[px];
                        unsigned int dr = (dst >> 16) & 0xFF;
                        unsigned int dg = (dst >> 8) & 0xFF;
                        unsigned int db = dst & 0xFF;
                        unsigned int inv = 255 - a;
                        unsigned int rr = (sr * a + dr * inv) / 255;
                        unsigned int rg = (sg * a + dg * inv) / 255;
                        unsigned int rb = (sb * a + db * inv) / 255;
                        drow[px] = (rr << 16) | (rg << 8) | rb;
                    }
                }
            }
        }
    }
    return Q_NIL;
}

/* ===== ZERO-DEPS AUDIO & SFX SYNTHESIZER ===== */

static uint32_t q_sfx_rng = 0x12345678u;

static QObjBytes *q_sfx_synth(QVM *vm, const char *wave, double freq, double dur_ms,
                              double vol, double freq_end, int sample_rate) {
    if (dur_ms < 1.0) dur_ms = 1.0;
    if (dur_ms > 30000.0) dur_ms = 30000.0;
    if (sample_rate < 8000) sample_rate = 8000;
    if (sample_rate > 96000) sample_rate = 96000;
    if (vol < 0.0) vol = 0.0;
    if (vol > 1.0) vol = 1.0;

    int64_t nsamples = (int64_t)((dur_ms / 1000.0) * (double)sample_rate);
    if (nsamples < 1) nsamples = 1;
    QObjBytes *out = q_bytes_new(vm, nsamples * 2);

    int mode = 0; /* 0=sine, 1=square, 2=tri, 3=saw, 4=noise */
    if (!strcmp(wave, "square") || !strcmp(wave, "sq")) mode = 1;
    else if (!strcmp(wave, "triangle") || !strcmp(wave, "tri")) mode = 2;
    else if (!strcmp(wave, "saw") || !strcmp(wave, "sawtooth")) mode = 3;
    else if (!strcmp(wave, "noise")) mode = 4;

    double phase = 0.0;
    const double pi = 3.14159265358979323846;
    int64_t fade = nsamples / 20;
    if (fade > 256) fade = 256;
    if (fade < 1) fade = 1;

    for (int64_t i = 0; i < nsamples; i++) {
        double t = nsamples > 1 ? (double)i / (double)(nsamples - 1) : 0.0;
        double f = freq + (freq_end - freq) * t;
        phase += f / (double)sample_rate;
        if (phase >= 1.0) phase -= (double)(int64_t)phase;
        if (phase < 0.0) phase += 1.0 - (double)(int64_t)phase;

        double s = 0.0;
        switch (mode) {
            case 0: {
                /* 7th-order minimax/Taylor sine on [-pi, pi], zero -lm dep */
                double x = phase * 2.0 * pi;
                if (x > pi) x -= 2.0 * pi;
                if (x > pi * 0.5) x = pi - x;
                else if (x < -pi * 0.5) x = -pi - x;
                double x2 = x * x;
                s = x * (1.0 - x2 * (1.0/6.0 - x2 * (1.0/120.0 - x2 * (1.0/5040.0))));
                break;
            }
            case 1: s = phase < 0.5 ? 1.0 : -1.0; break;
            case 2: {
                double d = phase - 0.5;
                if (d < 0.0) d = -d;
                s = 4.0 * d - 1.0;
                break;
            }
            case 3: s = 2.0 * phase - 1.0; break;
            case 4:
                q_sfx_rng = q_sfx_rng * 1664525u + 1013904223u;
                s = ((double)(q_sfx_rng >> 16) / 32767.5) - 1.0;
                break;
        }
        double env = 1.0;
        if (i < fade) env = (double)i / (double)fade;
        else if (i > nsamples - fade) env = (double)(nsamples - i) / (double)fade;

        double scaled = s * vol * env * 32767.0;
        if (scaled > 32767.0) scaled = 32767.0;
        if (scaled < -32768.0) scaled = -32768.0;
        int16_t iv = (int16_t)scaled;
        out->data[i * 2 + 0] = (unsigned char)(iv & 0xFF);
        out->data[i * 2 + 1] = (unsigned char)((iv >> 8) & 0xFF);
    }
    return out;
}

static QObjBytes *q_audio_make_wav(QVM *vm, const unsigned char *pcm, int64_t pcm_len, int sample_rate, int channels) {
    if (sample_rate < 8000) sample_rate = 44100;
    if (channels < 1 || channels > 2) channels = 1;
    QByteBuf b;
    qbb_init(&b, (size_t)pcm_len + 64);
    uint32_t data_sz = (uint32_t)pcm_len;
    uint32_t riff_sz = 36u + data_sz;
    uint32_t byte_rate = (uint32_t)(sample_rate * channels * 2);
    uint16_t block_align = (uint16_t)(channels * 2);
    qbb_append(&b, (const uint8_t *)"RIFF", 4);
    qbb_u32(&b, riff_sz);
    qbb_append(&b, (const uint8_t *)"WAVE", 4);
    qbb_append(&b, (const uint8_t *)"fmt ", 4);
    qbb_u32(&b, 16);
    qbb_u16(&b, 1); /* PCM */
    qbb_u16(&b, (uint16_t)channels);
    qbb_u32(&b, (uint32_t)sample_rate);
    qbb_u32(&b, byte_rate);
    qbb_u16(&b, block_align);
    qbb_u16(&b, 16); /* bits per sample */
    qbb_append(&b, (const uint8_t *)"data", 4);
    qbb_u32(&b, data_sz);
    if (pcm_len > 0) qbb_append(&b, pcm, (size_t)pcm_len);
    QObjBytes *out = q_bytes_new(vm, (int64_t)b.len);
    memcpy(out->data, b.data, b.len);
    free(b.data);
    return out;
}

#ifdef _WIN32
typedef struct {
    uint16_t wFormatTag;
    uint16_t nChannels;
    uint32_t nSamplesPerSec;
    uint32_t nAvgBytesPerSec;
    uint16_t nBlockAlign;
    uint16_t wBitsPerSample;
    uint16_t cbSize;
} QWaveFmtEx;
typedef struct {
    char *lpData;
    uint32_t dwBufferLength;
    uint32_t dwBytesRecorded;
    uintptr_t dwUser;
    uint32_t dwFlags;
    uint32_t dwLoops;
    void *lpNext;
    uintptr_t reserved;
} QWaveHdr;
typedef uint32_t (WINAPI *q_wo_open_fn)(void **, uint32_t, const QWaveFmtEx *, uintptr_t, uintptr_t, uint32_t);
typedef uint32_t (WINAPI *q_wo_prep_fn)(void *, QWaveHdr *, uint32_t);
typedef uint32_t (WINAPI *q_wo_write_fn)(void *, QWaveHdr *, uint32_t);
typedef uint32_t (WINAPI *q_wo_unprep_fn)(void *, QWaveHdr *, uint32_t);
typedef uint32_t (WINAPI *q_wo_close_fn)(void *);
static void *q_winmm_lib = NULL;
static q_wo_open_fn q_wo_open = NULL;
static q_wo_prep_fn q_wo_prep = NULL;
static q_wo_write_fn q_wo_write = NULL;
static q_wo_unprep_fn q_wo_unprep = NULL;
static q_wo_close_fn q_wo_close = NULL;

static int q_audio_init_backend(void) {
    if (q_wo_open) return 1;
    char err[64];
    q_winmm_lib = q_dl_open("winmm.dll", err, sizeof(err));
    if (!q_winmm_lib) return 0;
    q_wo_open = (q_wo_open_fn)q_dl_sym(q_winmm_lib, "waveOutOpen");
    q_wo_prep = (q_wo_prep_fn)q_dl_sym(q_winmm_lib, "waveOutPrepareHeader");
    q_wo_write = (q_wo_write_fn)q_dl_sym(q_winmm_lib, "waveOutWrite");
    q_wo_unprep = (q_wo_unprep_fn)q_dl_sym(q_winmm_lib, "waveOutUnprepareHeader");
    q_wo_close = (q_wo_close_fn)q_dl_sym(q_winmm_lib, "waveOutClose");
    return q_wo_open && q_wo_prep && q_wo_write && q_wo_unprep && q_wo_close;
}
#else
typedef int (*q_alsa_open_fn)(void **, const char *, int, int);
typedef int (*q_alsa_set_params_fn)(void *, int, int, unsigned int, unsigned int, int, unsigned int);
typedef long (*q_alsa_writei_fn)(void *, const void *, unsigned long);
typedef int (*q_alsa_drain_fn)(void *);
typedef int (*q_alsa_close_fn)(void *);
static void *q_alsa_lib = NULL;
static q_alsa_open_fn q_alsa_open = NULL;
static q_alsa_set_params_fn q_alsa_set_params = NULL;
static q_alsa_writei_fn q_alsa_writei = NULL;
static q_alsa_drain_fn q_alsa_drain = NULL;
static q_alsa_close_fn q_alsa_close = NULL;
static int q_audio_probed = 0;

static int q_audio_init_backend(void) {
    if (q_alsa_open) return 1;
    if (q_audio_probed) return 0;
    q_audio_probed = 1;
    char err[64];
    q_alsa_lib = q_dl_open("libasound.so.2", err, sizeof(err));
    if (!q_alsa_lib) q_alsa_lib = q_dl_open("libasound.so", err, sizeof(err));
    if (!q_alsa_lib) return 0;
    q_alsa_open = (q_alsa_open_fn)q_dl_sym(q_alsa_lib, "snd_pcm_open");
    q_alsa_set_params = (q_alsa_set_params_fn)q_dl_sym(q_alsa_lib, "snd_pcm_set_params");
    q_alsa_writei = (q_alsa_writei_fn)q_dl_sym(q_alsa_lib, "snd_pcm_writei");
    q_alsa_drain = (q_alsa_drain_fn)q_dl_sym(q_alsa_lib, "snd_pcm_drain");
    q_alsa_close = (q_alsa_close_fn)q_dl_sym(q_alsa_lib, "snd_pcm_close");
    if (!(q_alsa_open && q_alsa_set_params && q_alsa_writei && q_alsa_drain && q_alsa_close)) {
        q_alsa_open = NULL;
        return 0;
    }
    return 1;
}
#endif

static int q_audio_play_raw(const unsigned char *pcm, int64_t len, int sample_rate) {
    if (!pcm || len <= 0) return 0;
    if (sample_rate < 8000) sample_rate = 44100;
#ifdef _WIN32
    if (!q_audio_init_backend()) return 0;
    void *hwo = NULL;
    QWaveFmtEx fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.wFormatTag = 1;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = (uint32_t)sample_rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = (uint32_t)(sample_rate * 2);
    if (q_wo_open(&hwo, 0xFFFFFFFFu, &fmt, 0, 0, 0) != 0) return 0;
    QWaveHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.lpData = (char *)pcm;
    hdr.dwBufferLength = (uint32_t)len;
    q_wo_prep(hwo, &hdr, sizeof(hdr));
    q_wo_write(hwo, &hdr, sizeof(hdr));
    while ((hdr.dwFlags & 1u) == 0) Sleep(5); /* WHDR_DONE = 1 */
    q_wo_unprep(hwo, &hdr, sizeof(hdr));
    q_wo_close(hwo);
    return 1;
#else
    if (!q_audio_init_backend()) return 0;
    void *pcm_h = NULL;
    if (q_alsa_open(&pcm_h, "default", 0, 0) < 0 || !pcm_h) return 0;
    /* SND_PCM_FORMAT_S16_LE = 2, SND_PCM_ACCESS_RW_INTERLEAVED = 3 */
    if (q_alsa_set_params(pcm_h, 2, 3, 1, (unsigned int)sample_rate, 1, 100000) < 0) {
        q_alsa_close(pcm_h);
        return 0;
    }
    unsigned long frames = (unsigned long)(len / 2);
    q_alsa_writei(pcm_h, pcm, frames);
    q_alsa_drain(pcm_h);
    q_alsa_close(pcm_h);
    return 1;
#endif
}

static QVal qbi_audio_available(QVM *vm, int argc, QVal *args) {
    (void)vm; (void)argc; (void)args;
    return Q_BOOL(q_audio_init_backend());
}

static QVal qbi_sfx_tone(QVM *vm, int argc, QVal *args) {
    const char *wave = q_arg_s(vm, argc, args, 0)->data;
    double freq = q_arg_f(argc, args, 1, 440.0);
    double dur_ms = q_arg_f(argc, args, 2, 150.0);
    double vol = q_arg_f(argc, args, 3, 0.5);
    double freq_end = argc > 4 ? q_arg_f(argc, args, 4, freq) : freq;
    int sr = (int)q_arg_i(argc, args, 5, 44100);
    return Q_OBJ(q_sfx_synth(vm, wave, freq, dur_ms, vol, freq_end, sr));
}

static QVal qbi_audio_encode_wav(QVM *vm, int argc, QVal *args) {
    if (argc < 1) return Q_OBJ(q_bytes_new(vm, 0));
    int64_t len = 0;
    const unsigned char *pcm = q_val_as_bytes_view(args[0], &len);
    int sr = (int)q_arg_i(argc, args, 1, 44100);
    int ch = (int)q_arg_i(argc, args, 2, 1);
    return Q_OBJ(q_audio_make_wav(vm, pcm, len, sr, ch));
}

static QVal qbi_audio_write_wav(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "audio_write_wav")) return Q_BOOL(0);
    if (argc < 2) return Q_BOOL(0);
    const char *path = q_arg_s(vm, argc, args, 0)->data;
    int64_t len = 0;
    const unsigned char *pcm = q_val_as_bytes_view(args[1], &len);
    int sr = (int)q_arg_i(argc, args, 2, 44100);
    int ch = (int)q_arg_i(argc, args, 3, 1);
    QObjBytes *wav = q_audio_make_wav(vm, pcm, len, sr, ch);
    FILE *f = fopen(path, "wb");
    if (!f) return Q_BOOL(0);
    size_t nw = fwrite(wav->data, 1, (size_t)wav->len, f);
    fclose(f);
    return Q_BOOL(nw == (size_t)wav->len);
}

static QVal qbi_audio_play_pcm(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "audio_play_pcm")) return Q_BOOL(0);
    if (argc < 1) return Q_BOOL(0);
    int64_t len = 0;
    const unsigned char *pcm = q_val_as_bytes_view(args[0], &len);
    int sr = (int)q_arg_i(argc, args, 1, 44100);
    return Q_BOOL(q_audio_play_raw(pcm, len, sr));
}

static QVal qbi_sfx_play(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "sfx_play")) return Q_BOOL(0);
    const char *wave = q_arg_s(vm, argc, args, 0)->data;
    double freq = q_arg_f(argc, args, 1, 440.0);
    double dur_ms = q_arg_f(argc, args, 2, 150.0);
    double vol = q_arg_f(argc, args, 3, 0.5);
    double freq_end = argc > 4 ? q_arg_f(argc, args, 4, freq) : freq;
    int sr = (int)q_arg_i(argc, args, 5, 44100);
    QObjBytes *pcm = q_sfx_synth(vm, wave, freq, dur_ms, vol, freq_end, sr);
    return Q_BOOL(q_audio_play_raw(pcm->data, pcm->len, sr));
}

/* ===== CLIPBOARD & SYSTEM FILE DIALOGS ===== */

#ifndef _WIN32
static int q_cmd_capture(const char *cmd, QSB *out) {
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    char tmp[512];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), p)) > 0) qsb_add(out, tmp, n);
    int rc = pclose(p);
    return rc == 0;
}

static int q_cmd_pipe_in(const char *cmd, const char *data, size_t len) {
    FILE *p = popen(cmd, "w");
    if (!p) return 0;
    if (len > 0) fwrite(data, 1, len, p);
    return pclose(p) == 0;
}
#endif

static QVal qbi_clipboard_get(QVM *vm, int argc, QVal *args) {
    (void)argc; (void)args;
    if (!q_check_pure(vm, "clipboard_get")) return Q_OBJ(q_str_cstr(vm, ""));
#ifdef _WIN32
    if (!OpenClipboard(NULL)) return Q_OBJ(q_str_cstr(vm, ""));
    HANDLE h = GetClipboardData(CF_TEXT);
    QObjStr *res = q_str_cstr(vm, "");
    if (h) {
        const char *txt = (const char *)GlobalLock(h);
        if (txt) {
            res = q_str_cstr(vm, txt);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return Q_OBJ(res);
#else
    static const char *cmds[] = {
        "termux-clipboard-get 2>/dev/null",
        "wl-paste -n 2>/dev/null",
        "xclip -o -selection clipboard 2>/dev/null",
        "xsel -ob 2>/dev/null",
        "pbpaste 2>/dev/null",
        NULL
    };
    for (int i = 0; cmds[i]; i++) {
        QSB sb; qsb_init(&sb);
        if (q_cmd_capture(cmds[i], &sb)) {
            QObjStr *r = q_str_new(vm, sb.buf, (int64_t)sb.len);
            free(sb.buf);
            return Q_OBJ(r);
        }
        free(sb.buf);
    }
    return Q_OBJ(q_str_cstr(vm, ""));
#endif
}

static QVal qbi_clipboard_set(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "clipboard_set")) return Q_BOOL(0);
    QObjStr *s = q_arg_s(vm, argc, args, 0);
#ifdef _WIN32
    if (!OpenClipboard(NULL)) return Q_BOOL(0);
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (size_t)s->len + 1);
    if (!hg) { CloseClipboard(); return Q_BOOL(0); }
    char *dst = (char *)GlobalLock(hg);
    memcpy(dst, s->data, (size_t)s->len + 1);
    GlobalUnlock(hg);
    SetClipboardData(CF_TEXT, hg);
    CloseClipboard();
    return Q_BOOL(1);
#else
    static const char *cmds[] = {
        "termux-clipboard-set 2>/dev/null",
        "wl-copy 2>/dev/null",
        "xclip -i -selection clipboard 2>/dev/null",
        "xsel -ib 2>/dev/null",
        "pbcopy 2>/dev/null",
        NULL
    };
    for (int i = 0; cmds[i]; i++) {
        if (q_cmd_pipe_in(cmds[i], s->data, (size_t)s->len)) return Q_BOOL(1);
    }
    return Q_BOOL(0);
#endif
}

#ifdef _WIN32
typedef struct {
    DWORD lStructSize;
    HWND hwndOwner;
    HINSTANCE hInstance;
    const char *lpstrFilter;
    char *lpstrCustomFilter;
    DWORD nMaxCustFilter;
    DWORD nFilterIndex;
    char *lpstrFile;
    DWORD nMaxFile;
    char *lpstrFileTitle;
    DWORD nMaxFileTitle;
    const char *lpstrInitialDir;
    const char *lpstrTitle;
    DWORD Flags;
    WORD nFileOffset;
    WORD nFileExtension;
    const char *lpstrDefExt;
    LPARAM lCustData;
    void *lpfnHook;
    const char *lpTemplateName;
} QOpenFileNameA;
typedef BOOL (WINAPI *q_ofn_fn)(QOpenFileNameA *);

static QVal q_win_file_dialog(QVM *vm, int save, const char *title) {
    char err[64];
    void *lib = q_dl_open("comdlg32.dll", err, sizeof(err));
    if (!lib) return Q_OBJ(q_str_cstr(vm, ""));
    q_ofn_fn fn = (q_ofn_fn)q_dl_sym(lib, save ? "GetSaveFileNameA" : "GetOpenFileNameA");
    if (!fn) { q_dl_close(lib, 0); return Q_OBJ(q_str_cstr(vm, "")); }
    char path[1024];
    path[0] = '\0';
    QOpenFileNameA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = q_hwnd;
    ofn.lpstrFilter = "All Files\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.lpstrTitle = (title && title[0]) ? title : (save ? "Save File" : "Open File");
    ofn.Flags = save ? 0x00000002u : 0x00001000u; /* OFN_OVERWRITEPROMPT / OFN_FILEMUSTEXIST */
    BOOL ok = fn(&ofn);
    q_dl_close(lib, 0);
    return Q_OBJ(q_str_cstr(vm, ok ? path : ""));
}
#endif

static QVal qbi_dialog_open_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "dialog_open_file")) return Q_OBJ(q_str_cstr(vm, ""));
    const char *title = argc > 0 ? q_arg_s(vm, argc, args, 0)->data : "Open File";
#ifdef _WIN32
    return q_win_file_dialog(vm, 0, title);
#else
    (void)title;
    QSB sb; qsb_init(&sb);
    int ok = q_cmd_capture("zenity --file-selection 2>/dev/null", &sb);
    if (!ok) {
        free(sb.buf); qsb_init(&sb);
        ok = q_cmd_capture("kdialog --getopenfilename 2>/dev/null", &sb);
    }
    while (sb.len > 0 && (sb.buf[sb.len - 1] == '\n' || sb.buf[sb.len - 1] == '\r')) sb.buf[--sb.len] = '\0';
    QObjStr *r = ok ? q_str_new(vm, sb.buf, (int64_t)sb.len) : q_str_cstr(vm, "");
    free(sb.buf);
    return Q_OBJ(r);
#endif
}

static QVal qbi_dialog_save_file(QVM *vm, int argc, QVal *args) {
    if (!q_check_pure(vm, "dialog_save_file")) return Q_OBJ(q_str_cstr(vm, ""));
    const char *title = argc > 0 ? q_arg_s(vm, argc, args, 0)->data : "Save File";
#ifdef _WIN32
    return q_win_file_dialog(vm, 1, title);
#else
    (void)title;
    QSB sb; qsb_init(&sb);
    int ok = q_cmd_capture("zenity --file-selection --save --confirm-overwrite 2>/dev/null", &sb);
    if (!ok) {
        free(sb.buf); qsb_init(&sb);
        ok = q_cmd_capture("kdialog --getsavefilename 2>/dev/null", &sb);
    }
    while (sb.len > 0 && (sb.buf[sb.len - 1] == '\n' || sb.buf[sb.len - 1] == '\r')) sb.buf[--sb.len] = '\0';
    QObjStr *r = ok ? q_str_new(vm, sb.buf, (int64_t)sb.len) : q_str_cstr(vm, "");
    free(sb.buf);
    return Q_OBJ(r);
#endif
}

/* ===== MEDIA BUILTIN REGISTRATION ===== */

static void q_register_media_builtins(QVM *vm) {
    /* Frame loop */
    q_def_bi(vm, "frame_begin", qbi_frame_begin, 0);
    q_def_bi(vm, "delta_time", qbi_delta_time, 1);
    q_def_bi(vm, "fps", qbi_fps, 1);
    /* Extended input */
    q_def_bi(vm, "key_pressed", qbi_key_pressed, 0);
    q_def_bi(vm, "key_released", qbi_key_released, 0);
    q_def_bi(vm, "key_char", qbi_key_char, 0);
    q_def_bi(vm, "mouse_pressed", qbi_mouse_pressed, 0);
    q_def_bi(vm, "mouse_released", qbi_mouse_released, 0);
    q_def_bi(vm, "mouse_wheel", qbi_mouse_wheel, 0);
    q_def_bi(vm, "input_inject", qbi_input_inject, 0);
    /* Extended 2D window & sprites */
    q_def_bi(vm, "win_width", qbi_win_width, 1);
    q_def_bi(vm, "win_height", qbi_win_height, 1);
    q_def_bi(vm, "win_close", qbi_win_close, 0);
    q_def_bi(vm, "win_set_title", qbi_win_set_title, 0);
    q_def_bi(vm, "win_clip", qbi_win_clip, 0);
    q_def_bi(vm, "win_clip_reset", qbi_win_clip_reset, 0);
    q_def_bi(vm, "win_rect_outline", qbi_win_rect_outline, 0);
    q_def_bi(vm, "win_measure_text", qbi_win_measure_text, 1);
    q_def_bi(vm, "win_get_pixel", qbi_win_get_pixel, 1);
    q_def_bi(vm, "win_blit", qbi_win_blit, 0);
    q_def_bi(vm, "win_save_png", qbi_win_save_png, 0);
    /* PNG & BMP codecs */
    q_def_bi(vm, "img_new", qbi_img_new, 1);
    q_def_bi(vm, "img_decode_png", qbi_img_decode_png, 1);
    q_def_bi(vm, "img_encode_png", qbi_img_encode_png, 1);
    q_def_bi(vm, "img_load_png", qbi_img_load_png, 0);
    q_def_bi(vm, "img_save_png", qbi_img_save_png, 0);
    q_def_bi(vm, "img_load_bmp", qbi_img_load_bmp, 0);
    /* Audio & SFX */
    q_def_bi(vm, "audio_available", qbi_audio_available, 1);
    q_def_bi(vm, "sfx_tone", qbi_sfx_tone, 1);
    q_def_bi(vm, "sfx_play", qbi_sfx_play, 0);
    q_def_bi(vm, "audio_encode_wav", qbi_audio_encode_wav, 1);
    q_def_bi(vm, "audio_write_wav", qbi_audio_write_wav, 0);
    q_def_bi(vm, "audio_play_pcm", qbi_audio_play_pcm, 0);
    /* Clipboard & file dialogs */
    q_def_bi(vm, "clipboard_get", qbi_clipboard_get, 0);
    q_def_bi(vm, "clipboard_set", qbi_clipboard_set, 0);
    q_def_bi(vm, "dialog_open_file", qbi_dialog_open_file, 0);
    q_def_bi(vm, "dialog_save_file", qbi_dialog_save_file, 0);
}
