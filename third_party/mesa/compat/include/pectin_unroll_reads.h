/* A loop that walks through a buffer reads one value per turn: "for (k = 0; k < n; k++) sum += a[x + k] * w[k]".
 * The TMU and the uniform stream deliver four neighbours as fast as one, so this pass makes four turns at once of
 * such loops, and nir_opt_load_store_vectorize joins the reads. What is left of a count that isn't a multiple of
 * four runs in a copy of the loop as it was. Only innermost loops without other branches, that count up by one.
 *
 * A loop that steps through a buffer with a wider stride, "for (k = first; k < n; k += step)", gets the same when it
 * only reads: four reads are under way at once then, and the lanes' different numbers of turns are kept track of
 * once in four turns.
 */
#define UNROLL_TURNS 4
#define UNROLL_MOST_INSTRS 64
#define UNROLL_MOST_VALUES 16

struct unroll {
        nir_builder *b;
        nir_block *body;
        nir_scalar end;                 /* the counter's value after the last turn, */
        bool end_is_last;               /* or in it */
        bool below;                     /* the loop goes on while the counter's next value is below end */
        nir_def *step;                  /* of such a loop, NULL: 1 */
        unsigned counter;               /* index into phi[] */
        unsigned phis, exits;
        nir_phi_instr *phi[UNROLL_MOST_VALUES];
        nir_def *next[UNROLL_MOST_VALUES];      /* phi[i] in the next turn */
        nir_phi_instr *exit[UNROLL_MOST_VALUES];
        nir_def *last[UNROLL_MOST_VALUES];      /* exit[i]: this value of the last turn */
        bool inside;                    /* take clamps as if their value was always in the range */
};

/* min(max(phi, low), high), in either order */
struct unroll_clamp {
        nir_alu_instr *alu;
        unsigned phi;
        nir_scalar low, high;
};

static bool
unroll_is_clamp(const struct unroll *u, nir_scalar s, struct unroll_clamp *clamp)
{
        if (!nir_scalar_is_alu(s) || s.def->num_components != 1 || s.def->bit_size != 32)
                return false;
        const nir_op outer = nir_scalar_alu_op(s);
        if (outer != nir_op_imin && outer != nir_op_imax)
                return false;
        for (unsigned i = 0; i < 2; i++) {
                const nir_scalar inner = nir_scalar_chase_alu_src(s, i);
                if (!nir_scalar_is_alu(inner) ||
                    nir_scalar_alu_op(inner) != (outer == nir_op_imin ? nir_op_imax : nir_op_imin))
                        continue;
                for (unsigned k = 0; k < 2; k++) {
                        const nir_scalar x = nir_scalar_chase_alu_src(inner, k);
                        const nir_scalar a = nir_scalar_chase_alu_src(s, 1 - i), b = nir_scalar_chase_alu_src(inner, 1 - k);
                        if (nir_def_block(a.def) == u->body || nir_def_block(b.def) == u->body)
                                continue;
                        for (unsigned p = 0; p < u->phis; p++) {
                                if (x.def != &u->phi[p]->def || x.def->num_components != 1)
                                        continue;
                                *clamp = (struct unroll_clamp){ nir_def_as_alu(s.def), p, outer == nir_op_imin ? b : a,
                                                                outer == nir_op_imin ? a : b };
                                return true;
                        }
                }
        }
        return false;
}

