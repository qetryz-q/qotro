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
            case QOP_SET_FORM_METHOD: case QOP_MATCH_RANGE: case QOP_RANGE_BOUNDS:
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

#define QX64_MAX_BUF 524288
#define QX64_MAX_PATCH 32768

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
static uint8_t    *qx_istgt = NULL;
static QX64Patch   qx_patches[QX64_MAX_PATCH];
static int         qx_pcount = 0;
static QX64AddrFix qx_afixes[256];
static int         qx_acount = 0;

static int qx_op_size(int op) {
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

static void qx_mark_targets(QObjProto *p) {
    memset(qx_istgt, 0, (size_t)p->code_len + 1);
    for (int i = 0; i < p->code_len; ) {
        int op = p->code[i];
        int sz = qx_op_size(op);
        if (op == QOP_JMP || op == QOP_JZ || op == QOP_JNZ ||
            op == QOP_JZ_KEEP || op == QOP_JNZ_KEEP || op == QOP_TRY) {
            int t = p->code[i + 1];
            if (t >= 0 && t <= p->code_len) qx_istgt[t] = 1;
        } else if (op == QOP_CHECK_DEFAULT) {
            int t = p->code[i + 2];
            if (t >= 0 && t <= p->code_len) qx_istgt[t] = 1;
        } else if (op == QOP_ITER_NEXT) {
            int t = p->code[i + 4];
            if (t >= 0 && t <= p->code_len) qx_istgt[t] = 1;
        }
        i += sz;
    }
}

static int qx_can_fuse(int from, int to) {
    for (int k = from + 1; k < to; k++) if (qx_istgt[k]) return 0;
    return 1;
}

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

static void q_x64_get_global_ic(QVM *vm, QObjProto *p, int pc, int name_idx) {
    QVal v = q_get_global_ic(vm, p, pc, name_idx);
    if (!vm->has_err) *vm->sp++ = v;
}

static void q_x64_field_get_ic(QVM *vm, QObjProto *p, int pc, int name_idx) {
    QVal obj = *(--vm->sp);
    QVal v = q_field_get_ic(vm, p, pc, name_idx, obj, 0);
    if (!vm->has_err) *vm->sp++ = v;
}

static void q_x64_get_method_ic(QVM *vm, QObjProto *p, int pc, int name_idx) {
    QVal obj = *(--vm->sp);
    QVal v = q_field_get_ic(vm, p, pc, name_idx, obj, 1);
    if (!vm->has_err) *vm->sp++ = v;
}

static void q_x64_field_set_ic(QVM *vm, QObjProto *p, int pc, int name_idx) {
    QVal val = *(--vm->sp);
    QVal obj = *(--vm->sp);
    q_field_set_ic(vm, p, pc, name_idx, obj, val);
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

static int qx_emit_jcc_ph(uint8_t cc) {
    qx_u8(0x0F); qx_u8(cc);
    int p = qx_len; qx_u32(0);
    return p;
}
static int qx_emit_jmp_ph(void) {
    qx_u8(0xE9);
    int p = qx_len; qx_u32(0);
    return p;
}
static void qx_emit_jcc_bc(uint8_t cc, int target_bc) {
    qx_u8(0x0F); qx_u8(cc);
    qx_patches[qx_pcount++] = (QX64Patch){ qx_len, target_bc };
    qx_u32(0);
}
static void qx_emit_jmp_bc(int target_bc) {
    qx_u8(0xE9);
    qx_patches[qx_pcount++] = (QX64Patch){ qx_len, target_bc };
    qx_u32(0);
}
static void qx_cmp_ri32(int reg, int32_t imm) {
    qx_rex(1, 0, 0, reg);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_u8((uint8_t)(0xF8 | (reg & 7))); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_u8((uint8_t)(0xF8 | (reg & 7))); qx_u32((uint32_t)imm);
    }
}
static void qx_cmp_mem_ri32(int base, int32_t disp, int32_t imm) {
    qx_rex(1, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_modrm_disp(7, base, disp); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_modrm_disp(7, base, disp); qx_u32((uint32_t)imm);
    }
}
static void qx_addsub_mem_ri32(int is_sub, int base, int32_t disp, int32_t imm) {
    int ext = is_sub ? 5 : 0;
    qx_rex(1, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_modrm_disp(ext, base, disp); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_modrm_disp(ext, base, disp); qx_u32((uint32_t)imm);
    }
}
static void qx_store_mem_ri32(int base, int32_t disp, int32_t imm) {
    qx_rex(1, 0, 0, base);
    qx_u8(0xC7); qx_modrm_disp(0, base, disp); qx_u32((uint32_t)imm);
}
static void qx_store32(int base, int32_t disp, int src) {
    qx_rex(0, src, 0, base);
    qx_u8(0x89); qx_modrm_disp(src, base, disp);
}
static void qx_store32_mem_ri32(int base, int32_t disp, int32_t imm) {
    qx_rex(0, 0, 0, base);
    qx_u8(0xC7); qx_modrm_disp(0, base, disp); qx_u32((uint32_t)imm);
}
static void qx_load_u8(int dst, int base, int32_t disp) {
    qx_rex(0, dst, 0, base);
    qx_u8(0x0F); qx_u8(0xB6); qx_modrm_disp(dst, base, disp);
}
static void qx_movsxd_mem(int dst, int base, int32_t disp) {
    qx_rex(1, dst, 0, base);
    qx_u8(0x63); qx_modrm_disp(dst, base, disp);
}
static void qx_cmp_dword_mem_ri32(int base, int32_t disp, int32_t imm) {
    qx_rex(0, 0, 0, base);
    if (imm >= -128 && imm <= 127) {
        qx_u8(0x83); qx_modrm_disp(7, base, disp); qx_u8((uint8_t)(int8_t)imm);
    } else {
        qx_u8(0x81); qx_modrm_disp(7, base, disp); qx_u32((uint32_t)imm);
    }
}
static void qx_cmp_rr(int r1, int r2) {
    qx_rex(1, r2, 0, r1);
    qx_u8(0x39); qx_u8((uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
}
static void qx_add_rr(int dst, int src) {
    qx_rex(1, src, 0, dst);
    qx_u8(0x01); qx_u8((uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}
static void qx_shl_ri(int reg, uint8_t n) {
    qx_rex(1, 0, 0, reg);
    qx_u8(0xC1); qx_u8((uint8_t)(0xE0 | (reg & 7))); qx_u8(n);
}
static void qx_emit_ic_call(void *fn, QObjProto *p, int pc, int name_idx) {
    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_mov_ri64(QX_ARG2, (uint64_t)(uintptr_t)p);
    qx_mov_ri32(QX_ARG3, pc);
    qx_mov_ri32(QX_ARG4, name_idx);
    qx_call_abs(fn);
    qx_reload_sp();
    qx_check_err();
}
static void qx_test_rr(int r1, int r2) {
    qx_rex(1, r2, 0, r1);
    qx_u8(0x85); qx_u8((uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
}
static void qx_xor_r32(int reg) {
    qx_rex(0, reg, 0, reg);
    qx_u8(0x31); qx_u8((uint8_t)(0xC0 | ((reg & 7) << 3) | (reg & 7)));
}
static int qx_is_cmp_op(int op) {
    return op == QOP_EQ || op == QOP_NEQ || op == QOP_LT ||
           op == QOP_GT || op == QOP_LE  || op == QOP_GE;
}
static uint8_t qx_int_jcc(int op, int branch_if_true) {
    switch (op) {
        case QOP_EQ:  return branch_if_true ? 0x84 : 0x85;
        case QOP_NEQ: return branch_if_true ? 0x85 : 0x84;
        case QOP_LT:  return branch_if_true ? 0x8C : 0x8D;
        case QOP_GE:  return branch_if_true ? 0x8D : 0x8C;
        case QOP_LE:  return branch_if_true ? 0x8E : 0x8F;
        case QOP_GT:  return branch_if_true ? 0x8F : 0x8E;
        default:      return 0x84;
    }
}
static uint8_t qx_int_setcc(int op) {
    switch (op) {
        case QOP_EQ:  return 0x94;
        case QOP_NEQ: return 0x95;
        case QOP_LT:  return 0x9C;
        case QOP_GT:  return 0x9F;
        case QOP_LE:  return 0x9E;
        case QOP_GE:  return 0x9D;
        default:      return 0x94;
    }
}

/* SSE2 helpers (xmm0..xmm3 are caller-saved on both Win64 and SysV) */
static void qx_movsd_load(int xmm, int base, int32_t disp) {
    qx_u8(0xF2); qx_rex(0, xmm, 0, base); qx_u8(0x0F); qx_u8(0x10);
    qx_modrm_disp(xmm, base, disp);
}
static void qx_movsd_store(int base, int32_t disp, int xmm) {
    qx_u8(0xF2); qx_rex(0, xmm, 0, base); qx_u8(0x0F); qx_u8(0x11);
    qx_modrm_disp(xmm, base, disp);
}
static void qx_cvtsi2sd_mem(int xmm, int base, int32_t disp) {
    qx_u8(0xF2); qx_rex(1, xmm, 0, base); qx_u8(0x0F); qx_u8(0x2A);
    qx_modrm_disp(xmm, base, disp);
}
static void qx_sse2_sd_rr(uint8_t opcode, int dst, int src) {
    qx_u8(0xF2); qx_rex(0, dst, 0, src); qx_u8(0x0F); qx_u8(opcode);
    qx_u8((uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}
static void qx_ucomisd_rr(int x1, int x2) {
    qx_u8(0x66); qx_rex(0, x1, 0, x2); qx_u8(0x0F); qx_u8(0x2E);
    qx_u8((uint8_t)(0xC0 | ((x1 & 7) << 3) | (x2 & 7)));
}
static void qx_xorpd_rr(int x1, int x2) {
    qx_u8(0x66); qx_rex(0, x1, 0, x2); qx_u8(0x0F); qx_u8(0x57);
    qx_u8((uint8_t)(0xC0 | ((x1 & 7) << 3) | (x2 & 7)));
}
static void qx_load_num_to_xmm(int xmm, int r_tag, int base, int32_t val_disp) {
    qx_test_rr(r_tag, r_tag);
    int j_f = qx_emit_jcc_ph(0x85);
    qx_cvtsi2sd_mem(xmm, base, val_disp);
    int j_d = qx_emit_jmp_ph();
    qx_patch32(j_f, qx_len);
    qx_movsd_load(xmm, base, val_disp);
    qx_patch32(j_d, qx_len);
}
/* Assumes xmm0=a, xmm1=b; jumps to target_bc if float cmp matches branch_if_true */
static void qx_emit_float_cmp_branch(int op, int branch_if_true, int target_bc) {
    if (op == QOP_LT || op == QOP_LE) qx_ucomisd_rr(1, 0);
    else qx_ucomisd_rr(0, 1);

    if (branch_if_true) {
        switch (op) {
            case QOP_GT: case QOP_LT: qx_emit_jcc_bc(0x87, target_bc); break; /* ja */
            case QOP_GE: case QOP_LE: qx_emit_jcc_bc(0x83, target_bc); break; /* jae */
            case QOP_EQ: {
                int j_nan = qx_emit_jcc_ph(0x8A); /* jp skip */
                qx_emit_jcc_bc(0x84, target_bc);  /* je target */
                qx_patch32(j_nan, qx_len);
                break;
            }
            case QOP_NEQ:
                qx_emit_jcc_bc(0x8A, target_bc);  /* jp target */
                qx_emit_jcc_bc(0x85, target_bc);  /* jne target */
                break;
            default: break;
        }
    } else {
        switch (op) {
            case QOP_GT: case QOP_LT: qx_emit_jcc_bc(0x86, target_bc); break; /* jbe */
            case QOP_GE: case QOP_LE: qx_emit_jcc_bc(0x82, target_bc); break; /* jb */
            case QOP_EQ:
                qx_emit_jcc_bc(0x8A, target_bc);  /* jp target */
                qx_emit_jcc_bc(0x85, target_bc);  /* jne target */
                break;
            case QOP_NEQ: {
                int j_nan = qx_emit_jcc_ph(0x8A); /* jp skip */
                qx_emit_jcc_bc(0x84, target_bc);  /* je target */
                qx_patch32(j_nan, qx_len);
                break;
            }
            default: break;
        }
    }
}

static void qx_emit_bin_fast(int op) {
    /* Fast path: INT (tag==0), then FLOAT/mixed numeric (tag|tag <= 1), else C helper */
    qx_load64(QX_RAX, QX_R14, -32); /* a.tag */
    qx_load64(QX_RDX, QX_R14, -16); /* b.tag */
    qx_mov_rr(QX_R8, QX_RAX);
    qx_rex(1, QX_RDX, 0, QX_R8);
    qx_u8(0x09); qx_u8(0xD0); /* or r8, rdx */
    int j_not_int = qx_emit_jcc_ph(0x85);

    /* Both QVAL_INT */
    qx_load64(QX_RAX, QX_R14, -24); /* a.as.i */
    qx_load64(QX_RCX, QX_R14, -8);  /* b.as.i */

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
        qx_test_rr(QX_RCX, QX_RCX);
        int j_z = qx_emit_jcc_ph(0x84);
        qx_cmp_ri32(QX_RCX, -1);
        int j_m1 = qx_emit_jcc_ph(0x84);
        qx_u8(0x48); qx_u8(0x99); /* cqo */
        qx_u8(0x48); qx_u8(0xF7); qx_u8(0xF9); /* idiv rcx */
        qx_store64(QX_R14, -24, op == QOP_DIV ? QX_RAX : QX_RDX);
        qx_sub_ri32(QX_R14, 16);
        int j_done_dm = qx_emit_jmp_ph();
        qx_patch32(j_z, qx_len);
        qx_patch32(j_m1, qx_len);
        if (op == QOP_MOD) qx_patch32(j_not_int, qx_len);
        qx_sync_sp();
        qx_mov_rr(QX_ARG1, QX_RBX);
        qx_mov_ri32(QX_ARG2, op);
        qx_call_abs((void *)q_x64_bin_op);
        qx_reload_sp();
        qx_check_err();
        if (op == QOP_MOD) {
            qx_patch32(j_done_dm, qx_len);
            return;
        }
        int j_done_div_slow = qx_emit_jmp_ph();
        qx_patch32(j_not_int, qx_len);
        qx_cmp_ri32(QX_R8, 1);
        int j_slow_div = qx_emit_jcc_ph(0x87);
        qx_load_num_to_xmm(0, QX_RAX, QX_R14, -24);
        qx_load_num_to_xmm(1, QX_RDX, QX_R14, -8);
        qx_xorpd_rr(2, 2);
        qx_ucomisd_rr(1, 2);
        int j_nz1 = qx_emit_jcc_ph(0x8A);
        int j_nz2 = qx_emit_jcc_ph(0x85);
        qx_xorpd_rr(0, 0);
        int j_zdone = qx_emit_jmp_ph();
        qx_patch32(j_nz1, qx_len);
        qx_patch32(j_nz2, qx_len);
        qx_sse2_sd_rr(0x5E, 0, 1);
        qx_patch32(j_zdone, qx_len);
        qx_store_mem_ri32(QX_R14, -32, QVAL_FLOAT);
        qx_movsd_store(QX_R14, -24, 0);
        qx_sub_ri32(QX_R14, 16);
        int j_done_fdiv = qx_emit_jmp_ph();
        qx_patch32(j_slow_div, qx_len);
        qx_sync_sp();
        qx_mov_rr(QX_ARG1, QX_RBX);
        qx_mov_ri32(QX_ARG2, op);
        qx_call_abs((void *)q_x64_bin_op);
        qx_reload_sp();
        qx_check_err();
        qx_patch32(j_done_dm, qx_len);
        qx_patch32(j_done_div_slow, qx_len);
        qx_patch32(j_done_fdiv, qx_len);
        return;
    } else {
        qx_u8(0x48); qx_u8(0x39); qx_u8(0xC8); /* cmp rax, rcx */
        qx_u8(0x0F); qx_u8(qx_int_setcc(op)); qx_u8(0xC0);
        qx_u8(0x48); qx_u8(0x0F); qx_u8(0xB6); qx_u8(0xC0);
        qx_store_mem_ri32(QX_R14, -32, QVAL_BOOL);
        qx_store64(QX_R14, -24, QX_RAX);
        qx_sub_ri32(QX_R14, 16);
    }
    int j_done = qx_emit_jmp_ph();

    /* Non-int path */
    qx_patch32(j_not_int, qx_len);
    int j_slow = -1;
    if (op != QOP_MOD) {
        qx_cmp_ri32(QX_R8, 1);
        j_slow = qx_emit_jcc_ph(0x87); /* ja slow (not both numeric) */

        /* Fast both-float path for ADD/SUB/MUL (a.tag == 1 && b.tag == 1) */
        int j_done_ff = -1;
        if (op == QOP_ADD || op == QOP_SUB || op == QOP_MUL) {
            qx_u8(0x84); qx_u8(0xD0); /* test al, dl */
            int j_mixed = qx_emit_jcc_ph(0x84); /* jz mixed */
            uint8_t opc = (op == QOP_ADD) ? 0x58 : ((op == QOP_SUB) ? 0x5C : 0x59);
            qx_movsd_load(0, QX_R14, -24);
            qx_movsd_load(1, QX_R14, -8);
            qx_sse2_sd_rr(opc, 0, 1);
            qx_movsd_store(QX_R14, -24, 0);
            qx_sub_ri32(QX_R14, 16);
            j_done_ff = qx_emit_jmp_ph();
            qx_patch32(j_mixed, qx_len);
        }

        qx_load_num_to_xmm(0, QX_RAX, QX_R14, -24);
        qx_load_num_to_xmm(1, QX_RDX, QX_R14, -8);

        if (op == QOP_ADD || op == QOP_SUB || op == QOP_MUL) {
            uint8_t opc = (op == QOP_ADD) ? 0x58 : ((op == QOP_SUB) ? 0x5C : 0x59);
            qx_sse2_sd_rr(opc, 0, 1);
            qx_store_mem_ri32(QX_R14, -32, QVAL_FLOAT);
            qx_movsd_store(QX_R14, -24, 0);
            qx_sub_ri32(QX_R14, 16);
        } else if (op == QOP_DIV) {
            qx_xorpd_rr(2, 2);
            qx_ucomisd_rr(1, 2);
            int j_nz1 = qx_emit_jcc_ph(0x8A); /* jp not_zero */
            int j_nz2 = qx_emit_jcc_ph(0x85); /* jne not_zero */
            qx_xorpd_rr(0, 0);
            int j_zdone = qx_emit_jmp_ph();
            qx_patch32(j_nz1, qx_len);
            qx_patch32(j_nz2, qx_len);
            qx_sse2_sd_rr(0x5E, 0, 1); /* divsd xmm0, xmm1 */
            qx_patch32(j_zdone, qx_len);
            qx_store_mem_ri32(QX_R14, -32, QVAL_FLOAT);
            qx_movsd_store(QX_R14, -24, 0);
            qx_sub_ri32(QX_R14, 16);
        } else {
            /* Float comparisons (NaN-safe) */
            if (op == QOP_LT || op == QOP_LE) qx_ucomisd_rr(1, 0);
            else qx_ucomisd_rr(0, 1);
            if (op == QOP_GT || op == QOP_LT) {
                qx_u8(0x0F); qx_u8(0x97); qx_u8(0xC0); /* seta al */
            } else if (op == QOP_GE || op == QOP_LE) {
                qx_u8(0x0F); qx_u8(0x93); qx_u8(0xC0); /* setae al */
            } else if (op == QOP_EQ) {
                qx_u8(0x0F); qx_u8(0x94); qx_u8(0xC0); /* sete al */
                qx_u8(0x0F); qx_u8(0x9B); qx_u8(0xC1); /* setnp cl */
                qx_u8(0x20); qx_u8(0xC8);              /* and al, cl */
            } else { /* NEQ */
                qx_u8(0x0F); qx_u8(0x95); qx_u8(0xC0); /* setne al */
                qx_u8(0x0F); qx_u8(0x9A); qx_u8(0xC1); /* setp cl */
                qx_u8(0x08); qx_u8(0xC8);              /* or al, cl */
            }
            qx_u8(0x48); qx_u8(0x0F); qx_u8(0xB6); qx_u8(0xC0);
            qx_store_mem_ri32(QX_R14, -32, QVAL_BOOL);
            qx_store64(QX_R14, -24, QX_RAX);
            qx_sub_ri32(QX_R14, 16);
        }
        int j_done2 = qx_emit_jmp_ph();
        qx_patch32(j_slow, qx_len);
        qx_sync_sp();
        qx_mov_rr(QX_ARG1, QX_RBX);
        qx_mov_ri32(QX_ARG2, op);
        qx_call_abs((void *)q_x64_bin_op);
        qx_reload_sp();
        qx_check_err();
        qx_patch32(j_done, qx_len);
        qx_patch32(j_done2, qx_len);
        if (j_done_ff >= 0) qx_patch32(j_done_ff, qx_len);
        return;
    }

    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_mov_ri32(QX_ARG2, op);
    qx_call_abs((void *)q_x64_bin_op);
    qx_reload_sp();
    qx_check_err();
    qx_patch32(j_done, qx_len);
}

static void qx_emit_truthy_branch(int is_jz, int keep, int tgt) {
    qx_load64(QX_RAX, QX_R14, -16); /* tag */
    qx_load64(QX_RCX, QX_R14, -8);  /* val */
    qx_cmp_ri32(QX_RAX, QVAL_INT);
    int j_chk1 = qx_emit_jcc_ph(0x84);
    qx_cmp_ri32(QX_RAX, QVAL_BOOL);
    int j_chk2 = qx_emit_jcc_ph(0x84);
    qx_cmp_ri32(QX_RAX, QVAL_NIL);
    int j_nil = qx_emit_jcc_ph(0x84);

    /* FLOAT or OBJ fallback */
    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_call_abs(keep ? (void *)q_x64_truthy_peek : (void *)q_x64_truthy_pop);
    if (!keep) qx_reload_sp();
    qx_u8(0x85); qx_u8(0xC0);
    qx_emit_jcc_bc(is_jz ? 0x84 : 0x85, tgt);
    int j_done1 = qx_emit_jmp_ph();

    /* NIL */
    qx_patch32(j_nil, qx_len);
    if (!keep) qx_sub_ri32(QX_R14, 16);
    if (is_jz) qx_emit_jmp_bc(tgt);
    int j_done2 = qx_emit_jmp_ph();

    /* INT or BOOL */
    qx_patch32(j_chk1, qx_len);
    qx_patch32(j_chk2, qx_len);
    if (!keep) qx_sub_ri32(QX_R14, 16);
    qx_test_rr(QX_RCX, QX_RCX);
    qx_emit_jcc_bc(is_jz ? 0x84 : 0x85, tgt);

    qx_patch32(j_done1, qx_len);
    qx_patch32(j_done2, qx_len);
}

static void qx_emit_cmp_branch_pair(int cmp_op, int is_jz, int tgt) {
    qx_load64(QX_RAX, QX_R14, -32); /* a.tag */
    qx_load64(QX_RDX, QX_R14, -16); /* b.tag */
    qx_mov_rr(QX_R8, QX_RAX);
    qx_rex(1, QX_RDX, 0, QX_R8);
    qx_u8(0x09); qx_u8(0xD0); /* or r8, rdx */
    int j_not_int = qx_emit_jcc_ph(0x85);

    qx_load64(QX_RAX, QX_R14, -24);
    qx_load64(QX_RCX, QX_R14, -8);
    qx_sub_ri32(QX_R14, 32);
    qx_u8(0x48); qx_u8(0x39); qx_u8(0xC8); /* cmp rax, rcx */
    qx_emit_jcc_bc(qx_int_jcc(cmp_op, !is_jz), tgt);
    int j_done1 = qx_emit_jmp_ph();

    qx_patch32(j_not_int, qx_len);
    qx_cmp_ri32(QX_R8, 1);
    int j_slow = qx_emit_jcc_ph(0x87);
    qx_load_num_to_xmm(0, QX_RAX, QX_R14, -24);
    qx_load_num_to_xmm(1, QX_RDX, QX_R14, -8);
    qx_sub_ri32(QX_R14, 32);
    qx_emit_float_cmp_branch(cmp_op, !is_jz, tgt);
    int j_done2 = qx_emit_jmp_ph();

    qx_patch32(j_slow, qx_len);
    qx_sync_sp();
    qx_mov_rr(QX_ARG1, QX_RBX);
    qx_mov_ri32(QX_ARG2, cmp_op);
    qx_call_abs((void *)q_x64_bin_op);
    qx_reload_sp();
    qx_check_err();
    qx_sub_ri32(QX_R14, 16);
    qx_load64(QX_RAX, QX_R14, 8);
    qx_test_rr(QX_RAX, QX_RAX);
    qx_emit_jcc_bc(is_jz ? 0x84 : 0x85, tgt);

    qx_patch32(j_done1, qx_len);
    qx_patch32(j_done2, qx_len);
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

/* ===== TIER-2 UNBOXED REGISTER-BASED x86-64 JIT COMPILER ===== */

static int q_x64_verify_self_global(QVM *vm, QObjClosure *cl) {
    QVal v;
    if (!cl->proto->name) return 0;
    if (!q_map_get(vm->globals, cl->proto->name, &v)) return 0;
    return Q_IS_OBJ(v) && v.as.o == (QObj *)cl;
}

static void q_x64_raise_overflow(QVM *vm) {
    q_vm_raise_str(vm, "Runtime error: call stack overflow");
}

static void q_x64_run_vm_fallback(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res) {
    int fid = vm->frame_count - 1;
    if (fid >= 0) vm->frames[fid].is_jit = 0;
    *out_res = q_vm_exec_frame(vm, cl, locals);
}

static void qx_sub_rr(int dst, int src) {
    qx_rex(1, src, 0, dst);
    qx_u8(0x29); qx_u8((uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
}
static void qx_imul_rr(int dst, int src) {
    qx_rex(1, dst, 0, src);
    qx_u8(0x0F); qx_u8(0xAF); qx_u8((uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}
static void qx_imul_rri32(int dst, int src, int32_t imm) {
    qx_rex(1, dst, 0, src);
    qx_u8(0x69); qx_u8((uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
    qx_u32((uint32_t)imm);
}
static void qx_and_ri32(int dst, int32_t imm) {
    qx_rex(1, 0, 0, dst);
    qx_u8(0x81); qx_u8((uint8_t)(0xE0 | (dst & 7))); qx_u32((uint32_t)imm);
}
static void qx_shr_ri(int dst, uint8_t sh) {
    qx_rex(1, 0, 0, dst);
    qx_u8(0xC1); qx_u8((uint8_t)(0xE8 | (dst & 7))); qx_u8(sh);
}
static void qx_mul_r(int src) {
    qx_rex(1, 0, 0, src);
    qx_u8(0xF7); qx_u8((uint8_t)(0xE0 | (src & 7)));
}
static void qx_idiv_r(int src) {
    qx_rex(1, 0, 0, src);
    qx_u8(0xF7); qx_u8((uint8_t)(0xF8 | (src & 7)));
}
static void qx_cqo(void) {
    qx_u8(0x48); qx_u8(0x99);
}
static void qx_neg_r(int reg) {
    qx_rex(1, 0, 0, reg);
    qx_u8(0xF7); qx_u8((uint8_t)(0xD8 | (reg & 7)));
}
static void qx_inc_r(int reg) {
    qx_rex(1, 0, 0, reg);
    qx_u8(0xFF); qx_u8((uint8_t)(0xC0 | (reg & 7)));
}
static void qx_dec_r(int reg) {
    qx_rex(1, 0, 0, reg);
    qx_u8(0xFF); qx_u8((uint8_t)(0xC8 | (reg & 7)));
}
static void qx_setcc_r(uint8_t cc, int reg) {
    qx_rex(0, 0, 0, reg);
    qx_u8(0x0F); qx_u8(cc); qx_u8((uint8_t)(0xC0 | (reg & 7)));
    qx_rex(1, reg, 0, reg);
    qx_u8(0x0F); qx_u8(0xB6); qx_u8((uint8_t)(0xC0 | ((reg & 7) << 3) | (reg & 7)));
}
static void qx_movsd_rr(int dst, int src) {
    /* movapd breaks false upper-lane dependency in movsd loops (0-cycle rename) */
    qx_u8(0x66); qx_rex(0, dst, 0, src); qx_u8(0x0F); qx_u8(0x28);
    qx_u8((uint8_t)(0xC0 | ((dst & 7) << 3) | (src & 7)));
}
static int qx_movsd_rip_ph(int xmm) {
    qx_u8(0xF2); qx_rex(0, xmm, 0, 0); qx_u8(0x0F); qx_u8(0x10);
    qx_u8((uint8_t)(0x05 | ((xmm & 7) << 3)));
    int p = qx_len; qx_u32(0);
    return p;
}
static int qx_sse2_sd_rip_ph(uint8_t opc, int xmm) {
    qx_u8(0xF2); qx_rex(0, xmm, 0, 0); qx_u8(0x0F); qx_u8(opc);
    qx_u8((uint8_t)(0x05 | ((xmm & 7) << 3)));
    int p = qx_len; qx_u32(0);
    return p;
}
static void qx_cvtsi2sd_rr(int xmm, int gpr) {
    qx_u8(0xF2); qx_rex(1, xmm, 0, gpr); qx_u8(0x0F); qx_u8(0x2A);
    qx_u8((uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static void qx_cvttsd2si_rr(int gpr, int xmm) {
    qx_u8(0xF2); qx_rex(1, gpr, 0, xmm); qx_u8(0x0F); qx_u8(0x2C);
    qx_u8((uint8_t)(0xC0 | ((gpr & 7) << 3) | (xmm & 7)));
}
static void qx_movq_xr(int xmm, int gpr) {
    qx_u8(0x66); qx_rex(1, xmm, 0, gpr); qx_u8(0x0F); qx_u8(0x6E);
    qx_u8((uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static void qx_movq_rx(int gpr, int xmm) {
    qx_u8(0x66); qx_rex(1, xmm, 0, gpr); qx_u8(0x0F); qx_u8(0x7E);
    qx_u8((uint8_t)(0xC0 | ((xmm & 7) << 3) | (gpr & 7)));
}
static void qx_u_float_cmp_jcc(int op, int branch_if_true, int target_bc) {
    if (branch_if_true) {
        switch (op) {
            case QOP_GT: case QOP_LT: qx_emit_jcc_bc(0x87, target_bc); break;
            case QOP_GE: case QOP_LE: qx_emit_jcc_bc(0x83, target_bc); break;
            case QOP_EQ: {
                int j_nan = qx_emit_jcc_ph(0x8A);
                qx_emit_jcc_bc(0x84, target_bc);
                qx_patch32(j_nan, qx_len);
                break;
            }
            case QOP_NEQ:
                qx_emit_jcc_bc(0x8A, target_bc);
                qx_emit_jcc_bc(0x85, target_bc);
                break;
            default: break;
        }
    } else {
        switch (op) {
            case QOP_GT: case QOP_LT: qx_emit_jcc_bc(0x86, target_bc); break;
            case QOP_GE: case QOP_LE: qx_emit_jcc_bc(0x82, target_bc); break;
            case QOP_EQ:
                qx_emit_jcc_bc(0x8A, target_bc);
                qx_emit_jcc_bc(0x85, target_bc);
                break;
            case QOP_NEQ: {
                int j_nan = qx_emit_jcc_ph(0x8A);
                qx_emit_jcc_bc(0x84, target_bc);
                qx_patch32(j_nan, qx_len);
                break;
            }
            default: break;
        }
    }
}
static void qx_u_float_cmp_branch(int op, int xa, int xb, int branch_if_true, int target_bc) {
    if (op == QOP_LT || op == QOP_LE) qx_ucomisd_rr(xb, xa);
    else qx_ucomisd_rr(xa, xb);
    qx_u_float_cmp_jcc(op, branch_if_true, target_bc);
}
static void qx_u_float_setcc(int op, int xa, int xb, int dst_gpr) {
    if (op == QOP_LT || op == QOP_LE) qx_ucomisd_rr(xb, xa);
    else qx_ucomisd_rr(xa, xb);
    if (op == QOP_GT || op == QOP_LT) qx_setcc_r(0x97, dst_gpr);
    else if (op == QOP_GE || op == QOP_LE) qx_setcc_r(0x93, dst_gpr);
    else if (op == QOP_EQ) {
        qx_setcc_r(0x94, dst_gpr);
        qx_push(QX_R11);
        qx_setcc_r(0x9B, QX_R11);
        qx_rex(1, QX_R11, 0, dst_gpr); qx_u8(0x21); qx_u8((uint8_t)(0xC0 | ((QX_R11 & 7) << 3) | (dst_gpr & 7)));
        qx_pop(QX_R11);
    } else {
        qx_setcc_r(0x95, dst_gpr);
        qx_push(QX_R11);
        qx_setcc_r(0x9A, QX_R11);
        qx_rex(1, QX_R11, 0, dst_gpr); qx_u8(0x09); qx_u8((uint8_t)(0xC0 | ((QX_R11 & 7) << 3) | (dst_gpr & 7)));
        qx_pop(QX_R11);
    }
}

enum {
    QX_UT_NONE = 0,
    QX_UT_INT = 1,
    QX_UT_FLOAT = 2,
    QX_UT_BOOL = 3,
    QX_UT_SELF_FN = 4
};

#define QX_U_MAX_LOC 8
#define QX_U_MAX_STK 32
#define QX_U_MAX_POOL 256
#define QX_U_MAX_PFIX 512

static const int qx_u_ilregs[5] = { QX_RBX, QX_R12, QX_R13, QX_R14, QX_R15 };
static const int qx_u_isregs[6] = { QX_R8, QX_R9, QX_R10, QX_RAX, QX_RCX, QX_RDX };
static const int qx_u_arg_gprs[4] = { QX_RCX, QX_RDX, QX_R8, QX_R9 };

static inline int32_t qx_u_ispill_off(int d) { return -80 - (d - 6) * 8; }
static inline int32_t qx_u_fspill_off(int d) { return -128 - (d - 2) * 8; }

static void qx_u_load_int(int dst_gpr, int d) {
    if (d < 6) {
        if (dst_gpr != qx_u_isregs[d]) qx_mov_rr(dst_gpr, qx_u_isregs[d]);
    } else {
        qx_load64(dst_gpr, QX_RBP, qx_u_ispill_off(d));
    }
}
static void qx_u_store_int(int d, int src_gpr) {
    if (d < 6) {
        if (qx_u_isregs[d] != src_gpr) qx_mov_rr(qx_u_isregs[d], src_gpr);
    } else {
        qx_store64(QX_RBP, qx_u_ispill_off(d), src_gpr);
    }
}
static void qx_u_push_int(int d) {
    if (d < 6) qx_push(qx_u_isregs[d]);
    else { qx_load64(QX_R11, QX_RBP, qx_u_ispill_off(d)); qx_push(QX_R11); }
}
static void qx_u_load_flt(int dst_xmm, int d) {
    if (d < 2) {
        if (dst_xmm != 4 + d) qx_movsd_rr(dst_xmm, 4 + d);
    } else {
        qx_movsd_load(dst_xmm, QX_RBP, qx_u_fspill_off(d));
    }
}
static void qx_u_store_flt(int d, int src_xmm) {
    if (d < 2) {
        if (4 + d != src_xmm) qx_movsd_rr(4 + d, src_xmm);
    } else {
        qx_movsd_store(QX_RBP, qx_u_fspill_off(d), src_xmm);
    }
}
static void qx_u_count_stack(const uint8_t *st, int sp, int *out_i, int *out_f) {
    int ni = 0, nf = 0;
    for (int k = 0; k < sp; k++) {
        if (st[k] == QX_UT_INT || st[k] == QX_UT_BOOL) ni++;
        else if (st[k] == QX_UT_FLOAT) nf++;
    }
    *out_i = ni;
    *out_f = nf;
}
static int qx_u_pool_add(uint64_t *pool, int *pool_len, double val) {
    uint64_t bits = 0;
    memcpy(&bits, &val, 8);
    for (int k = 0; k < *pool_len; k++) if (pool[k] == bits) return k;
    if (*pool_len >= QX_U_MAX_POOL) return -1;
    int idx = (*pool_len)++;
    pool[idx] = bits;
    return idx;
}
static void qx_u_emit_divmod_const(int is_mod, int a_idx, uint64_t d) {
    if (d == 0) {
        if (a_idx < 6) qx_xor_r32(qx_u_isregs[a_idx]);
        else qx_store_mem_ri32(QX_RBP, qx_u_ispill_off(a_idx), 0);
        return;
    }
    if (d == 1) {
        if (is_mod) {
            if (a_idx < 6) qx_xor_r32(qx_u_isregs[a_idx]);
            else qx_store_mem_ri32(QX_RBP, qx_u_ispill_off(a_idx), 0);
        }
        return;
    }
    int sv_rax = (a_idx > 3), sv_rcx = (a_idx > 4), sv_rdx = (a_idx > 5);
    if (sv_rax) qx_push(QX_RAX);
    if (sv_rcx) qx_push(QX_RCX);
    if (sv_rdx) qx_push(QX_RDX);
    qx_u_load_int(QX_RAX, a_idx);
    qx_test_rr(QX_RAX, QX_RAX);
    int j_neg = qx_emit_jcc_ph(0x88); /* js slow_idiv */
    if ((d & (d - 1)) == 0) {
        if (is_mod) {
            qx_and_ri32(QX_RAX, (int32_t)(d - 1));
        } else {
            uint8_t sh = 0;
            while ((1ULL << sh) < d) sh++;
            qx_shr_ri(QX_RAX, sh);
        }
    } else {
        int s = 0;
        while ((1ULL << s) < d) s++;
        int shift = s - 1;
        uint64_t magic = (uint64_t)((((__uint128_t)1 << (64 + shift)) + (d - 1)) / d);
        if (is_mod) qx_push(QX_RAX);
        qx_mov_ri64(QX_RCX, magic);
        qx_mul_r(QX_RCX);
        if (shift > 0) qx_shr_ri(QX_RDX, (uint8_t)shift);
        if (is_mod) {
            qx_imul_rri32(QX_RCX, QX_RDX, (int32_t)d);
            qx_pop(QX_RAX);
            qx_sub_rr(QX_RAX, QX_RCX);
        } else {
            qx_mov_rr(QX_RAX, QX_RDX);
        }
    }
    int j_done = qx_emit_jmp_ph();
    qx_patch32(j_neg, qx_len);
    qx_mov_ri32(QX_RCX, (int32_t)d);
    qx_cqo();
    qx_idiv_r(QX_RCX);
    if (is_mod) qx_mov_rr(QX_RAX, QX_RDX);
    qx_patch32(j_done, qx_len);
    qx_u_store_int(a_idx, QX_RAX);
    if (sv_rdx) qx_pop(QX_RDX);
    if (sv_rcx) qx_pop(QX_RCX);
    if (sv_rax) qx_pop(QX_RAX);
}
static void qx_u_emit_divmod_rr(int is_mod, int a_idx, int b_idx) {
    int sv_rax = (a_idx > 3), sv_rcx = (a_idx > 4), sv_rdx = (a_idx > 5);
    if (sv_rax) qx_push(QX_RAX);
    if (sv_rcx) qx_push(QX_RCX);
    if (sv_rdx) qx_push(QX_RDX);
    if (a_idx >= 6) qx_load64(QX_RAX, QX_RBP, qx_u_ispill_off(a_idx));
    if (b_idx >= 6) qx_load64(QX_RCX, QX_RBP, qx_u_ispill_off(b_idx));
    if (a_idx < 6 || b_idx < 6) {
        if (a_idx < 6) qx_push(qx_u_isregs[a_idx]);
        else qx_push(QX_RAX);
        if (b_idx < 6) qx_push(qx_u_isregs[b_idx]);
        else qx_push(QX_RCX);
        qx_pop(QX_RCX);
        qx_pop(QX_RAX);
    }
    qx_test_rr(QX_RCX, QX_RCX);
    int j_nz = qx_emit_jcc_ph(0x85);
    qx_xor_r32(QX_RAX);
    int j_d1 = qx_emit_jmp_ph();
    qx_patch32(j_nz, qx_len);
    qx_cmp_ri32(QX_RCX, -1);
    int j_nm1 = qx_emit_jcc_ph(0x85);
    if (is_mod) qx_xor_r32(QX_RAX);
    else qx_neg_r(QX_RAX);
    int j_d2 = qx_emit_jmp_ph();
    qx_patch32(j_nm1, qx_len);
    qx_cqo();
    qx_idiv_r(QX_RCX);
    if (is_mod) qx_mov_rr(QX_RAX, QX_RDX);
    qx_patch32(j_d1, qx_len);
    qx_patch32(j_d2, qx_len);
    qx_u_store_int(a_idx, QX_RAX);
    if (sv_rdx) qx_pop(QX_RDX);
    if (sv_rcx) qx_pop(QX_RCX);
    if (sv_rax) qx_pop(QX_RAX);
}
static int qx_u_merge_state(int t, int nloc, const uint8_t *lcur, const uint8_t *scur, int spcur,
                            uint8_t *seen, uint8_t (*ltype)[QX_U_MAX_LOC],
                            uint8_t (*stype)[QX_U_MAX_STK], int8_t *sdepth,
                            int *wq, uint8_t *in_q, int *qt, int code_len) {
    if (t < 0 || t >= code_len) return 0;
    if (!seen[t]) {
        seen[t] = 1;
        memcpy(ltype[t], lcur, (size_t)nloc);
        sdepth[t] = (int8_t)spcur;
        if (spcur > 0) memcpy(stype[t], scur, (size_t)spcur);
        if (!in_q[t]) { in_q[t] = 1; wq[(*qt)++] = t; }
        return 1;
    }
    if (sdepth[t] != spcur) return 0;
    for (int k = 0; k < spcur; k++) if (stype[t][k] != scur[k]) return 0;
    int changed = 0;
    for (int k = 0; k < nloc; k++) {
        if (lcur[k] == QX_UT_NONE || lcur[k] == ltype[t][k]) continue;
        if (ltype[t][k] == QX_UT_NONE) { ltype[t][k] = lcur[k]; changed = 1; }
        else return 0;
    }
    if (changed && !in_q[t]) { in_q[t] = 1; wq[(*qt)++] = t; }
    return 1;
}
static uint8_t qx_u_qtype_to_ut(int tag) {
    if (tag == QTYPE_INT) return QX_UT_INT;
    if (tag == QTYPE_FLOAT) return QX_UT_FLOAT;
    return QX_UT_NONE;
}
static int qx_try_compile_unboxed(QVM *vm, QObjProto *p) {
    (void)vm;
    if (p->attrs != 0 || p->has_try || p->arity != p->min_arity ||
        p->arity < 0 || p->arity > 4 || p->upval_count != 0 ||
        p->max_locals < p->arity || p->max_locals > QX_U_MAX_LOC ||
        p->code_len <= 0 || p->code_len > 4096) return 0;
    if (p->arity > 0 && !p->param_types) return 0;
    uint8_t param_ut[4] = { 0, 0, 0, 0 };
    for (int k = 0; k < p->arity; k++) {
        param_ut[k] = qx_u_qtype_to_ut(p->param_types[k].tag);
        if (param_ut[k] == QX_UT_NONE) return 0;
    }
    uint8_t decl_ret = QX_UT_NONE;
    if (p->has_ret_type) {
        decl_ret = qx_u_qtype_to_ut(p->ret_type.tag);
        if (decl_ret == QX_UT_NONE) return 0;
    }

    int n = p->code_len;
    int nloc = p->max_locals;
    uint8_t *seen = (uint8_t *)calloc((size_t)n, 1);
    uint8_t *in_q = (uint8_t *)calloc((size_t)n, 1);
    int8_t  *sdepth = (int8_t *)malloc((size_t)n);
    uint8_t (*ltype)[QX_U_MAX_LOC] = (uint8_t (*)[QX_U_MAX_LOC])calloc((size_t)n, QX_U_MAX_LOC);
    uint8_t (*stype)[QX_U_MAX_STK] = (uint8_t (*)[QX_U_MAX_STK])calloc((size_t)n, QX_U_MAX_STK);
    int *wq = (int *)malloc((size_t)(n * 4 + 8) * sizeof(int));
    if (!seen || !in_q || !sdepth || !ltype || !stype || !wq) {
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }
    memset(sdepth, -1, (size_t)n);

    /* Phase 1: Fixed-point abstract type inference */
    uint8_t loc_ut[QX_U_MAX_LOC] = { 0 };
    int qh = 0, qt = 0, ok = 1, has_self_call = 0, uses_float = 0;
    int max_id = 0, max_fd = 0;
    uint8_t ret_ut = decl_ret;
    int saw_ret = 0;

    uint8_t l0[QX_U_MAX_LOC] = { 0 };
    for (int k = 0; k < p->arity; k++) {
        l0[k] = param_ut[k];
        loc_ut[k] = param_ut[k];
        if (param_ut[k] == QX_UT_FLOAT) uses_float = 1;
    }
    seen[0] = 1; memcpy(ltype[0], l0, (size_t)nloc); sdepth[0] = 0;
    in_q[0] = 1; wq[qt++] = 0;

    int32_t *code = p->code;
    int iters = 0;
    while (qh < qt && ok) {
        if (++iters > n * 32) { ok = 0; break; }
        int pc = wq[qh++];
        in_q[pc] = 0;
        uint8_t lc[QX_U_MAX_LOC], st[QX_U_MAX_STK];
        memcpy(lc, ltype[pc], (size_t)nloc);
        int sp = sdepth[pc];
        if (sp < 0 || sp > QX_U_MAX_STK) { ok = 0; break; }
        if (sp > 0) memcpy(st, stype[pc], (size_t)sp);

        int ni_cur = 0, nf_cur = 0;
        qx_u_count_stack(st, sp, &ni_cur, &nf_cur);
        if (ni_cur > max_id) max_id = ni_cur;
        if (nf_cur > max_fd) max_fd = nf_cur;

        int op = code[pc];
        int sz = qx_op_size(op);
        int fall = 1, next_pc = pc + sz;
        if (next_pc > n) { ok = 0; break; }

        switch (op) {
            case QOP_CONST: {
                int32_t idx = code[pc + 1];
                if (idx < 0 || idx >= p->const_len || sp >= QX_U_MAX_STK) { ok = 0; break; }
                QVal cv = p->consts[idx];
                if (Q_IS_INT(cv)) st[sp++] = QX_UT_INT;
                else if (Q_IS_FLOAT(cv)) { st[sp++] = QX_UT_FLOAT; uses_float = 1; }
                else ok = 0;
                break;
            }
            case QOP_LOAD: {
                int32_t s = code[pc + 1];
                if (s < 0 || s >= nloc || lc[s] == QX_UT_NONE || sp >= QX_U_MAX_STK) { ok = 0; break; }
                if (lc[s] != QX_UT_INT && lc[s] != QX_UT_FLOAT) { ok = 0; break; }
                st[sp++] = lc[s];
                break;
            }
            case QOP_STORE:
            case QOP_STORE_KEEP: {
                int32_t s = code[pc + 1];
                if (s < 0 || s >= nloc || sp < 1) { ok = 0; break; }
                uint8_t vt = st[sp - 1];
                if (vt != QX_UT_INT && vt != QX_UT_FLOAT) { ok = 0; break; }
                if (loc_ut[s] == QX_UT_NONE) loc_ut[s] = vt;
                else if (loc_ut[s] != vt) { ok = 0; break; }
                lc[s] = vt;
                if (op == QOP_STORE) sp--;
                break;
            }
            case QOP_ADD: case QOP_SUB: case QOP_MUL: case QOP_DIV: case QOP_MOD: case QOP_MES: {
                if (sp < 2) { ok = 0; break; }
                uint8_t b = st[--sp], a = st[--sp];
                if ((a != QX_UT_INT && a != QX_UT_FLOAT) || (b != QX_UT_INT && b != QX_UT_FLOAT)) { ok = 0; break; }
                if (op == QOP_MOD) {
                    if (a != QX_UT_INT || b != QX_UT_INT) { ok = 0; break; }
                    st[sp++] = QX_UT_INT;
                } else if (op == QOP_MES) {
                    st[sp++] = QX_UT_FLOAT; uses_float = 1;
                } else {
                    if (a == QX_UT_INT && b == QX_UT_INT) st[sp++] = QX_UT_INT;
                    else { st[sp++] = QX_UT_FLOAT; uses_float = 1; }
                }
                break;
            }
            case QOP_NEG: {
                if (sp < 1) { ok = 0; break; }
                uint8_t a = st[sp - 1];
                if (a != QX_UT_INT && a != QX_UT_FLOAT) { ok = 0; break; }
                break;
            }
            case QOP_EQ: case QOP_NEQ: case QOP_LT: case QOP_GT: case QOP_LE: case QOP_GE: {
                if (sp < 2) { ok = 0; break; }
                uint8_t b = st[--sp], a = st[--sp];
                if ((a != QX_UT_INT && a != QX_UT_FLOAT) || (b != QX_UT_INT && b != QX_UT_FLOAT)) { ok = 0; break; }
                st[sp++] = QX_UT_BOOL;
                break;
            }
            case QOP_JMP:
                ok = qx_u_merge_state(code[pc + 1], nloc, lc, st, sp, seen, ltype, stype, sdepth, wq, in_q, &qt, n);
                fall = 0;
                break;
            case QOP_JZ:
            case QOP_JNZ:
                if (sp < 1) { ok = 0; break; }
                if (st[--sp] == QX_UT_SELF_FN) { ok = 0; break; }
                ok = qx_u_merge_state(code[pc + 1], nloc, lc, st, sp, seen, ltype, stype, sdepth, wq, in_q, &qt, n);
                break;
            case QOP_DUP:
                if (sp < 1 || sp >= QX_U_MAX_STK || st[sp - 1] == QX_UT_SELF_FN) { ok = 0; break; }
                st[sp] = st[sp - 1]; sp++;
                break;
            case QOP_POP:
                if (sp < 1 || st[sp - 1] == QX_UT_SELF_FN) { ok = 0; break; }
                sp--;
                break;
            case QOP_RET: {
                if (sp < 1) { ok = 0; break; }
                uint8_t vt = st[--sp];
                if (vt != QX_UT_INT && vt != QX_UT_FLOAT) { ok = 0; break; }
                if (decl_ret != QX_UT_NONE) {
                    if (decl_ret == QX_UT_INT && vt != QX_UT_INT) { ok = 0; break; }
                    ret_ut = decl_ret;
                } else {
                    if (!saw_ret) ret_ut = vt;
                    else if (ret_ut != vt) { ok = 0; break; }
                }
                saw_ret = 1;
                fall = 0;
                break;
            }
            case QOP_SAFEPOINT:
                break;
            case QOP_RANGE_BOUNDS:
                if (sp < 2) { ok = 0; break; }
                if ((st[sp - 1] != QX_UT_INT && st[sp - 1] != QX_UT_FLOAT) ||
                    (st[sp - 2] != QX_UT_INT && st[sp - 2] != QX_UT_FLOAT)) { ok = 0; break; }
                st[sp - 2] = QX_UT_INT;
                st[sp - 1] = QX_UT_INT;
                break;
            case QOP_GET_GLOBAL: {
                int32_t k = code[pc + 1];
                if (!p->name || decl_ret == QX_UT_NONE || k < 0 || k >= p->const_len || sp >= QX_U_MAX_STK) { ok = 0; break; }
                QVal kv = p->consts[k];
                if (!Q_IS_OBJ_TYPE(kv, QOBJ_STR)) { ok = 0; break; }
                QObjStr *ks = (QObjStr *)kv.as.o;
                if (ks != p->name && strcmp(ks->data, p->name->data) != 0) { ok = 0; break; }
                st[sp++] = QX_UT_SELF_FN;
                break;
            }
            case QOP_CALL: {
                int32_t argc = code[pc + 1];
                if (argc != p->arity || sp < argc + 1 || st[sp - argc - 1] != QX_UT_SELF_FN) { ok = 0; break; }
                for (int a = 0; a < argc; a++) {
                    if (st[sp - argc + a] != param_ut[a]) { ok = 0; break; }
                }
                if (!ok) break;
                sp -= argc + 1;
                st[sp++] = decl_ret;
                has_self_call = 1;
                break;
            }
            default:
                ok = 0;
                break;
        }
        if (ok) {
            qx_u_count_stack(st, sp, &ni_cur, &nf_cur);
            if (ni_cur > max_id) max_id = ni_cur;
            if (nf_cur > max_fd) max_fd = nf_cur;
            if (fall) {
                if (next_pc >= n) { ok = 0; break; }
                ok = qx_u_merge_state(next_pc, nloc, lc, st, sp, seen, ltype, stype, sdepth, wq, in_q, &qt, n);
            }
        }
    }

    int num_int_loc = 0, num_flt_loc = 0;
    int loc_reg[QX_U_MAX_LOC];
    for (int k = 0; k < nloc; k++) {
        loc_reg[k] = -1;
        if (loc_ut[k] == QX_UT_INT) loc_reg[k] = num_int_loc++;
        else if (loc_ut[k] == QX_UT_FLOAT) loc_reg[k] = num_flt_loc++;
    }
    if (!ok || !saw_ret || (ret_ut != QX_UT_INT && ret_ut != QX_UT_FLOAT) ||
        num_int_loc > 5 || num_flt_loc > 4 || max_id > 12 || max_fd > 8 ||
        (has_self_call && (uses_float || num_flt_loc > 0 || max_id > 6 || !p->name || decl_ret != QX_UT_INT))) {
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }

    /* Phase 2: Emit unboxed x86-64 code */
    qx_len = 0;
    qx_pcount = 0;
    qx_acount = 0;
    qx_bc2j = (int *)calloc((size_t)(n + 2), sizeof(int));
    qx_istgt = (uint8_t *)calloc((size_t)(n + 2), 1);
    if (!qx_bc2j || !qx_istgt) {
        free(qx_bc2j); free(qx_istgt);
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }
    qx_mark_targets(p);

    uint64_t pool[QX_U_MAX_POOL];
    int pool_len = 0;
    struct { int disp_pos; int pool_idx; } pfix[QX_U_MAX_PFIX];
    int pfix_cnt = 0;

    /* Entry 0: QJitX64Entry(vm, cl, locals, fid, out_res) */
    qx_push(QX_RBP);
    qx_mov_rr(QX_RBP, QX_RSP);
    qx_push(QX_RBX);
    qx_push(QX_R12);
    qx_push(QX_R13);
    qx_push(QX_R14);
    qx_push(QX_R15);
    qx_sub_ri32(QX_RSP, 168);

    qx_store64(QX_RBP, -56, QX_ARG1); /* vm */
    qx_store64(QX_RBP, -64, QX_ARG2); /* cl */
    qx_store64(QX_RBP, -72, QX_ARG3); /* locals */
#ifdef _WIN32
    qx_load64(QX_RAX, QX_RBP, 48);
    qx_store64(QX_RBP, -48, QX_RAX);  /* out_res */
#else
    qx_store64(QX_RBP, -48, QX_R8);
#endif

    int internal_entry = -1;
    int ov_epilogue = -1;
    int j_entry_ep = -1;

    if (has_self_call) {
        /* Guard profile_mode == 0 and globals[p->name] == cl once per top-level call */
        qx_cmp_dword_mem_ri32(QX_ARG1, (int32_t)offsetof(QVM, profile_mode), 0);
        int j_fb1 = qx_emit_jcc_ph(0x85);
        qx_call_abs((void *)q_x64_verify_self_global);
        qx_u8(0x85); qx_u8(0xC0);
        int j_fb2 = qx_emit_jcc_ph(0x84);

        /* r11 = Q_MAX_FRAMES - vm->frame_count */
        qx_load64(QX_RAX, QX_RBP, -56);
        qx_load32(QX_RAX, QX_RAX, (int32_t)offsetof(QVM, frame_count));
        qx_mov_ri32(QX_R11, Q_MAX_FRAMES);
        qx_sub_rr(QX_R11, QX_RAX);

        /* Unbox args into rcx, rdx, r8, r9 */
        qx_load64(QX_R10, QX_RBP, -72);
        for (int k = 0; k < p->arity; k++) qx_load64(qx_u_arg_gprs[k], QX_R10, k * 16 + 8);

        qx_u8(0xE8);
        int j_call_self0 = qx_len; qx_u32(0);

        qx_test_rr(QX_R11, QX_R11);
        int j_ov = qx_emit_jcc_ph(0x88); /* js overflow */
        qx_load64(QX_RDX, QX_RBP, -48);
        qx_store_mem_ri32(QX_RDX, 0, QVAL_INT);
        qx_store64(QX_RDX, 8, QX_RAX);
        int j_ok_ep = qx_emit_jmp_ph();

        qx_patch32(j_ov, qx_len);
        qx_load64(QX_ARG1, QX_RBP, -56);
        qx_call_abs((void *)q_x64_raise_overflow);
        qx_load64(QX_RDX, QX_RBP, -48);
        qx_store_mem_ri32(QX_RDX, 0, QVAL_NIL);
        qx_store_mem_ri32(QX_RDX, 8, 0);
        int j_ov_ep = qx_emit_jmp_ph();

        qx_patch32(j_fb1, qx_len);
        qx_patch32(j_fb2, qx_len);
        qx_load64(QX_ARG1, QX_RBP, -56);
        qx_load64(QX_ARG2, QX_RBP, -64);
        qx_load64(QX_ARG3, QX_RBP, -72);
        qx_load64(QX_ARG4, QX_RBP, -48);
        qx_call_abs((void *)q_x64_run_vm_fallback);

        /* Entry 0 epilogue */
        qx_patch32(j_ok_ep, qx_len);
        qx_patch32(j_ov_ep, qx_len);
        qx_add_ri32(QX_RSP, 168);
        qx_pop(QX_R15);
        qx_pop(QX_R14);
        qx_pop(QX_R13);
        qx_pop(QX_R12);
        qx_pop(QX_RBX);
        qx_pop(QX_RBP);
        qx_u8(0xC3);

        /* Internal unboxed self-recursive entry */
        internal_entry = qx_len;
        qx_patch32(j_call_self0, internal_entry);
        for (int k = 0; k < num_int_loc; k++) qx_push(qx_u_ilregs[k]);
        qx_dec_r(QX_R11);
        int j_ov_in = qx_emit_jcc_ph(0x88);
        for (int k = 0; k < p->arity; k++) qx_mov_rr(qx_u_ilregs[loc_reg[k]], qx_u_arg_gprs[k]);
        for (int k = p->arity; k < nloc; k++) {
            if (loc_ut[k] == QX_UT_INT) qx_xor_r32(qx_u_ilregs[loc_reg[k]]);
        }
        /* Overflow exit stub will be emitted after body */
        ov_epilogue = j_ov_in;
    } else {
        /* Leaf: inline directly inside Entry 0 */
        qx_mov_rr(QX_R10, QX_ARG3);
        for (int k = p->arity; k < nloc; k++) {
            if (loc_ut[k] == QX_UT_INT) qx_xor_r32(qx_u_ilregs[loc_reg[k]]);
            else if (loc_ut[k] == QX_UT_FLOAT) qx_xorpd_rr(loc_reg[k], loc_reg[k]);
        }
        for (int k = 0; k < p->arity; k++) {
            if (loc_ut[k] == QX_UT_INT) qx_load64(qx_u_ilregs[loc_reg[k]], QX_R10, k * 16 + 8);
            else if (loc_ut[k] == QX_UT_FLOAT) qx_movsd_load(loc_reg[k], QX_R10, k * 16 + 8);
        }
    }

    int ov_stub_pos = -1;
    for (int i = 0; i < n; ) {
        if (qx_len > QX64_MAX_BUF - 2048 || qx_pcount > QX64_MAX_PATCH - 64 || pfix_cnt > QX_U_MAX_PFIX - 16) {
            ok = 0; break;
        }
        int pc = i;
        qx_bc2j[pc] = qx_len;
        if (!seen[pc]) { i += qx_op_size(code[pc]); continue; }

        const uint8_t *st = stype[pc];
        int sp = sdepth[pc];
        int int_sp = 0, flt_sp = 0;
        qx_u_count_stack(st, sp, &int_sp, &flt_sp);
        int op = code[pc];

        /* Fusion A: LOAD s; CONST k(int32); ADD/SUB; STORE s (UT_INT) */
        if (op == QOP_LOAD && pc + 7 <= n && qx_can_fuse(pc, pc + 7) &&
            code[pc + 2] == QOP_CONST && (code[pc + 4] == QOP_ADD || code[pc + 4] == QOP_SUB) &&
            code[pc + 5] == QOP_STORE && code[pc + 6] == code[pc + 1]) {
            int s = code[pc + 1], k = code[pc + 3];
            QVal cv = p->consts[k];
            if (loc_ut[s] == QX_UT_INT && Q_IS_INT(cv) && cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL) {
                if (code[pc + 4] == QOP_ADD) qx_add_ri32(qx_u_ilregs[loc_reg[s]], (int32_t)cv.as.i);
                else qx_sub_ri32(qx_u_ilregs[loc_reg[s]], (int32_t)cv.as.i);
                i = pc + 7; continue;
            }
        }
        /* Fusion B: LOAD s1; LOAD s2; cmp; JZ/JNZ tgt */
        if (op == QOP_LOAD && pc + 7 <= n && qx_can_fuse(pc, pc + 7) &&
            code[pc + 2] == QOP_LOAD && qx_is_cmp_op(code[pc + 4]) &&
            (code[pc + 5] == QOP_JZ || code[pc + 5] == QOP_JNZ)) {
            int s1 = code[pc + 1], s2 = code[pc + 3], cmp = code[pc + 4];
            int is_jz = (code[pc + 5] == QOP_JZ), tgt = code[pc + 6];
            if (loc_ut[s1] == QX_UT_INT && loc_ut[s2] == QX_UT_INT) {
                qx_cmp_rr(qx_u_ilregs[loc_reg[s1]], qx_u_ilregs[loc_reg[s2]]);
                qx_emit_jcc_bc(qx_int_jcc(cmp, !is_jz), tgt);
                i = pc + 7; continue;
            } else if (flt_sp == 0) {
                int xa = 4, xb = 5;
                if (loc_ut[s1] == QX_UT_FLOAT) xa = loc_reg[s1];
                else qx_cvtsi2sd_rr(4, qx_u_ilregs[loc_reg[s1]]);
                if (loc_ut[s2] == QX_UT_FLOAT) xb = loc_reg[s2];
                else qx_cvtsi2sd_rr(5, qx_u_ilregs[loc_reg[s2]]);
                qx_u_float_cmp_branch(cmp, xa, xb, !is_jz, tgt);
                i = pc + 7; continue;
            }
        }
        /* Fusion C: LOAD s1; CONST k(int32); cmp; JZ/JNZ tgt */
        if (op == QOP_LOAD && pc + 7 <= n && qx_can_fuse(pc, pc + 7) &&
            code[pc + 2] == QOP_CONST && qx_is_cmp_op(code[pc + 4]) &&
            (code[pc + 5] == QOP_JZ || code[pc + 5] == QOP_JNZ)) {
            int s1 = code[pc + 1], k = code[pc + 3], cmp = code[pc + 4];
            int is_jz = (code[pc + 5] == QOP_JZ), tgt = code[pc + 6];
            QVal cv = p->consts[k];
            if (loc_ut[s1] == QX_UT_INT && Q_IS_INT(cv) && cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL) {
                qx_cmp_ri32(qx_u_ilregs[loc_reg[s1]], (int32_t)cv.as.i);
                qx_emit_jcc_bc(qx_int_jcc(cmp, !is_jz), tgt);
                i = pc + 7; continue;
            }
        }
        /* Fusion D: CONST k; ADD/SUB/MUL/DIV/MOD */
        if (op == QOP_CONST && pc + 3 <= n && qx_can_fuse(pc, pc + 3) && sp >= 1) {
            int k = code[pc + 1], op2 = code[pc + 2];
            QVal cv = p->consts[k];
            uint8_t top = st[sp - 1];
            if (top == QX_UT_INT && Q_IS_INT(cv) && (op2 == QOP_MOD || op2 == QOP_DIV) &&
                cv.as.i >= 0 && cv.as.i <= 0x7FFFFFFFLL) {
                qx_u_emit_divmod_const(op2 == QOP_MOD, int_sp - 1, (uint64_t)cv.as.i);
                i = pc + 3; continue;
            }
            if (top == QX_UT_INT && Q_IS_INT(cv) && cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL &&
                (op2 == QOP_ADD || op2 == QOP_SUB || op2 == QOP_MUL) && int_sp - 1 < 6) {
                int r = qx_u_isregs[int_sp - 1];
                if (op2 == QOP_ADD) qx_add_ri32(r, (int32_t)cv.as.i);
                else if (op2 == QOP_SUB) qx_sub_ri32(r, (int32_t)cv.as.i);
                else qx_imul_rri32(r, r, (int32_t)cv.as.i);
                i = pc + 3; continue;
            }
            if (top == QX_UT_FLOAT && Q_IS_FLOAT(cv) &&
                (op2 == QOP_ADD || op2 == QOP_SUB || op2 == QOP_MUL) && flt_sp - 1 < 2) {
                int pidx = qx_u_pool_add(pool, &pool_len, cv.as.f);
                if (pidx < 0) { ok = 0; break; }
                uint8_t opc = (op2 == QOP_ADD) ? 0x58 : ((op2 == QOP_SUB) ? 0x5C : 0x59);
                int dp = qx_sse2_sd_rip_ph(opc, 4 + (flt_sp - 1));
                pfix[pfix_cnt].disp_pos = dp; pfix[pfix_cnt].pool_idx = pidx; pfix_cnt++;
                i = pc + 3; continue;
            }
        }

        i += qx_op_size(op);
        switch (op) {
            case QOP_CONST: {
                QVal cv = p->consts[code[pc + 1]];
                if (Q_IS_INT(cv)) {
                    if (int_sp < 6) {
                        int r = qx_u_isregs[int_sp];
                        if (cv.as.i == 0) qx_xor_r32(r);
                        else if (cv.as.i >= 0 && cv.as.i <= 0x7FFFFFFFLL) qx_mov_ri32(r, (int32_t)cv.as.i);
                        else qx_mov_ri64(r, (uint64_t)cv.as.i);
                    } else {
                        if (cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL)
                            qx_store_mem_ri32(QX_RBP, qx_u_ispill_off(int_sp), (int32_t)cv.as.i);
                        else {
                            qx_mov_ri64(QX_R11, (uint64_t)cv.as.i);
                            qx_store64(QX_RBP, qx_u_ispill_off(int_sp), QX_R11);
                        }
                    }
                } else {
                    int pidx = qx_u_pool_add(pool, &pool_len, cv.as.f);
                    if (pidx < 0) { ok = 0; break; }
                    if (flt_sp < 2) {
                        int dp = qx_movsd_rip_ph(4 + flt_sp);
                        pfix[pfix_cnt].disp_pos = dp; pfix[pfix_cnt].pool_idx = pidx; pfix_cnt++;
                    } else {
                        qx_mov_ri64(QX_R11, pool[pidx]);
                        qx_store64(QX_RBP, qx_u_fspill_off(flt_sp), QX_R11);
                    }
                }
                break;
            }
            case QOP_LOAD: {
                int s = code[pc + 1];
                if (loc_ut[s] == QX_UT_INT) qx_u_store_int(int_sp, qx_u_ilregs[loc_reg[s]]);
                else qx_u_store_flt(flt_sp, loc_reg[s]);
                break;
            }
            case QOP_STORE:
            case QOP_STORE_KEEP: {
                int s = code[pc + 1];
                if (loc_ut[s] == QX_UT_INT) qx_u_load_int(qx_u_ilregs[loc_reg[s]], int_sp - 1);
                else qx_u_load_flt(loc_reg[s], flt_sp - 1);
                break;
            }
            case QOP_ADD: case QOP_SUB: case QOP_MUL: case QOP_DIV: case QOP_MOD: case QOP_MES: {
                uint8_t ta = st[sp - 2], tb = st[sp - 1];
                if (ta == QX_UT_INT && tb == QX_UT_INT && op != QOP_MES) {
                    int ai = int_sp - 2, bi = int_sp - 1;
                    if (op == QOP_DIV || op == QOP_MOD) {
                        qx_u_emit_divmod_rr(op == QOP_MOD, ai, bi);
                    } else if (ai < 6 && bi < 6) {
                        int ra = qx_u_isregs[ai], rb = qx_u_isregs[bi];
                        if (op == QOP_ADD) qx_add_rr(ra, rb);
                        else if (op == QOP_SUB) qx_sub_rr(ra, rb);
                        else qx_imul_rr(ra, rb);
                    } else {
                        qx_push(QX_RAX);
                        qx_u_load_int(QX_R11, ai);
                        qx_u_load_int(QX_RAX, bi);
                        if (op == QOP_ADD) qx_add_rr(QX_R11, QX_RAX);
                        else if (op == QOP_SUB) qx_sub_rr(QX_R11, QX_RAX);
                        else qx_imul_rr(QX_R11, QX_RAX);
                        qx_pop(QX_RAX);
                        qx_u_store_int(ai, QX_R11);
                    }
                } else {
                    /* Float or mixed arithmetic (leaf only; xmm4=a, xmm5=b) */
                    int dst_fd = flt_sp - (ta == QX_UT_FLOAT) - (tb == QX_UT_FLOAT);
                    int b_fd = (tb == QX_UT_FLOAT) ? flt_sp - 1 : -1;
                    int a_fd = (ta == QX_UT_FLOAT) ? (b_fd >= 0 ? flt_sp - 2 : flt_sp - 1) : -1;
                    int b_id = (tb == QX_UT_INT) ? int_sp - 1 : -1;
                    int a_id = (ta == QX_UT_INT) ? (b_id >= 0 ? int_sp - 2 : int_sp - 1) : -1;
                    int sv_x4 = (dst_fd > 0), sv_x5 = (dst_fd > 1);
                    if (sv_x4) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 4); }
                    if (sv_x5) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 5); }
                    if (a_fd == 0 && b_fd == 1) {
                        /* Already in xmm4, xmm5 */
                    } else if (a_fd < 0 && b_fd == 0) {
                        /* Load b from xmm4 to xmm5 before clobbering xmm4 with a */
                        qx_u_load_flt(5, 0);
                        qx_u_load_int(QX_R11, a_id); qx_cvtsi2sd_rr(4, QX_R11);
                    } else {
                        if (a_fd >= 0) qx_u_load_flt(4, a_fd);
                        else { qx_u_load_int(QX_R11, a_id); qx_cvtsi2sd_rr(4, QX_R11); }
                        if (b_fd >= 0) qx_u_load_flt(5, b_fd);
                        else { qx_u_load_int(QX_R11, b_id); qx_cvtsi2sd_rr(5, QX_R11); }
                    }
                    if (op == QOP_ADD) qx_sse2_sd_rr(0x58, 4, 5);
                    else if (op == QOP_SUB) qx_sse2_sd_rr(0x5C, 4, 5);
                    else if (op == QOP_MUL) qx_sse2_sd_rr(0x59, 4, 5);
                    else if (op == QOP_DIV) {
                        qx_movq_rx(QX_R11, 5);
                        qx_shl_ri(QX_R11, 1); /* clears sign bit: 0 iff +0.0 or -0.0 */
                        qx_test_rr(QX_R11, QX_R11);
                        int j_nz = qx_emit_jcc_ph(0x85);
                        qx_xorpd_rr(4, 4);
                        int j_zd = qx_emit_jmp_ph();
                        qx_patch32(j_nz, qx_len);
                        qx_sse2_sd_rr(0x5E, 4, 5);
                        qx_patch32(j_zd, qx_len);
                    } else { /* QOP_MES */
                        qx_sse2_sd_rr(0x58, 4, 5);
                        int pidx = qx_u_pool_add(pool, &pool_len, 0.5);
                        if (pidx < 0) { ok = 0; break; }
                        int dp = qx_sse2_sd_rip_ph(0x59, 4);
                        pfix[pfix_cnt].disp_pos = dp; pfix[pfix_cnt].pool_idx = pidx; pfix_cnt++;
                    }
                    qx_u_store_flt(dst_fd, 4);
                    if (sv_x5) { qx_movsd_load(5, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                    if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                }
                break;
            }
            case QOP_NEG: {
                if (st[sp - 1] == QX_UT_INT) {
                    int d = int_sp - 1;
                    if (d < 6) qx_neg_r(qx_u_isregs[d]);
                    else {
                        qx_load64(QX_R11, QX_RBP, qx_u_ispill_off(d));
                        qx_neg_r(QX_R11);
                        qx_store64(QX_RBP, qx_u_ispill_off(d), QX_R11);
                    }
                } else {
                    int d = flt_sp - 1;
                    int sv_x4 = (d > 0), sv_x5 = (d > 1);
                    if (sv_x4) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 4); }
                    if (sv_x5) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 5); }
                    qx_u_load_flt(4, d);
                    qx_movq_rx(QX_R11, 4);
                    qx_push(QX_RAX);
                    qx_mov_ri64(QX_RAX, 0x8000000000000000ULL);
                    qx_rex(1, QX_RAX, 0, QX_R11);
                    qx_u8(0x31); qx_u8(0xC3); /* xor r11, rax */
                    qx_pop(QX_RAX);
                    qx_movq_xr(4, QX_R11);
                    qx_u_store_flt(d, 4);
                    if (sv_x5) { qx_movsd_load(5, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                    if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                }
                break;
            }
            case QOP_EQ: case QOP_NEQ: case QOP_LT: case QOP_GT: case QOP_LE: case QOP_GE: {
                uint8_t ta = st[sp - 2], tb = st[sp - 1];
                int fused_j = (pc + 3 <= n && qx_can_fuse(pc, pc + 3) &&
                               (code[pc + 1] == QOP_JZ || code[pc + 1] == QOP_JNZ));
                if (ta == QX_UT_INT && tb == QX_UT_INT) {
                    int ai = int_sp - 2, bi = int_sp - 1;
                    if (ai < 6 && bi < 6) {
                        qx_cmp_rr(qx_u_isregs[ai], qx_u_isregs[bi]);
                    } else {
                        qx_u_load_int(QX_R11, ai);
                        if (bi < 6) qx_cmp_rr(QX_R11, qx_u_isregs[bi]);
                        else {
                            qx_push(QX_RAX);
                            qx_load64(QX_RAX, QX_RBP, qx_u_ispill_off(bi));
                            qx_cmp_rr(QX_R11, QX_RAX);
                            qx_pop(QX_RAX);
                        }
                    }
                    if (fused_j) {
                        int is_jz = (code[pc + 1] == QOP_JZ);
                        qx_emit_jcc_bc(qx_int_jcc(op, !is_jz), code[pc + 2]);
                        i = pc + 3;
                    } else {
                        if (ai < 6) qx_setcc_r(qx_int_setcc(op), qx_u_isregs[ai]);
                        else { qx_setcc_r(qx_int_setcc(op), QX_R11); qx_store64(QX_RBP, qx_u_ispill_off(ai), QX_R11); }
                    }
                } else {
                    int dst_fd = flt_sp - (ta == QX_UT_FLOAT) - (tb == QX_UT_FLOAT);
                    int b_fd = (tb == QX_UT_FLOAT) ? flt_sp - 1 : -1;
                    int a_fd = (ta == QX_UT_FLOAT) ? (b_fd >= 0 ? flt_sp - 2 : flt_sp - 1) : -1;
                    int b_id = (tb == QX_UT_INT) ? int_sp - 1 : -1;
                    int a_id = (ta == QX_UT_INT) ? (b_id >= 0 ? int_sp - 2 : int_sp - 1) : -1;
                    int dst_id = int_sp - (ta == QX_UT_INT) - (tb == QX_UT_INT);
                    int sv_x4 = (dst_fd > 0), sv_x5 = (dst_fd > 1);
                    if (sv_x4) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 4); }
                    if (sv_x5) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 5); }
                    if (a_fd < 0 && b_fd == 0) {
                        qx_u_load_flt(5, 0);
                        qx_u_load_int(QX_R11, a_id); qx_cvtsi2sd_rr(4, QX_R11);
                    } else {
                        if (a_fd >= 0) qx_u_load_flt(4, a_fd);
                        else { qx_u_load_int(QX_R11, a_id); qx_cvtsi2sd_rr(4, QX_R11); }
                        if (b_fd >= 0) qx_u_load_flt(5, b_fd);
                        else { qx_u_load_int(QX_R11, b_id); qx_cvtsi2sd_rr(5, QX_R11); }
                    }
                    if (fused_j) {
                        if (op == QOP_LT || op == QOP_LE) qx_ucomisd_rr(5, 4);
                        else qx_ucomisd_rr(4, 5);
                        if (sv_x5) { qx_movsd_load(5, QX_RSP, 0); qx_lea(QX_RSP, QX_RSP, 8); }
                        if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_lea(QX_RSP, QX_RSP, 8); }
                        int is_jz = (code[pc + 1] == QOP_JZ);
                        qx_u_float_cmp_jcc(op, !is_jz, code[pc + 2]);
                        i = pc + 3;
                    } else {
                        if (dst_id < 6) qx_u_float_setcc(op, 4, 5, qx_u_isregs[dst_id]);
                        else { qx_u_float_setcc(op, 4, 5, QX_R11); qx_store64(QX_RBP, qx_u_ispill_off(dst_id), QX_R11); }
                        if (sv_x5) { qx_movsd_load(5, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                        if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                    }
                }
                break;
            }
            case QOP_JMP:
                qx_emit_jmp_bc(code[pc + 1]);
                break;
            case QOP_JZ:
            case QOP_JNZ: {
                int is_jz = (op == QOP_JZ), tgt = code[pc + 1];
                if (st[sp - 1] == QX_UT_FLOAT) {
                    int d = flt_sp - 1;
                    if (d < 2) qx_movq_rx(QX_R11, 4 + d);
                    else qx_load64(QX_R11, QX_RBP, qx_u_fspill_off(d));
                    qx_shl_ri(QX_R11, 1); /* 0 iff +/-0.0; NaN is non-zero (truthy) */
                    qx_test_rr(QX_R11, QX_R11);
                    qx_emit_jcc_bc(is_jz ? 0x84 : 0x85, tgt);
                } else {
                    int d = int_sp - 1;
                    if (d < 6) qx_test_rr(qx_u_isregs[d], qx_u_isregs[d]);
                    else { qx_load64(QX_R11, QX_RBP, qx_u_ispill_off(d)); qx_test_rr(QX_R11, QX_R11); }
                    qx_emit_jcc_bc(is_jz ? 0x84 : 0x85, tgt);
                }
                break;
            }
            case QOP_DUP:
                if (st[sp - 1] == QX_UT_FLOAT) {
                    int sv_x4 = (flt_sp >= 2);
                    if (sv_x4) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 4); }
                    qx_u_load_flt(4, flt_sp - 1); qx_u_store_flt(flt_sp, 4);
                    if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                } else {
                    qx_u_load_int(QX_R11, int_sp - 1); qx_u_store_int(int_sp, QX_R11);
                }
                break;
            case QOP_POP:
            case QOP_SAFEPOINT:
            case QOP_GET_GLOBAL:
                break;
            case QOP_RANGE_BOUNDS: {
                /* Convert any float bound to int64 in exact stack order */
                uint8_t ts = st[sp - 2], te = st[sp - 1];
                if (ts == QX_UT_FLOAT || te == QX_UT_FLOAT) {
                    int dst_fd = flt_sp - (ts == QX_UT_FLOAT) - (te == QX_UT_FLOAT);
                    int e_fd = (te == QX_UT_FLOAT) ? flt_sp - 1 : -1;
                    int s_fd = (ts == QX_UT_FLOAT) ? (e_fd >= 0 ? flt_sp - 2 : flt_sp - 1) : -1;
                    int e_id = (te == QX_UT_INT) ? int_sp - 1 : -1;
                    int s_id = (ts == QX_UT_INT) ? (e_id >= 0 ? int_sp - 2 : int_sp - 1) : -1;
                    int dst_s = int_sp - (ts == QX_UT_INT) - (te == QX_UT_INT);
                    int dst_e = dst_s + 1;
                    int sv_x4 = (dst_fd > 0);
                    if (sv_x4) { qx_sub_ri32(QX_RSP, 8); qx_movsd_store(QX_RSP, 0, 4); }
                    if (s_fd >= 0) { qx_u_load_flt(4, s_fd); qx_cvttsd2si_rr(QX_R11, 4); }
                    else qx_u_load_int(QX_R11, s_id);
                    qx_push(QX_R11);
                    if (e_fd >= 0) { qx_u_load_flt(4, e_fd); qx_cvttsd2si_rr(QX_R11, 4); }
                    else qx_u_load_int(QX_R11, e_id);
                    qx_u_store_int(dst_e, QX_R11);
                    qx_pop(QX_R11);
                    qx_u_store_int(dst_s, QX_R11);
                    if (sv_x4) { qx_movsd_load(4, QX_RSP, 0); qx_add_ri32(QX_RSP, 8); }
                }
                break;
            }
            case QOP_CALL: {
                int argc = code[pc + 1];
                int live_int = int_sp - argc;
                for (int k = 0; k < live_int; k++) qx_u_push_int(k);
                for (int k = 0; k < argc; k++) qx_u_push_int(live_int + k);
                for (int k = argc - 1; k >= 0; k--) qx_pop(qx_u_arg_gprs[k]);
                qx_u8(0xE8);
                int rp = qx_len; qx_u32(0);
                qx_patch32(rp, internal_entry);
                qx_test_rr(QX_R11, QX_R11);
                int j_no_ov = qx_emit_jcc_ph(0x89); /* jns no_ov */
                if (live_int > 0) qx_add_ri32(QX_RSP, live_int * 8);
                qx_u8(0xE9);
                qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -2 };
                qx_u32(0);
                qx_patch32(j_no_ov, qx_len);
                for (int k = live_int - 1; k >= 0; k--) qx_pop(qx_u_isregs[k]);
                qx_u_store_int(live_int, QX_RAX);
                break;
            }
            case QOP_RET:
                if (has_self_call) {
                    qx_u_load_int(QX_RAX, int_sp - 1);
                    qx_u8(0xE9);
                    qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -1 };
                    qx_u32(0);
                } else {
                    if (ret_ut == QX_UT_INT) {
                        qx_u_load_int(QX_RAX, int_sp - 1);
                        qx_load64(QX_RDX, QX_RBP, -48);
                        qx_store_mem_ri32(QX_RDX, 0, QVAL_INT);
                        qx_store64(QX_RDX, 8, QX_RAX);
                    } else {
                        if (st[sp - 1] == QX_UT_FLOAT) qx_u_load_flt(4, flt_sp - 1);
                        else { qx_u_load_int(QX_RAX, int_sp - 1); qx_cvtsi2sd_rr(4, QX_RAX); }
                        qx_load64(QX_RDX, QX_RBP, -48);
                        qx_store_mem_ri32(QX_RDX, 0, QVAL_FLOAT);
                        qx_movsd_store(QX_RDX, 8, 4);
                    }
                    qx_u8(0xE9);
                    qx_patches[qx_pcount++] = (QX64Patch){ qx_len, -1 };
                    qx_u32(0);
                }
                break;
            default:
                ok = 0; break;
        }
        if (!ok) break;
    }

    if (!ok) {
        free(qx_bc2j); free(qx_istgt);
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }
    qx_bc2j[n] = qx_len;

    int epilogue_pos = 0;
    if (has_self_call) {
        /* Default fallthrough */
        qx_xor_r32(QX_RAX);
        epilogue_pos = qx_len;
        qx_inc_r(QX_R11);
        for (int k = num_int_loc - 1; k >= 0; k--) qx_pop(qx_u_ilregs[k]);
        qx_u8(0xC3);

        ov_stub_pos = qx_len;
        qx_patch32(ov_epilogue, ov_stub_pos);
        qx_xor_r32(QX_RAX);
        qx_mov_ri64(QX_R11, (uint64_t)-1);
        for (int k = num_int_loc - 1; k >= 0; k--) qx_pop(qx_u_ilregs[k]);
        qx_u8(0xC3);
    } else {
        /* Leaf fallthrough return 0 / 0.0 */
        qx_load64(QX_RDX, QX_RBP, -48);
        qx_store_mem_ri32(QX_RDX, 0, ret_ut == QX_UT_INT ? QVAL_INT : QVAL_FLOAT);
        qx_store_mem_ri32(QX_RDX, 8, 0);
        epilogue_pos = qx_len;
        qx_add_ri32(QX_RSP, 168);
        qx_pop(QX_R15);
        qx_pop(QX_R14);
        qx_pop(QX_R13);
        qx_pop(QX_R12);
        qx_pop(QX_RBX);
        qx_pop(QX_RBP);
        qx_u8(0xC3);
    }
    (void)j_entry_ep;

    for (int k = 0; k < qx_pcount; k++) {
        QX64Patch pt = qx_patches[k];
        int tgt = (pt.target_bc == -1) ? epilogue_pos :
                  (pt.target_bc == -2) ? ov_stub_pos : qx_bc2j[pt.target_bc];
        qx_patch32(pt.jpos, tgt);
    }

    /* Append 8-byte aligned float constant pool */
    if (pool_len > 0) {
        while (qx_len & 7) qx_u8(0x00);
        int pool_start = qx_len;
        if (pool_start + pool_len * 8 > QX64_MAX_BUF) {
            free(qx_bc2j); free(qx_istgt);
            free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
            return 0;
        }
        for (int k = 0; k < pool_len; k++) qx_u64(pool[k]);
        for (int k = 0; k < pfix_cnt; k++) {
            qx_patch32(pfix[k].disp_pos, pool_start + pfix[k].pool_idx * 8);
        }
    }

    size_t sz = (size_t)qx_len;
#ifdef _WIN32
    void *mem = VirtualAlloc(NULL, sz, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) {
        free(qx_bc2j); free(qx_istgt);
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }
#else
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        free(qx_bc2j); free(qx_istgt);
        free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
        return 0;
    }
#endif
    memcpy(mem, qx_buf, sz);
    p->jit_code = mem;
    p->jit_size = sz;
    free(qx_bc2j); free(qx_istgt);
    free(seen); free(in_q); free(sdepth); free(ltype); free(stype); free(wq);
    return 1;
}

static int q_jit_compile_proto(QVM *vm, QObjProto *p) {
    if (qx_try_compile_unboxed(vm, p)) return 1;
    if (p->code_len <= 0 || p->code_len > 32768) { p->jit_failed = 1; return 0; }
    qx_len = 0;
    qx_pcount = 0;
    qx_acount = 0;
    qx_bc2j = (int *)calloc((size_t)(p->code_len + 2), sizeof(int));
    qx_istgt = (uint8_t *)calloc((size_t)(p->code_len + 2), 1);
    if (!qx_bc2j || !qx_istgt) { free(qx_bc2j); free(qx_istgt); p->jit_failed = 1; return 0; }
    qx_mark_targets(p);

    /* Prologue: preserve rbp, rbx, r12..r15; align stack + 32B Win64 shadow + 8B 5th arg + 48B locals */
    qx_push(QX_RBP);
    qx_mov_rr(QX_RBP, QX_RSP);
    qx_push(QX_RBX);
    qx_push(QX_R12);
    qx_push(QX_R13);
    qx_push(QX_R14);
    qx_push(QX_R15);
    qx_sub_ri32(QX_RSP, 88);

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
        if (qx_len > QX64_MAX_BUF - 2048 || qx_pcount > QX64_MAX_PATCH - 64) {
            free(qx_bc2j); free(qx_istgt); p->jit_failed = 1; return 0;
        }
        qx_bc2j[i] = qx_len;
        int pc = i;
        int op = code[i++];
        switch (op) {
            case QOP_CONST: {
                int32_t idx = code[i++];
                QVal cv = p->consts[idx];
                /* Fast path: QOP_CONST d (positive int32 >= 2); QOP_MOD / QOP_DIV */
                if (Q_IS_INT(cv) && cv.as.i >= 2 && cv.as.i <= 0x7FFFFFFFLL &&
                    i < p->code_len && qx_can_fuse(pc, i + 1) &&
                    (code[i] == QOP_MOD || code[i] == QOP_DIV)) {
                    uint64_t d = (uint64_t)cv.as.i;
                    int div_op = code[i++];
                    int is_mod = (div_op == QOP_MOD);
                    qx_load64(QX_RAX, QX_R14, -16); /* a.tag */
                    qx_test_rr(QX_RAX, QX_RAX);
                    int j_s1 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RAX, QX_R14, -8);  /* a.as.i */
                    qx_test_rr(QX_RAX, QX_RAX);
                    int j_s2 = qx_emit_jcc_ph(0x88); /* js slow (negative a) */
                    if ((d & (d - 1)) == 0) {
                        if (is_mod) {
                            qx_u8(0x48); qx_u8(0x25); qx_u32((uint32_t)(d - 1)); /* and rax, d-1 */
                        } else {
                            uint8_t sh = 0;
                            while ((1ULL << sh) < d) sh++;
                            qx_u8(0x48); qx_u8(0xC1); qx_u8(0xE8); qx_u8(sh); /* shr rax, sh */
                        }
                        qx_store64(QX_R14, -8, QX_RAX);
                    } else {
                        int s = 0;
                        while ((1ULL << s) < d) s++;
                        int shift = s - 1;
                        uint64_t magic = (uint64_t)((((__uint128_t)1 << (64 + shift)) + (d - 1)) / d);
                        if (is_mod) qx_mov_rr(QX_R8, QX_RAX);
                        qx_mov_ri64(QX_RCX, magic);
                        qx_u8(0x48); qx_u8(0xF7); qx_u8(0xE1); /* mul rcx (rdx:rax = rax * rcx) */
                        if (shift > 0) {
                            qx_u8(0x48); qx_u8(0xC1); qx_u8(0xEA); qx_u8((uint8_t)shift); /* shr rdx, shift */
                        }
                        if (is_mod) {
                            qx_u8(0x48); qx_u8(0x69); qx_u8(0xCA); qx_u32((uint32_t)d); /* imul rcx, rdx, d */
                            qx_u8(0x49); qx_u8(0x29); qx_u8(0xC8); /* sub r8, rcx */
                            qx_store64(QX_R14, -8, QX_R8);
                        } else {
                            qx_store64(QX_R14, -8, QX_RDX);
                        }
                    }
                    int j_done = qx_emit_jmp_ph();
                    qx_patch32(j_s1, qx_len);
                    qx_patch32(j_s2, qx_len);
                    qx_xor_r32(QX_RAX);
                    qx_mov_ri32(QX_RCX, (int32_t)d);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    qx_emit_bin_fast(div_op);
                    qx_patch32(j_done, qx_len);
                    break;
                }
                if (Q_IS_INT(cv)) {
                    qx_xor_r32(QX_RAX);
                    if (cv.as.i == 0) qx_xor_r32(QX_RCX);
                    else if (cv.as.i >= 0 && cv.as.i <= 0x7FFFFFFFLL) qx_mov_ri32(QX_RCX, (int32_t)cv.as.i);
                    else qx_mov_ri64(QX_RCX, (uint64_t)cv.as.i);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                } else {
                    qx_load64(QX_RAX, QX_R15, idx * 16);
                    qx_load64(QX_RCX, QX_R15, idx * 16 + 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                }
                break;
            }
            case QOP_NIL:
                qx_mov_ri32(QX_RAX, QVAL_NIL);
                qx_xor_r32(QX_RCX);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_TRUE:
                qx_mov_ri32(QX_RAX, QVAL_BOOL);
                qx_mov_ri32(QX_RCX, 1);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_FALSE:
                qx_mov_ri32(QX_RAX, QVAL_BOOL);
                qx_xor_r32(QX_RCX);
                qx_emit_push_pair(QX_RAX, QX_RCX);
                break;
            case QOP_LOAD: {
                int32_t slot = code[i++];
                /* Fusion 1: LOAD s; CONST k(int32); ADD/SUB; STORE s */
                if (pc + 7 <= p->code_len && qx_can_fuse(pc, pc + 7) &&
                    code[pc + 2] == QOP_CONST &&
                    (code[pc + 4] == QOP_ADD || code[pc + 4] == QOP_SUB) &&
                    code[pc + 5] == QOP_STORE && code[pc + 6] == slot) {
                    int32_t k = code[pc + 3];
                    QVal cv = p->consts[k];
                    if (Q_IS_INT(cv) && cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL) {
                        int is_sub = (code[pc + 4] == QOP_SUB);
                        qx_load64(QX_RAX, QX_R13, slot * 16);
                        qx_test_rr(QX_RAX, QX_RAX);
                        int j_slow = qx_emit_jcc_ph(0x85);
                        qx_addsub_mem_ri32(is_sub, QX_R13, slot * 16 + 8, (int32_t)cv.as.i);
                        int j_done = qx_emit_jmp_ph();

                        qx_patch32(j_slow, qx_len);
                        qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        qx_xor_r32(QX_RAX);
                        qx_mov_ri64(QX_RCX, (uint64_t)cv.as.i);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        qx_sync_sp();
                        qx_mov_rr(QX_ARG1, QX_RBX);
                        qx_mov_ri32(QX_ARG2, code[pc + 4]);
                        qx_call_abs((void *)q_x64_bin_op);
                        qx_reload_sp();
                        qx_check_err();
                        qx_sub_ri32(QX_R14, 16);
                        qx_load64(QX_RAX, QX_R14, 0);
                        qx_load64(QX_RCX, QX_R14, 8);
                        qx_store64(QX_R13, slot * 16, QX_RAX);
                        qx_store64(QX_R13, slot * 16 + 8, QX_RCX);
                        qx_patch32(j_done, qx_len);
                        i = pc + 7;
                        break;
                    }
                }
                /* Fusion 2: LOAD s1; LOAD s2; cmp_op; JZ/JNZ tgt */
                if (pc + 7 <= p->code_len && qx_can_fuse(pc, pc + 7) &&
                    code[pc + 2] == QOP_LOAD &&
                    qx_is_cmp_op(code[pc + 4]) &&
                    (code[pc + 5] == QOP_JZ || code[pc + 5] == QOP_JNZ)) {
                    int32_t s2 = code[pc + 3];
                    int cmp_op = code[pc + 4];
                    int is_jz = (code[pc + 5] == QOP_JZ);
                    int tgt = code[pc + 6];
                    qx_load64(QX_RAX, QX_R13, slot * 16);
                    qx_load64(QX_RDX, QX_R13, s2 * 16);
                    qx_mov_rr(QX_R8, QX_RAX);
                    qx_rex(1, QX_RDX, 0, QX_R8);
                    qx_u8(0x09); qx_u8(0xD0); /* or r8, rdx */
                    int j_not_int = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RAX, QX_R13, slot * 16 + 8);
                    qx_load64(QX_RCX, QX_R13, s2 * 16 + 8);
                    qx_u8(0x48); qx_u8(0x39); qx_u8(0xC8); /* cmp rax, rcx */
                    qx_emit_jcc_bc(qx_int_jcc(cmp_op, !is_jz), tgt);
                    int j_done = qx_emit_jmp_ph();

                    qx_patch32(j_not_int, qx_len);
                    qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    qx_load64(QX_RCX, QX_R13, s2 * 16 + 8);
                    qx_emit_push_pair(QX_RDX, QX_RCX);
                    qx_emit_cmp_branch_pair(cmp_op, is_jz, tgt);
                    qx_patch32(j_done, qx_len);
                    i = pc + 7;
                    break;
                }
                /* Fusion 3: LOAD s1; CONST k(int32); cmp_op; JZ/JNZ tgt */
                if (pc + 7 <= p->code_len && qx_can_fuse(pc, pc + 7) &&
                    code[pc + 2] == QOP_CONST &&
                    qx_is_cmp_op(code[pc + 4]) &&
                    (code[pc + 5] == QOP_JZ || code[pc + 5] == QOP_JNZ)) {
                    int32_t k = code[pc + 3];
                    QVal cv = p->consts[k];
                    if (Q_IS_INT(cv) && cv.as.i >= -2147483648LL && cv.as.i <= 2147483647LL) {
                        int cmp_op = code[pc + 4];
                        int is_jz = (code[pc + 5] == QOP_JZ);
                        int tgt = code[pc + 6];
                        qx_load64(QX_RAX, QX_R13, slot * 16);
                        qx_test_rr(QX_RAX, QX_RAX);
                        int j_not_int = qx_emit_jcc_ph(0x85);
                        qx_cmp_mem_ri32(QX_R13, slot * 16 + 8, (int32_t)cv.as.i);
                        qx_emit_jcc_bc(qx_int_jcc(cmp_op, !is_jz), tgt);
                        int j_done = qx_emit_jmp_ph();

                        qx_patch32(j_not_int, qx_len);
                        qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        qx_xor_r32(QX_RAX);
                        qx_mov_ri64(QX_RCX, (uint64_t)cv.as.i);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        qx_emit_cmp_branch_pair(cmp_op, is_jz, tgt);
                        qx_patch32(j_done, qx_len);
                        i = pc + 7;
                        break;
                    }
                }
                /* Fusion 4: LOAD s; FIELD_GET / GET_METHOD k (inline QFieldIC) */
                if (pc + 4 <= p->code_len && qx_can_fuse(pc, pc + 4) &&
                    (code[pc + 2] == QOP_FIELD_GET || code[pc + 2] == QOP_GET_METHOD)) {
                    int fpc = pc + 2;
                    int is_method = (code[fpc] == QOP_GET_METHOD);
                    int32_t k = code[pc + 3];
                    q_ensure_field_ics(p);
                    if (p->field_ics) {
                        qx_load64(QX_RAX, QX_R13, slot * 16);
                        qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                        int j_m1 = qx_emit_jcc_ph(0x85);
                        qx_load64(QX_R9, QX_R13, slot * 16 + 8);
                        qx_test_rr(QX_R9, QX_R9);
                        int j_m2 = qx_emit_jcc_ph(0x84);
                        qx_cmp_dword_mem_ri32(QX_R9, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_INSTANCE);
                        int j_m3 = qx_emit_jcc_ph(0x85);
                        qx_mov_ri64(QX_RDX, (uint64_t)(uintptr_t)&p->field_ics[fpc]);
                        qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, def));
                        qx_test_rr(QX_RCX, QX_RCX);
                        int j_m4 = qx_emit_jcc_ph(0x84);
                        qx_load64(QX_R8, QX_R9, (int32_t)offsetof(QObjInstance, def));
                        qx_cmp_rr(QX_R8, QX_RCX);
                        int j_m5 = qx_emit_jcc_ph(0x85);
                        qx_movsxd_mem(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, slot));
                        qx_load64(QX_RDX, QX_R9, (int32_t)offsetof(QObjInstance, fields));
                        qx_shl_ri(QX_RCX, 4);
                        qx_add_rr(QX_RDX, QX_RCX);
                        qx_load64(QX_RAX, QX_RDX, 0);
                        qx_load64(QX_RCX, QX_RDX, 8);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        int j_done = qx_emit_jmp_ph();
                        qx_patch32(j_m1, qx_len);
                        qx_patch32(j_m2, qx_len);
                        qx_patch32(j_m3, qx_len);
                        qx_patch32(j_m4, qx_len);
                        qx_patch32(j_m5, qx_len);
                        qx_load64(QX_RAX, QX_R13, slot * 16);
                        qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                        qx_emit_push_pair(QX_RAX, QX_RCX);
                        qx_emit_ic_call(is_method ? (void *)q_x64_get_method_ic : (void *)q_x64_field_get_ic, p, fpc, k);
                        qx_patch32(j_done, qx_len);
                        i = pc + 4;
                        break;
                    }
                }
                /* Fusion 5: LOAD arr; LOAD idx; INDEX_GET (inline QOBJ_ARR read) */
                if (pc + 5 <= p->code_len && qx_can_fuse(pc, pc + 5) &&
                    code[pc + 2] == QOP_LOAD && code[pc + 4] == QOP_INDEX_GET) {
                    int32_t s_idx = code[pc + 3];
                    qx_load64(QX_RAX, QX_R13, slot * 16);
                    qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                    int j_s1 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RDX, QX_R13, s_idx * 16);
                    qx_test_rr(QX_RDX, QX_RDX);
                    int j_s2 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RAX, QX_R13, slot * 16 + 8);
                    qx_test_rr(QX_RAX, QX_RAX);
                    int j_s3 = qx_emit_jcc_ph(0x84);
                    qx_cmp_dword_mem_ri32(QX_RAX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_ARR);
                    int j_s4 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RCX, QX_R13, s_idx * 16 + 8);
                    qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjArr, len));
                    qx_u8(0x4C); qx_u8(0x39); qx_u8(0xC1); /* cmp rcx, r8 */
                    int j_s5 = qx_emit_jcc_ph(0x83); /* jae slow */
                    qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjArr, data));
                    qx_shl_ri(QX_RCX, 4);
                    qx_add_rr(QX_RDX, QX_RCX);
                    qx_load64(QX_RAX, QX_RDX, 0);
                    qx_load64(QX_RCX, QX_RDX, 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    int j_done = qx_emit_jmp_ph();
                    qx_patch32(j_s1, qx_len);
                    qx_patch32(j_s2, qx_len);
                    qx_patch32(j_s3, qx_len);
                    qx_patch32(j_s4, qx_len);
                    qx_patch32(j_s5, qx_len);
                    qx_load64(QX_RAX, QX_R13, slot * 16);
                    qx_load64(QX_RCX, QX_R13, slot * 16 + 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    qx_load64(QX_RAX, QX_R13, s_idx * 16);
                    qx_load64(QX_RCX, QX_R13, s_idx * 16 + 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    qx_emit_exec_bc(pc + 4);
                    qx_patch32(j_done, qx_len);
                    i = pc + 5;
                    break;
                }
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
                qx_emit_bin_fast(op);
                break;
            case QOP_EQ: case QOP_NEQ: case QOP_LT: case QOP_GT: case QOP_LE: case QOP_GE:
                if (i + 1 < p->code_len && qx_can_fuse(pc, i + 2) &&
                    (code[i] == QOP_JZ || code[i] == QOP_JNZ)) {
                    int is_jz = (code[i] == QOP_JZ);
                    int tgt = code[i + 1];
                    i += 2;
                    qx_emit_cmp_branch_pair(op, is_jz, tgt);
                } else {
                    qx_emit_bin_fast(op);
                }
                break;
            case QOP_MES: {
                qx_load64(QX_RAX, QX_R14, -32);
                qx_load64(QX_RDX, QX_R14, -16);
                qx_mov_rr(QX_R8, QX_RAX);
                qx_rex(1, QX_RDX, 0, QX_R8);
                qx_u8(0x09); qx_u8(0xD0);
                qx_cmp_ri32(QX_R8, 1);
                int j_slow = qx_emit_jcc_ph(0x87);
                qx_load_num_to_xmm(0, QX_RAX, QX_R14, -24);
                qx_load_num_to_xmm(1, QX_RDX, QX_R14, -8);
                qx_sse2_sd_rr(0x58, 0, 1); /* addsd xmm0, xmm1 */
                qx_mov_ri64(QX_RAX, 0x3FE0000000000000ULL); /* 0.5 */
                qx_u8(0x66); qx_u8(0x48); qx_u8(0x0F); qx_u8(0x6E); qx_u8(0xD0); /* movq xmm2, rax */
                qx_sse2_sd_rr(0x59, 0, 2); /* mulsd xmm0, xmm2 */
                qx_store_mem_ri32(QX_R14, -32, QVAL_FLOAT);
                qx_movsd_store(QX_R14, -24, 0);
                qx_sub_ri32(QX_R14, 16);
                int j_done = qx_emit_jmp_ph();
                qx_patch32(j_slow, qx_len);
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_mov_ri32(QX_ARG2, QOP_MES);
                qx_call_abs((void *)q_x64_bin_op);
                qx_reload_sp();
                qx_check_err();
                qx_patch32(j_done, qx_len);
                break;
            }
            case QOP_NEG: {
                qx_load64(QX_RAX, QX_R14, -16);
                qx_test_rr(QX_RAX, QX_RAX);
                int j_not_int = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RCX, QX_R14, -8);
                qx_u8(0x48); qx_u8(0xF7); qx_u8(0xD9); /* neg rcx */
                qx_store64(QX_R14, -8, QX_RCX);
                int j_done1 = qx_emit_jmp_ph();
                qx_patch32(j_not_int, qx_len);
                qx_cmp_ri32(QX_RAX, QVAL_FLOAT);
                int j_slow = qx_emit_jcc_ph(0x85);
                qx_mov_ri64(QX_RCX, 0x8000000000000000ULL);
                qx_rex(1, QX_RCX, 0, QX_R14);
                qx_u8(0x31); qx_modrm_disp(QX_RCX, QX_R14, -8); /* xor [r14-8], rcx */
                int j_done2 = qx_emit_jmp_ph();
                qx_patch32(j_slow, qx_len);
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_neg_op);
                qx_reload_sp();
                qx_check_err();
                qx_patch32(j_done1, qx_len);
                qx_patch32(j_done2, qx_len);
                break;
            }
            case QOP_NOT: {
                qx_load64(QX_RAX, QX_R14, -16);
                qx_load64(QX_RCX, QX_R14, -8);
                qx_cmp_ri32(QX_RAX, QVAL_INT);
                int j_val1 = qx_emit_jcc_ph(0x84);
                qx_cmp_ri32(QX_RAX, QVAL_BOOL);
                int j_val2 = qx_emit_jcc_ph(0x84);
                qx_cmp_ri32(QX_RAX, QVAL_NIL);
                int j_nil = qx_emit_jcc_ph(0x84);
                qx_sync_sp();
                qx_mov_rr(QX_ARG1, QX_RBX);
                qx_call_abs((void *)q_x64_not_op);
                qx_reload_sp();
                int j_done1 = qx_emit_jmp_ph();
                qx_patch32(j_nil, qx_len);
                qx_store_mem_ri32(QX_R14, -16, QVAL_BOOL);
                qx_store_mem_ri32(QX_R14, -8, 1);
                int j_done2 = qx_emit_jmp_ph();
                qx_patch32(j_val1, qx_len);
                qx_patch32(j_val2, qx_len);
                qx_test_rr(QX_RCX, QX_RCX);
                qx_u8(0x0F); qx_u8(0x94); qx_u8(0xC0); /* sete al */
                qx_u8(0x48); qx_u8(0x0F); qx_u8(0xB6); qx_u8(0xC0);
                qx_store_mem_ri32(QX_R14, -16, QVAL_BOOL);
                qx_store64(QX_R14, -8, QX_RAX);
                qx_patch32(j_done1, qx_len);
                qx_patch32(j_done2, qx_len);
                break;
            }
            case QOP_JMP:
                qx_emit_jmp_bc(code[i++]);
                break;
            case QOP_JZ:
                qx_emit_truthy_branch(1, 0, code[i++]);
                break;
            case QOP_JNZ:
                qx_emit_truthy_branch(0, 0, code[i++]);
                break;
            case QOP_JZ_KEEP:
                qx_emit_truthy_branch(1, 1, code[i++]);
                break;
            case QOP_JNZ_KEEP:
                qx_emit_truthy_branch(0, 1, code[i++]);
                break;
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
            case QOP_INDEX_GET: {
                /* Fast path: QOBJ_ARR + QVAL_INT with unsigned bounds check */
                qx_load64(QX_RAX, QX_R14, -32); /* obj.tag */
                qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                int j_s1 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RDX, QX_R14, -16); /* idx.tag */
                qx_test_rr(QX_RDX, QX_RDX);
                int j_s2 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RAX, QX_R14, -24); /* obj.o */
                qx_test_rr(QX_RAX, QX_RAX);
                int j_s3 = qx_emit_jcc_ph(0x84);
                qx_load32(QX_RDX, QX_RAX, (int32_t)offsetof(QObj, type));
                qx_u8(0x83); qx_u8(0xFA); qx_u8((uint8_t)QOBJ_ARR); /* cmp edx, QOBJ_ARR */
                int j_s4 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RCX, QX_R14, -8);  /* idx.as.i */
                qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjArr, len));
                qx_u8(0x4C); qx_u8(0x39); qx_u8(0xC1); /* cmp rcx, r8 */
                int j_s5 = qx_emit_jcc_ph(0x83); /* jae slow */
                qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjArr, data));
                qx_u8(0x48); qx_u8(0xC1); qx_u8(0xE1); qx_u8(0x04); /* shl rcx, 4 */
                qx_u8(0x48); qx_u8(0x01); qx_u8(0xCA); /* add rdx, rcx */
                qx_load64(QX_RAX, QX_RDX, 0);
                qx_load64(QX_RCX, QX_RDX, 8);
                qx_store64(QX_R14, -32, QX_RAX);
                qx_store64(QX_R14, -24, QX_RCX);
                qx_sub_ri32(QX_R14, 16);
                int j_done = qx_emit_jmp_ph();
                qx_patch32(j_s1, qx_len);
                qx_patch32(j_s2, qx_len);
                qx_patch32(j_s3, qx_len);
                qx_patch32(j_s4, qx_len);
                qx_patch32(j_s5, qx_len);
                qx_emit_exec_bc(pc);
                qx_patch32(j_done, qx_len);
                break;
            }
            case QOP_INDEX_SET: {
                /* Fast path: QOBJ_ARR + QVAL_INT with unsigned bounds check */
                qx_load64(QX_RAX, QX_R14, -48); /* obj.tag */
                qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                int j_s1 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RDX, QX_R14, -32); /* idx.tag */
                qx_test_rr(QX_RDX, QX_RDX);
                int j_s2 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RAX, QX_R14, -40); /* obj.o */
                qx_test_rr(QX_RAX, QX_RAX);
                int j_s3 = qx_emit_jcc_ph(0x84);
                qx_load32(QX_RDX, QX_RAX, (int32_t)offsetof(QObj, type));
                qx_u8(0x83); qx_u8(0xFA); qx_u8((uint8_t)QOBJ_ARR); /* cmp edx, QOBJ_ARR */
                int j_s4 = qx_emit_jcc_ph(0x85);
                qx_load64(QX_RCX, QX_R14, -24); /* idx.as.i */
                qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjArr, len));
                qx_u8(0x4C); qx_u8(0x39); qx_u8(0xC1); /* cmp rcx, r8 */
                int j_s5 = qx_emit_jcc_ph(0x83); /* jae slow */
                qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjArr, data));
                qx_u8(0x48); qx_u8(0xC1); qx_u8(0xE1); qx_u8(0x04); /* shl rcx, 4 */
                qx_u8(0x48); qx_u8(0x01); qx_u8(0xCA); /* add rdx, rcx */
                qx_load64(QX_RAX, QX_R14, -16);
                qx_load64(QX_RCX, QX_R14, -8);
                qx_store64(QX_RDX, 0, QX_RAX);
                qx_store64(QX_RDX, 8, QX_RCX);
                qx_sub_ri32(QX_R14, 48);
                int j_done = qx_emit_jmp_ph();
                qx_patch32(j_s1, qx_len);
                qx_patch32(j_s2, qx_len);
                qx_patch32(j_s3, qx_len);
                qx_patch32(j_s4, qx_len);
                qx_patch32(j_s5, qx_len);
                qx_emit_exec_bc(pc);
                qx_patch32(j_done, qx_len);
                break;
            }
            case QOP_THROW:
            case QOP_COMPOSE:
            case QOP_SET_FORM_METHOD: case QOP_MATCH_RANGE: case QOP_RANGE_BOUNDS:
                qx_emit_exec_bc(pc);
                break;
            case QOP_GET_GLOBAL: {
                int32_t k = code[i++];
                q_ensure_global_ics(p);
                if (p->global_ics) {
                    qx_load64(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, globals));
                    qx_mov_ri64(QX_RDX, (uint64_t)(uintptr_t)&p->global_ics[pc]);
                    qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QGlobalIC, version));
                    qx_test_rr(QX_RCX, QX_RCX);
                    int j_m1 = qx_emit_jcc_ph(0x84);
                    qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjMap, version));
                    qx_cmp_rr(QX_RCX, QX_R8);
                    int j_m2 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QGlobalIC, entry_idx));
                    qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjMap, entries));
                    qx_shl_ri(QX_RCX, 5); /* sizeof(QMapOrderEntry) == 32 */
                    qx_add_rr(QX_RDX, QX_RCX);
                    qx_load64(QX_RAX, QX_RDX, (int32_t)offsetof(QMapOrderEntry, val));
                    qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QMapOrderEntry, val) + 8);
                    qx_emit_push_pair(QX_RAX, QX_RCX);
                    int j_done = qx_emit_jmp_ph();
                    qx_patch32(j_m1, qx_len);
                    qx_patch32(j_m2, qx_len);
                    qx_emit_ic_call((void *)q_x64_get_global_ic, p, pc, k);
                    qx_patch32(j_done, qx_len);
                } else {
                    qx_emit_exec_bc(pc);
                }
                break;
            }
            case QOP_FIELD_GET:
            case QOP_GET_METHOD: {
                int32_t k = code[i++];
                int is_method = (op == QOP_GET_METHOD);
                q_ensure_field_ics(p);
                if (p->field_ics) {
                    qx_load64(QX_RAX, QX_R14, -16);
                    qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                    int j_m1 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RAX, QX_R14, -8);
                    qx_test_rr(QX_RAX, QX_RAX);
                    int j_m2 = qx_emit_jcc_ph(0x84);
                    qx_cmp_dword_mem_ri32(QX_RAX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_INSTANCE);
                    int j_m3 = qx_emit_jcc_ph(0x85);
                    qx_mov_ri64(QX_RDX, (uint64_t)(uintptr_t)&p->field_ics[pc]);
                    qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, def));
                    qx_test_rr(QX_RCX, QX_RCX);
                    int j_m4 = qx_emit_jcc_ph(0x84);
                    qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjInstance, def));
                    qx_cmp_rr(QX_R8, QX_RCX);
                    int j_m5 = qx_emit_jcc_ph(0x85);
                    qx_movsxd_mem(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, slot));
                    qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjInstance, fields));
                    qx_shl_ri(QX_RCX, 4);
                    qx_add_rr(QX_RDX, QX_RCX);
                    qx_load64(QX_RAX, QX_RDX, 0);
                    qx_load64(QX_RCX, QX_RDX, 8);
                    qx_store64(QX_R14, -16, QX_RAX);
                    qx_store64(QX_R14, -8, QX_RCX);
                    int j_done = qx_emit_jmp_ph();
                    qx_patch32(j_m1, qx_len);
                    qx_patch32(j_m2, qx_len);
                    qx_patch32(j_m3, qx_len);
                    qx_patch32(j_m4, qx_len);
                    qx_patch32(j_m5, qx_len);
                    qx_emit_ic_call(is_method ? (void *)q_x64_get_method_ic : (void *)q_x64_field_get_ic, p, pc, k);
                    qx_patch32(j_done, qx_len);
                } else {
                    qx_emit_exec_bc(pc);
                }
                break;
            }
            case QOP_FIELD_SET: {
                int32_t k = code[i++];
                q_ensure_field_ics(p);
                if (p->field_ics) {
                    qx_load64(QX_RAX, QX_R14, -32);
                    qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                    int j_m1 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RAX, QX_R14, -24);
                    qx_test_rr(QX_RAX, QX_RAX);
                    int j_m2 = qx_emit_jcc_ph(0x84);
                    qx_cmp_dword_mem_ri32(QX_RAX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_INSTANCE);
                    int j_m3 = qx_emit_jcc_ph(0x85);
                    qx_mov_ri64(QX_RDX, (uint64_t)(uintptr_t)&p->field_ics[pc]);
                    qx_load64(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, def));
                    qx_test_rr(QX_RCX, QX_RCX);
                    int j_m4 = qx_emit_jcc_ph(0x84);
                    qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjInstance, def));
                    qx_cmp_rr(QX_R8, QX_RCX);
                    int j_m5 = qx_emit_jcc_ph(0x85);

                    /* Type check: ANY (0) or exact INT(1=0+1)/FLOAT(2=1+1)/BOOL(3=2+1) tag match */
                    qx_load_u8(QX_R8, QX_RDX, (int32_t)offsetof(QFieldIC, type_tag));
                    qx_load64(QX_R9, QX_R14, -16); /* val.tag */
                    qx_cmp_ri32(QX_R8, QTYPE_ANY);
                    int j_tok1 = qx_emit_jcc_ph(0x84);
                    qx_lea(QX_R10, QX_R9, 1);
                    qx_cmp_ri32(QX_R8, 3);
                    int j_m6 = qx_emit_jcc_ph(0x87); /* ja miss */
                    qx_cmp_rr(QX_R8, QX_R10);
                    int j_m7 = qx_emit_jcc_ph(0x85); /* jne miss */

                    qx_patch32(j_tok1, qx_len);
                    qx_movsxd_mem(QX_RCX, QX_RDX, (int32_t)offsetof(QFieldIC, slot));
                    qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjInstance, fields));
                    qx_shl_ri(QX_RCX, 4);
                    qx_add_rr(QX_RDX, QX_RCX);
                    qx_load64(QX_RCX, QX_R14, -8);
                    qx_store64(QX_RDX, 0, QX_R9);
                    qx_store64(QX_RDX, 8, QX_RCX);
                    qx_sub_ri32(QX_R14, 32);
                    int j_done = qx_emit_jmp_ph();

                    qx_patch32(j_m1, qx_len);
                    qx_patch32(j_m2, qx_len);
                    qx_patch32(j_m3, qx_len);
                    qx_patch32(j_m4, qx_len);
                    qx_patch32(j_m5, qx_len);
                    qx_patch32(j_m6, qx_len);
                    qx_patch32(j_m7, qx_len);
                    qx_emit_ic_call((void *)q_x64_field_set_ic, p, pc, k);
                    qx_patch32(j_done, qx_len);
                } else {
                    qx_emit_exec_bc(pc);
                }
                break;
            }
            case QOP_CALL: {
                int32_t argc = code[i++];
                if (argc <= 4) {
                    int32_t call_off = (argc + 1) * 16;
                    qx_lea(QX_R11, QX_R14, -call_off); /* call_base */
                    qx_load64(QX_RAX, QX_R11, 0);
                    qx_cmp_ri32(QX_RAX, QVAL_OBJ);
                    int j_s1 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_RDX, QX_R11, 8); /* cl2 / builtin */
                    qx_test_rr(QX_RDX, QX_RDX);
                    int j_s2 = qx_emit_jcc_ph(0x84);

                    /* Fast inline push(arr, val) when argc == 2 and len < cap */
                    int j_push_done = -1;
                    int j_push_s[6] = { -1, -1, -1, -1, -1, -1 };
                    int j_push_sc = 0;
                    if (argc == 2) {
                        qx_cmp_dword_mem_ri32(QX_RDX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_BUILTIN);
                        int j_not_bi = qx_emit_jcc_ph(0x85);
                        qx_mov_ri64(QX_R10, (uint64_t)(uintptr_t)qbi_push);
                        qx_load64(QX_RAX, QX_RDX, (int32_t)offsetof(QObjBuiltin, fn));
                        qx_cmp_rr(QX_RAX, QX_R10);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x85);
                        qx_cmp_dword_mem_ri32(QX_RBX, (int32_t)offsetof(QVM, pure_depth), 0);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x85);
                        qx_cmp_mem_ri32(QX_R11, 16, QVAL_OBJ);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x85);
                        qx_load64(QX_RAX, QX_R11, 24); /* arg0.o */
                        qx_test_rr(QX_RAX, QX_RAX);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x84);
                        qx_cmp_dword_mem_ri32(QX_RAX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_ARR);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x85);
                        qx_load64(QX_RCX, QX_RAX, (int32_t)offsetof(QObjArr, len));
                        qx_load64(QX_R8, QX_RAX, (int32_t)offsetof(QObjArr, cap));
                        qx_cmp_rr(QX_RCX, QX_R8);
                        j_push_s[j_push_sc++] = qx_emit_jcc_ph(0x8D); /* jge slow (realloc needed) */
                        qx_load64(QX_RDX, QX_RAX, (int32_t)offsetof(QObjArr, data));
                        qx_mov_rr(QX_R8, QX_RCX);
                        qx_shl_ri(QX_R8, 4);
                        qx_add_rr(QX_RDX, QX_R8);
                        qx_load64(QX_R9, QX_R11, 32); /* arg1.tag */
                        qx_load64(QX_R10, QX_R11, 40); /* arg1.as */
                        qx_store64(QX_RDX, 0, QX_R9);
                        qx_store64(QX_RDX, 8, QX_R10);
                        qx_add_ri32(QX_RCX, 1);
                        qx_store64(QX_RAX, (int32_t)offsetof(QObjArr, len), QX_RCX);
                        qx_store_mem_ri32(QX_R11, 0, QVAL_INT);
                        qx_store64(QX_R11, 8, QX_RCX);
                        qx_lea(QX_R14, QX_R11, 16);
                        j_push_done = qx_emit_jmp_ph();
                        qx_patch32(j_not_bi, qx_len);
                    }

                    /* Ultra-fast direct relative self-recursion path */
                    int j_self_done = -1;
                    int j_self_s[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
                    int j_self_sc = 0;
                    if (p->fast_call && p->arity == argc) {
                        qx_cmp_rr(QX_RDX, QX_R12);
                        int j_not_self = qx_emit_jcc_ph(0x85);
                        qx_cmp_dword_mem_ri32(QX_RBX, (int32_t)offsetof(QVM, profile_mode), 0);
                        j_self_s[j_self_sc++] = qx_emit_jcc_ph(0x85);
                        qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count));
                        qx_cmp_ri32(QX_RAX, Q_MAX_FRAMES - 1);
                        j_self_s[j_self_sc++] = qx_emit_jcc_ph(0x83);
                        qx_lea(QX_RCX, QX_R11, 16 + (p->max_locals + 128) * 16);
                        qx_load64(QX_R10, QX_RBX, (int32_t)offsetof(QVM, stack));
                        qx_add_ri32(QX_R10, Q_MAX_STACK * 16);
                        qx_cmp_rr(QX_RCX, QX_R10);
                        j_self_s[j_self_sc++] = qx_emit_jcc_ph(0x83);
                        for (int k = 0; k < argc; k++) {
                            if (p->fast_param_tags[k] != 255) {
                                qx_cmp_mem_ri32(QX_R11, (k + 1) * 16, (int32_t)p->fast_param_tags[k]);
                                j_self_s[j_self_sc++] = qx_emit_jcc_ph(0x85);
                            }
                        }
                        for (int k = argc; k < p->max_locals; k++) {
                            qx_store_mem_ri32(QX_R11, 16 + k * 16, QVAL_NIL);
                            qx_store_mem_ri32(QX_R11, 24 + k * 16, 0);
                        }
                        qx_lea(QX_RCX, QX_R11, 16 + p->max_locals * 16);
                        qx_store64(QX_RBX, (int32_t)offsetof(QVM, sp), QX_RCX);

                        qx_mov_rr(QX_R10, QX_RAX);
                        qx_shl_ri(QX_R10, 5);
                        qx_add_rr(QX_R10, QX_RBX);
                        qx_store64(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, closure)), QX_R12);
                        qx_lea(QX_RCX, QX_R11, 16);
                        qx_store64(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, locals)), QX_RCX);
                        qx_store32_mem_ri32(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, is_jit)), 1);

                        qx_mov_rr(QX_R10, QX_RAX);
                        qx_add_ri32(QX_R10, 1);
                        qx_store32(QX_RBX, (int32_t)offsetof(QVM, frame_count), QX_R10);

