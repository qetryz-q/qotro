/* ===== NATIVE ARM64 JIT COMPILER (Q'otro v1.0) =====
 *
 * Register ABI inside JIT frame:
 *   x19 = QVal *locals       (frame base on vm->stack)
 *   x20 = QVal *sp           (VM value stack top, synced to vm->sp around C calls)
 *   x21 = QVM  *vm
 *   x22 = QVal *consts       (proto->consts)
 *   x23 = QObjClosure *cl
 *   x24 = int   frame_id
 *   x25 = QJitRT *rt         (&vm->rt)
 *
 * Native 64-bit QVal fast-paths:
 *   - QVAL_INT == 0 so `(tagA | tagB) == 0` checks both ints in 2 instructions!
 *   - Peephole fusion for tight loops (`i += 1`, `s += i`, `i < limit`)
 *   - Native `guard / trap / fault` unwinding via rt->push_try / rt->pop_try / rt->jit_unwind
 *   - Zero VM fallback needed!
 */

#if defined(__aarch64__)

#define QJIT_MAX_BUF 131072
#define QJIT_MAX_PATCH 8192

typedef struct {
    int jpos;
    int target_bc;
    int kind; /* 0 = B, 1 = B.cond, 2 = ADR_PATCH (load code ptr via literal/mov) */
    int cond;
} QJitPatch;

static uint32_t  qj_buf[QJIT_MAX_BUF];
static int       qj_len = 0;
static int      *qj_bc2j = NULL;
static uint8_t  *qj_istgt = NULL;
static QJitPatch qj_patches[QJIT_MAX_PATCH];
static int       qj_pcount = 0;
static int       qj_throw_jpos = 0;
static int       qj_epilogue_jpos = 0;

/* Store patch entries for TRY handler target addresses (resolved after mmap) */
typedef struct {
    int mov_jpos;   /* 4 MOVZ/MOVK insns starting here */
    int target_bc;
} QJitAddrFix;
static QJitAddrFix qj_afixes[256];
static int qj_acount = 0;

static void qje(uint32_t insn) {
    if (qj_len < QJIT_MAX_BUF) qj_buf[qj_len++] = insn;
}