/* How much def grows per turn of the loop, -1: not known */
static int64_t
unroll_stride(const struct unroll *u, nir_scalar s, unsigned depth)
{
        s = nir_scalar_chase_movs(s);
        for (unsigned i = 0; i < u->phis; i++) {
                if (s.def != &u->phi[i]->def)
                        continue;
                const nir_scalar next = nir_get_scalar(u->next[i], s.comp);
                if (!nir_scalar_is_alu(next) || nir_scalar_alu_op(next) != nir_op_iadd)
                        return -1;
                for (unsigned k = 0; k < 2; k++) {
                        const nir_scalar from = nir_scalar_chase_alu_src(next, k), by = nir_scalar_chase_alu_src(next, 1 - k);
                        if (from.def == s.def && from.comp == s.comp && nir_scalar_is_const(by) && nir_scalar_as_int(by) >= 0)
                                return nir_scalar_as_uint(by);
                }
                return -1;
        }
        if (nir_def_block(s.def) != u->body)
                return 0;
        if (!nir_scalar_is_alu(s) || depth > 8)
                return -1;
        struct unroll_clamp clamp;
        if (u->inside && unroll_is_clamp(u, s, &clamp))
                return unroll_stride(u, nir_get_scalar(&u->phi[clamp.phi]->def, 0), depth + 1);
        const nir_op op = nir_scalar_alu_op(s);
        if (op != nir_op_iadd && op != nir_op_ishl && op != nir_op_imul && op != nir_op_ior)
                return -1;
        const nir_scalar s0 = nir_scalar_chase_alu_src(s, 0), s1 = nir_scalar_chase_alu_src(s, 1);
        const int64_t x = unroll_stride(u, s0, depth + 1);
        if (x < 0)
                return -1;
        if (op == nir_op_ishl)
                return nir_scalar_is_const(s1) ? x << (nir_scalar_as_uint(s1) & 31) : x ? -1 : 0;
        const int64_t y = unroll_stride(u, s1, depth + 1);
        if (y < 0)
                return -1;
        switch (op) {
        case nir_op_iadd:
                return x + y;
        case nir_op_imul:
                if (!x && !y)
                        return 0;
                if (nir_scalar_is_const(s1))
                        return x * nir_scalar_as_uint(s1);
                return nir_scalar_is_const(s0) ? y * nir_scalar_as_uint(s0) : -1;
        default:
                return x || y ? -1 : 0;
        }
}

static bool
unroll_is_worthwhile(const struct unroll *u)
{
        unsigned instrs = 0, far_reads = 0;
        bool reads = false;
        nir_foreach_instr(instr, u->body) {
                if (instr->type == nir_instr_type_phi)
                        continue;
                if (++instrs > UNROLL_MOST_INSTRS)
                        return false;
                if (instr->type == nir_instr_type_deref || instr->type == nir_instr_type_call)
                        return false;
                if (instr->type != nir_instr_type_intrinsic)
                        continue;
                nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
                switch (in->intrinsic) {
                case nir_intrinsic_load_ssbo:
                case nir_intrinsic_load_ubo:
                case nir_intrinsic_load_shared: {
                        far_reads += in->intrinsic == nir_intrinsic_load_ssbo;
                        const nir_src *offset = nir_get_io_offset_src(in);
                        if (in->def.bit_size == 32 &&
                            unroll_stride(u, nir_get_scalar(offset->ssa, 0), 0) == in->def.num_components * 4)
                                reads |= in->def.num_components <= 2;
                        break;
                }
                case nir_intrinsic_store_ssbo:
                case nir_intrinsic_store_shared:
                case nir_intrinsic_image_store:
                case nir_intrinsic_image_load:
                        if (u->below)
                                return false;
                        break;
                default:
                        /* barriers, atomics, operations across threads */
                        if (!(nir_intrinsic_infos[in->intrinsic].flags & NIR_INTRINSIC_CAN_REORDER) ||
                            nir_intrinsic_infos[in->intrinsic].has_dest == false)
                                return false;
                        break;
                }
        }
        return u->below ? far_reads >= 1 && far_reads <= 2 : reads;
}

/* "k += step; if (k >= end) break;" */
static bool
unroll_match_below(struct unroll *u, nir_scalar cond, bool leaves)
{
        if (!nir_scalar_is_alu(cond) || nir_scalar_alu_op(cond) != (leaves ? nir_op_uge : nir_op_ult))
                return false;
        const nir_scalar at = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, 0));
        u->end = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, 1));
        if (at.def->bit_size != 32 || at.def->num_components != 1 || nir_def_block(u->end.def) == u->body)
                return false;
        for (u->counter = 0; u->counter < u->phis; u->counter++) {
                if (at.def != u->next[u->counter] || !nir_scalar_is_alu(at) || nir_scalar_alu_op(at) != nir_op_iadd)
                        continue;
                for (unsigned i = 0; i < 2; i++) {
                        const nir_scalar from = nir_scalar_chase_alu_src(at, i), by = nir_scalar_chase_alu_src(at, 1 - i);
                        if (from.def != &u->phi[u->counter]->def || by.def->num_components != 1 ||
                            nir_def_block(by.def) == u->body)
                                continue;
                        /* so that a few steps don't wrap */
                        struct hash_table *ranges = _mesa_pointer_hash_table_create(NULL);
                        const uint32_t most = nir_unsigned_upper_bound(u->b->shader, ranges, by);
                        _mesa_hash_table_destroy(ranges, NULL);
                        if (most >= 1u << 28)
                                return false;
                        u->step = by.def;
                        u->below = true;
                        return true;
                }
        }
        return false;
}