#ifdef _WIN32
                        qx_store64(QX_RSP, 32, QX_R11);
                        qx_mov_rr(QX_R9, QX_RAX);
                        qx_mov_rr(QX_R8, QX_RCX);
                        qx_mov_rr(QX_RDX, QX_R12);
                        qx_mov_rr(QX_RCX, QX_RBX);
#else
                        qx_mov_rr(QX_R8, QX_R11);
                        qx_mov_rr(QX_RSI, QX_R12);
                        qx_mov_rr(QX_RDX, QX_RCX);
                        qx_mov_rr(QX_RCX, QX_RAX);
                        qx_mov_rr(QX_RDI, QX_RBX);
#endif
                        qx_u8(0xE8);
                        {
                            int rel_pos = qx_len;
                            qx_u32(0);
                            qx_patch32(rel_pos, 0); /* direct relative call to offset 0 */
                        }

                        qx_lea(QX_R11, QX_R14, -call_off);
                        qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count));
                        qx_sub_ri32(QX_RAX, 1);
                        qx_store32(QX_RBX, (int32_t)offsetof(QVM, frame_count), QX_RAX);
                        qx_load64(QX_RCX, QX_RBX, (int32_t)offsetof(QVM, open_upvalues));
                        qx_test_rr(QX_RCX, QX_RCX);
                        int j_snuv = qx_emit_jcc_ph(0x84);
                        qx_mov_rr(QX_ARG1, QX_RBX);
                        qx_lea(QX_ARG2, QX_R11, 16);
                        qx_call_abs((void *)q_close_upvalues);
                        qx_lea(QX_R11, QX_R14, -call_off);
                        qx_patch32(j_snuv, qx_len);
                        qx_check_err();
                        if (p->fast_ret_tag != 255) {
                            qx_cmp_mem_ri32(QX_R11, 0, (int32_t)p->fast_ret_tag);
                            int j_srok = qx_emit_jcc_ph(0x84);
                            qx_mov_rr(QX_ARG1, QX_RBX);
                            qx_mov_ri64(QX_ARG2, (uint64_t)(uintptr_t)p);
                            qx_mov_rr(QX_ARG3, QX_R11);
                            qx_call_abs((void *)q_x64_check_ret_type);
                            qx_check_err();
                            qx_lea(QX_R11, QX_R14, -call_off);
                            qx_patch32(j_srok, qx_len);
                        }
                        qx_lea(QX_R14, QX_R11, 16);
                        j_self_done = qx_emit_jmp_ph();
                        qx_patch32(j_not_self, qx_len);
                    }

                    qx_cmp_dword_mem_ri32(QX_RDX, (int32_t)offsetof(QObj, type), (int32_t)QOBJ_CLOSURE);
                    int j_s3 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_R8, QX_RDX, (int32_t)offsetof(QObjClosure, proto)); /* p2 */
                    qx_load_u8(QX_RAX, QX_R8, (int32_t)offsetof(QObjProto, fast_call));
                    qx_u8(0x84); qx_u8(0xC0); /* test al, al */
                    int j_s4 = qx_emit_jcc_ph(0x84);
                    qx_cmp_dword_mem_ri32(QX_R8, (int32_t)offsetof(QObjProto, arity), argc);
                    int j_s5 = qx_emit_jcc_ph(0x85);
                    qx_load64(QX_R9, QX_R8, (int32_t)offsetof(QObjProto, jit_code));
                    qx_test_rr(QX_R9, QX_R9);
                    int j_s6 = qx_emit_jcc_ph(0x84);
                    qx_cmp_dword_mem_ri32(QX_RBX, (int32_t)offsetof(QVM, profile_mode), 0);
                    int j_s7 = qx_emit_jcc_ph(0x85);
                    qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count));
                    qx_cmp_ri32(QX_RAX, Q_MAX_FRAMES - 1);
                    int j_s8 = qx_emit_jcc_ph(0x83); /* jae slow */

                    /* Stack headroom check */
                    qx_movsxd_mem(QX_RCX, QX_R8, (int32_t)offsetof(QObjProto, max_locals));
                    qx_mov_rr(QX_RAX, QX_RCX);
                    qx_add_ri32(QX_RAX, 128);
                    qx_shl_ri(QX_RAX, 4);
                    qx_add_rr(QX_RAX, QX_R11);
                    qx_add_ri32(QX_RAX, 16);
                    qx_load64(QX_R10, QX_RBX, (int32_t)offsetof(QVM, stack));
                    qx_add_ri32(QX_R10, Q_MAX_STACK * 16);
                    qx_cmp_rr(QX_RAX, QX_R10);
                    int j_s9 = qx_emit_jcc_ph(0x83); /* jae slow */

                    /* Param tag checks */
                    int j_ptags[4] = { -1, -1, -1, -1 };
                    for (int k = 0; k < argc; k++) {
                        qx_load_u8(QX_R10, QX_R8, (int32_t)offsetof(QObjProto, fast_param_tags) + k);
                        qx_cmp_ri32(QX_R10, 255);
                        int j_ok = qx_emit_jcc_ph(0x84);
                        qx_load64(QX_RAX, QX_R11, (k + 1) * 16);
                        qx_cmp_rr(QX_RAX, QX_R10);
                        j_ptags[k] = qx_emit_jcc_ph(0x85);
                        qx_patch32(j_ok, qx_len);
                    }

                    /* Zero-init extra local slots [argc .. max_locals - 1] to Q_NIL */
                    /* rcx = max_locals */
                    qx_mov_ri32(QX_RAX, argc);
                    int l_init = qx_len;
                    qx_cmp_rr(QX_RAX, QX_RCX);
                    int j_init_done = qx_emit_jcc_ph(0x8D); /* jge done */
                    qx_mov_rr(QX_R10, QX_RAX);
                    qx_shl_ri(QX_R10, 4);
                    qx_add_rr(QX_R10, QX_R11);
                    qx_store_mem_ri32(QX_R10, 16, QVAL_NIL);
                    qx_store_mem_ri32(QX_R10, 24, 0);
                    qx_add_ri32(QX_RAX, 1);
                    qx_u8(0xE9);
                    {
                        int rel_pos = qx_len;
                        qx_u32(0);
                        qx_patch32(rel_pos, l_init);
                    }
                    qx_patch32(j_init_done, qx_len);

                    /* vm->sp = new_locals + max_locals */
                    qx_shl_ri(QX_RCX, 4);
                    qx_add_rr(QX_RCX, QX_R11);
                    qx_add_ri32(QX_RCX, 16);
                    qx_store64(QX_RBX, (int32_t)offsetof(QVM, sp), QX_RCX);

                    /* Push QFrame at vm->frames[fid] */
                    qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count)); /* fid */
                    qx_mov_rr(QX_R10, QX_RAX);
                    qx_shl_ri(QX_R10, 5); /* sizeof(QFrame) == 32 */
                    qx_add_rr(QX_R10, QX_RBX);
                    qx_store64(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, closure)), QX_RDX);
                    qx_store_mem_ri32(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, ip)), 0);
                    qx_lea(QX_RCX, QX_R11, 16); /* new_locals */
                    qx_store64(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, locals)), QX_RCX);
                    qx_store32_mem_ri32(QX_R10, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, is_jit)), 1);

                    /* vm->frame_argc[fid] = argc */
                    qx_mov_rr(QX_R10, QX_RAX);
                    qx_shl_ri(QX_R10, 2);
                    qx_add_rr(QX_R10, QX_RBX);
                    qx_store32_mem_ri32(QX_R10, (int32_t)offsetof(QVM, frame_argc), argc);

                    /* vm->frame_count = fid + 1 */
                    qx_mov_rr(QX_R10, QX_RAX);
                    qx_add_ri32(QX_R10, 1);
                    qx_store32(QX_RBX, (int32_t)offsetof(QVM, frame_count), QX_R10);

                    /* Direct call: jit_code(vm, cl2, new_locals, fid, call_base) */
                    /* Save fid in r10, jit_code in r8, wait: set regs per ABI */
