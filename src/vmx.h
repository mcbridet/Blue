#ifndef BLUE_VMX_H
#define BLUE_VMX_H

#include "ppc.h"

/* Classic 7400 opcode 4. Unrecognised instructions leave the CPU unchanged. */
bool vmx_int(struct ppc_cpu *c, uint32_t i);
bool vmx_fp(struct ppc_cpu *c, uint32_t i);
bool vmx_perm(struct ppc_cpu *c, uint32_t i);

/* Shared by the scalar and packed, two-double estimate implementations. */
enum {
	VMX_EXP = 0, VMX_EXP_LAST = VMX_EXP + 12,
	VMX_LOG, VMX_LOG_LAST = VMX_LOG + 10,
	VMX_ROUND, VMX_HALF_BIT, VMX_BIAS, VMX_BIAS_PLUS_1023, VMX_CONSTANTS
};
extern const double vmx_coeff[VMX_CONSTANTS];

static inline void vmx_save(struct vmx_saved *out, const struct ppc_cpu *c)
{
	out->state = c->vmx;
	out->vrsave = c->vrsave;
}

static inline void vmx_load(struct ppc_cpu *c, const struct vmx_saved *in)
{
	c->vmx = in->state;
	c->vrsave = in->vrsave;
}

#endif