/* Recognises the loop. The caller has made its exit values phis (LCSSA). */
static bool
unroll_match(struct unroll *u, nir_loop *loop)
{
        if (nir_loop_has_continue_construct(loop))
                return false;
        nir_block *body = nir_loop_first_block(loop), *tail = nir_loop_last_block(loop);
        nir_cf_node *node = nir_cf_node_next(&body->cf_node);
        if (!node || node->type != nir_cf_node_if || nir_cf_node_next(node) != &tail->cf_node ||
            !exec_list_is_empty(&tail->instr_list))
                return false;
        nir_if *test = nir_cf_node_as_if(node);
        nir_block *then = nir_if_first_then_block(test), *other = nir_if_first_else_block(test);
        if (then != nir_if_last_then_block(test) || other != nir_if_last_else_block(test))
                return false;
        const bool leaves = !exec_list_is_empty(&then->instr_list);
        nir_block *out = leaves ? then : other, *stay = leaves ? other : then;
        nir_instr *jump = nir_block_last_instr(out);
        if (!exec_list_is_empty(&stay->instr_list) || !jump || jump != nir_block_first_instr(out) ||
            jump->type != nir_instr_type_jump || nir_instr_as_jump(jump)->type != nir_jump_break)
                return false;

        u->body = body;
        nir_foreach_phi(phi, body) {
                if (u->phis == UNROLL_MOST_VALUES)
                        return false;
                u->phi[u->phis] = phi;
                nir_foreach_phi_src(src, phi) {
                        if (src->pred == tail)
                                u->next[u->phis] = src->src.ssa;
                }
                if (!u->next[u->phis] || exec_list_length(&phi->srcs) != 2)
                        return false;
                u->phis++;
        }

        nir_scalar cond = nir_get_scalar(test->condition.ssa, 0);
        if (unroll_match_below(u, cond, leaves))
                goto counts;
        if (!nir_scalar_is_alu(cond) || nir_scalar_alu_op(cond) != (leaves ? nir_op_ieq : nir_op_ine))
                return false;
        for (unsigned side = 0; side < 2; side++) {
                const nir_scalar at = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, side));
                u->end = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, 1 - side));
                if (at.def->bit_size != 32 || at.def->num_components != 1 || nir_def_block(u->end.def) == body)
                        continue;
                for (u->counter = 0; u->counter < u->phis; u->counter++) {
                        nir_def *now = &u->phi[u->counter]->def;
                        u->end_is_last = at.def == now;
                        if (at.def != now && at.def != u->next[u->counter])
                                continue;
                        const nir_scalar next = nir_get_scalar(u->next[u->counter], 0);
                        if (!nir_scalar_is_alu(next) || nir_scalar_alu_op(next) != nir_op_iadd)
                                continue;
                        for (unsigned i = 0; i < 2; i++) {
                                const nir_scalar from = nir_scalar_chase_alu_src(next, i), by = nir_scalar_chase_alu_src(next, 1 - i);
                                if (from.def == now && nir_scalar_is_const(by) && nir_scalar_as_uint(by) == 1)
                                        goto counts;
                        }
                }
        }
        return false;

counts:
        nir_foreach_phi(phi, nir_cf_node_as_block(nir_cf_node_next(&loop->cf_node))) {
                if (u->exits == UNROLL_MOST_VALUES || exec_list_length(&phi->srcs) != 1)
                        return false;
                u->exit[u->exits] = phi;
                u->last[u->exits++] = nir_phi_get_src_from_block(phi, out)->src.ssa;
        }
        return unroll_is_worthwhile(u);
}

static nir_def *
unrolled_value(struct hash_table *map, nir_def *def)
{
        struct hash_entry *e = _mesa_hash_table_search(map, def);
        return e ? e->data : def;
}

/* How many turns are left when the counter has this value */
static nir_def *
unroll_left(const struct unroll *u, nir_def *counter)
{
        nir_def *left = nir_isub(u->b, nir_mov_scalar(u->b, u->end), counter);
        return u->end_is_last ? nir_iadd_imm(u->b, left, 1) : left;
}