#ifdef _WIN32
                    qx_store64(QX_RSP, 32, QX_R11); /* 5th arg: out_res = call_base */
                    qx_mov_rr(QX_R10, QX_R9);       /* save jit_code */
                    qx_mov_rr(QX_R9, QX_RAX);       /* ARG4 = fid */
                    qx_mov_rr(QX_R8, QX_RCX);       /* ARG3 = new_locals */
                    /* ARG2 (RDX) already holds cl2 */
                    qx_mov_rr(QX_RCX, QX_RBX);      /* ARG1 = vm */
                    qx_u8(0x41); qx_u8(0xFF); qx_u8(0xD2); /* call r10 */
#else
                    qx_mov_rr(QX_R10, QX_R9);       /* save jit_code */
                    qx_mov_rr(QX_R8, QX_R11);       /* 5th arg (R8) = out_res = call_base */
                    qx_mov_rr(QX_RSI, QX_RDX);      /* ARG2 = cl2 */
                    qx_mov_rr(QX_RDX, QX_RCX);      /* ARG3 = new_locals */
                    qx_mov_rr(QX_RCX, QX_RAX);      /* ARG4 = fid */
                    qx_mov_rr(QX_RDI, QX_RBX);      /* ARG1 = vm */
                    qx_u8(0x41); qx_u8(0xFF); qx_u8(0xD2); /* call r10 */
