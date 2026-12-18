#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <sys/mman.h>

typedef enum {
    TOK_EOF, TOK_NL, TOK_INT, TOK_IDENT,
    TOK_IF, TOK_LOOP, TOK_FN, TOK_RET, TOK_OUT,
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH,
    TOK_EQ, TOK_EQEQ, TOK_NEQ, TOK_LT, TOK_GT,
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACE, TOK_RBRACE, TOK_COMMA
} TokenType;

typedef struct {
    TokenType type;
    const char *start;
    int len;
    int val;
} Token;

static const char *src;
static Token cur;

static void next_tok(void) {
    while (*src == ' ' || *src == '\t' || *src == '\r') src++;
    if (*src == '#') { while (*src && *src != '\n') src++; }
    if (*src == '\0') { cur.type = TOK_EOF; return; }
    if (*src == '\n') { while (*src == '\n') src++; cur.type = TOK_NL; return; }
    if (isdigit((unsigned char)*src)) {
        cur.type = TOK_INT; cur.val = 0;
        while (isdigit((unsigned char)*src)) { cur.val = cur.val * 10 + (*src - '0'); src++; }
        return;
    }
    if (isalpha((unsigned char)*src) || *src == '_') {
        cur.start = src;
        while (isalnum((unsigned char)*src) || *src == '_') src++;
        cur.len = (int)(src - cur.start);
        if (cur.len == 2 && !memcmp(cur.start, "if", 2)) cur.type = TOK_IF;
        else if (cur.len == 4 && !memcmp(cur.start, "loop", 4)) cur.type = TOK_LOOP;
        else if (cur.len == 2 && !memcmp(cur.start, "fn", 2)) cur.type = TOK_FN;
        else if (cur.len == 6 && !memcmp(cur.start, "return", 6)) cur.type = TOK_RET;
        else if (cur.len == 3 && !memcmp(cur.start, "out", 3)) cur.type = TOK_OUT;
        else cur.type = TOK_IDENT;
        return;
    }
    char c = *src++;
    if (c == '+') cur.type = TOK_PLUS;
    else if (c == '-') cur.type = TOK_MINUS;
    else if (c == '*') cur.type = TOK_STAR;
    else if (c == '/') cur.type = TOK_SLASH;
    else if (c == '(') cur.type = TOK_LPAREN;
    else if (c == ')') cur.type = TOK_RPAREN;
    else if (c == '{') cur.type = TOK_LBRACE;
    else if (c == '}') cur.type = TOK_RBRACE;
    else if (c == ',') cur.type = TOK_COMMA;
    else if (c == '<') cur.type = TOK_LT;
    else if (c == '>') cur.type = TOK_GT;
    else if (c == '=') {
        if (*src == '=') { src++; cur.type = TOK_EQEQ; } else cur.type = TOK_EQ;
    } else if (c == '!' && *src == '=') { src++; cur.type = TOK_NEQ; }
    else { fprintf(stderr, "Неизвестный символ: '%c'\n", c); exit(1); }
}

static void skip_nl(void) { while (cur.type == TOK_NL) next_tok(); }

typedef enum {
    OP_CONST, OP_LOAD, OP_STORE,
    OP_ADD, OP_SUB, OP_MUL, OP_DIV,
    OP_EQ, OP_NEQ, OP_LT, OP_GT,
    OP_JMP, OP_JZ, OP_CALL, OP_RET,
    OP_OUT, OP_HALT
} Op;

#define MAX_CODE 4096
#define MAX_LOCALS 64
#define MAX_FNS  64

static int code[MAX_CODE], clen = 0;
static char var_names[MAX_LOCALS][32]; static int vcount = 0;
typedef struct { char name[32]; int addr; int params[8]; int pcount; } Fn;
static Fn fns[MAX_FNS]; static int fcount = 0;

static int emit(int x) { code[clen] = x; return clen++; }

