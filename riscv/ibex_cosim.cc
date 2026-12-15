// See LICENSE for license details.
#include "processor.h"
#include "simif.h"
#include "mmu.h"
#include <stdexcept>

namespace {
class ibex_cpuctrl_t final : public basic_csr_t {
public:
  explicit ibex_cpuctrl_t(processor_t* cpu)
    : basic_csr_t(cpu, CSR_CPUCTRLSTS, 0) {}

  reg_t read() const noexcept override {
    const auto& config = proc->get_ibex_cfg();
    const reg_t mask = 0xc0 | (config.secure ? 0x3e : 0) | (config.icache ? 1 : 0);
    return (basic_csr_t::read() & mask) |
           (config.icache && proc->get_ic_scr_key_valid() ? 0x100 : 0);
  }
};

class ibex_mshadowcfg_t final : public basic_csr_t {
public:
  explicit ibex_mshadowcfg_t(processor_t* cpu)
    : basic_csr_t(cpu, CSR_MSHADOWCFG, 0) {}

  bool unlogged_write(reg_t value) noexcept override {
    return !(read() & 0x80000000) && basic_csr_t::unlogged_write(value & 0x800000f7);
  }
};
}

const cfg_t& simif_t::prepare_ibex(const isa_parser_t& isa, uint32_t id)
{
  if (!ibex_harts.empty())
    throw std::logic_error("Ibex DPI expects one processor per simulation");
  if (isa.get_max_xlen() != 32)
    throw std::invalid_argument("Ibex requires an RV32 ISA");

  ibex_isa = isa.get_isa_string();
  ibex_cfg.isa = ibex_isa.c_str();
  // feat/mmu has S-mode even in a Bare build. Its original DPI client
  // still passes "MU", which would hide satp and the supervisor CSRs.
  ibex_cfg.priv = "MSU";
  ibex_cfg.hartids = {id};
  ibex_cfg.misaligned = true;
  ibex_cfg.trigger_count = 1;
  ibex_cfg.ibex.emplace();
  return ibex_cfg;
}

processor_t::processor_t(const isa_parser_t* parser, const char*, simif_t* system,
                         uint32_t hart, bool halted, FILE* log, std::ostream& out)
  : processor_t(system->prepare_ibex(*parser, hart), system, hart, halted, log, out)
{}

processor_t::processor_t(const cfg_t& config, simif_t* system, uint32_t hart,
                         bool halted, FILE* log, std::ostream& out)
  : processor_t(config.isa, config.priv, &config, system, hart, halted, log, out)
{
  legacy_ibex = true;
  system->ibex_harts.emplace(hart, this);
}

void processor_t::set_ibex_flags(bool secure, bool icache)
{
  ibex.value().secure = secure;
  ibex->icache = icache;
}

void processor_t::set_debug_module_range(reg_t start, reg_t end)
{
  if (start > end)
    throw std::invalid_argument("Invalid Ibex debug module address range");
  ibex.value().debug_start = start;
  ibex->debug_end = end;
}

void processor_t::set_mhpm_counter_num(reg_t count)
{
  if (count > N_HPMCOUNTERS)
    throw std::invalid_argument("Invalid Ibex HPM counter count");
  ibex.value().mhpm_count = count;
  ibex_configure_counters();
}

void processor_t::ibex_configure_counters()
{
  const unsigned count = ibex->mhpm_count;
  const reg_t implemented = ((reg_t(1) << (count + 3)) - 1) & ~reg_t(2);
  state.mcountinhibit = std::make_shared<masked_csr_t>(
      this, CSR_MCOUNTINHIBIT, implemented, state.mcountinhibit->read() & implemented);
  state.add_csr(CSR_MCOUNTINHIBIT, state.mcountinhibit);
  for (unsigned i = 0; i < N_HPMCOUNTERS; ++i) {
    reg_t width_mask = i >= count ? 0 : UINT64_MAX >> (64 - ibex->mhpm_width);
    const unsigned lo = CSR_MHPMCOUNTER3 + i, hi = CSR_MHPMCOUNTER3H + i;
    state.add_csr(lo, std::make_shared<masked_csr_t>(this, lo, uint32_t(width_mask), 0));
    state.add_csr(hi, std::make_shared<masked_csr_t>(this, hi, width_mask >> 32, 0));
    auto event = CSR_MHPMEVENT3 + i;
    state.mevent[i] = std::make_shared<const_csr_t>(this, event, i < count ? 1u << i : 0);
    state.add_csr(event, state.mevent[i]);
  }
}

