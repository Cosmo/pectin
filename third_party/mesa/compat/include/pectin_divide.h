/* Division of 32-bit integers. nir_lower_idiv multiplies by a fixed-point reciprocal, which takes the high half of two
 * products. V3D has no instruction for those, so that is some 50 instructions for a division. This takes about 20:
 * a quotient from floating point that is never too high, the exact remainder of it, and the same again for the
 * remainder.
 *
 * The reciprocal is lowered by 8 to 16 parts in 2^24. That is more than the roundings of both operands, the
 * reciprocal and the product can add, and less than one part in 2^19. So the first quotient q satisfies
 * 0 <= n / d - q < 2^13 + 1, and the second one is at most 1 too low.
 */
static nir_def *
divide_unsigned(nir_builder *b, nir_def *n, nir_def *d, bool modulo)
{
        nir_def *by = nir_iadd_imm(b, nir_frcp(b, nir_u2f32(b, d)), -8);
        nir_def *q = nir_f2u32(b, nir_fmul(b, nir_u2f32(b, n), by));
        nir_def *r = nir_isub(b, n, nir_imul(b, q, d));
        nir_def *more = nir_f2u32(b, nir_fmul(b, nir_u2f32(b, r), by));
        r = nir_isub(b, r, nir_imul(b, more, d));
        nir_def *last = nir_uge(b, r, d);
        if (modulo)
                return nir_bcsel(b, last, nir_isub(b, r, d), r);
        q = nir_iadd(b, q, more);
        return nir_bcsel(b, last, nir_iadd_imm(b, q, 1), q);
}

static bool
divide_instr(const nir_instr *instr, UNUSED const void *data)
{
        if (instr->type != nir_instr_type_alu)
                return false;
        const nir_alu_instr *alu = nir_instr_as_alu(instr);
        return alu->def.bit_size == 32 &&
               (alu->op == nir_op_udiv || alu->op == nir_op_umod || alu->op == nir_op_idiv ||
                alu->op == nir_op_irem || alu->op == nir_op_imod);
}

static nir_def *
divide(nir_builder *b, nir_instr *instr, UNUSED void *data)
{
        nir_alu_instr *alu = nir_instr_as_alu(instr);
        nir_def *n = nir_ssa_for_alu_src(b, alu, 0), *d = nir_ssa_for_alu_src(b, alu, 1);
        b->fp_math_ctrl |= nir_fp_exact;
        if (alu->op == nir_op_udiv || alu->op == nir_op_umod)
                return divide_unsigned(b, n, d, alu->op == nir_op_umod);
        nir_def *r = divide_unsigned(b, nir_iabs(b, n), nir_iabs(b, d), alu->op != nir_op_idiv);
        if (alu->op == nir_op_idiv)
                return nir_bcsel(b, nir_ilt_imm(b, nir_ixor(b, n, d), 0), nir_ineg(b, r), r);
        r = nir_bcsel(b, nir_ilt_imm(b, n, 0), nir_ineg(b, r), r);
        if (alu->op == nir_op_irem)
                return r;
        nir_def *fits = nir_ior(b, nir_ieq_imm(b, r, 0), nir_ige_imm(b, nir_ixor(b, r, d), 0));
        return nir_bcsel(b, fits, r, nir_iadd(b, r, d));
}

bool
v3d_divide(nir_shader *s)
{
        return nir_shader_lower_instructions(s, divide_instr, divide, NULL);
}