static int var_id(const char *s, int len) {
    if (len > 31) len = 31;
    for (int i = 0; i < vcount; i++)
        if ((int)strlen(var_names[i]) == len && !memcmp(var_names[i], s, len)) return i;
    memcpy(var_names[vcount], s, len); var_names[vcount][len] = '\0';
    return vcount++;
}

static int fn_find(const char *s, int len) {
    for (int i = 0; i < fcount; i++)
        if ((int)strlen(fns[i].name) == len && !memcmp(fns[i].name, s, len)) return i;
    return -1;
}

static void expect(TokenType t, const char *msg) {
    if (cur.type != t) { fprintf(stderr, "Ошибка синтаксиса: ожидалось %s\n", msg); exit(1); }
    next_tok();
}

static void parse_expr(void);
static void parse_block(void);

static void parse_primary(void) {
    if (cur.type == TOK_INT) { emit(OP_CONST); emit(cur.val); next_tok(); }
    else if (cur.type == TOK_MINUS) { next_tok(); emit(OP_CONST); emit(0); parse_primary(); emit(OP_SUB); }
    else if (cur.type == TOK_LPAREN) { next_tok(); parse_expr(); expect(TOK_RPAREN, "')'"); }
    else if (cur.type == TOK_IDENT) {
        const char *ns = cur.start; int nl = cur.len; next_tok();
        if (cur.type == TOK_LPAREN) {
            int fi = fn_find(ns, nl);
            if (fi < 0) { fprintf(stderr, "Неизвестная функция\n"); exit(1); }
            next_tok();
            int argc = 0;
            if (cur.type != TOK_RPAREN) {
                parse_expr(); argc++;
                while (cur.type == TOK_COMMA) { next_tok(); parse_expr(); argc++; }
            }
            expect(TOK_RPAREN, "')'");
            emit(OP_CALL); emit(fi); emit(argc);
        } else {
            emit(OP_LOAD); emit(var_id(ns, nl));
        }
    } else { fprintf(stderr, "Ожидалось выражение\n"); exit(1); }
}

static void parse_mul(void) {
    parse_primary();
    while (cur.type == TOK_STAR || cur.type == TOK_SLASH) {
        TokenType op = cur.type; next_tok(); parse_primary();
        emit(op == TOK_STAR ? OP_MUL : OP_DIV);
    }
}

static void parse_add(void) {
    parse_mul();
    while (cur.type == TOK_PLUS || cur.type == TOK_MINUS) {
        TokenType op = cur.type; next_tok(); parse_mul();
        emit(op == TOK_PLUS ? OP_ADD : OP_SUB);
    }
}

static void parse_expr(void) {
    parse_add();
    while (cur.type == TOK_EQEQ || cur.type == TOK_NEQ || cur.type == TOK_LT || cur.type == TOK_GT) {
        TokenType op = cur.type; next_tok(); parse_add();
        if (op == TOK_EQEQ) emit(OP_EQ);
        else if (op == TOK_NEQ) emit(OP_NEQ);
        else if (op == TOK_LT) emit(OP_LT);
        else emit(OP_GT);
    }
}