/* Whether fewer than that many turns are left. limit: unroll_limit() of a loop that runs while it is below end */
static nir_def *
unroll_ends(const struct unroll *u, nir_def *counter, unsigned turns, nir_def *limit)
{
        if (u->below)
                return nir_uge(u->b, counter, turns == 1 ? nir_mov_scalar(u->b, u->end) : limit);
        nir_def *left = unroll_left(u, counter);
        return turns == 1 ? nir_ieq_imm(u->b, left, 0) : nir_ult_imm(u->b, left, turns);
}

/* A counter below this one has UNROLL_TURNS turns left: the last of them starts below end */
static nir_def *
unroll_limit(const struct unroll *u)
{
        if (!u->below)
                return NULL;
        nir_def *ahead = nir_imul_imm(u->b, u->step, UNROLL_TURNS - 1);
        return nir_isub(u->b, nir_umax(u->b, nir_mov_scalar(u->b, u->end), ahead), ahead);
}

/* do { turns bodies } while (at least that many are left): value[] of the phis and last[] go in and out */
static void
unrolled_loop(const struct unroll *u, unsigned turns, nir_def *limit, nir_def **value, nir_def **last)
{
        nir_builder *b = u->b;
        struct hash_table *map = _mesa_pointer_hash_table_create(NULL);
        nir_loop *loop = nir_push_loop(b);
        loop->control = nir_loop_control_dont_unroll;
        nir_block *head = nir_loop_first_block(loop);
        nir_block *before = nir_cf_node_as_block(nir_cf_node_prev(&loop->cf_node));
        nir_phi_instr *phi[UNROLL_MOST_VALUES];
        for (unsigned i = 0; i < u->phis; i++) {
                phi[i] = nir_phi_instr_create(b->shader);
                nir_def_init(&phi[i]->instr, &phi[i]->def, u->phi[i]->def.num_components, u->phi[i]->def.bit_size);
                nir_phi_instr_add_src(phi[i], before, value[i]);
                value[i] = &phi[i]->def;
        }
        for (unsigned turn = 0; turn < turns; turn++) {
                for (unsigned i = 0; i < u->phis; i++)
                        _mesa_hash_table_insert(map, &u->phi[i]->def, value[i]);
                nir_foreach_instr(instr, u->body) {
                        if (instr->type != nir_instr_type_phi)
                                nir_builder_instr_insert(b, nir_instr_clone_deep(b->shader, instr, map));
                }
                for (unsigned i = 0; i < u->exits; i++)
                        last[i] = unrolled_value(map, u->last[i]);
                for (unsigned i = 0; i < u->phis; i++)
                        value[i] = unrolled_value(map, u->next[i]);
        }
        nir_push_if(b, unroll_ends(u, value[u->counter], turns, limit));
        nir_jump(b, nir_jump_break);
        nir_pop_if(b, NULL);
        nir_block *tail = nir_loop_last_block(loop);
        for (unsigned i = 0; i < u->phis; i++) {
                nir_phi_instr_add_src(phi[i], tail, value[i]);
                nir_instr_insert(nir_before_block(head), &phi[i]->instr);
        }
        nir_pop_loop(b, loop);
        _mesa_hash_table_destroy(map, NULL);
}

/* "a[clamp(x + k, 0, width - 1)]": filters do this for the pixels at the edges, and everywhere else the clamp only
 * hides that the reads are neighbours. So the loop gets a copy without clamps, for when no lane needs them.
 */
