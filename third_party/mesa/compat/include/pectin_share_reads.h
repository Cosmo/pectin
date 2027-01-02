/* Threadgroup memory read at an address that is the same in all 16 lanes, such as a[row * 32 + k] in a product of
 * matrices, where "row" comes from the thread's position in y: the TMU would fetch one value 16 times. This pass
 * collects such reads, lets every lane fetch a different one of them, and hands the values round with "shuffle".
 * The TMU delivers 4 lanes of 32 bits per cycle, so up to 16 values cost as much as one before.
 */
#define SHARE_LANES 16
#define SHARE_MOST_READS 64
#define SHARE_MOST_WORDS 128
#define SHARE_MOST_TERMS 8

/* sum of value[i] * times[i], plus bytes */
struct share_address {
        nir_scalar value[SHARE_MOST_TERMS];
        uint32_t times[SHARE_MOST_TERMS];
        unsigned terms;
        uint32_t bytes;
};

struct share_fetch {
        nir_def *values;        /* lane i has word i of this fetch */
        unsigned lane;
};

static bool
share_split(nir_scalar s, uint32_t times, struct share_address *a)
{
        if (nir_scalar_is_const(s)) {
                a->bytes += nir_scalar_as_uint(s) * times;
                return true;
        }
        if (nir_scalar_is_alu(s) && s.def->bit_size == 32) {
                const nir_op op = nir_scalar_alu_op(s);
                if (op == nir_op_mov)
                        return share_split(nir_scalar_chase_alu_src(s, 0), times, a);
                if (op == nir_op_iadd || op == nir_op_isub) {
                        return share_split(nir_scalar_chase_alu_src(s, 0), times, a) &&
                               share_split(nir_scalar_chase_alu_src(s, 1), op == nir_op_isub ? -times : times, a);
                }
                if (op == nir_op_ishl || op == nir_op_imul) {
                        for (unsigned i = 0; i < (op == nir_op_imul ? 2 : 1); i++) {
                                nir_scalar by = nir_scalar_chase_alu_src(s, 1 - i);
                                if (!nir_scalar_is_const(by))
                                        continue;
                                const uint32_t n = nir_scalar_as_uint(by);
                                return share_split(nir_scalar_chase_alu_src(s, i),
                                                   times * (op == nir_op_imul ? n : 1u << (n & 31)), a);
                        }
                }
                if (op == nir_op_ior) {         /* (x << n) | less than 1 << n */
                        nir_scalar x = nir_scalar_chase_alu_src(s, 0), low = nir_scalar_chase_alu_src(s, 1);
                        if (nir_scalar_is_const(low) && nir_scalar_is_alu(x) && nir_scalar_alu_op(x) == nir_op_ishl) {
                                nir_scalar n = nir_scalar_chase_alu_src(x, 1);
                                if (nir_scalar_is_const(n) && nir_scalar_as_uint(low) < 1u << (nir_scalar_as_uint(n) & 31))
                                        return share_split(x, times, a) && share_split(low, times, a);
                        }
                }
        }
        for (unsigned i = 0; i < a->terms; i++) {
                if (nir_scalar_equal(a->value[i], s)) {
                        a->times[i] += times;
                        return true;
                }
        }
        if (a->terms == SHARE_MOST_TERMS)
                return false;
        a->value[a->terms] = s;
        a->times[a->terms++] = times;
        return true;
}

/* The same value in all lanes? The 16 lanes hold consecutive threads, so they agree on the index without its low four bits. */
static bool
share_agrees(nir_scalar s, nir_block *block, unsigned depth)
{
        if (nir_scalar_is_const(s) || !nir_def_is_divergent_at_use_block(s.def, block))
                return true;
        if (!nir_scalar_is_alu(s) || depth == 8)
                return false;
        const nir_op op = nir_scalar_alu_op(s);
        if (op == nir_op_ushr || op == nir_op_iand) {
                nir_scalar x = nir_scalar_chase_alu_src(s, 0), by = nir_scalar_chase_alu_src(s, 1);
                if (nir_scalar_is_intrinsic(x) && nir_scalar_intrinsic_op(x) == nir_intrinsic_load_local_invocation_index &&
                    nir_scalar_is_const(by)) {
                        const uint32_t n = nir_scalar_as_uint(by);
                        return op == nir_op_ushr ? (n & 31) >= 4 : (n & (SHARE_LANES - 1)) == 0;
                }
        }
        const nir_op_info *info = &nir_op_infos[op];
        if (info->output_size)          /* (a dot product or the like) */
                return false;
        for (unsigned i = 0; i < info->num_inputs; i++) {
                if (info->input_sizes[i] || !share_agrees(nir_scalar_chase_alu_src(s, i), block, depth + 1))
                        return false;
        }
        return true;
}

