require_extension(EXT_ZCA);
if (!STATE.debug_mode && (
        (!STATE.v && STATE.prv == PRV_M && STATE.dcsr->ebreakm) ||
        (!STATE.v && STATE.prv == PRV_S && STATE.dcsr->ebreaks) ||
        (!STATE.v && STATE.prv == PRV_U && STATE.dcsr->ebreaku) ||
        (STATE.v && STATE.prv == PRV_S && STATE.dcsr->ebreakvs) ||
        (STATE.v && STATE.prv == PRV_U && STATE.dcsr->ebreakvu))) {
	throw trap_debug_mode();
} else {
#ifdef RISCV_ENABLE_IBEX_COSIM
	throw trap_breakpoint(STATE.v, p->is_ibex() ? 0 : pc);
#else
	throw trap_breakpoint(STATE.v, pc);
#endif
}
