/* ===== LEXER (Q'otro v1.0) ===== */

typedef enum {
    QTOK_EOF = 0,
    QTOK_NL,
    QTOK_INT,
    QTOK_FLOAT,
    QTOK_STR,
    QTOK_STR_PART,    /* "abc${  (more parts follow) */
    QTOK_STR_END,     /* }def"   (closes interpolation) */
    QTOK_IDENT,

    /* Keywords */
    QTOK_FORM, QTOK_GUARD, QTOK_TRAP, QTOK_FAULT,
    QTOK_LINK, QTOK_STOP, QTOK_SKIP,
    QTOK_TRUE, QTOK_FALSE, QTOK_NIL,

    /* Alien Portal & Attributed I/O & Operators */
    QTOK_QFN,         /* q' */
    QTOK_EMIT,        /* ~>> */
    QTOK_RECV,        /* <<~ */
    QTOK_CONST_EQ,    /* ::= */
    QTOK_DECL,        /* := */
    QTOK_COLONCOLON,  /* :: */
    QTOK_FAT_ARROW,   /* => */
    QTOK_MES,         /* ~> */
    QTOK_PIPE,        /* |> */
    QTOK_RPIPE,       /* <| */
    QTOK_COMPOSE,     /* >> */
    QTOK_LARROW,      /* <- */
    QTOK_MATCH,       /* ?? */
    QTOK_ELIF,        /* ?! */
    QTOK_DOTDOTEQ,    /* ..= */
    QTOK_DOTDOT,      /* .. */

    QTOK_AND, QTOK_OR, QTOK_EQEQ, QTOK_NEQ, QTOK_LE, QTOK_GE,
    QTOK_PLUSEQ, QTOK_MINUSEQ, QTOK_STAREQ, QTOK_SLASHEQ, QTOK_MODEQ,

    QTOK_PLUS, QTOK_MINUS, QTOK_STAR, QTOK_SLASH, QTOK_MOD,
    QTOK_EQ, QTOK_LT, QTOK_GT,
    QTOK_QMARK, QTOK_BANG, QTOK_AT, QTOK_CARET, QTOK_BAR,
    QTOK_LPAREN, QTOK_RPAREN, QTOK_LBRACE, QTOK_RBRACE,
    QTOK_LBRACKET, QTOK_RBRACKET,
    QTOK_COMMA, QTOK_COLON, QTOK_DOT, QTOK_SEMI
} QTokType;

typedef struct {
    QTokType    type;
    const char *start;
    int         len;
    int64_t     ival;
    double      fval;
    char       *sval; /* heap-owned decoded string for QTOK_STR / STR_PART / STR_END */
    int         slen;
    int         line;
    int         col;
    int         file_id;
} QToken;

typedef struct {
    QVM        *vm;
    const char *src;
    const char *p;
    int         file_id;
    int         line;
    int         col;
    int         interp_depth;
    int         interp_braces[16];
} QLexer;

static void qlex_init(QLexer *lx, QVM *vm, const char *src, int file_id) {
    memset(lx, 0, sizeof(*lx));
    lx->vm = vm;
    if ((unsigned char)src[0] == 0xEF && (unsigned char)src[1] == 0xBB && (unsigned char)src[2] == 0xBF)
        src += 3;
    if (src[0] == '#' && src[1] == '!') {
        while (*src && *src != '\n') src++;
    }
    lx->src = src;
    lx->p = src;
    lx->file_id = file_id;
    lx->line = 1;
    lx->col = 1;
}

static char qlex_adv(QLexer *lx) {
    char c = *lx->p++;
    if (c == '\n') { lx->line++; lx->col = 1; }
    else { lx->col++; }
    return c;
}

static QToken qlex_make_tok(QLexer *lx, QTokType t, const char *start, int len, int line, int col) {
    QToken tk;
    memset(&tk, 0, sizeof(tk));
    tk.type = t;
    tk.start = start;
    tk.len = len;
    tk.line = line;
    tk.col = col;
    tk.file_id = lx->file_id;
    return tk;
}

