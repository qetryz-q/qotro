/*
 * q_fmt.c — Black-style pure-C code formatter for Q'otro (.qo)
 * Provides `qotro fmt [--check|--stdout] <file.qo>` CLI and `fmt_code(src)` builtin.
 */

static char *q_format_source(const char *src, size_t len, size_t *out_len) {
    size_t cap = len + 256;
    char *out = (char *)malloc(cap);
    if (!out) { perror("malloc"); exit(1); }
    size_t olen = 0;

    int indent = 0;
    int blank_run = 0;
    size_t i = 0;

    while (i < len) {
        size_t line_start = i;
        while (i < len && src[i] != '\n') i++;
        size_t line_end = i;
        if (i < len && src[i] == '\n') i++;

        /* Strip trailing CR and spaces/tabs */
        while (line_end > line_start &&
               (src[line_end - 1] == '\r' || src[line_end - 1] == ' ' || src[line_end - 1] == '\t')) {
            line_end--;
        }
        /* Strip leading spaces/tabs */
        size_t content_start = line_start;
        while (content_start < line_end &&
               (src[content_start] == ' ' || src[content_start] == '\t')) {
            content_start++;
        }

        size_t clen = line_end - content_start;
        if (clen == 0) {
            blank_run++;
            if (blank_run <= 1 && olen > 0) {
                if (olen + 2 >= cap) { cap = cap * 2 + 64; out = (char *)realloc(out, cap); }
                out[olen++] = '\n';
            }
            continue;
        }
        blank_run = 0;

        const char *line = src + content_start;

        /* Count leading closing braces/brackets to dedent before emitting this line */
        int lead_close = 0;
        for (size_t k = 0; k < clen; k++) {
            if (line[k] == '}' || line[k] == ']') lead_close++;
            else break;
        }
        int line_indent = indent - lead_close;
        if (line_indent < 0) line_indent = 0;

        /* Ensure buffer capacity */
        size_t need = (size_t)line_indent * 4 + clen + 4;
        if (olen + need >= cap) {
            while (olen + need >= cap) cap = cap * 2 + 128;
            out = (char *)realloc(out, cap);
            if (!out) { perror("realloc"); exit(1); }
        }
        for (int s = 0; s < line_indent * 4; s++) out[olen++] = ' ';
        memcpy(out + olen, line, clen);
        olen += clen;
        out[olen++] = '\n';

        /* Compute net brace delta outside strings and ;; comments */
        int in_str = 0;
        int delta = 0;
        for (size_t k = 0; k < clen; k++) {
            char c = line[k];
            if (in_str) {
                if (c == '\\' && k + 1 < clen) { k++; continue; }
                if (c == '"') in_str = 0;
                continue;
            }
            if (c == ';') {
                if (k + 1 < clen && line[k + 1] == ';') break;
            }
            if (c == '"') { in_str = 1; continue; }
            if (c == '{' || c == '[') delta++;
            else if (c == '}' || c == ']') delta--;
        }
        indent += delta;
        if (indent < 0) indent = 0;
    }

    /* Trim trailing extra blank lines, keep single final newline if non-empty */
    while (olen >= 2 && out[olen - 1] == '\n' && out[olen - 2] == '\n') olen--;
    out[olen] = '\0';
    if (out_len) *out_len = olen;
    return out;
}

static int q_cmd_fmt(int argc, char **argv) {
    int check_only = 0;
    int to_stdout = 0;
    int files = 0;
    int changed = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--check")) { check_only = 1; continue; }
        if (!strcmp(argv[i], "--stdout")) { to_stdout = 1; continue; }
        files++;
        const char *path = argv[i];
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return 1; }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz < 0) { fclose(f); return 1; }
        char *buf = (char *)malloc((size_t)sz + 1);
        if (!buf) { fclose(f); return 1; }
        size_t n = fread(buf, 1, (size_t)sz, f);
        fclose(f);
        buf[n] = '\0';

        size_t flen = 0;
        char *formatted = q_format_source(buf, n, &flen);
        int is_diff = (flen != n || memcmp(buf, formatted, n) != 0);
        if (to_stdout) {
            fwrite(formatted, 1, flen, stdout);
        } else if (check_only) {
            if (is_diff) {
                fprintf(stderr, "Would reformat: %s\n", path);
                changed++;
            }
        } else {
            if (is_diff) {
                FILE *wf = fopen(path, "wb");
                if (!wf) { perror(path); free(buf); free(formatted); return 1; }
                fwrite(formatted, 1, flen, wf);
                fclose(wf);
                printf("Formatted %s\n", path);
                changed++;
            }
        }
        free(buf);
        free(formatted);
    }
    if (files == 0) {
        fprintf(stderr, "Usage: qotro fmt [--check|--stdout] <file.qo> [...]\n");
        return 1;
    }
    if (check_only && changed > 0) return 1;
    return 0;
}

static QVal qbi_fmt_code(QVM *vm, int argc, QVal *args) {
    if (argc < 1 || !Q_IS_OBJ_TYPE(args[0], QOBJ_STR))
        q_vm_raise_str(vm, "fmt_code: expected string");
    QObjStr *s = (QObjStr *)args[0].as.o;
    size_t flen = 0;
    char *formatted = q_format_source(s->data, (size_t)s->len, &flen);
    QObjStr *res = q_str_new(vm, formatted, (int)flen);
    free(formatted);
    return Q_OBJ(res);
}