static bool
unroll_without_clamps(struct unroll *u, nir_loop *loop, nir_def **value)
{
        struct unroll_clamp clamp[4];
        unsigned clamps = 0;
        if (u->below || loop->partially_unrolled)
                return false;
        nir_foreach_instr(instr, u->body) {
                if (instr->type != nir_instr_type_alu || clamps == ARRAY_SIZE(clamp))
                        continue;
                clamps += unroll_is_clamp(u, nir_get_scalar(nir_instr_def(instr), 0), &clamp[clamps]) &&
                          unroll_stride(u, nir_get_scalar(&u->phi[clamp[clamps].phi]->def, 0), 0) == 1;
        }
        /* only when that makes neighbours of reads that aren't any now */
        bool gains = false;
        nir_foreach_instr(instr, u->body) {
                if (!clamps || instr->type != nir_instr_type_intrinsic)
                        continue;
                nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
                if (in->intrinsic != nir_intrinsic_load_ssbo || in->def.bit_size != 32 || in->def.num_components > 2)
                        continue;
                const nir_scalar offset = nir_get_scalar(in->src[1].ssa, 0);
                u->inside = false;
                const bool now = unroll_stride(u, offset, 0) == in->def.num_components * 4;
                u->inside = true;
                gains |= !now && unroll_stride(u, offset, 0) == in->def.num_components * 4;
                u->inside = false;
        }
        if (!gains)
                return false;

        nir_builder *b = u->b;
        b->cursor = nir_before_cf_node(&loop->cf_node);
        nir_def *more = nir_isub(b, nir_mov_scalar(b, u->end), value[u->counter]);
        if (!u->end_is_last)
                more = nir_iadd_imm(b, more, -1);
        nir_def *free = nir_imm_true(b);
        for (unsigned i = 0; i < clamps; i++) {
                nir_def *first = value[clamp[i].phi], *last = nir_iadd(b, first, more);
                free = nir_iand(b, free, nir_ige(b, first, nir_mov_scalar(b, clamp[i].low)));
                free = nir_iand(b, free, nir_ige(b, nir_mov_scalar(b, clamp[i].high), last));
                free = nir_iand(b, free, nir_ige(b, last, first));
        }
        /* What the code after the loop uses, until both loops are in place */
        nir_def *after[UNROLL_MOST_VALUES];
        for (unsigned i = 0; i < u->exits; i++) {
                after[i] = nir_undef(b, u->last[i]->num_components, u->last[i]->bit_size);
                nir_def_rewrite_uses(&u->exit[i]->def, after[i]);
                nir_instr_remove(&u->exit[i]->instr);
        }
        nir_if *inside = nir_push_if(b, nir_vote_all(b, 1, free));
        nir_push_else(b, inside);
        nir_pop_if(b, inside);

        nir_cf_list list;
        nir_cf_extract(&list, nir_before_cf_node(&loop->cf_node), nir_after_cf_node(&loop->cf_node));
        struct hash_table *map = _mesa_pointer_hash_table_create(NULL);
        nir_cf_list_clone_and_reinsert(&list, &inside->cf_node, nir_before_cf_list(&inside->then_list), map);
        nir_cf_reinsert(&list, nir_before_cf_list(&inside->else_list));
        loop->partially_unrolled = true;        /* not again */

        for (unsigned i = 0; i < u->exits; i++) {
                nir_phi_instr *phi = nir_phi_instr_create(b->shader);
                nir_def_init(&phi->instr, &phi->def, u->last[i]->num_components, u->last[i]->bit_size);
                nir_phi_instr_add_src(phi, nir_if_last_then_block(inside), unrolled_value(map, u->last[i]));
                nir_phi_instr_add_src(phi, nir_if_last_else_block(inside), u->last[i]);
                nir_instr_insert(nir_after_phis(nir_cf_node_as_block(nir_cf_node_next(&inside->cf_node))), &phi->instr);
                nir_def_replace(after[i], &phi->def);
        }
        for (unsigned i = 0; i < clamps; i++) {
                nir_def *copy = unrolled_value(map, &clamp[i].alu->def);
                nir_def_rewrite_uses(copy, unrolled_value(map, &u->phi[clamp[i].phi]->def));
        }
        _mesa_hash_table_destroy(map, NULL);
        return true;
}