static bool
share_same_base(const struct share_address *a, const struct share_address *b)
{
        if (a->terms != b->terms)
                return false;
        for (unsigned i = 0; i < a->terms; i++) {
                unsigned j = 0;
                while (j < b->terms && !nir_scalar_equal(a->value[i], b->value[j]))
                        j++;
                if (j == b->terms || a->times[i] != b->times[j])
                        return false;
        }
        return true;
}

static int
share_word(const int32_t *word, unsigned words, int32_t w)
{
        for (unsigned i = 0; i < words; i++) {
                if (word[i] == w)
                        return i;
        }
        return -1;
}

/* Reads from the first of them on, with one base. None of them is behind a write. */
static bool
share_group(nir_builder *b, nir_intrinsic_instr **read, const struct share_address *address, unsigned reads)
{
        int32_t word[SHARE_MOST_WORDS];         /* counted from the first read's address */
        struct share_fetch from[SHARE_MOST_WORDS];
        unsigned words = 0;
        for (unsigned i = 0; i < reads; i++) {
                for (unsigned c = 0; c < read[i]->def.num_components; c++) {
                        const int32_t w = (int32_t)(address[i].bytes - address[0].bytes) / 4 + (int)c;
                        if (share_word(word, words, w) >= 0)
                                continue;
                        if (words == SHARE_MOST_WORDS)
                                return false;
                        from[words].values = NULL;
                        word[words++] = w;
                }
        }
        if (words < 2)
                return false;
        for (unsigned i = 1; i < words; i++) {
                for (unsigned j = i; j && word[j - 1] > word[j]; j--)
                        SWAP(word[j - 1], word[j]);
        }

        b->cursor = nir_before_instr(&read[0]->instr);
        nir_def *lane = NULL;
        for (unsigned i = 0; i < words; i++) {
                if (from[i].values)
                        continue;
                /* "rows" rows of "across" neighbours each, as many as there are in 16 lanes */
                unsigned across = 1, rows = 1;
                int32_t apart = 0;
                for (unsigned a = 1; a <= SHARE_LANES; a *= 2) {
                        bool all = true;
                        for (unsigned k = a / 2; k < a && all; k++) {
                                const int at = share_word(word, words, word[i] + (int)k);
                                all = at >= 0 && !from[at].values;
                        }
                        if (!all)
                                break;
                        if (a > across * rows)
                                across = a, rows = 1;
                        for (unsigned j = i + 1; j < words && a < SHARE_LANES; j++) {
                                const int32_t d = word[j] - word[i];
                                unsigned r = 1;
                                if (d < (int32_t)a)
                                        continue;
                                for (; r < SHARE_LANES / a; r++) {
                                        bool row = true;
                                        for (unsigned k = 0; k < a && row; k++) {
                                                const int at = share_word(word, words, word[i] + (int)r * d + (int)k);
                                                row = at >= 0 && !from[at].values;
                                        }
                                        if (!row)
                                                break;
                                }
                                if (a * r > across * rows)
                                        across = a, rows = r, apart = d;
                        }
                }
                nir_def *offset = nir_imm_int(b, 4 * word[i]);
                if (across * rows > 1) {
                        if (!lane)
                                lane = nir_load_subgroup_invocation(b);
                        nir_def *column = nir_iand_imm(b, lane, across - 1);
                        nir_def *row = nir_ushr_imm(b, lane, util_logbase2(across));
                        if (across * rows < SHARE_LANES)        /* the lanes that are left over read the last row again */
                                row = nir_umin(b, row, nir_imm_int(b, (int)rows - 1));
                        offset = nir_iadd(b, offset, nir_ishl_imm(b, column, 2));
                        if (rows > 1)
                                offset = nir_iadd(b, offset, nir_imul_imm(b, row, 4 * apart));
                }
                nir_def *values = nir_load_shared(b, 1, 32, nir_iadd(b, read[0]->src[0].ssa, offset),
                                                  .base = nir_intrinsic_base(read[0]), .align_mul = 4, .align_offset = 0);
                for (unsigned k = 0; k < across * rows; k++) {
                        const int at = share_word(word, words, word[i] + (int)(k / across) * apart + (int)(k % across));
                        from[at].values = values;
                        from[at].lane = across * rows > 1 ? k : SHARE_LANES;
                }
        }

        for (unsigned i = 0; i < reads; i++) {
                nir_def *c[NIR_MAX_VEC_COMPONENTS];
                b->cursor = nir_before_instr(&read[i]->instr);
                for (unsigned k = 0; k < read[i]->def.num_components; k++) {
                        const int at = share_word(word, words, (int32_t)(address[i].bytes - address[0].bytes) / 4 + (int)k);
                        c[k] = from[at].lane == SHARE_LANES ? from[at].values :
                               nir_read_invocation(b, from[at].values, nir_imm_int(b, (int)from[at].lane));
                }
                nir_def_replace(&read[i]->def, nir_vec(b, c, read[i]->def.num_components));
        }
        return true;
}