static void parse_stmt(void) {
    skip_nl();
    if (cur.type == TOK_EOF || cur.type == TOK_RBRACE) return;
    if (cur.type == TOK_OUT) {
        next_tok(); parse_expr(); emit(OP_OUT);
    } else if (cur.type == TOK_RET) {
        next_tok(); parse_expr(); emit(OP_RET);
    } else if (cur.type == TOK_IF) {
        next_tok(); parse_expr();
        emit(OP_JZ); int jmp_pos = emit(0);
        parse_block();
        code[jmp_pos] = clen;
    } else if (cur.type == TOK_LOOP) {
        next_tok(); int start = clen;
        parse_expr();
        emit(OP_JZ); int exit_pos = emit(0);
        parse_block();
        emit(OP_JMP); emit(start);
        code[exit_pos] = clen;
    } else if (cur.type == TOK_FN) {
        next_tok();
        if (cur.type != TOK_IDENT) { fprintf(stderr, "Ожидалось имя функции\n"); exit(1); }
        emit(OP_JMP); int skip_pos = emit(0);
        Fn *f = &fns[fcount++];
        int len = cur.len > 31 ? 31 : cur.len;
        memcpy(f->name, cur.start, len); f->name[len] = '\0';
        f->addr = clen; f->pcount = 0;
        next_tok(); expect(TOK_LPAREN, "'('");
        if (cur.type != TOK_RPAREN) {
            f->params[f->pcount++] = var_id(cur.start, cur.len); next_tok();
            while (cur.type == TOK_COMMA) {
                next_tok(); f->params[f->pcount++] = var_id(cur.start, cur.len); next_tok();
            }
        }
        expect(TOK_RPAREN, "')'");
        parse_block();
        emit(OP_CONST); emit(0); emit(OP_RET);
        code[skip_pos] = clen;
    } else if (cur.type == TOK_IDENT) {
        const char *ns = cur.start; int nl = cur.len; next_tok();
        if (cur.type == TOK_EQ) {
            next_tok(); parse_expr();
            emit(OP_STORE); emit(var_id(ns, nl));
        } else if (cur.type == TOK_LPAREN) {
            int fi = fn_find(ns, nl);
            if (fi < 0) { fprintf(stderr, "Неизвестная функция\n"); exit(1); }
            next_tok(); int argc = 0;
            if (cur.type != TOK_RPAREN) {
                parse_expr(); argc++;
                while (cur.type == TOK_COMMA) { next_tok(); parse_expr(); argc++; }
            }
            expect(TOK_RPAREN, "')'");
            emit(OP_CALL); emit(fi); emit(argc);
        } else { fprintf(stderr, "Ожидалось '=' или '('\n"); exit(1); }
    }
    if (cur.type == TOK_NL) next_tok();
}

static void parse_block(void) {
    skip_nl(); expect(TOK_LBRACE, "'{'");
    while (cur.type != TOK_RBRACE && cur.type != TOK_EOF) parse_stmt();
    expect(TOK_RBRACE, "'}'");
}

/* ===== КЛАССИЧЕСКАЯ ВИРТУАЛЬНАЯ МАШИНА ===== */

static void run_vm(void) {
    static const void *dispatch[] = {
        &&L_CONST, &&L_LOAD, &&L_STORE,
        &&L_ADD, &&L_SUB, &&L_MUL, &&L_DIV,
        &&L_EQ, &&L_NEQ, &&L_LT, &&L_GT,
        &&L_JMP, &&L_JZ, &&L_CALL, &&L_RET,
        &&L_OUT, &&L_HALT
    };
    int stack[4096], sp = 0;
    int locals[1024 * MAX_LOCALS];
    int *bp = locals;
    int ret_ip[1024], csp = 0;
    int *ip = code;

    #define DISPATCH() goto *dispatch[*ip++]
    DISPATCH();

    L_CONST: stack[sp++] = *ip++; DISPATCH();
    L_LOAD:  stack[sp++] = bp[*ip++]; DISPATCH();
    L_STORE: bp[*ip++] = stack[--sp]; DISPATCH();
    L_ADD:   { int b = stack[--sp]; stack[sp - 1] += b; DISPATCH(); }
    L_SUB:   { int b = stack[--sp]; stack[sp - 1] -= b; DISPATCH(); }
    L_MUL:   { int b = stack[--sp]; stack[sp - 1] *= b; DISPATCH(); }
    L_DIV:   { int b = stack[--sp]; stack[sp - 1] = b ? stack[sp - 1] / b : 0; DISPATCH(); }
    L_EQ:    { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] == b); DISPATCH(); }
    L_NEQ:   { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] != b); DISPATCH(); }
    L_LT:    { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] < b); DISPATCH(); }
    L_GT:    { int b = stack[--sp]; stack[sp - 1] = (stack[sp - 1] > b); DISPATCH(); }
    L_JMP:   ip = code + *ip; DISPATCH();
    L_JZ:    { int addr = *ip++; if (!stack[--sp]) ip = code + addr; DISPATCH(); }
    L_CALL: {
        int fi = *ip++, argc = *ip++;
        Fn *f = &fns[fi];
        ret_ip[csp++] = (int)(ip - code);
        bp += MAX_LOCALS;
        for (int i = argc - 1; i >= 0; i--) bp[f->params[i]] = stack[--sp];
        ip = code + f->addr;
        DISPATCH();
    }
    L_RET: {
        bp -= MAX_LOCALS;
        ip = code + ret_ip[--csp];
        DISPATCH();
    }
    L_OUT:   printf("%d\n", stack[--sp]); DISPATCH();
    L_HALT:  return;
}