void processor_t::ibex_set_mcycle(uint64_t value)
{
  if (!is_ibex())
    throw std::logic_error("RVFI counter injection requires an Ibex processor");
  state.mcycle->ibex_sync(value);
}

void processor_t::ibex_set_page_table(ibex_window_t window)
{
  ibex.value().page_table = window;
  get_mmu()->flush_tlb();
}

void processor_t::ibex_set_shadow_ram(ibex_window_t window)
{
  ibex.value().shadow_ram = window;
  get_mmu()->flush_tlb();
}

bool processor_t::ibex_shadow_csrs() const
{
  return is_ibex() && extension_enabled(EXT_ZICFISS) &&
         (!ibex->pmp_shadow_stack || n_pmp != 0);
}

bool processor_t::ibex_pmp_shadow_allowed(reg_t addr, reg_t mode) const
{
  if (!ibex_shadow_csrs() || !ibex->pmp_shadow_stack ||
      state.debug_mode || state.mseccfg->get_mml() || state.mseccfg->get_rlb())
    return false;
  const auto control = state.csrmap.at(CSR_MSHADOWCFG)->read();
  const unsigned enable = mode == PRV_U ? 2 : mode == PRV_S ? 4 : 0;
  if (!(control & 1) || !(control & enable))
    return false;
  for (unsigned i = 0; i < n_pmp; ++i) {
    if (state.pmpaddr[i]->match4(addr)) {
      const auto byte = state.csrmap.at(CSR_PMPCFG0 + i / 4)->read() >> (8 * (i % 4));
      return ((control >> 4) & 15) == i &&
             (byte & (PMP_L | PMP_R | PMP_W | PMP_X)) == (PMP_L | PMP_R);
    }
  }
  return false;
}

void processor_t::ibex_configure_shadow_pmp()
{
  if (!ibex->pmp_shadow_stack) return;
  if (ibex_shadow_csrs()) {
    if (!state.csrmap.count(CSR_MSHADOWCFG))
      state.add_csr(CSR_MSHADOWCFG, std::make_shared<ibex_mshadowcfg_t>(this));
  } else {
    state.csrmap.erase(CSR_MSHADOWCFG);
    state.menvcfg->write(state.menvcfg->read() & ~reg_t(MENVCFG_SSE));
    state.ssp->write(0);
  }
}