static bool
unroll_loop(nir_loop *loop)
{
        nir_convert_loop_to_lcssa(loop);
        nir_builder b = nir_builder_at(nir_before_cf_node(&loop->cf_node));
        struct unroll u = { .b = &b };
        if (!unroll_match(&u, loop))
                return false;

        nir_def *value[UNROLL_MOST_VALUES], *last[UNROLL_MOST_VALUES];
        nir_block *before = nir_cf_node_as_block(nir_cf_node_prev(&loop->cf_node));
        for (unsigned i = 0; i < u.phis; i++)
                value[i] = nir_phi_get_src_from_block(u.phi[i], before)->src.ssa;
        if (unroll_without_clamps(&u, loop, value))
                return true;
        nir_scalar first = nir_get_scalar(value[u.counter], 0);
        first = nir_scalar_chase_movs(first);
        const bool known = !u.below && nir_scalar_is_const(first) && nir_scalar_is_const(u.end);
        const uint32_t turns = known ? nir_scalar_as_uint(u.end) - nir_scalar_as_uint(first) + u.end_is_last : 0;
        if (known && turns && turns < UNROLL_TURNS)
                return false;
        if (known && turns && turns % UNROLL_TURNS == 0) {
                unrolled_loop(&u, UNROLL_TURNS, NULL, value, last);
        } else {
                nir_def *start[UNROLL_MOST_VALUES], *none[UNROLL_MOST_VALUES];
                memcpy(start, value, sizeof(start));
                /* Most of what is used after the loop goes round in it too, and doesn't need registers of its own */
                int same[UNROLL_MOST_VALUES];
                for (unsigned i = 0; i < u.exits; i++) {
                        same[i] = -1;
                        for (unsigned k = 0; k < u.phis; k++) {
                                if (u.last[i] == u.next[k])
                                        same[i] = k;
                        }
                }
                for (unsigned i = 0; i < u.exits; i++)
                        none[i] = same[i] >= 0 ? NULL : nir_undef(&b, u.last[i]->num_components, u.last[i]->bit_size);
                nir_def *limit = unroll_limit(&u), *always = nir_imm_true(&b);
                nir_push_if(&b, nir_inot(&b, unroll_ends(&u, start[u.counter], UNROLL_TURNS, limit)));
                unrolled_loop(&u, UNROLL_TURNS, limit, value, last);
                nir_def *rest = nir_inot(&b, unroll_ends(&u, value[u.counter], 1, NULL));
                nir_pop_if(&b, NULL);
                /* the first turn runs whatever the counter starts with */
                rest = nir_if_phi(&b, rest, always);
                for (unsigned i = 0; i < u.phis; i++)
                        value[i] = nir_if_phi(&b, value[i], start[i]);
                for (unsigned i = 0; i < u.exits; i++) {
                        if (same[i] < 0)
                                none[i] = nir_if_phi(&b, last[i], none[i]);
                }
                memcpy(start, value, sizeof(start));
                nir_push_if(&b, rest);
                unrolled_loop(&u, 1, NULL, value, last);
                nir_pop_if(&b, NULL);
                for (unsigned i = 0; i < u.exits; i++)
                        last[i] = nir_if_phi(&b, last[i], same[i] >= 0 ? start[same[i]] : none[i]);
        }
        for (unsigned i = 0; i < u.exits; i++) {
                nir_def_rewrite_uses(&u.exit[i]->def, last[i]);
                nir_instr_remove(&u.exit[i]->instr);
        }
        nir_cf_node_remove(&loop->cf_node);
        return true;
}

/* Whether s has t's value when a == b */
static bool
unroll_same_if_equal(nir_scalar s, nir_scalar t, nir_scalar a, nir_scalar b, unsigned depth)
{
        s = nir_scalar_chase_movs(s);
        t = nir_scalar_chase_movs(t);
        if (nir_scalar_equal(s, t) || (nir_scalar_equal(s, a) && nir_scalar_equal(t, b)))
                return true;
        if (s.def->bit_size != t.def->bit_size)
                return false;
        if (nir_scalar_is_const(s) && nir_scalar_is_const(t))
                return nir_scalar_as_uint(s) == nir_scalar_as_uint(t);
        if (!nir_scalar_is_alu(s) || !nir_scalar_is_alu(t) || nir_scalar_alu_op(s) != nir_scalar_alu_op(t) || depth > 8)
                return false;
        const nir_op_info *op = &nir_op_infos[nir_scalar_alu_op(s)];
        if (op->output_size)
                return false;
        for (unsigned i = 0; i < op->num_inputs; i++) {
                if (op->input_sizes[i] ||
                    !unroll_same_if_equal(nir_scalar_chase_alu_src(s, i), nir_scalar_chase_alu_src(t, i), a, b, depth + 1))
                        return false;
        }
        return true;
}

/* "if (k != self) { ... a[k] ... }" in a loop: almost every turn takes the branch. It can't be made a select because
 * a read could fault when the branch isn't taken. But if a[self] has been read before, a[k] can be read in any case.
 */
