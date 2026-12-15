require_extension('S');
#ifdef RISCV_ENABLE_IBEX_COSIM
// The feat/mmu S-mode decoder also accepts SFENCE.VMA in Bare-only cores.
if (!p->is_ibex())
#endif
require_impl(IMPL_MMU);
if (STATE.v) {
  if (STATE.prv == PRV_U || get_field(STATE.hstatus->read(), HSTATUS_VTVM))
    require_novirt();
} else {
  require_privilege(get_field(STATE.mstatus->read(), MSTATUS_TVM) ? PRV_M : PRV_S);
}
MMU.flush_tlb();