static void qj_stp_pre(int t1, int t2, int rn, int imm) {
    qje(0xA9800000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void qj_stp(int t1, int t2, int rn, int imm) {
    qje(0xA9000000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void qj_ldp(int t1, int t2, int rn, int imm) {
    qje(0xA9400000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void qj_ldp_post(int t1, int t2, int rn, int imm) {
    qje(0xA8C00000u | (((uint32_t)(imm / 8) & 0x7Fu) << 15) | ((uint32_t)t2 << 10) | ((uint32_t)rn << 5) | (uint32_t)t1);
}
static void qj_mov_imm64(int rd, uint64_t val) {
    qje(0xD2800000u | ((uint32_t)(val & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 16) & 0xFFFFu) qje(0xF2A00000u | ((uint32_t)((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 32) & 0xFFFFu) qje(0xF2C00000u | ((uint32_t)((val >> 32) & 0xFFFFu) << 5) | (uint32_t)rd);
    if ((val >> 48) & 0xFFFFu) qje(0xF2E00000u | ((uint32_t)((val >> 48) & 0xFFFFu) << 5) | (uint32_t)rd);
}
static void qj_mov_imm64_fixed4(int rd, uint64_t val) {
    qje(0xD2800000u | ((uint32_t)(val & 0xFFFFu) << 5) | (uint32_t)rd);
    qje(0xF2A00000u | ((uint32_t)((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd);
    qje(0xF2C00000u | ((uint32_t)((val >> 32) & 0xFFFFu) << 5) | (uint32_t)rd);
    qje(0xF2E00000u | ((uint32_t)((val >> 48) & 0xFFFFu) << 5) | (uint32_t)rd);
}
static void qj_patch_mov64_fixed4(uint32_t *base, int pos, uint64_t val, int rd) {
    base[pos + 0] = 0xD2800000u | ((uint32_t)(val & 0xFFFFu) << 5) | (uint32_t)rd;
    base[pos + 1] = 0xF2A00000u | ((uint32_t)((val >> 16) & 0xFFFFu) << 5) | (uint32_t)rd;
    base[pos + 2] = 0xF2C00000u | ((uint32_t)((val >> 32) & 0xFFFFu) << 5) | (uint32_t)rd;
    base[pos + 3] = 0xF2E00000u | ((uint32_t)((val >> 48) & 0xFFFFu) << 5) | (uint32_t)rd;
}
static void qj_mov_reg(int rd, int rn) {
    qje(0xAA0003E0u | ((uint32_t)rn << 16) | (uint32_t)rd);
}
static void qj_mov_w_imm(int rd, int32_t imm) {
    uint32_t u = (uint32_t)imm;
    qje(0x52800000u | ((u & 0xFFFFu) << 5) | (uint32_t)rd);
    if (u >> 16) qje(0x72A00000u | (((u >> 16) & 0xFFFFu) << 5) | (uint32_t)rd);
}
static void qj_ldr_x(int rt, int rn, int byte_off) {
    qje(0xF9400000u | (((uint32_t)(byte_off / 8) & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt);
}
static void qj_str_x(int rt, int rn, int byte_off) {
    qje(0xF9000000u | (((uint32_t)(byte_off / 8) & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt);
}
static void qj_ldr_w(int rt, int rn, int byte_off) {
    qje(0xB9400000u | (((uint32_t)(byte_off / 4) & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rt);
}
static void qj_add_x_imm(int rd, int rn, int imm12) {
    qje(0x91000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}
static void qj_sub_x_imm(int rd, int rn, int imm12) {
    qje(0xD1000000u | (((uint32_t)imm12 & 0xFFFu) << 10) | ((uint32_t)rn << 5) | (uint32_t)rd);
}

/* Load QVal (tag->t1, val->t2) from base + slot*16 safely for ANY slot index */
static void qj_load_qval(int base_reg, int slot, int t1, int t2) {
    int byte_off = slot * 16;
    if (byte_off >= 0 && byte_off <= 504) {
        qj_ldp(t1, t2, base_reg, byte_off);
    } else {
        qj_mov_imm64(15, (uint64_t)byte_off);
        qje(0x8B0F0000u | ((uint32_t)base_reg << 5) | 15u);
        qj_ldp(t1, t2, 15, 0);
    }
}

static void qj_store_qval(int base_reg, int slot, int t1, int t2) {
    int byte_off = slot * 16;
    if (byte_off >= 0 && byte_off <= 504) {
        qj_stp(t1, t2, base_reg, byte_off);
    } else {
        qj_mov_imm64(15, (uint64_t)byte_off);
        qje(0x8B0F0000u | ((uint32_t)base_reg << 5) | 15u);
        qj_stp(t1, t2, 15, 0);
    }
}

static void qj_push_pair(int t1, int t2) {
    qj_stp(t1, t2, 20, 0);
    qj_add_x_imm(20, 20, 16);
}
static void qj_pop_pair(int t1, int t2) {
    qj_sub_x_imm(20, 20, 16);
    qj_ldp(t1, t2, 20, 0);
}

static void qj_sync_sp_to_vm(void) {
    qj_str_x(20, 21, (int)offsetof(QVM, sp));
}
static void qj_reload_sp_from_vm(void) {
    qj_ldr_x(20, 21, (int)offsetof(QVM, sp));
}

/* Call rt->field (offset in QJitRT) */
static void qj_call_rt(size_t rt_off) {
    qj_ldr_x(16, 25, (int)rt_off);
    qje(0xD63F0200u); /* blr x16 */
}

static void qj_emit_check_err(void) {
    qj_ldr_w(9, 21, (int)offsetof(QVM, has_err));
    qj_patches[qj_pcount++] = (QJitPatch){ qj_len, -1, 1, 1 /* NE */ };
    qje(0x35000009u); /* cbnz w9, throw_jpos (patched specially via kind=3) */
    qj_patches[qj_pcount - 1].kind = 3;
}

static void qj_emit_exec_op(int op, int32_t a1, int32_t a2, int32_t a3, int32_t a4) {
    qj_sync_sp_to_vm();
    qj_mov_reg(0, 21);
    qj_mov_reg(1, 23);
    qj_mov_w_imm(2, op);
    qj_mov_w_imm(3, a1);
    qj_mov_w_imm(4, a2);
    qj_mov_w_imm(5, a3);
    qj_mov_w_imm(6, a4);
    qj_call_rt(offsetof(QJitRT, exec_op));
    qj_reload_sp_from_vm();
    qj_emit_check_err();
}

static int qj_op_size(int op) {
    switch (op) {
        case QOP_CONST: case QOP_LOAD: case QOP_STORE: case QOP_STORE_KEEP:
        case QOP_GET_GLOBAL: case QOP_SET_GLOBAL: case QOP_DEF_GLOBAL: case QOP_DEF_GLOBAL_CONST:
        case QOP_GET_UPVAL: case QOP_SET_UPVAL: case QOP_GET_STATE: case QOP_SET_STATE:
        case QOP_CLOSE_UPVAL:
        case QOP_JMP: case QOP_JZ: case QOP_JNZ: case QOP_JZ_KEEP: case QOP_JNZ_KEEP:
        case QOP_CALL: case QOP_BUILD_ARR: case QOP_BUILD_TUPLE: case QOP_BUILD_MAP: case QOP_BUILD_RANGE:
        case QOP_FIELD_GET: case QOP_FIELD_SET: case QOP_GET_METHOD:
        case QOP_DEF_FORM: case QOP_ITER_INIT: case QOP_EMIT: case QOP_RECV:
        case QOP_TRY: case QOP_MATCH_CHECK_TUPLE:
            return 2;
        case QOP_CALL_METHOD: case QOP_CLOSURE: case QOP_CHECK_DEFAULT:
            return 3;
        case QOP_ITER_NEXT:
            return 5;
        default:
            return 1;
    }
}

static void qj_mark_targets(QObjProto *p) {
    memset(qj_istgt, 0, (size_t)p->code_len + 1);
    for (int i = 0; i < p->code_len; ) {
        int op = p->code[i];
        int sz = qj_op_size(op);
        if (op == QOP_JMP || op == QOP_JZ || op == QOP_JNZ ||
            op == QOP_JZ_KEEP || op == QOP_JNZ_KEEP || op == QOP_TRY) {
            int t = p->code[i + 1];
            if (t >= 0 && t <= p->code_len) qj_istgt[t] = 1;
        } else if (op == QOP_CHECK_DEFAULT) {
            int t = p->code[i + 2];
            if (t >= 0 && t <= p->code_len) qj_istgt[t] = 1;
        } else if (op == QOP_ITER_NEXT) {
            int t = p->code[i + 4];
            if (t >= 0 && t <= p->code_len) qj_istgt[t] = 1;
        }
        i += sz;
    }
}

static int qj_can_fuse(int from, int to) {
    for (int k = from + 1; k < to; k++) if (qj_istgt[k]) return 0;
    return 1;
}

/* Emit inline 64-bit QVAL_INT fast-path binary arithmetic with slow C helper fallback */
static void qj_emit_bin_arith(int op) {
    /* pop b (x11,x12), pop a (x9,x10) */
    qj_pop_pair(11, 12);
    qj_pop_pair(9, 10);
    /* orr x13, x9, x11; cbnz x13, slow */
    qje(0xAA0B012Du);
    int cbnz_slow = qj_len;
    qje(0xB500000Du);

    if (op == QOP_ADD) qje(0x8B0C014Au);       /* add x10, x10, x12 */
    else if (op == QOP_SUB) qje(0xCB0C014Au);  /* sub x10, x10, x12 */
    else if (op == QOP_MUL) qje(0x9B0C7D4Au);  /* mul x10, x10, x12 */
    else if (op == QOP_DIV) {
        /* sdiv x10, x10, x12 (Rd=10, Rn=10, Rm=12) */
        qje(0x9AC00C00u | (12u << 16) | (10u << 5) | 10u);
    } else if (op == QOP_MOD) {
        /* sdiv x13, x10, x12 */
        qje(0x9AC00C00u | (12u << 16) | (10u << 5) | 13u);
        /* msub x10, x13, x12, x10  (Rd=10, Ra=10, Rm=12, Rn=13) */
        qje(0x9B008000u | (12u << 16) | (10u << 10) | (13u << 5) | 10u);
        /* cmp x12, #0 */
        qje(0xF100019Fu);
        /* csel x10, xzr, x10, eq */
        qje(0x9A8A03EAu);
    }
    qj_mov_imm64(9, QVAL_INT);
    qj_push_pair(9, 10);
    int b_done = qj_len;
    qje(0x14000000u);

    /* slow path: rt->bin_op(vm, op, a(x2,x3), b(x4,x5)) -> (x0,x1) */
    int slow_pos = qj_len;
    qj_buf[cbnz_slow] = 0xB5000000u | (((uint32_t)(slow_pos - cbnz_slow) & 0x7FFFFu) << 5) | 13u;
    qj_mov_reg(0, 21);
    qj_mov_w_imm(1, op);
    qj_mov_reg(2, 9); qj_mov_reg(3, 10);
    qj_mov_reg(4, 11); qj_mov_reg(5, 12);
    qj_call_rt(offsetof(QJitRT, bin_op));
    qj_push_pair(0, 1);
    qj_emit_check_err();

    int done_pos = qj_len;
    qj_buf[b_done] = 0x14000000u | ((uint32_t)(done_pos - b_done) & 0x03FFFFFFu);
}

static void qj_emit_cmp(int op) {
    qj_pop_pair(11, 12);
    qj_pop_pair(9, 10);
    qje(0xAA0B012Du);
    int cbnz_slow = qj_len;
    qje(0xB500000Du);
    qje(0xEB0C015Fu); /* cmp x10, x12 */
    int cond = (op == QOP_EQ) ? 1 : (op == QOP_NEQ) ? 0 :
               (op == QOP_LT) ? 10 : (op == QOP_GT) ? 13 :
               (op == QOP_LE) ? 12 : 11;
    qje(0x9A9F07EAu | ((uint32_t)cond << 12)); /* cset x10, cond (inverted in AArch64) */
    qj_mov_imm64(9, QVAL_BOOL);
    qj_push_pair(9, 10);
    int b_done = qj_len;
    qje(0x14000000u);

    int slow_pos = qj_len;
    qj_buf[cbnz_slow] = 0xB5000000u | (((uint32_t)(slow_pos - cbnz_slow) & 0x7FFFFu) << 5) | 13u;
    qj_mov_reg(0, 21);
    qj_mov_w_imm(1, op);
    qj_mov_reg(2, 9); qj_mov_reg(3, 10);
    qj_mov_reg(4, 11); qj_mov_reg(5, 12);
    qj_call_rt(offsetof(QJitRT, bin_op));
    qj_push_pair(0, 1);
    qj_emit_check_err();

    int done_pos = qj_len;
    qj_buf[b_done] = 0x14000000u | ((uint32_t)(done_pos - b_done) & 0x03FFFFFFu);
}

/* Emit truthiness test of (x9=tag, x10=val) -> w0 (0/1) */
static void qj_emit_truthy_x9_x10(void) {
    /* Fast path: if tag==INT(0) || tag==BOOL(2) -> val != 0; if tag==NIL(3) -> 0; else rt->truthy */
    qje(0xF100013Fu); /* cmp x9, #0 */
    int beq_int = qj_len; qje(0x54000000u);
    qje(0xF100093Fu); /* cmp x9, #2 */
    int beq_bool = qj_len; qje(0x54000000u);
    qje(0xF1000D3Fu); /* cmp x9, #3 */
    int beq_nil = qj_len; qje(0x54000000u);
    /* slow call */
    qj_mov_reg(0, 9); qj_mov_reg(1, 10);
    qj_call_rt(offsetof(QJitRT, truthy));
    int b_end1 = qj_len; qje(0x14000000u);

    int int_pos = qj_len;
    qj_buf[beq_int]  = 0x54000000u | (((uint32_t)(int_pos - beq_int) & 0x7FFFFu) << 5) | 0u;
    qj_buf[beq_bool] = 0x54000000u | (((uint32_t)(int_pos - beq_bool) & 0x7FFFFu) << 5) | 0u;
    qje(0xF100015Fu); /* cmp x10, #0 */
    qje(0x1A9F07E0u); /* cset w0, ne */
    int b_end2 = qj_len; qje(0x14000000u);

    int nil_pos = qj_len;
    qj_buf[beq_nil] = 0x54000000u | (((uint32_t)(nil_pos - beq_nil) & 0x7FFFFu) << 5) | 0u;
    qje(0x52800000u); /* mov w0, #0 */

    int end_pos = qj_len;
    qj_buf[b_end1] = 0x14000000u | ((uint32_t)(end_pos - b_end1) & 0x03FFFFFFu);
    qj_buf[b_end2] = 0x14000000u | ((uint32_t)(end_pos - b_end2) & 0x03FFFFFFu);
}

static int q_jit_compile_proto(QVM *vm, QObjProto *p) {
    (void)vm;
    if (p->code_len <= 0 || p->code_len > 32768) { p->jit_failed = 1; return 0; }
    qj_bc2j = (int *)malloc((size_t)(p->code_len + 1) * sizeof(int));
    qj_istgt = (uint8_t *)malloc((size_t)(p->code_len + 1));
    qj_len = 0; qj_pcount = 0; qj_acount = 0;
    qj_mark_targets(p);

    /* Prologue: save x19..x26, x29, x30 (80 bytes) */
    qj_stp_pre(19, 20, 31, -80);
    qj_stp(21, 22, 31, 16);
    qj_stp(23, 24, 31, 32);
    qj_stp(25, 30, 31, 48);

    /* args: x0=vm, x1=cl, x2=locals, x3=frame_id */
    qj_mov_reg(21, 0);
    qj_mov_reg(23, 1);
    qj_mov_reg(19, 2);
    qj_mov_reg(24, 3);
    qj_ldr_x(20, 21, (int)offsetof(QVM, sp));
    qj_ldr_x(22, 23, (int)offsetof(QObjClosure, proto));
    qj_ldr_x(22, 22, (int)offsetof(QObjProto, consts));
    qj_add_x_imm(25, 21, (int)offsetof(QVM, rt));

    int32_t *code = p->code;
    for (int i = 0; i < p->code_len; ) {
        qj_bc2j[i] = qj_len;
        if (qj_len > QJIT_MAX_BUF - 256 || qj_pcount > QJIT_MAX_PATCH - 32) {
            free(qj_bc2j); free(qj_istgt); p->jit_failed = 1; return 0;
        }

        /* Peephole 1: LOAD a; CONST k; ADD/SUB; STORE a (64-bit QVAL_INT fast-path!) */
        if (i + 6 < p->code_len && code[i] == QOP_LOAD && code[i + 2] == QOP_CONST &&
            (code[i + 4] == QOP_ADD || code[i + 4] == QOP_SUB) &&
            code[i + 5] == QOP_STORE && qj_can_fuse(i, i + 7)) {
            int sa = code[i + 1], kc = code[i + 3], op = code[i + 4], dst = code[i + 6];
            if (p->consts[kc].tag == QVAL_INT && p->consts[kc].as.i >= 0 && p->consts[kc].as.i <= 4095) {
                int imm = (int)p->consts[kc].as.i;
                qj_load_qval(19, sa, 9, 10);
                int cbnz = qj_len; qje(0xB5000009u);
                qje(((op == QOP_ADD) ? 0x91000000u : 0xD1000000u) | ((uint32_t)imm << 10) | (10u << 5) | 10u);
                qj_store_qval(19, dst, 9, 10);
                int b_ok = qj_len; qje(0x14000000u);
                int slow = qj_len;
                qj_buf[cbnz] = 0xB5000000u | (((uint32_t)(slow - cbnz) & 0x7FFFFu) << 5) | 9u;
                qj_mov_reg(0, 21); qj_mov_w_imm(1, op);
                qj_mov_reg(2, 9); qj_mov_reg(3, 10);
                qj_load_qval(22, kc, 4, 5);
                qj_call_rt(offsetof(QJitRT, bin_op));
                qj_store_qval(19, dst, 0, 1);
                qj_emit_check_err();
                int end = qj_len;
                qj_buf[b_ok] = 0x14000000u | ((uint32_t)(end - b_ok) & 0x03FFFFFFu);
                i += 7; continue;
            }
        }

        /* Peephole 2: LOAD a; LOAD b; ADD/SUB/MUL; STORE dst */
        if (i + 6 < p->code_len && code[i] == QOP_LOAD && code[i + 2] == QOP_LOAD &&
            (code[i + 4] == QOP_ADD || code[i + 4] == QOP_SUB || code[i + 4] == QOP_MUL) &&
            code[i + 5] == QOP_STORE && qj_can_fuse(i, i + 7)) {
            int sa = code[i + 1], sb = code[i + 3], op = code[i + 4], dst = code[i + 6];
            qj_load_qval(19, sa, 9, 10);
            qj_load_qval(19, sb, 11, 12);
            qje(0xAA0B012Du);
            int cbnz = qj_len; qje(0xB500000Du);
            if (op == QOP_ADD) qje(0x8B0C014Au);
            else if (op == QOP_SUB) qje(0xCB0C014Au);
            else qje(0x9B0C7D4Au);
            qj_store_qval(19, dst, 9, 10);
            int b_ok = qj_len; qje(0x14000000u);
            int slow = qj_len;
            qj_buf[cbnz] = 0xB5000000u | (((uint32_t)(slow - cbnz) & 0x7FFFFu) << 5) | 13u;
            qj_mov_reg(0, 21); qj_mov_w_imm(1, op);
            qj_mov_reg(2, 9); qj_mov_reg(3, 10);
            qj_mov_reg(4, 11); qj_mov_reg(5, 12);
            qj_call_rt(offsetof(QJitRT, bin_op));
            qj_store_qval(19, dst, 0, 1);
            qj_emit_check_err();
            int end = qj_len;
            qj_buf[b_ok] = 0x14000000u | ((uint32_t)(end - b_ok) & 0x03FFFFFFu);
            i += 7; continue;
        }

        /* Peephole 3: LOAD a; CONST/LOAD b; LT/LE/GT/GE/EQ/NEQ; JZ target */
        if (i + 6 < p->code_len && code[i] == QOP_LOAD &&
            (code[i + 2] == QOP_CONST || code[i + 2] == QOP_LOAD) &&
            (code[i + 4] >= QOP_EQ && code[i + 4] <= QOP_GE) &&
            code[i + 5] == QOP_JZ && qj_can_fuse(i, i + 7)) {
            int sa = code[i + 1], is_c = (code[i + 2] == QOP_CONST), b_arg = code[i + 3];
            int cmp = code[i + 4], tgt = code[i + 6];
            qj_load_qval(19, sa, 9, 10);
            if (is_c) qj_load_qval(22, b_arg, 11, 12);
            else qj_load_qval(19, b_arg, 11, 12);
            qje(0xAA0B012Du);
            int cbnz = qj_len; qje(0xB500000Du);
            qje(0xEB0C015Fu); /* cmp x10, x12 */
            int inv_cond = (cmp == QOP_EQ) ? 1 : (cmp == QOP_NEQ) ? 0 :
                           (cmp == QOP_LT) ? 10 : (cmp == QOP_GT) ? 13 :
                           (cmp == QOP_LE) ? 12 : 11;
            qj_patches[qj_pcount++] = (QJitPatch){ qj_len, tgt, 1, inv_cond };
            qje(0x54000000u);
            int b_ok = qj_len; qje(0x14000000u);
            int slow = qj_len;
            qj_buf[cbnz] = 0xB5000000u | (((uint32_t)(slow - cbnz) & 0x7FFFFu) << 5) | 13u;
            qj_mov_reg(0, 21); qj_mov_w_imm(1, cmp);
            qj_mov_reg(2, 9); qj_mov_reg(3, 10);
            qj_mov_reg(4, 11); qj_mov_reg(5, 12);
            qj_call_rt(offsetof(QJitRT, bin_op));
            qj_emit_check_err();
            qj_mov_reg(9, 0); qj_mov_reg(10, 1);
            qj_emit_truthy_x9_x10();
            qje(0x7100001Fu); /* cmp w0, #0 */
            qj_patches[qj_pcount++] = (QJitPatch){ qj_len, tgt, 1, 0 /* EQ */ };
            qje(0x54000000u);
            int end = qj_len;
            qj_buf[b_ok] = 0x14000000u | ((uint32_t)(end - b_ok) & 0x03FFFFFFu);
            i += 7; continue;
        }

        int op = code[i++];
        switch (op) {
            case QOP_CONST:
                qj_load_qval(22, code[i++], 9, 10);
                qj_push_pair(9, 10);
                break;
            case QOP_NIL:
                qj_mov_imm64(9, QVAL_NIL); qj_mov_imm64(10, 0); qj_push_pair(9, 10); break;
            case QOP_TRUE:
                qj_mov_imm64(9, QVAL_BOOL); qj_mov_imm64(10, 1); qj_push_pair(9, 10); break;
            case QOP_FALSE:
                qj_mov_imm64(9, QVAL_BOOL); qj_mov_imm64(10, 0); qj_push_pair(9, 10); break;
            case QOP_LOAD:
                qj_load_qval(19, code[i++], 9, 10);
                qj_push_pair(9, 10);
                break;
            case QOP_STORE:
                qj_pop_pair(9, 10);
                qj_store_qval(19, code[i++], 9, 10);
                break;
            case QOP_STORE_KEEP:
                qj_ldp(9, 10, 20, -16);
                qj_store_qval(19, code[i++], 9, 10);
                break;
            case QOP_ADD: case QOP_SUB: case QOP_MUL: case QOP_DIV: case QOP_MOD:
                qj_emit_bin_arith(op);
                break;
            case QOP_MES: {
                qj_pop_pair(11, 12); qj_pop_pair(9, 10);
                qj_mov_reg(0, 21); qj_mov_w_imm(1, QOP_MES);
                qj_mov_reg(2, 9); qj_mov_reg(3, 10); qj_mov_reg(4, 11); qj_mov_reg(5, 12);
                qj_call_rt(offsetof(QJitRT, bin_op));
                qj_push_pair(0, 1);
                qj_emit_check_err();
                break;
            }
            case QOP_EQ: case QOP_NEQ: case QOP_LT: case QOP_GT: case QOP_LE: case QOP_GE:
                qj_emit_cmp(op);
                break;
            case QOP_NEG:
                qj_pop_pair(9, 10);
                qj_mov_reg(0, 21); qj_mov_reg(1, 9); qj_mov_reg(2, 10);
                qj_call_rt(offsetof(QJitRT, neg_op));
                qj_push_pair(0, 1);
                qj_emit_check_err();
                break;
            case QOP_NOT:
                qj_pop_pair(9, 10);
                qj_emit_truthy_x9_x10();
                qje(0x7100001Fu);
                qje(0x9A9F17EAu); /* cset x10, eq */
                qj_mov_imm64(9, QVAL_BOOL);
                qj_push_pair(9, 10);
                break;
            case QOP_JMP:
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, code[i++], 0, 0 };
                qje(0x14000000u);
                break;
            case QOP_JZ:
                qj_pop_pair(9, 10);
                qj_emit_truthy_x9_x10();
                qje(0x7100001Fu);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, code[i++], 1, 0 /* EQ */ };
                qje(0x54000000u);
                break;
            case QOP_JNZ:
                qj_pop_pair(9, 10);
                qj_emit_truthy_x9_x10();
                qje(0x7100001Fu);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, code[i++], 1, 1 /* NE */ };
                qje(0x54000000u);
                break;
            case QOP_JZ_KEEP:
                qj_ldp(9, 10, 20, -16);
                qj_emit_truthy_x9_x10();
                qje(0x7100001Fu);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, code[i++], 1, 0 /* EQ */ };
                qje(0x54000000u);
                break;
            case QOP_JNZ_KEEP:
                qj_ldp(9, 10, 20, -16);
                qj_emit_truthy_x9_x10();
                qje(0x7100001Fu);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, code[i++], 1, 1 /* NE */ };
                qje(0x54000000u);
                break;
            case QOP_DUP:
                qj_ldp(9, 10, 20, -16);
                qj_push_pair(9, 10);
                break;
            case QOP_POP:
                qj_sub_x_imm(20, 20, 16);
                break;
            case QOP_RET:
                qj_pop_pair(0, 1);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, -1, 4, 0 }; /* branch to epilogue */
                qje(0x14000000u);
                break;
            case QOP_HALT:
                qj_mov_imm64(0, QVAL_NIL);
                qj_mov_imm64(1, 0);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, -1, 4, 0 };
                qje(0x14000000u);
                break;
            case QOP_SAFEPOINT: {
                qj_ldr_x(9, 21, (int)offsetof(QVM, gc_bytes));
                qj_ldr_x(10, 21, (int)offsetof(QVM, gc_next));
                qje(0xEB0A013Fu); /* cmp x9, x10 */
                int blo_skip = qj_len;
                qje(0x54000003u); /* b.lo skip */
                qj_sync_sp_to_vm();
                qj_mov_reg(0, 21);
                qj_call_rt(offsetof(QJitRT, safepoint));
                qj_buf[blo_skip] = 0x54000000u | (((uint32_t)(qj_len - blo_skip) & 0x7FFFFu) << 5) | 3u;
                break;
            }
            case QOP_TRY: {
                int catch_bc = code[i++];
                qj_sync_sp_to_vm();
                qj_mov_reg(0, 21);
                qj_mov_reg(1, 24);
                qj_afixes[qj_acount++] = (QJitAddrFix){ qj_len, catch_bc };
                qj_mov_imm64_fixed4(2, 0);
                qj_call_rt(offsetof(QJitRT, push_try));
                break;
            }
            case QOP_ENDTRY:
                qj_mov_reg(0, 21);
                qj_call_rt(offsetof(QJitRT, pop_try));
                break;
            case QOP_THROW:
                qj_emit_exec_op(QOP_THROW, 0, 0, 0, 0);
                break;
            case QOP_CALL: {
                int32_t argc = code[i++];
                if (p->locs && i - 2 >= 0) {
                    QLoc lc = p->locs[i - 2];
                    qj_mov_reg(0, 21); qj_mov_w_imm(1, lc.line); qj_mov_w_imm(2, lc.col); qj_mov_w_imm(3, lc.file_id);
                    qj_call_rt(offsetof(QJitRT, set_loc));
                }
                qj_emit_exec_op(QOP_CALL, argc, 0, 0, 0);
                break;
            }
            case QOP_ITER_NEXT: {
                int32_t a1 = code[i++], a2 = code[i++], a3 = code[i++], end_bc = code[i++];
                qj_emit_exec_op(QOP_ITER_NEXT, a1, a2, a3, end_bc);
                qj_pop_pair(9, 10);
                qje(0xF100015Fu); /* cmp x10, #0 */
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, end_bc, 1, 0 /* EQ */ };
                qje(0x54000000u);
                break;
            }
            case QOP_CHECK_DEFAULT: {
                int32_t param = code[i++], jmp_bc = code[i++];
                qj_emit_exec_op(QOP_CHECK_DEFAULT, param, jmp_bc, 0, 0);
                qj_pop_pair(9, 10);
                qje(0xF100015Fu);
                qj_patches[qj_pcount++] = (QJitPatch){ qj_len, jmp_bc, 1, 1 /* NE */ };
                qje(0x54000000u);
                break;
            }
            case QOP_GET_GLOBAL: case QOP_SET_GLOBAL: case QOP_DEF_GLOBAL: case QOP_DEF_GLOBAL_CONST:
            case QOP_GET_UPVAL: case QOP_SET_UPVAL: case QOP_GET_STATE: case QOP_SET_STATE:
            case QOP_CLOSE_UPVAL: case QOP_BUILD_ARR: case QOP_BUILD_TUPLE: case QOP_BUILD_MAP:
            case QOP_BUILD_RANGE: case QOP_FIELD_GET: case QOP_FIELD_SET: case QOP_GET_METHOD:
            case QOP_DEF_FORM: case QOP_ITER_INIT: case QOP_EMIT: case QOP_RECV:
            case QOP_MATCH_CHECK_TUPLE:
                qj_emit_exec_op(op, code[i++], 0, 0, 0);
                break;
            case QOP_CALL_METHOD: case QOP_CLOSURE: {
                int32_t a1 = code[i++], a2 = code[i++];
                qj_emit_exec_op(op, a1, a2, 0, 0);
                break;
            }
            case QOP_COMPOSE: case QOP_INDEX_GET: case QOP_INDEX_SET:
            case QOP_SET_FORM_METHOD: case QOP_MATCH_RANGE:
                qj_emit_exec_op(op, 0, 0, 0, 0);
                break;
            default:
                free(qj_bc2j); free(qj_istgt); p->jit_failed = 1; return 0;
        }
    }
    qj_bc2j[p->code_len] = qj_len;

    /* Default fallthrough return nil */
    qj_mov_imm64(0, QVAL_NIL);
    qj_mov_imm64(1, 0);
    int b_ep = qj_len; qje(0x14000000u);

    /* Throw / unwind stub */
    qj_throw_jpos = qj_len;
    /* Reserve 2 stack slots (16 bytes) for out_catch_jit [sp], out_sp [sp+8] */
    qj_sub_x_imm(31, 31, 16);
    qj_mov_reg(0, 21);
    qj_mov_reg(1, 24);
    qj_add_x_imm(2, 31, 0);
    qj_add_x_imm(3, 31, 8);
    qj_call_rt(offsetof(QJitRT, jit_unwind));
    qj_ldr_x(9, 31, 0);  /* out_catch_jit */
    qj_ldr_x(10, 31, 8); /* out_sp */
    qj_add_x_imm(31, 31, 16);
    int cbz_uncaught = qj_len; qje(0x34000000u); /* cbz w0, uncaught */
    qj_mov_reg(20, 10);
    qj_ldr_x(11, 21, (int)offsetof(QVM, err_val) + 0);
    qj_ldr_x(12, 21, (int)offsetof(QVM, err_val) + 8);
    qj_push_pair(11, 12);
    qje(0xD61F0120u); /* br x9 */

    /* Uncaught error path: return nil cleanly */
    int uncaught_jpos = qj_len;
    qj_buf[cbz_uncaught] = 0x34000000u | (((uint32_t)(uncaught_jpos - cbz_uncaught) & 0x7FFFFu) << 5) | 0u;
    qj_mov_imm64(0, QVAL_NIL);
    qj_mov_imm64(1, 0);

    /* Epilogue */
    qj_epilogue_jpos = qj_len;
    qj_buf[b_ep] = 0x14000000u | ((uint32_t)(qj_epilogue_jpos - b_ep) & 0x03FFFFFFu);

    qj_sync_sp_to_vm();
    qj_ldp(25, 30, 31, 48);
    qj_ldp(23, 24, 31, 32);
    qj_ldp(21, 22, 31, 16);
    qj_ldp_post(19, 20, 31, 80);
    qje(0xD65F03C0u); /* ret */

    /* Patch branches */
    for (int k = 0; k < qj_pcount; k++) {
        QJitPatch pt = qj_patches[k];
        int tgt_j = (pt.kind == 3) ? qj_throw_jpos :
                    (pt.kind == 4) ? qj_epilogue_jpos : qj_bc2j[pt.target_bc];
        int off = tgt_j - pt.jpos;
        if (pt.kind == 0 || pt.kind == 4)
            qj_buf[pt.jpos] = 0x14000000u | ((uint32_t)off & 0x03FFFFFFu);
        else if (pt.kind == 1)
            qj_buf[pt.jpos] = 0x54000000u | (((uint32_t)off & 0x7FFFFu) << 5) | (uint32_t)pt.cond;
        else if (pt.kind == 3)
            qj_buf[pt.jpos] = 0x35000000u | (((uint32_t)off & 0x7FFFFu) << 5) | 9u;
    }

    size_t sz = (size_t)qj_len * 4;
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { free(qj_bc2j); free(qj_istgt); p->jit_failed = 1; return 0; }
    memcpy(mem, qj_buf, sz);

    /* Patch absolute JIT catch handler addresses for OP_TRY */
    for (int k = 0; k < qj_acount; k++) {
        uint64_t addr = (uint64_t)((uintptr_t)mem + (uintptr_t)qj_bc2j[qj_afixes[k].target_bc] * 4u);
        qj_patch_mov64_fixed4((uint32_t *)mem, qj_afixes[k].mov_jpos, addr, 2);
    }
    __builtin___clear_cache((char *)mem, (char *)mem + sz);

    p->jit_code = mem;
    p->jit_size = sz;
    free(qj_bc2j);
    free(qj_istgt);
    return 1;
}

static pthread_mutex_t q_jit_mtx = PTHREAD_MUTEX_INITIALIZER;

static int q_jit_exec_closure(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res) {
    QObjProto *p = cl->proto;
    if (!p->jit_code) {
        pthread_mutex_lock(&q_jit_mtx);
        if (!p->jit_code && !p->jit_failed) {
            q_jit_compile_proto(vm, p);
        }
        pthread_mutex_unlock(&q_jit_mtx);
        if (!p->jit_code) return 0;
    }
    typedef QVal (*QJitEntry)(QVM *, QObjClosure *, QVal *, int);
    int fid = vm->frame_count - 1;
    *out_res = ((QJitEntry)p->jit_code)(vm, cl, locals, fid);
    return 1;
}

static void q_jit_free_proto(QObjProto *p) {
    if (p->jit_code) {
        munmap(p->jit_code, p->jit_size);
        p->jit_code = NULL;
        p->jit_size = 0;
    }
}

#elif defined(__x86_64__) || defined(_M_X64)

/* ===== NATIVE x86-64 JIT COMPILER (Q'otro v1.2.0, SysV AMD64 & Win64 ABI) =====
 *
 * Register ABI inside JIT frame (callee-saved on both SysV & Win64):
 *   rbx = QVM *vm
 *   r12 = QObjClosure *cl
 *   r13 = QVal *locals
 *   r14 = QVal *sp           (synced to vm->sp around C helper calls)
 *   r15 = QVal *consts       (proto->consts)
 *   rbp = native frame pointer:
 *     [rbp - 48] = QVal *out_res
 *     [rbp - 56] = int64_t frame_id
 *     [rbp - 64] = void *unwind_catch
 *     [rbp - 72] = QVal *unwind_sp
 */

#define QX64_MAX_BUF 262144
#define QX64_MAX_PATCH 16384

typedef struct {
    int jpos;       /* byte offset of rel32 immediate to patch */
    int target_bc;  /* bytecode index, or -1 for epilogue, -2 for throw */
} QX64Patch;

typedef struct {
    int imm_jpos;   /* byte offset of 8-byte imm64 address to patch */
    int target_bc;
} QX64AddrFix;

static uint8_t     qx_buf[QX64_MAX_BUF];
static int         qx_len = 0;
static int        *qx_bc2j = NULL;
static QX64Patch   qx_patches[QX64_MAX_PATCH];
static int         qx_pcount = 0;
static QX64AddrFix qx_afixes[256];
static int         qx_acount = 0;

/* Scalar-only C helpers (100% ABI-identical across SysV & Win64) */
static void q_x64_bin_op(QVM *vm, int op) {
    QVal b = *(--vm->sp);
    QVal a = *(--vm->sp);
    QVal r = q_bin_op(vm, op, a, b);
    *vm->sp++ = r;
}

static void q_x64_neg_op(QVM *vm) {
    QVal a = *(--vm->sp);
    QVal r = q_neg_op(vm, a);
    *vm->sp++ = r;
}

static void q_x64_not_op(QVM *vm) {
    QVal a = *(--vm->sp);
    *vm->sp++ = Q_BOOL(!q_val_truthy(a));
}

static int q_x64_truthy_pop(QVM *vm) {
    QVal a = *(--vm->sp);
    return q_val_truthy(a);
}

static int q_x64_truthy_peek(QVM *vm) {
    QVal a = *(vm->sp - 1);
    return q_val_truthy(a);
}

static void q_x64_exec_bc(QVM *vm, QObjClosure *cl, int pc) {
    QObjProto *p = cl->proto;
    int32_t *code = p->code;
    int op = code[pc];
    int32_t a1 = 0, a2 = 0, a3 = 0, a4 = 0;
    if (op == QOP_CALL && p->locs) {
        QLoc lc = p->locs[pc];
        vm->cur_line = lc.line;
        vm->cur_col = lc.col;
        vm->cur_file_id = lc.file_id;
    }
    switch (op) {
        case QOP_ITER_NEXT:
            a1 = code[pc + 1]; a2 = code[pc + 2]; a3 = code[pc + 3]; a4 = code[pc + 4];
            break;
        case QOP_CHECK_DEFAULT:
        case QOP_CALL_METHOD:
        case QOP_CLOSURE:
            a1 = code[pc + 1]; a2 = code[pc + 2];
            break;
        case QOP_CALL:
        case QOP_GET_GLOBAL: case QOP_SET_GLOBAL: case QOP_DEF_GLOBAL: case QOP_DEF_GLOBAL_CONST:
        case QOP_GET_UPVAL: case QOP_SET_UPVAL: case QOP_GET_STATE: case QOP_SET_STATE:
        case QOP_CLOSE_UPVAL: case QOP_BUILD_ARR: case QOP_BUILD_TUPLE: case QOP_BUILD_MAP:
        case QOP_BUILD_RANGE: case QOP_FIELD_GET: case QOP_FIELD_SET: case QOP_GET_METHOD:
        case QOP_DEF_FORM: case QOP_ITER_INIT: case QOP_EMIT: case QOP_RECV:
        case QOP_MATCH_CHECK_TUPLE:
            a1 = code[pc + 1];
            break;
        default:
            break;
    }
    q_vm_exec_op(vm, cl, op, a1, a2, a3, a4);
}

static inline void qx_u8(uint8_t b) {
    if (qx_len < QX64_MAX_BUF) qx_buf[qx_len++] = b;
}
static inline void qx_u32(uint32_t v) {
    qx_u8((uint8_t)(v & 0xFF));
    qx_u8((uint8_t)((v >> 8) & 0xFF));
    qx_u8((uint8_t)((v >> 16) & 0xFF));
    qx_u8((uint8_t)((v >> 24) & 0xFF));
}
static inline void qx_u64(uint64_t v) {
    qx_u32((uint32_t)(v & 0xFFFFFFFFu));
    qx_u32((uint32_t)(v >> 32));
}
static inline void qx_patch32(int pos, int target) {
    int32_t rel = (int32_t)(target - (pos + 4));
    memcpy(qx_buf + pos, &rel, 4);
}

/* x86-64 register numbers */
enum {
    QX_RAX = 0, QX_RCX = 1, QX_RDX = 2, QX_RBX = 3,
    QX_RSP = 4, QX_RBP = 5, QX_RSI = 6, QX_RDI = 7,
    QX_R8  = 8, QX_R9  = 9, QX_R10 = 10, QX_R11 = 11,
    QX_R12 = 12, QX_R13 = 13, QX_R14 = 14, QX_R15 = 15
};

#ifdef _WIN32
#define QX_ARG1 QX_RCX
#define QX_ARG2 QX_RDX
#define QX_ARG3 QX_R8
#define QX_ARG4 QX_R9
#else
#define QX_ARG1 QX_RDI
#define QX_ARG2 QX_RSI
#define QX_ARG3 QX_RDX
#define QX_ARG4 QX_RCX
#endif

static void qx_rex(int w, int r, int x, int b) {
    uint8_t v = 0x40u | (w ? 8u : 0u) | ((r & 8) ? 4u : 0u) | ((x & 8) ? 2u : 0u) | ((b & 8) ? 1u : 0u);
    if (v != 0x40u) qx_u8(v);
}

static void qx_modrm_disp(int reg, int base, int32_t disp) {
    int r = reg & 7, b = base & 7;
    if (disp == 0 && b != 5) {
        qx_u8((uint8_t)((r << 3) | b));
        if (b == 4) qx_u8(0x24);
    } else if (disp >= -128 && disp <= 127) {
        qx_u8((uint8_t)(0x40 | (r << 3) | b));
        if (b == 4) qx_u8(0x24);
        qx_u8((uint8_t)(int8_t)disp);
    } else {
        qx_u8((uint8_t)(0x80 | (r << 3) | b));
        if (b == 4) qx_u8(0x24);
        qx_u32((uint32_t)disp);
    }
}

static void qx_push(int reg) {
    if (reg >= 8) qx_u8(0x41);
    qx_u8((uint8_t)(0x50 + (reg & 7)));
}
static void qx_pop(int reg) {
    if (reg >= 8) qx_u8(0x41);
    qx_u8((uint8_t)(0x58 + (reg & 7)));
}
static void qx_mov_rr(int dst, int src) {
    qx_rex(1, src, 0, dst);
    qx_u8(0x89);
    qx_u8((uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}
static void qx_mov_ri64(int dst, uint64_t imm) {
    qx_rex(1, 0, 0, dst);
    qx_u8((uint8_t)(0xB8 + (dst & 7)));
    qx_u64(imm);
}
static void qx_mov_ri32(int dst, int32_t imm) {
    if (dst >= 8) qx_u8(0x41);
    qx_u8((uint8_t)(0xB8 + (dst & 7)));
    qx_u32((uint32_t)imm);
}
static void qx_load64(int dst, int base, int32_t disp) {
    qx_rex(1, dst, 0, base);
    qx_u8(0x8B);
    qx_modrm_disp(dst, base, disp);
}
static void qx_load32(int dst, int base, int32_t disp) {
    qx_rex(0, dst, 0, base);
    qx_u8(0x8B);
    qx_modrm_disp(dst, base, disp);
}
static void qx_store64(int base, int32_t disp, int src) {
    qx_rex(1, src, 0, base);
    qx_u8(0x89);
    qx_modrm_disp(src, base, disp);
}
static void qx_lea(int dst, int base, int32_t disp) {
    qx_rex(1, dst, 0, base);
    qx_u8(0x8D);
    qx_modrm_disp(dst, base, disp);
}
static void qx_add_ri32(int dst, int32_t imm) {
    qx_rex(1, 0, 0, dst);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_u8((uint8_t)(0xC0 | (dst & 7))); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_u8((uint8_t)(0xC0 | (dst & 7))); qx_u32((uint32_t)imm);
    }
}
static void qx_sub_ri32(int dst, int32_t imm) {
    qx_rex(1, 0, 0, dst);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_u8((uint8_t)(0xE8 | (dst & 7))); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_u8((uint8_t)(0xE8 | (dst & 7))); qx_u32((uint32_t)imm);
    }
}
static void qx_call_abs(void *fn) {
    qx_mov_ri64(QX_RAX, (uint64_t)(uintptr_t)fn);
    qx_u8(0xFF); qx_u8(0xD0); /* call rax */
}

static void qx_sync_sp(void) {
    qx_store64(QX_RBX, (int32_t)offsetof(QVM, sp), QX_R14);
}
static void qx_reload_sp(void) {
    qx_load64(QX_R14, QX_RBX, (int32_t)offsetof(QVM, sp));
}

static void qx_check_err(void) {
    /* cmp dword ptr [rbx + offsetof(QVM, has_err)], 0; jne throw */
    qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, has_err));
    qx_u8(0x85); qx_u8(0xC0); /* test eax, eax */
    qx_u8(0x0F); qx_u8(0x85); /* jne rel32 */
    qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -2 };
    qx_u32(0);
}

static void qx_emit_push_pair(int r_tag, int r_val) {
    qx_store64(QX_R14, 0, r_tag);
    qx_store64(QX_R14, 8, r_val);
    qx_add_ri32(QX_R14, 16);
}

static void qx_emit_bin_fast(int op) {
    /* Fast path when both operands are QVAL_INT (tag == 0) */
    qx_load64(QX_RAX, QX_R14, -32); /* a.tag */
    qx_rex(1, QX_RAX, 0, QX_R14);
    qx_u8(0x0B); qx_modrm_disp(QX_RAX, QX_R14, -16); /* or rax, [r14 - 16] */
    qx_u8(0x48); qx_u8(0x85); qx_u8(0xC0); /* test rax, rax */
    qx_u8(0x0F); qx_u8(0x85); /* jne slow */
    int j_slow = qx_len; qx_u32(0);

    qx_load64(QX_RAX, QX_R14, -24); /* a.as.i */
    qx_load64(QX_RCX, QX_R14, -8);  /* b.as.i */

    int j_slow2 = -1;
    if (op == QOP_ADD) {
        qx_u8(0x48); qx_u8(0x01); qx_u8(0xC8); /* add rax, rcx */
        qx_store64(QX_R14, -24, QX_RAX);
        qx_sub_ri32(QX_R14, 16);
    } else if (op == QOP_SUB) {
        qx_u8(0x48); qx_u8(0x29); qx_u8(0xC8); /* sub rax, rcx */
        qx_store64(QX_R14, -24, QX_RAX);
        qx_sub_ri32(QX_R14, 16);
    } else if (op == QOP_MUL) {
        qx_u8(0x48); qx_u8(0x0F); qx_u8(0xAF); qx_u8(0xC1); /* imul rax, rcx */
        qx_store64(QX_R14, -24, QX_RAX);
        qx_sub_ri32(QX_R14, 16);
    } else if (op == QOP_DIV || op == QOP_MOD) {
        /* If b == 0 or b == -1, take slow path for safety */
        qx_u8(0x48); qx_u8(0x85); qx_u8(0xC9); /* test rcx, rcx */
        qx_u8(0x0F); qx_u8(0x84); j_slow2 = qx_len; qx_u32(0); /* je slow */
        qx_u8(0x48); qx_u8(0x83); qx_u8(0xF9); qx_u8(0xFF); /* cmp rcx, -1 */
        qx_u8(0x0F); qx_u8(0x84); int j_slow3 = qx_len; qx_u32(0);
        qx_u8(0x48); qx_u8(0x99); /* cqo */
        qx_u8(0x48); qx_u8(0xF7); qx_u8(0xF9); /* idiv rcx */
        qx_store64(QX_R14, -24, op == QOP_DIV ? QX_RAX : QX_RDX);
        qx_sub_ri32(QX_R14, 16);
        qx_u8(0xE9); int j_done_dm = qx_len; qx_u32(0);
        qx_patch32(j_slow3, qx_len);
        /* fall through to slow path */
        qx_patch32(j_slow, qx_len);
        qx_patch32(j_slow2, qx_len);
        qx_sync_sp();
        qx_mov_rr(QX_ARG1, QX_RBX);
        qx_mov_ri32(QX_ARG2, op);
        qx_call_abs((void *)q_x64_bin_op);
        qx_reload_sp();
        qx_check_err();
        qx_patch32(j_done_dm, qx_len);
        return;
    } else {
        /* Comparisons: EQ, NEQ, LT, GT, LE, GE */
        qx_u8(0x48); qx_u8(0x39); qx_u8(0xC8); /* cmp rax, rcx */
        uint8_t setcc = 0x94;
        if (op == QOP_EQ) setcc = 0x94;      /* sete */
        else if (op == QOP_NEQ) setcc = 0x95; /* setne */
        else if (op == QOP_LT) setcc = 0x9C;  /* setl */
        else if (op == QOP_GT) setcc = 0x9F;  /* setg */
        else if (op == QOP_LE) setcc = 0x9E;  /* setle */
        else if (op == QOP_GE) setcc = 0x9D;  /* setge */
        qx_u8(0x0F); qx_u8(setcc); qx_u8(0xC0); /* setcc al */
        qx_u8(0x48); qx_u8(0x0F); qx_u8(0xB6); qx_u8(0xC0); /* movzx rax, al */
        qx_mov_ri64(QX_RCX, QVAL_BOOL);
        qx_store64(QX_R14, -32, QX_RCX);
        qx_store64(QX_R14, -24, QX_RAX);
        qx_sub_ri32(QX_R14, 16);
    }

    qx_u8(0xE9); /* jmp done */
    int j_done = qx_len; qx_u32(0);

    qx_patch32(j_slow, qx_len);
    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_mov_ri32(QX_ARG2, op);
    qx_call_abs((void *)q_x64_bin_op);
    qx_reload_sp();
    qx_check_err();

    qx_patch32(j_done, qx_len);
}

static void qx_emit_exec_bc(int pc) {
    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_mov_rr(QX_ARG2, QX_R12);
    qx_mov_ri32(QX_ARG3, pc);
    qx_call_abs((void *)q_x64_exec_bc);
    qx_reload_sp();
    qx_check_err();
}

static int q_jit_compile_proto(QVM *vm, QObjProto *p) {
    (void)vm;
    if (p->code_len <= 0 || p->code_len > 32768) { p->jit_failed = 1; return 0; }
    qx_len = 0;
    qx_pcount = 0;
    qx_acount = 0;
    qx_bc2j = (int *)calloc((size_t)(p->code_len + 2), sizeof(int));
    if (!qx_bc2j) { p->jit_failed = 1; return 0; }

    /* Prologue: preserve rbp, rbx, r12..r15; align stack + 32B Win64 shadow + 32B locals */
    qx_push(QX_RBP);
    qx_mov_rr(QX_RBP, QX_RSP);
    qx_push(QX_RBX);
    qx_push(QX_R12);
    qx_push(QX_R13);
    qx_push(QX_R14);
    qx_push(QX_R15);
    qx_sub_ri32(QX_RSP, 72);

    /* Move arguments into persistent registers */
    qx_mov_rr(QX_RBX, QX_ARG1); /* vm */
    qx_mov_rr(QX_R12, QX_ARG2); /* cl */
    qx_mov_rr(QX_R13, QX_ARG3); /* locals */
    qx_store64(QX_RBP, -56, QX_ARG4); /* frame_id */
#ifdef _WIN32
    qx_load64(QX_RAX, QX_RBP, 48);    /* 5th arg out_res */
    qx_store64(QX_RBP, -48, QX_RAX);
#else
    qx_store64(QX_RBP, -48, QX_R8);   /* 5th arg out_res */
#endif
    qx_reload_sp();
    qx_mov_ri64(QX_R15, (uint64_t)(uintptr_t)p->consts);

    int32_t *code = p->code;
    for (int i = 0; i < p->code_len; ) {
        if (qx_len > QX64_MAX_BUF - 512 || qx_pcount > QX64_MAX_PATCH - 32) {
            free(qx_bc2j); p->jit_failed = 1; return 0;
        }
        qx_bc2j[i] = qx_len;
        int pc = i;
        int op = code[i++];
        switch (op) {
            case QOP_CONST: {
                int32_t idx = code[i++];
                qx_load64(QX_RAX, QX_R15, idx * 16);
                qx_load64(QX_RCX, QX_R15, idx * 16 + 8);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            }
            case QOP_NIL:
                qx_mov_ri64(QX_RAX, QVAL_NIL);
                qx_mov_ri32(QX_RCX, 0);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_TRUE:
                qx_mov_ri64(QX_RAX, QVAL_BOOL);
                qx_mov_ri32(QX_RCX, 1);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_FALSE:
                qx_mov_ri64(QX_RAX, QVAL_BOOL);
                qx_mov_ri32(QX_RCX, 0);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_LOAD: {
                int32_t slot = code[i++];
                qx_load64(QX_RAX, QX_R13, slot * 16);
                qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            }
            case QOP_STORE: {
                int32_t slot = code[i++];
                qx_sub_ri32(QX_R14, 16);
                qx_load64(QX_RAX, QX_R14, 0);
                qx_load64(QX_RCX, QX_R14, 8);
                qx_store64(QX_R13, slot * 16, QX_RAX);
                qx_store64(QX_R13, slot * 16 + 8, QX_RCX);
                break;
            }
            case QOP_STORE_KEEP: {
                int32_t slot = code[i++];
                qx_load64(QX_RAX, QX_R14, -16);
                qx_load64(QX_RCX, QX_R14, -8);
                qx_store64(QX_R13, slot * 16, QX_RAX);
                qx_store64(QX_R13, slot * 16 + 8, QX_RCX);
                break;
            }
            case QOP_ADD: case QOP_SUB: case QOP_MUL: case QOP_DIV: case QOP_MOD:
            case QOP_EQ: case QOP_NEQ: case QOP_LT: case QOP_GT: case QOP_LE: case QOP_GE:
                qx_emit_bin_fast(op);
                break;
            case QOP_MES:
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_mov_ri32(QX_ARG2, QOP_MES);
                qx_call_abs((void *)q_x64_bin_op);
                qx_reload_sp();
                qx_check_err();
                break;
            case QOP_NEG:
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_neg_op);
                qx_reload_sp();
                qx_check_err();
                break;
            case QOP_NOT:
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_not_op);
                qx_reload_sp();
                break;
            case QOP_JMP:
                qx_u8(0xE9);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, code[i++] };
                qx_u32(0);
                break;
            case QOP_JZ:
            case QOP_JNZ: {
                int tgt = code[i++];
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_truthy_pop);
                qx_reload_sp();
                qx_u8(0x85); qx_u8(0xC0); /* test eax, eax */
                qx_u8(0x0F); qx_u8(op == QOP_JZ ? 0x84 : 0x85);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, tgt };
                qx_u32(0);
                break;
            }
            case QOP_JZ_KEEP:
            case QOP_JNZ_KEEP: {
                int tgt = code[i++];
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_truthy_peek);
                qx_u8(0x85); qx_u8(0xC0);
                qx_u8(0x0F); qx_u8(op == QOP_JZ_KEEP ? 0x84 : 0x85);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, tgt };
                qx_u32(0);
                break;
            }
            case QOP_DUP:
                qx_load64(QX_RAX, QX_R14, -16);
                qx_load64(QX_RCX, QX_R14, -8);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_POP:
                qx_sub_ri32(QX_R14, 16);
                break;
            case QOP_RET:
                qx_sub_ri32(QX_R14, 16);
                qx_load64(QX_RAX, QX_R14, 0);
                qx_load64(QX_RCX, QX_R14, 8);
                qx_load64(QX_RDX, QX_RBP, -48);
                qx_store64(QX_RDX, 0, QX_RAX);
                qx_store64(QX_RDX, 8, QX_RCX);
                qx_u8(0xE9);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -1 };
                qx_u32(0);
                break;
            case QOP_HALT:
                qx_mov_ri64(QX_RAX, QVAL_NIL);
                qx_mov_ri32(QX_RCX, 0);
                qx_load64(QX_RDX, QX_RBP, -48);
                qx_store64(QX_RDX, 0, QX_RAX);
                qx_store64(QX_RDX, 8, QX_RCX);
                qx_u8(0xE9);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -1 };
                qx_u32(0);
                break;
            case QOP_SAFEPOINT: {
                qx_load64(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, gc_bytes));
                qx_load64(QX_RCX, QX_RBX, (int32_t)offsetof(QVM, gc_next));
                qx_u8(0x48); qx_u8(0x39); qx_u8(0xC8); /* cmp rax, rcx */
                qx_u8(0x0F); qx_u8(0x82); /* jb skip */
                int j_skip = qx_len; qx_u32(0);
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_load64(QX_RAX, QX_RBX, (int32_t)(offsetof(QVM, rt) + offsetof(QJitRT, safepoint)));
                qx_u8(0xFF); qx_u8(0xD0);
                qx_patch32(j_skip, qx_len);
                break;
            }
            case QOP_TRY: {
                int catch_bc = code[i++];
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_load64(QX_ARG2, QX_RBP, -56);
                qx_rex(1, 0, 0, QX_ARG3);
                qx_u8((uint8_t)(0xB8 + (QX_ARG3 & 7)));
                qx_afixes[qx_acount++] = (QX64AddrFix){ qx_len, catch_bc };
                qx_u64(0);
                qx_load64(QX_RAX, QX_RBX, (int32_t)(offsetof(QVM, rt) + offsetof(QJitRT, push_try)));
                qx_u8(0xFF); qx_u8(0xD0);
                break;
            }
            case QOP_ENDTRY:
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_load64(QX_RAX, QX_RBX, (int32_t)(offsetof(QVM, rt) + offsetof(QJitRT, pop_try)));
                qx_u8(0xFF); qx_u8(0xD0);
                break;
            case QOP_ITER_NEXT: {
                int32_t end_bc = code[i + 3];
                i += 4;
                qx_emit_exec_bc(pc);
                qx_sub_ri32(QX_R14, 16);
                qx_load64(QX_RAX, QX_R14, 8);
                qx_u8(0x48); qx_u8(0x85); qx_u8(0xC0); /* test rax, rax */
                qx_u8(0x0F); qx_u8(0x84); /* je end_bc */
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, end_bc };
                qx_u32(0);
                break;
            }
            case QOP_CHECK_DEFAULT: {
                int32_t jmp_bc = code[i + 1];
                i += 2;
                qx_emit_exec_bc(pc);
                qx_sub_ri32(QX_R14, 16);
                qx_load64(QX_RAX, QX_R14, 8);
                qx_u8(0x48); qx_u8(0x85); qx_u8(0xC0);
                qx_u8(0x0F); qx_u8(0x85); /* jne jmp_bc */
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, jmp_bc };
                qx_u32(0);
                break;
            }
            case QOP_THROW:
            case QOP_COMPOSE: case QOP_INDEX_GET: case QOP_INDEX_SET:
            case QOP_SET_FORM_METHOD: case QOP_MATCH_RANGE:
                qx_emit_exec_bc(pc);
                break;
            case QOP_CALL:
            case QOP_GET_GLOBAL: case QOP_SET_GLOBAL: case QOP_DEF_GLOBAL: case QOP_DEF_GLOBAL_CONST:
            case QOP_GET_UPVAL: case QOP_SET_UPVAL: case QOP_GET_STATE: case QOP_SET_STATE:
            case QOP_CLOSE_UPVAL: case QOP_BUILD_ARR: case QOP_BUILD_TUPLE: case QOP_BUILD_MAP:
            case QOP_BUILD_RANGE: case QOP_FIELD_GET: case QOP_FIELD_SET: case QOP_GET_METHOD:
            case QOP_DEF_FORM: case QOP_ITER_INIT: case QOP_EMIT: case QOP_RECV:
            case QOP_MATCH_CHECK_TUPLE:
                i += 1;
                qx_emit_exec_bc(pc);
                break;
            case QOP_CALL_METHOD: case QOP_CLOSURE:
                i += 2;
                qx_emit_exec_bc(pc);
                break;
            default:
                free(qx_bc2j); p->jit_failed = 1; return 0;
        }
    }
    qx_bc2j[p->code_len] = qx_len;

    /* Default fallthrough: return nil */
    qx_mov_ri64(QX_RAX, QVAL_NIL);
    qx_mov_ri32(QX_RCX, 0);
    qx_load64(QX_RDX, QX_RBP, -48);
    qx_store64(QX_RDX, 0, QX_RAX);
    qx_store64(QX_RDX, 8, QX_RCX);
    qx_u8(0xE9);
    int j_fall_ep = qx_len; qx_u32(0);

    /* Throw / unwind stub */
    int throw_jpos = qx_len;
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_load64(QX_ARG2, QX_RBP, -56);
    qx_lea(QX_ARG3, QX_RBP, -64); /* &unwind_catch */
    qx_lea(QX_ARG4, QX_RBP, -72); /* &unwind_sp */
    qx_load64(QX_RAX, QX_RBX, (int32_t)(offsetof(QVM, rt) + offsetof(QJitRT, jit_unwind)));
    qx_u8(0xFF); qx_u8(0xD0);
    qx_u8(0x85); qx_u8(0xC0); /* test eax, eax */
    qx_u8(0x0F); qx_u8(0x84); /* je uncaught */
    int j_uncaught = qx_len; qx_u32(0);
    qx_load64(QX_R14, QX_RBP, -72); /* restored sp */
    qx_load64(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, err_val));
    qx_load64(QX_RCX, QX_RBX, (int32_t)offsetof(QVM, err_val) + 8);
    qx_emit_push_pair(QX_RAX, QX_RCX);
    qx_load64(QX_RAX, QX_RBP, -64); /* catch_jit */
    qx_u8(0xFF); qx_u8(0xE0); /* jmp rax */

    /* Uncaught error -> return nil cleanly */
    qx_patch32(j_uncaught, qx_len);
    qx_mov_ri64(QX_RAX, QVAL_NIL);
    qx_mov_ri32(QX_RCX, 0);
    qx_load64(QX_RDX, QX_RBP, -48);
    qx_store64(QX_RDX, 0, QX_RAX);
    qx_store64(QX_RDX, 8, QX_RCX);

    /* Epilogue */
    int epilogue_jpos = qx_len;
    qx_patch32(j_fall_ep, epilogue_jpos);
    qx_sync_sp();
    qx_add_ri32(QX_RSP, 72);
    qx_pop(QX_R15);
    qx_pop(QX_R14);
    qx_pop(QX_R13);
    qx_pop(QX_R12);
    qx_pop(QX_RBX);
    qx_pop(QX_RBP);
    qx_u8(0xC3); /* ret */

    /* Patch relative branches */
    for (int k = 0; k < qx_pcount; k++) {
        QX64Patch pt = qx_patches[k];
        int tgt = (pt.target_bc == -1) ? epilogue_jpos :
                  (pt.target_bc == -2) ? throw_jpos : qx_bc2j[pt.target_bc];
        qx_patch32(pt.jpos, tgt);
    }

    size_t sz = (size_t)qx_len;