static bool
share_flush(nir_builder *b, nir_intrinsic_instr **read, struct share_address *address, unsigned *reads)
{
        bool progress = false;
        for (unsigned i = 0; i < *reads; i++) {
                nir_intrinsic_instr *same[SHARE_MOST_READS];
                struct share_address at[SHARE_MOST_READS];
                unsigned n = 0;
                if (!read[i])
                        continue;
                const nir_intrinsic_instr *first = read[i];
                for (unsigned j = i; j < *reads; j++) {
                        if (!read[j] || nir_intrinsic_base(read[j]) != nir_intrinsic_base(first) ||
                            (address[j].bytes - address[i].bytes) % 4 || !share_same_base(&address[i], &address[j]))
                                continue;
                        same[n] = read[j];
                        at[n++] = address[j];
                        if (j != i)
                                read[j] = NULL;
                }
                progress |= share_group(b, same, at, n);
        }
        *reads = 0;
        return progress;
}

bool
v3d_share_reads(nir_shader *s)
{
        if (s->info.workgroup_size_variable ||
            s->info.workgroup_size[0] * s->info.workgroup_size[1] * s->info.workgroup_size[2] % SHARE_LANES)
                return false;           /* not all lanes run */
        bool progress = false;
        nir_divergence_analysis(s);
        nir_foreach_function_impl(impl, s) {
                nir_builder b = nir_builder_create(impl);
                bool changed = false;
                nir_foreach_block(block, impl) {
                        nir_intrinsic_instr *read[SHARE_MOST_READS];
                        struct share_address address[SHARE_MOST_READS];
                        unsigned reads = 0;
                        if (block->divergent)
                                continue;
                        nir_foreach_instr_safe(instr, block) {
                                if (instr->type == nir_instr_type_call) {
                                        changed |= share_flush(&b, read, address, &reads);
                                        continue;
                                }
                                if (instr->type != nir_instr_type_intrinsic)
                                        continue;
                                nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
                                if (in->intrinsic != nir_intrinsic_load_shared) {
                                        if (in->intrinsic == nir_intrinsic_store_shared ||
                                            in->intrinsic == nir_intrinsic_shared_atomic ||
                                            in->intrinsic == nir_intrinsic_shared_atomic_swap ||
                                            in->intrinsic == nir_intrinsic_barrier)
                                                changed |= share_flush(&b, read, address, &reads);
                                        continue;
                                }
                                if (in->def.bit_size != 32 || nir_intrinsic_access(in) & (ACCESS_VOLATILE | ACCESS_ATOMIC))
                                        continue;
                                if (reads == SHARE_MOST_READS)
                                        changed |= share_flush(&b, read, address, &reads);
                                struct share_address *a = &address[reads];
                                *a = (struct share_address){ 0 };
                                bool agrees = share_split(nir_get_scalar(in->src[0].ssa, 0), 1, a);
                                for (unsigned i = 0; i < a->terms && agrees; i++)
                                        agrees = share_agrees(a->value[i], block, 0);
                                if (agrees)
                                        read[reads++] = in;
                        }
                        changed |= share_flush(&b, read, address, &reads);
                }
                progress |= nir_progress(changed, impl, nir_metadata_control_flow);
        }
        return progress;
}

static bool
share_move_to_use(nir_src *src, void *instr)
{
        nir_instr *from = nir_def_instr(src->ssa);
        if (from->type == nir_instr_type_intrinsic && !from->pass_flags && from->block == ((nir_instr *)instr)->block &&
            nir_instr_as_intrinsic(from)->intrinsic == nir_intrinsic_read_invocation) {
                nir_instr_move(nir_before_instr(instr), from);
                from->pass_flags = 1;
        }
        return true;
}

/* Takes a value from another lane right before its first use. All values of a fetch wait in one register until then,
 * and not in one each: a loop with four turns at once needs 24 fewer registers that way.
 */
bool
v3d_shuffle_late(nir_shader *s)
{
        nir_foreach_function_impl(impl, s) {
                nir_foreach_block(block, impl) {
                        nir_foreach_instr(instr, block)
                                instr->pass_flags = 0;
                        nir_foreach_instr_safe(instr, block) {
                                if (instr->type != nir_instr_type_phi)
                                        nir_foreach_src(instr, share_move_to_use, instr);
                        }
                }
                nir_progress(true, impl, nir_metadata_control_flow);
        }
        return true;
}