void processor_t::ibex_reset()
{
  state.last_inst_pc = PC_INVALID;
  state.ibex_trap.reset();
  state.nmi = state.nmi_int = false;
  state.nmi_int_addr = 0;
  ibex_mstack.reset();
  ic_scr_key_valid = false;
  state.add_csr(CSR_CPUCTRLSTS, std::make_shared<ibex_cpuctrl_t>(this));
  state.add_csr(CSR_SECURESEED, std::make_shared<const_csr_t>(this, CSR_SECURESEED, 0));
  state.add_csr(CSR_MARCHID, std::make_shared<const_csr_t>(this, CSR_MARCHID, 22));
  state.csrmap.erase(CSR_MSHADOWCFG);
  ibex_configure_shadow_pmp();
  state.mstatus->write(MSTATUS_MPIE | MSTATUS_SPIE);
  state.dcsr->prv = PRV_M;
  state.mtvec->write(1);
  if (extension_enabled('S')) {
    // This core has independent supervisor enables, but no S interrupt
    // inputs. There is no software-writable alias of a machine pin.
    constexpr reg_t delegable = MIP_SSIP | MIP_STIP | MIP_SEIP;
    state.nonvirtual_sie = std::make_shared<masked_csr_t>(this, CSR_SIE, delegable, 0);
    state.nonvirtual_sip = std::make_shared<const_csr_t>(this, CSR_SIP, 0);
    state.add_csr(CSR_SIE, state.nonvirtual_sie);
    state.add_csr(CSR_SIP, state.nonvirtual_sip);
    state.mideleg = std::make_shared<masked_csr_t>(this, CSR_MIDELEG, delegable, 0);
    state.add_csr(CSR_MIDELEG, state.mideleg);
    constexpr reg_t exceptions = (1u << CAUSE_MISALIGNED_FETCH) | (1u << CAUSE_FETCH_ACCESS) |
        (1u << CAUSE_ILLEGAL_INSTRUCTION) | (1u << CAUSE_BREAKPOINT) |
        (1u << CAUSE_LOAD_ACCESS) | (1u << CAUSE_STORE_ACCESS) |
        (1u << CAUSE_USER_ECALL) | (1u << CAUSE_SUPERVISOR_ECALL) |
        (1u << CAUSE_FETCH_PAGE_FAULT) | (1u << CAUSE_LOAD_PAGE_FAULT) |
        (1u << CAUSE_STORE_PAGE_FAULT);
    const bool cfi = extension_enabled(EXT_ZICFILP) || extension_enabled(EXT_ZICFISS);
    state.medeleg = std::make_shared<masked_csr_t>(this, CSR_MEDELEG,
        exceptions | (cfi ? 1u << CAUSE_SOFTWARE_CHECK_FAULT : 0), 0);
    state.add_csr(CSR_MEDELEG, state.medeleg);
    if (!cfi)
      state.csrmap.erase(CSR_SENVCFG);
  }
  state.csrmap.erase(CSR_TINFO);
  state.csrmap.erase(CSR_TCONTROL);
  for (unsigned addr : {CSR_TDATA3, CSR_MCONTEXT, CSR_MSCONTEXT, CSR_SCONTEXT})
    state.add_csr(addr, std::make_shared<const_csr_t>(this, addr, 0));
  if (!TM.count()) {
    for (unsigned addr : {CSR_TSELECT, CSR_TDATA1, CSR_TDATA2, CSR_TDATA3,
                          CSR_MCONTEXT, CSR_MSCONTEXT, CSR_SCONTEXT})
      state.csrmap.erase(addr);
  }
  // The trigger module enforces the debug-only writes used after reset.
  state.debug_mode = true;
  for (unsigned i = 0; i < TM.count(); ++i) {
    TM.tdata1_write(i, 0x28001048);
    TM.tdata2_write(i, 0);
  }
  state.debug_mode = false;
  for (unsigned i = 16; i < state_t::max_pmp; ++i)
    state.csrmap.erase(CSR_PMPADDR0 + i);
  for (unsigned i = 4; i < state_t::max_pmp / 4; ++i)
    state.csrmap.erase(CSR_PMPCFG0 + i);
  ibex_configure_counters();
  state.log_reg_write.clear();
}

void processor_t::ibex_take_pending_interrupt()
{
  if (state.debug_mode || ibex_mstack || state.single_step != state_t::STEP_NONE)
    return;
  if (state.nmi) {
    state.nmi = false;
    throw trap_t(IBEX_NMI);
  }
  if (state.nmi_int) {
    state.nmi_int = false;
    throw insn_trap_t(IBEX_NMI_INTERNAL, false, state.nmi_int_addr);
  }
  // Arbitration samples the lines before ID stalls. CSR reads see the
  // possibly different post-stall value injected through write_with_mask.
  take_interrupt(state.mip->read_pre_val() & state.mie->read());
}

void processor_t::ibex_record_trap(trap_t& t, reg_t epc)
{
  state.ibex_trap = ibex_trap_t{epc, t.cause(), t.get_tval()};
  if (t.cause() == IBEX_NMI || t.cause() == IBEX_NMI_INTERNAL)
    ibex_mstack = ibex_mstack_t{state.mstatus->read(), state.mepc->read(), state.mcause->read()};

  // The original Ibex DPI client owns these two bits on exception entry.
  if (!legacy_ibex && !(t.cause() >> 31)) {
    auto& control = state.csrmap.at(CSR_CPUCTRLSTS);
    reg_t old = control->read();
    control->write(old | 0x40 | ((old & 0x40) << 1));
  }
}

void processor_t::ibex_retire(reg_t pc, insn_t insn)
{
  state.last_inst_pc = pc;
  // Debug code runs at M privilege, but an indirect debug jump must not
  // create an expectation. DRET has already left debug mode at this point.
  if (state.debug_mode)
    state.elp = elp_t::NO_LP_EXPECTED;
  if (insn.bits() == MATCH_MRET || insn.bits() == MATCH_SRET) {
    auto& control = state.csrmap.at(CSR_CPUCTRLSTS);
    control->write(control->read() & ~reg_t(0x40));
  }
  if (insn.bits() == MATCH_MRET && ibex_mstack) {
    constexpr reg_t saved = MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MPELP;
    state.mstatus->write((state.mstatus->read() & ~saved) | (ibex_mstack->mstatus & saved));
    state.mepc->write(ibex_mstack->mepc);
    state.mcause->write(ibex_mstack->mcause);
    ibex_mstack.reset();
  }
}
