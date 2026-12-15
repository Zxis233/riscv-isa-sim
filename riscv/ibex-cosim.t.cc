// See LICENSE for license details.
#include "processor.h"
#include "mmu.h"
#include <iostream>
#include <stdexcept>

// Match the subset of simif_t implemented in Ibex dv/cosim/spike_cosim.h.
class ibex_test_sim_t : public simif_t {
public:
  char* addr_to_mem(reg_t) override { return nullptr; }
  std::map<reg_t, uint8_t> memory;
  bool mmio_load(reg_t addr, size_t len, uint8_t* bytes) override {
    for (size_t i = 0; i < len; ++i) {
      auto byte = memory.find(addr + i);
      if (byte == memory.end()) return false;
      bytes[i] = byte->second;
    }
    return true;
  }
  bool mmio_store(reg_t addr, size_t len, const uint8_t* bytes) override {
    for (size_t i = 0; i < len; ++i)
      memory[addr + i] = bytes[i];
    return true;
  }
  void put(reg_t addr, uint32_t word) {
    for (unsigned i = 0; i < 4; ++i)
      memory[addr + i] = word >> (i * 8);
  }
  void proc_reset(unsigned) override {}
  const char* get_symbol(uint64_t) override { return nullptr; }
};

static void check(bool ok, const char* what)
{
  if (!ok)
    throw std::runtime_error(what);
}

static constexpr reg_t base = 0x100000;

static void test_retirement(ibex_test_sim_t& sim, processor_t& cpu)
{
  auto* s = cpu.get_state();
  s->pc = base;
  sim.put(base, 0x02a00093);      // addi x1,x0,42
  sim.put(base + 4, 0x02108133);  // mul x2,x1,x1
  sim.put(base + 8, MATCH_WFI);
  sim.put(base + 12, MATCH_ECALL);
  cpu.step(1);
  check(s->last_inst_pc == base && s->log_reg_write.at(1 << 4).v[0] == 42,
        "GPR write log when textual tracing is off");
  cpu.step(1);
  check(s->last_inst_pc == base + 4 && s->XPR[2] == 1764 &&
        !s->log_reg_write.count(1 << 4), "multiply and write log lifetime");
  cpu.step(1);
  check(s->last_inst_pc == base + 8 && s->pc == base + 12, "WFI retires once");
  cpu.step(1);
  check(s->last_inst_pc == PC_INVALID && s->ibex_trap &&
        s->ibex_trap->cause == CAUSE_MACHINE_ECALL && s->ibex_trap->pc == base + 12 &&
        s->minstret->read() == 3, "synchronous trap must not retire");
  cpu.reset();
  check(s->last_inst_pc == PC_INVALID && !s->ibex_trap && !s->nmi && !s->nmi_int,
        "trace reset");
}