static QToken qlex_scan_string(QLexer *lx, int is_continuation, int start_line, int start_col) {
    size_t cap = 64, n = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { perror("malloc"); exit(1); }

    while (*lx->p) {
        if (*lx->p == '"') {
            qlex_adv(lx);
            buf[n] = '\0';
            QToken tk = qlex_make_tok(lx, is_continuation ? QTOK_STR_END : QTOK_STR, "", 0, start_line, start_col);
            tk.sval = buf;
            tk.slen = (int)n;
            return tk;
        }
        if (*lx->p == '$' && lx->p[1] == '{') {
            qlex_adv(lx); qlex_adv(lx);
            if (lx->interp_depth >= 16) {
                free(buf);
                q_compile_error(lx->vm, lx->file_id, lx->line, lx->col, "Syntax error: string interpolation nested too deep");
            }
            lx->interp_braces[lx->interp_depth++] = 0;
            buf[n] = '\0';
            QToken tk = qlex_make_tok(lx, QTOK_STR_PART, "", 0, start_line, start_col);
            tk.sval = buf;
            tk.slen = (int)n;
            return tk;
        }
        char ch = qlex_adv(lx);
        if (ch == '\\' && *lx->p) {
            char esc = qlex_adv(lx);
            if (esc == 'n') ch = '\n';
            else if (esc == 't') ch = '\t';
            else if (esc == 'r') ch = '\r';
            else if (esc == '"') ch = '"';
            else if (esc == '\\') ch = '\\';
            else if (esc == '$') ch = '$';
            else if (esc == '0') ch = '\0';
            else ch = esc;
        }
        if (n + 2 > cap) {
            cap *= 2;
            buf = (char *)realloc(buf, cap);
            if (!buf) { perror("realloc"); exit(1); }
        }
        buf[n++] = ch;
    }
    free(buf);
    q_compile_error(lx->vm, lx->file_id, start_line, start_col, "Syntax error: unterminated string literal");
    return qlex_make_tok(lx, QTOK_EOF, "", 0, start_line, start_col);
}