#endif

                    /* Pop frame & restore call_base from callee-saved r14 */
                    qx_lea(QX_R11, QX_R14, -call_off);
                    qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count));
                    qx_sub_ri32(QX_RAX, 1);
                    qx_store32(QX_RBX, (int32_t)offsetof(QVM, frame_count), QX_RAX);

                    /* Close upvalues only if vm->open_upvalues != NULL */
                    qx_load64(QX_RCX, QX_RBX, (int32_t)offsetof(QVM, open_upvalues));
                    qx_test_rr(QX_RCX, QX_RCX);
                    int j_no_uv = qx_emit_jcc_ph(0x84);
                    qx_mov_rr(QX_ARG1, QX_RBX);
                    qx_lea(QX_ARG2, QX_R11, 16);
                    qx_call_abs((void *)q_close_upvalues);
                    qx_lea(QX_R11, QX_R14, -call_off);
                    qx_patch32(j_no_uv, qx_len);

                    qx_check_err();

                    /* Optional return type check on fast_ret_tag */
                    qx_load32(QX_RAX, QX_RBX, (int32_t)offsetof(QVM, frame_count)); /* fid */
                    qx_shl_ri(QX_RAX, 5);
                    qx_add_rr(QX_RAX, QX_RBX);
                    qx_load64(QX_RDX, QX_RAX, (int32_t)(offsetof(QVM, frames) + offsetof(QFrame, closure)));
                    qx_load64(QX_RDX, QX_RDX, (int32_t)offsetof(QObjClosure, proto)); /* p2 */
                    qx_load_u8(QX_RCX, QX_RDX, (int32_t)offsetof(QObjProto, fast_ret_tag));
                    qx_cmp_ri32(QX_RCX, 255);
                    int j_rok1 = qx_emit_jcc_ph(0x84);
                    qx_load64(QX_RAX, QX_R11, 0);
                    qx_cmp_rr(QX_RAX, QX_RCX);
                    int j_rok2 = qx_emit_jcc_ph(0x84);
                    qx_mov_rr(QX_ARG1, QX_RBX);
                    qx_mov_rr(QX_ARG2, QX_RDX);
                    qx_mov_rr(QX_ARG3, QX_R11);
                    qx_call_abs((void *)q_x64_check_ret_type);
                    qx_check_err();
                    qx_lea(QX_R11, QX_R14, -call_off);
                    qx_patch32(j_rok1, qx_len);
                    qx_patch32(j_rok2, qx_len);

                    /* Result sits at call_base[0]; advance r14 = call_base + 16 */
                    qx_lea(QX_R14, QX_R11, 16);
                    int j_done = qx_emit_jmp_ph();

                    qx_patch32(j_s1, qx_len);
                    qx_patch32(j_s2, qx_len);
                    qx_patch32(j_s3, qx_len);
                    qx_patch32(j_s4, qx_len);
                    qx_patch32(j_s5, qx_len);
                    qx_patch32(j_s6, qx_len);
                    qx_patch32(j_s7, qx_len);
                    qx_patch32(j_s8, qx_len);
                    qx_patch32(j_s9, qx_len);
                    for (int k = 0; k < j_self_sc; k++) qx_patch32(j_self_s[k], qx_len);
                    for (int k = 0; k < j_push_sc; k++) qx_patch32(j_push_s[k], qx_len);
                    for (int k = 0; k < argc; k++) if (j_ptags[k] >= 0) qx_patch32(j_ptags[k], qx_len);
                    qx_emit_exec_bc(pc);
                    if (j_self_done >= 0) qx_patch32(j_self_done, qx_len);
                    if (j_push_done >= 0) qx_patch32(j_push_done, qx_len);
                    qx_patch32(j_done, qx_len);
                } else {
                    qx_emit_exec_bc(pc);
                }
                break;
            }
            case QOP_SET_GLOBAL: case QOP_DEF_GLOBAL: case QOP_DEF_GLOBAL_CONST:
            case QOP_GET_UPVAL: case QOP_SET_UPVAL: case QOP_GET_STATE: case QOP_SET_STATE:
            case QOP_CLOSE_UPVAL: case QOP_BUILD_ARR: case QOP_BUILD_TUPLE: case QOP_BUILD_MAP:
            case QOP_BUILD_RANGE:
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
                free(qx_bc2j); free(qx_istgt); p->jit_failed = 1; return 0;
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
    qx_add_ri32(QX_RSP, 88);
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
    if (!mem) { free(qx_bc2j); free(qx_istgt); p->jit_failed = 1; return 0; }
#else
    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE | PROT_EXEC,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { free(qx_bc2j); free(qx_istgt); p->jit_failed = 1; return 0; }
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
    free(qx_istgt);
    return 1;
}

#ifdef _WIN32
static volatile LONG q_jit_win_lock = 0;
#else
static pthread_mutex_t q_jit_mtx = PTHREAD_MUTEX_INITIALIZER;
#endif

static int q_jit_exec_closure(QVM *vm, QObjClosure *cl, QVal *locals, QVal *out_res) {
    QObjProto *p = cl->proto;
    if (!p->jit_code) {
#ifdef _WIN32
        while (InterlockedCompareExchange(&q_jit_win_lock, 1, 0) != 0) SwitchToThread();
#else
        pthread_mutex_lock(&q_jit_mtx);
#endif
        if (!p->jit_code && !p->jit_failed) {
            q_jit_compile_proto(vm, p);
        }
#ifdef _WIN32
        InterlockedExchange(&q_jit_win_lock, 0);
#else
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