static void test_csrs(processor_t& cpu)
{
  check(cpu.get_csr(CSR_MARCHID) == 22, "Ibex architecture ID");
  check(cpu.get_csr(CSR_PMPCFG0) == 0 && cpu.get_csr(CSR_PMPADDR0) == 0,
        "no implicit PMP region");
  cpu.put_csr(CSR_MTVEC, 0x1234abcd);
  check(cpu.get_csr(CSR_MTVEC) == 0x1234ab01, "mtvec alignment");
  cpu.put_csr(CSR_MIE, UINT32_MAX);
  cpu.put_csr(CSR_MIP, UINT32_MAX);
  check(cpu.get_csr(CSR_MIE) == IBEX_IRQ_MASK && !cpu.get_csr(CSR_MIP),
        "Ibex interrupt masks");
  cpu.put_csr(CSR_CPUCTRLSTS, UINT32_MAX);
  cpu.put_csr(CSR_SECURESEED, 23);
  cpu.set_ic_scr_key_valid(false);
  check(cpu.get_csr(CSR_CPUCTRLSTS) == 0xff && !cpu.get_csr(CSR_SECURESEED),
        "CPUCTRLSTS key-valid must be read-only");
  cpu.set_ibex_flags(false, true);
  cpu.set_ic_scr_key_valid(true);
  check(cpu.get_csr(CSR_CPUCTRLSTS) == 0x1c1, "ICache independent of SecureIbex");
  cpu.set_ibex_flags(true, false);
  check(cpu.get_csr(CSR_CPUCTRLSTS) == 0xfe, "SecureIbex independent of ICache");
  cpu.put_csr(CSR_MHPMCOUNTER3, UINT32_MAX);
  cpu.put_csr(CSR_MHPMCOUNTER3H, UINT32_MAX);
  cpu.put_csr(CSR_MHPMCOUNTER3 + 10, 8);
  cpu.put_csr(CSR_MCOUNTINHIBIT, UINT32_MAX);
  check(cpu.get_csr(CSR_MHPMCOUNTER3) == UINT32_MAX &&
        cpu.get_csr(CSR_MHPMCOUNTER3H) == 0xff && !cpu.get_csr(CSR_MHPMCOUNTER3 + 10) &&
        cpu.get_csr(CSR_MHPMEVENT3 + 9) == 512 && !cpu.get_csr(CSR_MHPMEVENT3 + 10) &&
        cpu.get_csr(CSR_MCOUNTINHIBIT) == 0x1ffd, "HPM width, count, events and inhibit");
  cpu.ibex_set_mcycle(UINT64_C(0x342fffffff1));
  check(cpu.get_state()->mcycle->read() == UINT64_C(0x342fffffff1), "RVFI mcycle injection");
  const reg_t misa = cpu.get_csr(CSR_MISA);
  cpu.put_csr(CSR_MISA, 0);
  check(cpu.get_csr(CSR_MISA) == misa, "read-only MISA");
  cpu.reset();
}

static void test_counters(ibex_test_sim_t& sim, processor_t& cpu)
{
  auto* s = cpu.get_state();
  s->pc = base;
  s->XPR.write(3, 0x12);
  sim.put(base, 0xb0019073);     // csrw mcycle,x3
  sim.put(base + 4, 0xb8019073); // csrw mcycleh,x3
  sim.put(base + 8, 0xb0219073); // csrw minstret,x3
  cpu.ibex_set_mcycle(0);
  cpu.step(1);
  check(s->mcycle->read() == 0x12, "mcycle CSR write suppresses increment");
  cpu.step(1);
  check(s->mcycle->read() == UINT64_C(0x1200000012), "mcycleh CSR write retains lower half");
  cpu.step(1);
  check(s->minstret->read() == 0x12, "minstret CSR write suppresses increment");
  cpu.reset();
}

static void test_interrupts(ibex_test_sim_t& sim, processor_t& cpu)
{
  auto* s = cpu.get_state();
  s->pc = base;
  s->mtvec->write(base + 0x1000);
  s->mie->write(IBEX_IRQ_MASK);
  s->mstatus->write(MSTATUS_MIE);
  s->mip->write_pre_val(0);
  s->mip->write_with_mask(UINT32_MAX, MIP_MEIP);
  sim.put(base, 0x344020f3); // csrr x1,mip
  cpu.step(1);
  check(s->XPR[1] == MIP_MEIP && s->last_inst_pc == base, "post-ID mip during CSR read");
  s->mip->write_pre_val(MIP_MEIP | (1u << 18) | (1u << 24));
  s->mip->write_with_mask(UINT32_MAX, 0);
  cpu.step(1);
  reg_t vector = base + 0x1000 + 4 * 18;
  check(s->last_inst_pc == PC_INVALID && s->pc == vector &&
        s->mcause->read() == 0x80000012 && s->mepc->read() == base + 4,
        "pre-ID fast IRQ priority");
  s->mip->write_pre_val(0);
  reg_t nmi_vector = base + 0x1000 + 4 * 31;
  sim.put(nmi_vector, MATCH_MRET);
  for (bool internal : {false, true}) {
    s->nmi = !internal;
    s->nmi_int = internal;
    s->nmi_int_addr = 0xbadcafe0;
    cpu.step(1);
    check(s->pc == nmi_vector && s->last_inst_pc == PC_INVALID &&
          s->mcause->read() == (internal ? IBEX_NMI_INTERNAL : IBEX_NMI) &&
          s->mtval->read() == (internal ? s->nmi_int_addr : 0), "NMI entry");
    cpu.step(1);
    check(s->last_inst_pc == nmi_vector && s->pc == vector &&
          s->mcause->read() == 0x80000012 && s->mepc->read() == base + 4,
          "recoverable NMI return");
  }
  cpu.reset();
}