static QToken qlex_next(QLexer *lx) {
    for (;;) {
        while (*lx->p == ' ' || *lx->p == '\t' || *lx->p == '\r') qlex_adv(lx);
        /* Line comment ;; */
        if (lx->p[0] == ';' && lx->p[1] == ';') {
            while (*lx->p && *lx->p != '\n') qlex_adv(lx);
            continue;
        }
        /* Nested block comment ;* ... *; */
        if (lx->p[0] == ';' && lx->p[1] == '*') {
            int sline = lx->line, scol = lx->col;
            qlex_adv(lx); qlex_adv(lx);
            int depth = 1;
            while (*lx->p && depth > 0) {
                if (lx->p[0] == ';' && lx->p[1] == '*') { depth++; qlex_adv(lx); qlex_adv(lx); }
                else if (lx->p[0] == '*' && lx->p[1] == ';') { depth--; qlex_adv(lx); qlex_adv(lx); }
                else qlex_adv(lx);
            }
            if (depth > 0)
                q_compile_error(lx->vm, lx->file_id, sline, scol, "Syntax error: unterminated block comment ';*'");
            continue;
        }
        break;
    }

    int line = lx->line, col = lx->col;
    const char *start = lx->p;
    if (*lx->p == '\0') return qlex_make_tok(lx, QTOK_EOF, start, 0, line, col);
    if (*lx->p == '\n') {
        while (*lx->p == '\n' || *lx->p == '\r') qlex_adv(lx);
        return qlex_make_tok(lx, QTOK_NL, start, 1, line, col);
    }

    /* Handle closing brace of string interpolation */
    if (*lx->p == '}' && lx->interp_depth > 0) {
        if (lx->interp_braces[lx->interp_depth - 1] == 0) {
            qlex_adv(lx);
            lx->interp_depth--;
            return qlex_scan_string(lx, 1, line, col);
        }
        lx->interp_braces[lx->interp_depth - 1]--;
        qlex_adv(lx);
        return qlex_make_tok(lx, QTOK_RBRACE, start, 1, line, col);
    }
    if (*lx->p == '{' && lx->interp_depth > 0) {
        lx->interp_braces[lx->interp_depth - 1]++;
        qlex_adv(lx);
        return qlex_make_tok(lx, QTOK_LBRACE, start, 1, line, col);
    }

    if (*lx->p == '"') {
        qlex_adv(lx);
        return qlex_scan_string(lx, 0, line, col);
    }

    /* Alien portal prefix q' */
    if (lx->p[0] == 'q' && lx->p[1] == '\'') {
        qlex_adv(lx); qlex_adv(lx);
        return qlex_make_tok(lx, QTOK_QFN, start, 2, line, col);
    }

    /* Numbers: hex (0x...), binary (0b...), decimal & float (careful not to eat '..') */
    if (lx->p[0] == '0' && (lx->p[1] == 'x' || lx->p[1] == 'X') && isxdigit((unsigned char)lx->p[2])) {
        qlex_adv(lx); qlex_adv(lx);
        while (isxdigit((unsigned char)*lx->p) || *lx->p == '_') qlex_adv(lx);
        QToken tk = qlex_make_tok(lx, QTOK_INT, start, (int)(lx->p - start), line, col);
        uint64_t val = 0;
        for (const char *q = start + 2; q < lx->p; q++) {
            if (*q == '_') continue;
            uint64_t d = (*q >= '0' && *q <= '9') ? (uint64_t)(*q - '0') :
                         (*q >= 'a' && *q <= 'f') ? (uint64_t)(*q - 'a' + 10) : (uint64_t)(*q - 'A' + 10);
            val = (val << 4) | d;
        }
        tk.ival = (int64_t)val;
        return tk;
    }
    if (lx->p[0] == '0' && (lx->p[1] == 'b' || lx->p[1] == 'B') && (lx->p[2] == '0' || lx->p[2] == '1')) {
        qlex_adv(lx); qlex_adv(lx);
        while (*lx->p == '0' || *lx->p == '1' || *lx->p == '_') qlex_adv(lx);
        QToken tk = qlex_make_tok(lx, QTOK_INT, start, (int)(lx->p - start), line, col);
        uint64_t val = 0;
        for (const char *q = start + 2; q < lx->p; q++) {
            if (*q == '_') continue;
            val = (val << 1) | (uint64_t)(*q - '0');
        }
        tk.ival = (int64_t)val;
        return tk;
    }
    if (isdigit((unsigned char)*lx->p)) {
        while (isdigit((unsigned char)*lx->p)) qlex_adv(lx);
        int is_float = 0;
        if (lx->p[0] == '.' && isdigit((unsigned char)lx->p[1])) {
            is_float = 1;
            qlex_adv(lx);
            while (isdigit((unsigned char)*lx->p)) qlex_adv(lx);
        }
        if ((*lx->p == 'e' || *lx->p == 'E') &&
            (isdigit((unsigned char)lx->p[1]) || ((lx->p[1] == '+' || lx->p[1] == '-') && isdigit((unsigned char)lx->p[2])))) {
            is_float = 1;
            qlex_adv(lx);
            if (*lx->p == '+' || *lx->p == '-') qlex_adv(lx);
            while (isdigit((unsigned char)*lx->p)) qlex_adv(lx);
        }
        QToken tk = qlex_make_tok(lx, is_float ? QTOK_FLOAT : QTOK_INT, start, (int)(lx->p - start), line, col);
        if (is_float) tk.fval = strtod(start, NULL);
        else tk.ival = (int64_t)strtoll(start, NULL, 10);
        return tk;
    }

    /* Identifiers & keywords */
    if (isalpha((unsigned char)*lx->p) || *lx->p == '_') {
        while (isalnum((unsigned char)*lx->p) || *lx->p == '_') qlex_adv(lx);
        int len = (int)(lx->p - start);
        QTokType t = QTOK_IDENT;
        if      (len == 4 && !memcmp(start, "form", 4))  t = QTOK_FORM;
        else if (len == 5 && !memcmp(start, "guard", 5)) t = QTOK_GUARD;
        else if (len == 4 && !memcmp(start, "trap", 4))  t = QTOK_TRAP;
        else if (len == 5 && !memcmp(start, "fault", 5)) t = QTOK_FAULT;
        else if (len == 4 && !memcmp(start, "link", 4))  t = QTOK_LINK;
        else if (len == 4 && !memcmp(start, "stop", 4))  t = QTOK_STOP;
        else if (len == 4 && !memcmp(start, "skip", 4))  t = QTOK_SKIP;
        else if (len == 4 && !memcmp(start, "true", 4))  t = QTOK_TRUE;
        else if (len == 5 && !memcmp(start, "false", 5)) t = QTOK_FALSE;
        else if (len == 3 && !memcmp(start, "nil", 3))   t = QTOK_NIL;
        return qlex_make_tok(lx, t, start, len, line, col);
    }

    /* 3-char operators */
    if (lx->p[0] == '~' && lx->p[1] == '>' && lx->p[2] == '>') { qlex_adv(lx); qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_EMIT, start, 3, line, col); }
    if (lx->p[0] == '<' && lx->p[1] == '<' && lx->p[2] == '~') { qlex_adv(lx); qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_RECV, start, 3, line, col); }
    if (lx->p[0] == ':' && lx->p[1] == ':' && lx->p[2] == '=') { qlex_adv(lx); qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_CONST_EQ, start, 3, line, col); }
    if (lx->p[0] == '.' && lx->p[1] == '.' && lx->p[2] == '=') { qlex_adv(lx); qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_DOTDOTEQ, start, 3, line, col); }

    /* 2-char operators */
    char c0 = lx->p[0], c1 = lx->p[1];
    if (c0 == ':' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_DECL, start, 2, line, col); }
    if (c0 == ':' && c1 == ':') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_COLONCOLON, start, 2, line, col); }
    if (c0 == '=' && c1 == '>') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_FAT_ARROW, start, 2, line, col); }
    if (c0 == '~' && c1 == '>') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_MES, start, 2, line, col); }
    if (c0 == '|' && c1 == '>') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_PIPE, start, 2, line, col); }
    if (c0 == '<' && c1 == '|') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_RPIPE, start, 2, line, col); }
    if (c0 == '>' && c1 == '>') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_COMPOSE, start, 2, line, col); }
    if (c0 == '<' && c1 == '-') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_LARROW, start, 2, line, col); }
    if (c0 == '?' && c1 == '?') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_MATCH, start, 2, line, col); }
    if (c0 == '?' && c1 == '!') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_ELIF, start, 2, line, col); }
    if (c0 == '.' && c1 == '.') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_DOTDOT, start, 2, line, col); }
    if (c0 == '&' && c1 == '&') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_AND, start, 2, line, col); }
    if (c0 == '|' && c1 == '|') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_OR, start, 2, line, col); }
    if (c0 == '=' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_EQEQ, start, 2, line, col); }
    if (c0 == '!' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_NEQ, start, 2, line, col); }
    if (c0 == '<' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_LE, start, 2, line, col); }
    if (c0 == '>' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_GE, start, 2, line, col); }
    if (c0 == '+' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_PLUSEQ, start, 2, line, col); }
    if (c0 == '-' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_MINUSEQ, start, 2, line, col); }
    if (c0 == '*' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_STAREQ, start, 2, line, col); }
    if (c0 == '/' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_SLASHEQ, start, 2, line, col); }
    if (c0 == '%' && c1 == '=') { qlex_adv(lx); qlex_adv(lx); return qlex_make_tok(lx, QTOK_MODEQ, start, 2, line, col); }

    /* Single-char tokens */
    qlex_adv(lx);
    switch (c0) {
        case '+': return qlex_make_tok(lx, QTOK_PLUS, start, 1, line, col);
        case '-': return qlex_make_tok(lx, QTOK_MINUS, start, 1, line, col);
        case '*': return qlex_make_tok(lx, QTOK_STAR, start, 1, line, col);
        case '/': return qlex_make_tok(lx, QTOK_SLASH, start, 1, line, col);
        case '%': return qlex_make_tok(lx, QTOK_MOD, start, 1, line, col);
        case '=': return qlex_make_tok(lx, QTOK_EQ, start, 1, line, col);
        case '<': return qlex_make_tok(lx, QTOK_LT, start, 1, line, col);
        case '>': return qlex_make_tok(lx, QTOK_GT, start, 1, line, col);
        case '?': return qlex_make_tok(lx, QTOK_QMARK, start, 1, line, col);
        case '!': return qlex_make_tok(lx, QTOK_BANG, start, 1, line, col);
        case '@': return qlex_make_tok(lx, QTOK_AT, start, 1, line, col);
        case '^': return qlex_make_tok(lx, QTOK_CARET, start, 1, line, col);
        case '|': return qlex_make_tok(lx, QTOK_BAR, start, 1, line, col);
        case '(': return qlex_make_tok(lx, QTOK_LPAREN, start, 1, line, col);
        case ')': return qlex_make_tok(lx, QTOK_RPAREN, start, 1, line, col);
        case '{': return qlex_make_tok(lx, QTOK_LBRACE, start, 1, line, col);
        case '}': return qlex_make_tok(lx, QTOK_RBRACE, start, 1, line, col);
        case '[': return qlex_make_tok(lx, QTOK_LBRACKET, start, 1, line, col);
        case ']': return qlex_make_tok(lx, QTOK_RBRACKET, start, 1, line, col);
        case ',': return qlex_make_tok(lx, QTOK_COMMA, start, 1, line, col);
        case ':': return qlex_make_tok(lx, QTOK_COLON, start, 1, line, col);
        case '.': return qlex_make_tok(lx, QTOK_DOT, start, 1, line, col);
        case ';': return qlex_make_tok(lx, QTOK_SEMI, start, 1, line, col);
        default:
            if ((unsigned char)c0 >= 0x80) {
                int ulen = 1;
                while (((unsigned char)start[ulen] & 0xC0) == 0x80) ulen++;
                q_compile_error(lx->vm, lx->file_id, line, col, "Unknown character '%.*s'", ulen, start);
            } else {
                q_compile_error(lx->vm, lx->file_id, line, col, "Unknown character '%c'", c0);
            }
    }
    return qlex_make_tok(lx, QTOK_EOF, start, 0, line, col);
}
