/* "t = a + b; r.ifa = t" becomes "r.ifa = a + b": the ALUs can write their result under a condition themselves. This
 * is what "if (c) x += y" leads to after the branch has become a select.
 */
static bool
predicate_can(const struct qinst *def)
{
        const struct v3d_qpu_instr *q = &def->qpu;
        if (q->type != V3D_QPU_INSTR_TYPE_ALU || def->dst.file != QFILE_TEMP || v3d_qpu_writes_flags(q) ||
            q->flags.ac != V3D_QPU_COND_NONE || q->flags.mc != V3D_QPU_COND_NONE ||
            q->sig.ldunif || q->sig.ldunifrf || q->sig.ldunifa || q->sig.ldunifarf || q->sig.ldtmu || q->sig.thrsw ||
            q->sig.ldvary || q->sig.ldvpm || q->sig.ldtlb || q->sig.ldtlbu || q->sig.wrtmuc)
                return false;
        for (unsigned i = 0; i < ARRAY_SIZE(def->src); i++) {
                if (def->src[i].file != QFILE_TEMP && def->src[i].file != QFILE_SMALL_IMM && def->src[i].file != QFILE_NULL)
                        return false;
        }
        if (q->alu.mul.op == V3D_QPU_M_NOP) {
                if (q->alu.add.output_pack != V3D_QPU_PACK_NONE)
                        return false;
                switch (q->alu.add.op) {
                case V3D_QPU_A_FADD:
                case V3D_QPU_A_FADDNF:
                case V3D_QPU_A_FSUB:
                case V3D_QPU_A_FMIN:
                case V3D_QPU_A_FMAX:
                case V3D_QPU_A_ADD:
                case V3D_QPU_A_SUB:
                case V3D_QPU_A_MIN:
                case V3D_QPU_A_MAX:
                case V3D_QPU_A_UMIN:
                case V3D_QPU_A_UMAX:
                case V3D_QPU_A_SHL:
                case V3D_QPU_A_SHR:
                case V3D_QPU_A_ASR:
                case V3D_QPU_A_AND:
                case V3D_QPU_A_OR:
                case V3D_QPU_A_XOR:
                case V3D_QPU_A_NOT:
                case V3D_QPU_A_NEG:
                        return true;
                default:
                        return false;
                }
        }
        return q->alu.add.op == V3D_QPU_A_NOP && q->alu.mul.output_pack == V3D_QPU_PACK_NONE &&
               (q->alu.mul.op == V3D_QPU_M_FMUL || q->alu.mul.op == V3D_QPU_M_UMUL24 || q->alu.mul.op == V3D_QPU_M_SMUL24);
}

/* UMUL24 and SMUL24 add what the MULTOP before them left in rtop. That register is lost at a thread switch, so the two
 * halves of a 32-bit multiplication stay together.
 */
static bool
predicate_reads_rtop(const struct qblock *block, const struct qinst *def)
{
        if (def->qpu.alu.mul.op != V3D_QPU_M_UMUL24 && def->qpu.alu.mul.op != V3D_QPU_M_SMUL24)
                return false;
        for (const struct list_head *at = def->link.prev; at != &block->instructions; at = at->prev) {
                const struct v3d_qpu_instr *q = &list_entry(at, struct qinst, link)->qpu;
                if (q->type != V3D_QPU_INSTR_TYPE_ALU)
                        continue;
                if (q->alu.mul.op == V3D_QPU_M_MULTOP)
                        return true;
                if (q->sig.thrsw || q->alu.mul.op == V3D_QPU_M_UMUL24 || q->alu.mul.op == V3D_QPU_M_SMUL24)
                        return false;
        }
        return false;
}

bool
vir_opt_predicate(struct v3d_compile *c)
{
        bool progress = false;
        uint8_t *uses = calloc(c->num_temps, 1);
        vir_for_each_inst_inorder(inst, c) {
                for (unsigned i = 0; i < ARRAY_SIZE(inst->src); i++) {
                        if (inst->src[i].file == QFILE_TEMP && uses[inst->src[i].index] < 2)
                                uses[inst->src[i].index]++;
                }
        }
        vir_for_each_block(block, c) {
                vir_for_each_inst_safe(mov, block) {
                        if (!vir_is_add(mov) && !vir_is_mul(mov))
                                continue;
                        const enum v3d_qpu_cond cond = vir_get_cond(mov);
                        if (cond == V3D_QPU_COND_NONE || mov->dst.file != QFILE_TEMP || mov->src[0].file != QFILE_TEMP ||
                            v3d_qpu_writes_flags(&mov->qpu) || uses[mov->src[0].index] != 1)
                                continue;
                        const struct v3d_qpu_alu_instr *alu = &mov->qpu.alu;
                        const bool plain = alu->mul.op == V3D_QPU_M_NOP ?
                                alu->add.op == V3D_QPU_A_MOV && alu->add.output_pack == V3D_QPU_PACK_NONE && alu->add.a.unpack == V3D_QPU_UNPACK_NONE :
                                alu->add.op == V3D_QPU_A_NOP && alu->mul.op == V3D_QPU_M_MOV && alu->mul.output_pack == V3D_QPU_PACK_NONE && alu->mul.a.unpack == V3D_QPU_UNPACK_NONE;
                        struct qinst *def = c->defs[mov->src[0].index];
                        if (!plain || !def || !predicate_can(def) || predicate_reads_rtop(block, def))
                                continue;
                        /* close before it in this block, and what it reads stays as it is up to here */
                        struct qinst *at = mov;
                        bool found = false;
                        for (unsigned steps = 0; steps < 24 && at->link.prev != &block->instructions; steps++) {
                                at = list_entry(at->link.prev, struct qinst, link);
                                if (at == def) {
                                        found = true;
                                        break;
                                }
                                bool changed = false;
                                for (unsigned i = 0; i < ARRAY_SIZE(def->src); i++)
                                        changed |= def->src[i].file == QFILE_TEMP && at->dst.file == QFILE_TEMP &&
                                                   at->dst.index == def->src[i].index;
                                if (changed)
                                        break;
                        }
                        if (!found)
                                continue;
                        c->defs[def->dst.index] = NULL;
                        list_del(&def->link);
                        list_addtail(&def->link, &mov->link);
                        def->dst = mov->dst;
                        vir_set_cond(def, cond);
                        vir_remove_instruction(c, mov);
                        c->live_intervals_valid = false;
                        progress = true;
                }
        }
        free(uses);
        return progress;
}
