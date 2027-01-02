/* Four 8-bit values made one word, as a kernel writes a pixel: V3D 7.1 packs 2 x 32 to 2 x 16 and 4 x 16 to 4 x 8
 * bits, and both take only the low bits. So three instructions do what masks, shifts and ors need ten for.
 */
static nir_def *
pack_bytes_source(nir_builder *b, nir_scalar s)
{
        s = nir_scalar_chase_movs(s);
        if (nir_scalar_is_alu(s)) {
                const nir_op op = nir_scalar_alu_op(s);
                if (op == nir_op_u2u8 || op == nir_op_i2i8) {
                        nir_scalar from = nir_scalar_chase_alu_src(s, 0);
                        if (from.def->bit_size == 32)
                                return nir_mov_scalar(b, from);
                }
        }
        return nir_u2u32(b, nir_mov_scalar(b, s));
}

/* Which byte of which word s is. Loads are taken apart with unpack_32_4x8, kernels also do it with shifts. */
static bool
pack_bytes_byte_of(nir_scalar s, nir_scalar *word, unsigned *byte)
{
        s = nir_scalar_chase_movs(s);
        if (!nir_scalar_is_alu(s))
                return false;
        const nir_alu_instr *alu = nir_def_as_alu(s.def);
        if (alu->op == nir_op_unpack_32_4x8) {
                *word = nir_scalar_chase_movs(nir_get_scalar(alu->src[0].src.ssa, alu->src[0].swizzle[0]));
                *byte = s.comp;
                return true;
        }
        if (alu->op != nir_op_u2u8)
                return false;
        *word = nir_scalar_chase_movs(nir_scalar_chase_alu_src(s, 0));
        *byte = 0;
        if (nir_scalar_is_alu(*word) && nir_scalar_alu_op(*word) == nir_op_ushr) {
                const nir_scalar by = nir_scalar_chase_alu_src(*word, 1);
                if (nir_scalar_is_const(by) && nir_scalar_as_uint(by) % 8 == 0 && nir_scalar_as_uint(by) < 32) {
                        *byte = nir_scalar_as_uint(by) / 8;
                        *word = nir_scalar_chase_movs(nir_scalar_chase_alu_src(*word, 0));
                }
        }
        return word->def->bit_size == 32;
}

static bool
pack_bytes_instr(nir_builder *b, nir_alu_instr *alu, void *data)
{
        nir_scalar part[4];
        b->cursor = nir_before_instr(&alu->instr);
        switch (alu->op) {
        case nir_op_pack_32_4x8:
        case nir_op_pack_32_4x8_split:
                for (unsigned i = 0; i < 4; i++) {
                        part[i] = alu->op == nir_op_pack_32_4x8 ?
                                nir_get_scalar(alu->src[0].src.ssa, alu->src[0].swizzle[i]) :
                                nir_get_scalar(alu->src[i].src.ssa, alu->src[i].swizzle[0]);
                }
                break;
        case nir_op_u2u32: {
                /* The top byte of a word needs no mask. */
                nir_scalar s = nir_scalar_chase_movs(nir_get_scalar(alu->src[0].src.ssa, alu->src[0].swizzle[0]));
                if (alu->def.num_components != 1 || s.def->bit_size != 8 || !nir_scalar_is_alu(s) ||
                    nir_scalar_alu_op(s) != nir_op_u2u8)
                        return false;
                s = nir_scalar_chase_movs(nir_scalar_chase_alu_src(s, 0));
                if (s.def->bit_size != 32 || !nir_scalar_is_alu(s) || nir_scalar_alu_op(s) != nir_op_ushr)
                        return false;
                const nir_scalar by = nir_scalar_chase_alu_src(s, 1);
                if (!nir_scalar_is_const(by) || (nir_scalar_as_uint(by) & 31) < 24)
                        return false;
                nir_def_replace(&alu->def, nir_mov_scalar(b, s));
                return true;
        }
        default:
                return false;
        }
        /* a pixel that is only copied stays one word */
        nir_scalar word, other;
        unsigned byte, same = 0;
        if (pack_bytes_byte_of(part[0], &word, &byte) && byte == 0) {
                for (same = 1; same < 4; same++) {
                        if (!pack_bytes_byte_of(part[same], &other, &byte) || byte != same || !nir_scalar_equal(other, word))
                                break;
                }
        }
        if (same == 4) {
                nir_def_replace(&alu->def, nir_mov_scalar(b, word));
                return true;
        }
        nir_def *low = nir_pack_2x32_to_2x16_v3d(b, pack_bytes_source(b, part[0]), pack_bytes_source(b, part[1]));
        nir_def *high = nir_pack_2x32_to_2x16_v3d(b, pack_bytes_source(b, part[2]), pack_bytes_source(b, part[3]));
        nir_def_replace(&alu->def, nir_pack_4x16_to_4x8_v3d(b, low, high));
        return true;
}

static bool
v3d_pack_bytes(nir_shader *s)
{
        return nir_shader_alu_pass(s, pack_bytes_instr, nir_metadata_control_flow, NULL);
}