static bool
unroll_flatten(nir_function_impl *impl, nir_if *nif)
{
        nir_block *then = nir_if_first_then_block(nif), *other = nir_if_first_else_block(nif);
        nir_block *before = nir_cf_node_as_block(nir_cf_node_prev(&nif->cf_node));
        const nir_scalar cond = nir_scalar_chase_movs(nir_get_scalar(nif->condition.ssa, 0));
        if (then != nir_if_last_then_block(nif) || other != nir_if_last_else_block(nif) ||
            !exec_list_is_empty(&other->instr_list) || !nir_scalar_is_alu(cond) || nir_scalar_alu_op(cond) != nir_op_ine)
                return false;
        const nir_scalar a = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, 0));
        const nir_scalar b = nir_scalar_chase_movs(nir_scalar_chase_alu_src(cond, 1));
        unsigned instrs = 0, reads = 0;
        nir_foreach_instr(instr, then) {
                if (++instrs > UNROLL_MOST_INSTRS)
                        return false;
                if (instr->type == nir_instr_type_alu || instr->type == nir_instr_type_load_const ||
                    instr->type == nir_instr_type_undef)
                        continue;
                if (instr->type != nir_instr_type_intrinsic ||
                    nir_instr_as_intrinsic(instr)->intrinsic != nir_intrinsic_load_ssbo || ++reads > 2)
                        return false;
                nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
                if (nir_intrinsic_access(in) & ACCESS_VOLATILE)
                        return false;
                bool safe = false;
                nir_foreach_block(block, impl) {
                        if (!nir_block_dominates(block, before))
                                continue;
                        nir_foreach_instr(earlier, block) {
                                if (earlier->type != nir_instr_type_intrinsic)
                                        continue;
                                nir_intrinsic_instr *read = nir_instr_as_intrinsic(earlier);
                                if (read->intrinsic != nir_intrinsic_load_ssbo ||
                                    read->def.bit_size * read->def.num_components < in->def.bit_size * in->def.num_components ||
                                    !unroll_same_if_equal(nir_get_scalar(in->src[0].ssa, 0), nir_get_scalar(read->src[0].ssa, 0), a, b, 0))
                                        continue;
                                const nir_scalar to = nir_get_scalar(read->src[1].ssa, 0), from = nir_get_scalar(in->src[1].ssa, 0);
                                safe |= unroll_same_if_equal(from, to, a, b, 0) || unroll_same_if_equal(from, to, b, a, 0);
                        }
                }
                if (!safe)
                        return false;
        }
        if (!reads)
                return false;
        nir_foreach_instr_safe(instr, then)
                nir_instr_move(nir_after_block_before_jump(before), instr);
        return true;
}

static bool
unroll_flatten_in_loops(nir_function_impl *impl, struct exec_list *list, bool in_loop)
{
        bool progress = false;
        foreach_list_typed(nir_cf_node, node, node, list) {
                if (node->type == nir_cf_node_if) {
                        nir_if *nif = nir_cf_node_as_if(node);
                        progress |= unroll_flatten_in_loops(impl, &nif->then_list, in_loop);
                        progress |= unroll_flatten_in_loops(impl, &nif->else_list, in_loop);
                        progress |= in_loop && unroll_flatten(impl, nif);
                } else if (node->type == nir_cf_node_loop) {
                        progress |= unroll_flatten_in_loops(impl, &nir_cf_node_as_loop(node)->body, true);
                }
        }
        return progress;
}

/* Reads in a branch that depends on k != self, moved in front of it: nir_opt_peephole_select removes the branch then */
bool
v3d_flatten_reads(nir_shader *s)
{
        nir_function_impl *impl = nir_shader_get_entrypoint(s);
        nir_metadata_require(impl, nir_metadata_dominance);
        return nir_progress(unroll_flatten_in_loops(impl, &impl->body, false), impl, nir_metadata_control_flow);
}

/* Takes the first loop that fits. The control flow after it is new then, so the caller starts over. */
static bool
unroll_first(nir_function_impl *impl, struct exec_list *list, bool *loops)
{
        foreach_list_typed(nir_cf_node, node, node, list) {
                if (node->type == nir_cf_node_if) {
                        nir_if *nif = nir_cf_node_as_if(node);
                        if (unroll_first(impl, &nif->then_list, loops) ||
                            unroll_first(impl, &nif->else_list, loops))
                                return true;
                } else if (node->type == nir_cf_node_loop) {
                        nir_loop *loop = nir_cf_node_as_loop(node);
                        bool inner = false;
                        *loops = true;
                        if (unroll_first(impl, &loop->body, &inner))
                                return true;
                        if (!inner && loop->control != nir_loop_control_dont_unroll && unroll_loop(loop))
                                return true;
                }
        }
        return false;
}

bool
v3d_unroll_reads(nir_shader *s)
{
        nir_function_impl *impl = nir_shader_get_entrypoint(s);
        bool progress = false, loops = false;
        while (unroll_first(impl, &impl->body, &loops))
                progress = true;
        nir_progress(loops, impl, nir_metadata_none);
        return progress;
}
