/* The TMU works on several reads of a thread at once, but the thread waits for all of them as soon as it needs one.
 * "t[i] = a[i]; t[i + 1] = a[i + 1]; ..." waits once per value that way. This pass moves a read up to the one before
 * it, with the calculation of its address, for as many values as the TMU's queue has room for. Reads stay behind
 * barriers, atomics, and writes to the same kind of memory, unless nothing writes to their buffer.
 */
#define BATCH_MOST_READS 8
#define BATCH_MOST_MOVED 24

struct batch {
        nir_instr *last;                /* the read that the next one goes behind */
        nir_def *value[BATCH_MOST_READS];
        unsigned reads, values;
        /* since then */
        bool wrote_shared, wrote_buffer, wrote_register;
        nir_instr *move[BATCH_MOST_MOVED];
        unsigned moves;
};

/* Puts what "instr" needs, and has to move with it, into move[]. */
static bool
batch_needs(struct batch *b, nir_instr *instr);

static bool
batch_needs_src(nir_src *src, void *data)
{
        struct batch *b = data;
        nir_instr *from = nir_def_instr(src->ssa);
        for (unsigned i = 0; i < b->reads; i++) {
                if (src->ssa == b->value[i])
                        return false;
        }
        if (from->block != b->last->block || from->index <= b->last->index)
                return true;
        for (unsigned i = 0; i < b->moves; i++) {
                if (b->move[i] == from)
                        return true;
        }
        if (from->type == nir_instr_type_intrinsic) {
                const nir_intrinsic_instr *in = nir_instr_as_intrinsic(from);
                if (in->intrinsic != nir_intrinsic_load_reg || b->wrote_register)
                        return false;
        } else if (from->type != nir_instr_type_alu && from->type != nir_instr_type_load_const) {
                return false;
        }
        return batch_needs(b, from);
}

static bool
batch_needs(struct batch *b, nir_instr *instr)
{
        if (!nir_foreach_src(instr, batch_needs_src, b) || b->moves == BATCH_MOST_MOVED)
                return false;
        b->move[b->moves++] = instr;
        return true;
}

bool
v3d_batch_reads(nir_shader *s, unsigned most_values)
{
        bool progress = false;
        nir_foreach_function_impl(impl, s) {
                bool changed = false;
                nir_metadata_require(impl, nir_metadata_instr_index);
                nir_foreach_block(block, impl) {
                        struct batch b = { 0 };
                        nir_foreach_instr_safe(instr, block) {
                                if (instr->type == nir_instr_type_tex || instr->type == nir_instr_type_call) {
                                        b.last = NULL;
                                        continue;
                                }
                                if (instr->type != nir_instr_type_intrinsic)
                                        continue;
                                nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
                                bool behind = false;    /* it has to stay there */
                                switch (in->intrinsic) {
                                case nir_intrinsic_load_shared:
                                        behind = b.wrote_shared;
                                        break;
                                case nir_intrinsic_load_ssbo:
                                        /* (one address for all lanes: read with the uniform stream) */
                                        if (nir_intrinsic_access(in) & ACCESS_CAN_REORDER && !nir_src_is_divergent(&in->src[1]))
                                                continue;
                                        behind = b.wrote_buffer && !(nir_intrinsic_access(in) & ACCESS_CAN_REORDER);
                                        break;
                                case nir_intrinsic_store_shared:
                                        b.wrote_shared = true;
                                        continue;
                                case nir_intrinsic_store_ssbo:
                                        b.wrote_buffer = true;
                                        continue;
                                case nir_intrinsic_store_reg:
                                        b.wrote_register = true;
                                        continue;
                                case nir_intrinsic_load_ubo:
                                case nir_intrinsic_load_reg:
                                case nir_intrinsic_decl_reg:
                                case nir_intrinsic_load_subgroup_invocation:
                                case nir_intrinsic_read_invocation:
                                case nir_intrinsic_shuffle:
                                        continue;
                                default:
                                        b.last = NULL;
                                        continue;
                                }
                                if (nir_intrinsic_access(in) & (ACCESS_VOLATILE | ACCESS_ATOMIC)) {
                                        b.last = NULL;
                                        continue;
                                }
                                const unsigned n = in->def.num_components;
                                b.moves = 0;
                                if (b.last && !behind && b.reads < BATCH_MOST_READS && b.values + n <= most_values &&
                                    batch_needs(&b, instr)) {
                                        for (unsigned i = 0; i < b.moves; i++) {
                                                changed |= nir_instr_move(nir_after_instr(b.last), b.move[i]);
                                                b.move[i]->index = b.last->index;
                                                b.last = b.move[i];
                                        }
                                } else {
                                        b = (struct batch){ .last = instr };
                                }
                                b.value[b.reads++] = &in->def;
                                b.values += n;
                        }
                }
                progress |= nir_progress(changed, impl, nir_metadata_control_flow);
        }
        return progress;
}