static void test_debug(ibex_test_sim_t& sim, processor_t& cpu)
{
  auto* s = cpu.get_state();
  auto* mmu = cpu.get_mmu();
  s->pc = base;
  sim.put(0x80000000, 0x00000013);
  sim.put(0x80000004, MATCH_ECALL);
  sim.put(0x80000008, MATCH_DRET);
  check(!mmu->pmp_ok(0x1a110100, 4, LOAD, PRV_U), "PMP before debug");
  cpu.halt_request = processor_t::HR_REGULAR;
  cpu.step(1);
  cpu.halt_request = processor_t::HR_NONE;
  check(s->debug_mode && s->last_inst_pc == 0x80000000 &&
        s->dpc->read() == base, "debug request entry");
  check(mmu->pmp_ok(0x1a110100, 4, LOAD, PRV_U) &&
        !mmu->pmp_ok(0x1a111000, 4, LOAD, PRV_U), "debug PMP window");
  cpu.put_csr(CSR_TDATA1, UINT32_MAX);
  cpu.put_csr(CSR_TDATA2, base);
  check(cpu.get_csr(CSR_TDATA1) == 0x2800104c, "address-only trigger");
  cpu.step(1);
  check(s->pc == 0x80000008 && s->last_inst_pc == PC_INVALID, "debug exception entry");
  cpu.step(1);
  check(!s->debug_mode && s->pc == base, "DRET");
  cpu.put_csr(CSR_TDATA2, base + 4);
  check(cpu.get_csr(CSR_TDATA2) == base, "non-debug trigger write");
  sim.put(base - 4, 0x00000013);
  s->pc = base - 4;
  cpu.step(1);
  check(!s->debug_mode && s->pc == base, "preceding instruction retires normally");
  cpu.step(1);
  check(s->debug_mode && s->dpc->read() == base, "execute trigger");
  cpu.put_csr(CSR_TDATA2, base + 2);
  s->pc = 0x80000008;
  cpu.step(1);
  cpu.step(1);
  check(!s->debug_mode && s->pc == base + 4, "trigger on second parcel must not fire");
  cpu.reset();
}

int main()
{
  ibex_test_sim_t sim;
  isa_parser_t isa("rv32im", "MU");
  {
    processor_t cpu(&isa, DEFAULT_VARCH, &sim, 0, false, nullptr, std::cerr);
    cpu.set_ibex_flags(true, true);
    cpu.set_mhpm_counter_num(10);
    cpu.set_debug_module_range(0x1a110000, 0x1a111000);
    cpu.set_pmp_num(8);
    cpu.set_pmp_granularity(4);
    cpu.set_ic_scr_key_valid(true);
    check(sim.get_harts().at(0) == &cpu && sim.nprocs() == 1, "hart registration");
    check(cpu.is_ibex() && cpu.get_ic_scr_key_valid(), "Ibex configuration");
    check(cpu.get_mmu()->is_misaligned_enabled(), "unaligned LSU support");
    check(cpu.get_mmu()->pmp_ok(0x1000, 4, LOAD, PRV_M), "PMP query");
    test_retirement(sim, cpu);
    test_csrs(cpu);
    test_counters(sim, cpu);
    test_interrupts(sim, cpu);
    test_debug(sim, cpu);
  }
  check(sim.get_harts().empty(), "dangling hart after destruction");
  cfg_t cfg;
  processor_t regular("rv32im", "MU", &cfg, &sim, 0, false, stderr, std::cerr);
  check(!regular.is_ibex() && !regular.get_mmu()->is_misaligned_enabled(),
        "normal processor should not inherit Ibex options");
  std::cout << "Ibex co-simulation Unit Tests passed\n";
}
