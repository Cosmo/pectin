/* "atomic_fetch_add(&total[i], part[i])" without a use of the result does nothing when part[i] is 0. That's what the
 * end of a histogram is made of: each threadgroup adds its few filled bins, and all the empty ones, to the same
 * words in memory, which the TMU has to do one after another. So those lanes skip it.
 */
static bool
skip_empty_atomic(nir_builder *b, nir_intrinsic_instr *in, void *state)
{
        if (in->intrinsic != nir_intrinsic_ssbo_atomic || !nir_def_is_unused(&in->def) || in->def.bit_size != 32)
                return false;
        switch (nir_intrinsic_atomic_op(in)) {
        case nir_atomic_op_iadd:
        case nir_atomic_op_ior:
        case nir_atomic_op_ixor:
        case nir_atomic_op_umax:
                break;
        default:
                return false;
        }
        /* a value from memory: often 0, unlike one that was calculated or is the same in every turn */
        nir_intrinsic_instr *from = nir_src_as_intrinsic(in->src[2]);
        if (!from || (from->intrinsic != nir_intrinsic_load_shared && from->intrinsic != nir_intrinsic_load_ssbo &&
                      from->intrinsic != nir_intrinsic_shared_atomic))
                return false;
        b->cursor = nir_before_instr(&in->instr);
        nir_if *filled = nir_push_if(b, nir_ine_imm(b, in->src[2].ssa, 0));
        nir_pop_if(b, filled);
        nir_instr_move(nir_before_block(nir_if_first_then_block(filled)), &in->instr);
        return true;
}

bool
v3d_skip_empty_atomics(nir_shader *s)
{
        return nir_shader_intrinsics_pass(s, skip_empty_atomic, nir_metadata_none, NULL);
}