/* ===== НАТИВНЫЙ ARM64 JIT-КОМПИЛЯТОР ===== */

static void jit_print(int x) { printf("%d\n", x); }

#if defined(__aarch64__)
#define REG_LOCALS 7 /* w22..w28 */

static uint32_t jbuf[65536];
static int jlen = 0;
static int bc_to_jit[MAX_CODE + 1];
static uint8_t is_target[MAX_CODE + 1];

static void je(uint32_t insn) { jbuf[jlen++] = insn; }

static void emit_stp_x_pre(int t1, int t2, int rn, int imm) {
    je(0xA9800000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_stp_x(int t1, int t2, int rn, int imm) {
    je(0xA9000000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_ldp_x(int t1, int t2, int rn, int imm) {
    je(0xA9400000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void emit_ldp_x_post(int t1, int t2, int rn, int imm) {
    je(0xA8C00000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}

static void emit_mov_w(int rd, uint32_t val) {
    je(0x52800000u | ((val & 0xFFFFu) << 5) | (uint32_t)rd); /* movz wRd, #lo16 */
    if (val >> 16)
        je(0x72A00000u | (((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd); /* movk wRd, #hi16, lsl #16 */
}

static void emit_mov_wr(int rd, int rm) {
    if (rd != rm) je(0x2A0003E0u | ((uint32_t)rm << 16) | (uint32_t)rd); /* mov wRd, wRm */
}

static void emit_push_w(int rt) {
    je(0xB9000280u | (uint32_t)rt); /* str wRt, [x20] */
    je(0x91001294u);                /* add x20, x20, #4 */
}

static void emit_pop_w(int rt) {
    je(0xD1001294u);                /* sub x20, x20, #4 */
    je(0xB9400280u | (uint32_t)rt); /* ldr wRt, [x20] */
}

static int load_local_to(int slot, int tmp_reg) {
    if (slot < REG_LOCALS) return 22 + slot;
    je(0xB9400260u | ((uint32_t)slot << 10) | (uint32_t)tmp_reg);
    return tmp_reg;
}


static void emit_add_x_imm(int rd, int rn, int imm12) {
    je(0x91000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static void emit_sub_x_imm(int rd, int rn, int imm12) {
    je(0xD1000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

enum { PATCH_B = 0, PATCH_BL = 1, PATCH_BC = 2 };
typedef struct { int jpos; int target_bc; int kind; int cond; } Patch;
static Patch patches[2048];
static int pcount = 0;

static void mark_targets(void) {
    memset(is_target, 0, sizeof(is_target));
    for (int f = 0; f < fcount; f++) is_target[fns[f].addr] = 1;
    for (int i = 0; i < clen; ) {
        int op = code[i++];
        if (op == OP_CONST || op == OP_LOAD || op == OP_STORE) i++;
        else if (op == OP_JMP || op == OP_JZ) { is_target[code[i++]] = 1; }
        else if (op == OP_CALL) i += 2;
    }
}

static int can_fuse(int from, int to) {
    for (int k = from + 1; k < to; k++) if (is_target[k]) return 0;
    return 1;
}

static void run_jit(void) {
    jlen = 0; pcount = 0;
    mark_targets();

    /* Пролог: сохраняем x19..x28 и x30 (96 байт, выравнивание 16) */
    emit_stp_x_pre(19, 20, 31, -96);
    emit_stp_x(21, 22, 31, 16);
    emit_stp_x(23, 24, 31, 32);
    emit_stp_x(25, 26, 31, 48);
    emit_stp_x(27, 28, 31, 64);
    emit_stp_x(30, 31, 31, 80);

    /* x0 = locals, x1 = stack, x2 = jit_print */
    je(0xAA0003F3u); /* mov x19, x0 */
    je(0xAA0103F4u); /* mov x20, x1 */
    je(0xAA0203F5u); /* mov x21, x2 */
    for (int r = 0; r < REG_LOCALS; r++) emit_mov_w(22 + r, 0);

    for (int i = 0; i < clen; ) {
        bc_to_jit[i] = jlen;

        /* Паттерн 1: OP_CONST c; OP_STORE dst */
        if (i + 3 < clen && code[i] == OP_CONST && code[i + 2] == OP_STORE && can_fuse(i, i + 4)) {
            uint32_t c = (uint32_t)code[i + 1];
            int dst = code[i + 3];
            if (dst < REG_LOCALS) emit_mov_w(22 + dst, c);
            else { emit_mov_w(0, c); je(0xB9000260u | ((uint32_t)dst << 10)); }
            i += 4;
            continue;
        }

        /* Паттерн 2: OP_LOAD a; OP_LOAD b; OP_ADD/SUB/MUL; OP_STORE dst */
        if (i + 6 < clen && code[i] == OP_LOAD && code[i + 2] == OP_LOAD &&
            (code[i + 4] == OP_ADD || code[i + 4] == OP_SUB || code[i + 4] == OP_MUL) &&
            code[i + 5] == OP_STORE && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            int rb = load_local_to(code[i + 3], 1);
            int dst = code[i + 6];
            int rd = (dst < REG_LOCALS) ? (22 + dst) : 0;
            int alu = code[i + 4];
            if (alu == OP_ADD) je(0x0B000000u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            else if (alu == OP_SUB) je(0x4B000000u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            else je(0x1B007C00u | ((uint32_t)rb << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            if (dst >= REG_LOCALS) je(0xB9000260u | ((uint32_t)dst << 10) | (uint32_t)rd);
            i += 7;
            continue;
        }

        /* Паттерн 3: OP_LOAD a; OP_CONST c; OP_ADD/SUB; OP_STORE dst */
        if (i + 6 < clen && code[i] == OP_LOAD && code[i + 2] == OP_CONST &&
            (code[i + 4] == OP_ADD || code[i + 4] == OP_SUB) &&
            code[i + 5] == OP_STORE && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            int c = code[i + 3];
            int alu = code[i + 4];
            int dst = code[i + 6];
            int rd = (dst < REG_LOCALS) ? (22 + dst) : 0;
            if (c >= 0 && c <= 4095) {
                uint32_t base = (alu == OP_ADD) ? 0x11000000u : 0x51000000u;
                je(base | (((uint32_t)c & 0xFFFu) << 10) | ((uint32_t)ra << 5) | (uint32_t)rd);
            } else {
                emit_mov_w(1, (uint32_t)c);
                uint32_t base = (alu == OP_ADD) ? 0x0B000000u : 0x4B000000u;
                je(base | (1u << 16) | ((uint32_t)ra << 5) | (uint32_t)rd);
            }
            if (dst >= REG_LOCALS) je(0xB9000260u | ((uint32_t)dst << 10) | (uint32_t)rd);
            i += 7;
            continue;
        }

        /* Паттерн 4: OP_LOAD a; (OP_CONST c | OP_LOAD b); OP_EQ/NEQ/LT/GT; OP_JZ target */
        if (i + 6 < clen && code[i] == OP_LOAD &&
            (code[i + 2] == OP_CONST || code[i + 2] == OP_LOAD) &&
            (code[i + 4] == OP_EQ || code[i + 4] == OP_NEQ || code[i + 4] == OP_LT || code[i + 4] == OP_GT) &&
            code[i + 5] == OP_JZ && can_fuse(i, i + 7)) {
            int ra = load_local_to(code[i + 1], 0);
            if (code[i + 2] == OP_CONST) {
                int c = code[i + 3];
                if (c >= 0 && c <= 4095) {
                    je(0x7100001Fu | (((uint32_t)c & 0xFFFu) << 10) | ((uint32_t)ra << 5));
                } else {
                    emit_mov_w(1, (uint32_t)c);
                    je(0x6B00001Fu | (1u << 16) | ((uint32_t)ra << 5));
                }
            } else {
                int rb = load_local_to(code[i + 3], 1);
                je(0x6B00001Fu | ((uint32_t)rb << 16) | ((uint32_t)ra << 5));
            }
            int cmp = code[i + 4];
            /* Инвертированное условие для JZ: EQ->NE(1), NEQ->EQ(0), LT->GE(10), GT->LE(13) */
            int cond = (cmp == OP_EQ) ? 1 : (cmp == OP_NEQ) ? 0 : (cmp == OP_LT) ? 10 : 13;
            patches[pcount++] = (Patch){ jlen, code[i + 6], PATCH_BC, cond };
            je(0x54000000u);
            i += 7;
            continue;
        }

        int op = code[i++];
        switch (op) {
            case OP_CONST:
                emit_mov_w(0, (uint32_t)code[i++]);
                emit_push_w(0);
                break;
            case OP_LOAD: {
                int slot = code[i++];
                int r = load_local_to(slot, 0);
                emit_push_w(r);
                break;
            }
            case OP_STORE: {
                int slot = code[i++];
                if (slot < REG_LOCALS) emit_pop_w(22 + slot);
                else { emit_pop_w(0); je(0xB9000260u | ((uint32_t)slot << 10)); }
                break;
            }
            case OP_ADD:
                emit_pop_w(1); emit_pop_w(0);
                je(0x0B010000u); /* add w0, w0, w1 */
                emit_push_w(0);
                break;
            case OP_SUB:
                emit_pop_w(1); emit_pop_w(0);
                je(0x4B010000u); /* sub w0, w0, w1 */
                emit_push_w(0);
                break;
            case OP_MUL:
                emit_pop_w(1); emit_pop_w(0);
                je(0x1B017C00u); /* mul w0, w0, w1 */
                emit_push_w(0);
                break;
            case OP_DIV:
                emit_pop_w(1); emit_pop_w(0);
                je(0x1AC10C00u); /* sdiv w0, w0, w1 */
                emit_push_w(0);
                break;
            case OP_EQ:
                emit_pop_w(1); emit_pop_w(0);
                je(0x6B01001Fu); je(0x1A9F17E0u); /* cmp + cset eq */
                emit_push_w(0);
                break;
            case OP_NEQ:
                emit_pop_w(1); emit_pop_w(0);
                je(0x6B01001Fu); je(0x1A9F07E0u); /* cmp + cset ne */
                emit_push_w(0);
                break;
            case OP_LT:
                emit_pop_w(1); emit_pop_w(0);
                je(0x6B01001Fu); je(0x1A9FA7E0u); /* cmp + cset lt */
                emit_push_w(0);
                break;
            case OP_GT:
                emit_pop_w(1); emit_pop_w(0);
                je(0x6B01001Fu); je(0x1A9FD7E0u); /* cmp + cset gt */
                emit_push_w(0);
                break;
            case OP_JMP:
                patches[pcount++] = (Patch){ jlen, code[i++], PATCH_B, 0 };
                je(0x14000000u);
                break;
            case OP_JZ:
                emit_pop_w(0);
                je(0x7100001Fu); /* cmp w0, #0 */
                patches[pcount++] = (Patch){ jlen, code[i++], PATCH_BC, 0 };
                je(0x54000000u);
                break;
            case OP_CALL: {
                int fi = code[i++], argc = code[i++];
                Fn *f = &fns[fi];
                /* Сбрасываем регистровые локальные переменные вызывающего в кадр */
                for (int r = 0; r < REG_LOCALS; r++)
                    je(0xB9000260u | ((uint32_t)r << 10) | (uint32_t)(22 + r));
                emit_add_x_imm(19, 19, MAX_LOCALS * 4);
                /* Раскладываем аргументы со стека в параметры функции */
                for (int k = argc - 1; k >= 0; k--) {
                    int slot = f->params[k];
                    if (slot < REG_LOCALS) emit_pop_w(22 + slot);
                    else { emit_pop_w(0); je(0xB9000260u | ((uint32_t)slot << 10)); }
                }
                emit_stp_x_pre(30, 31, 31, -16);
                patches[pcount++] = (Patch){ jlen, f->addr, PATCH_BL, 0 };
                je(0x94000000u); /* bl <patched> */
                emit_ldp_x_post(30, 31, 31, 16);
                emit_sub_x_imm(19, 19, MAX_LOCALS * 4);
                /* Восстанавливаем регистровые локальные переменные вызывающего */
                for (int r = 0; r < REG_LOCALS; r++)
                    je(0xB9400260u | ((uint32_t)r << 10) | (uint32_t)(22 + r));
                break;
            }
            case OP_RET:
                je(0xD65F03C0u); /* ret */
                break;
            case OP_OUT:
                emit_pop_w(0);
                je(0xD63F02A0u); /* blr x21 */
                break;
            case OP_HALT:
                goto done_emit;
            default:
                fprintf(stderr, "JIT пока не поддерживает инструкцию %d — запускаю в VM\n", op);
                run_vm();
                return;
        }
    }

done_emit:
    bc_to_jit[clen] = jlen;
    /* Эпилог */
    emit_ldp_x(30, 31, 31, 80);
    emit_ldp_x(27, 28, 31, 64);
    emit_ldp_x(25, 26, 31, 48);
    emit_ldp_x(23, 24, 31, 32);
    emit_ldp_x(21, 22, 31, 16);
    emit_ldp_x_post(19, 20, 31, 96);
    je(0xD65F03C0u); /* ret */

    /* Патчим переходы и вызовы */
    for (int k = 0; k < pcount; k++) {
        int off = bc_to_jit[patches[k].target_bc] - patches[k].jpos;
        if (patches[k].kind == PATCH_B)
            jbuf[patches[k].jpos] = 0x14000000u | ((uint32_t)off & 0x03FFFFFFu);
        else if (patches[k].kind == PATCH_BL)
            jbuf[patches[k].jpos] = 0x94000000u | ((uint32_t)off & 0x03FFFFFFu);
        else
            jbuf[patches[k].jpos] = 0x54000000u | (((uint32_t)off & 0x7FFFFu) << 5) | (uint32_t)patches[k].cond;
    }

    size_t sz = (size_t)jlen * 4;
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap"); exit(1); }
    memcpy(mem, jbuf, sz);
    __builtin___clear_cache((char *)mem, (char *)mem + sz);

    int *locals = calloc(1024 * MAX_LOCALS, sizeof(int));
    int *stack = malloc(4096 * sizeof(int));
    typedef void (*JitFn)(int *, int *, void (*)(int));
    ((JitFn)mem)(locals, stack, jit_print);
    free(locals);
    free(stack);
    munmap(mem, sz);
}
#else
static void run_jit(void) {
    fprintf(stderr, "ARM64 JIT доступен только на aarch64 — запускаю VM\n");
    run_vm();
}
#endif

int main(int argc, char **argv) {
    int use_jit = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--jit")) use_jit = 1;
        else path = argv[i];
    }
    if (!path) { printf("Использование: %s [--jit] <файл.qo>\n", argv[0]); return 1; }
    FILE *f = fopen(path, "rb");
    if (!f) { perror("Файл не найден"); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    fread(buf, 1, (size_t)sz, f); buf[sz] = '\0'; fclose(f);
    src = buf; next_tok();
    while (cur.type != TOK_EOF) parse_stmt();
    emit(OP_HALT);
    if (use_jit) run_jit();
    else run_vm();
    free(buf);
    return 0;
}