#ifdef _WIN32
    void *mem = VirtualAlloc(NULL, sz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { free(qx_bc2j); p->jit_failed = 1; return 0; }
#else
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { free(qx_bc2j); p->jit_failed = 1; return 0; }
#endif
    memcpy(mem, qx_buf, sz);

    /* Patch absolute catch handler addresses */
    for (int k = 0; k < qx_acount; k++) {
        uint64_t addr = (uint64_t)((uintptr_t)mem + (uintptr_t)qx_bc2j[qx_afixes[k].target_bc]);
        memcpy((uint8_t *)mem + qx_afixes[k].imm_jpos, &addr, 8);
    }

    p->jit_code = mem;
    p->jit_size = sz;
    free(qx_bc2j);
    return 1;
}

#ifndef _WIN32
static pthread_mutex_t q_jit_mtx = PTHREAD_MUTEX_INITIALIZER;
#endif

static int q_jit_exec_closure(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res) {
    QObjProto *p = cl->proto;
    if (!p->jit_code) {
#ifndef _WIN32
        pthread_mutex_lock(&q_jit_mtx);
#endif
        if (!p->jit_code && !p->jit_failed) {
            q_jit_compile_proto(vm, p);
        }
#ifndef _WIN32
        pthread_mutex_unlock(&q_jit_mtx);
#endif
        if (!p->jit_code) return 0;
    }
    typedef void (*QJitX64Entry)(QVM *, QObjClosure *, QVal *, int64_t, QVal *);
    int fid = vm->frame_count - 1;
    *out_res = Q_NIL;
    ((QJitX64Entry)p->jit_code)(vm, cl, locals, (int64_t)fid, out_res);
    return 1;
}

static void q_jit_free_proto(QObjProto *p) {
    if (p->jit_code) {
#ifdef _WIN32
        VirtualFree(p->jit_code, 0, MEM_RELEASE);
#else
        munmap(p->jit_code, p->jit_size);
#endif
        p->jit_code = NULL;
        p->jit_size = 0;
    }
}

#else
static int q_jit_exec_closure(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res) {
    (void)vm; (void)cl; (void)locals; (void)out_res;
    return 0;
}
static void q_jit_free_proto(QObjProto *p) { (void)p; }
#endif
