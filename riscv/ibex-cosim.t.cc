// See LICENSE for license details.
#include "processor.h"
#include "mmu.h"
#include "disasm.h"
#include <iostream>
#include <stdexcept>

// Match the subset of simif_t implemented in Ibex dv/cosim/spike_cosim.h.
class ibex_test_sim_t : public simif_t {
public:
  char* addr_to_mem(reg_t) override { return nullptr; }
  std::map<reg_t, uint8_t> memory;
  unsigned parcels = 0;
  unsigned walks = 0, loads = 0, stores = 0;
  reg_t last_fetch_va = 0, last_fetch_pa = 0;
  reg_t write_error = UINT64_MAX;
  bool ibex_fetch(reg_t va, reg_t pa, size_t len, uint8_t* bytes) override {
    last_fetch_va = va;
    last_fetch_pa = pa;
    return mmio_fetch(pa, len, bytes);
  }
  bool mmio_fetch(reg_t addr, size_t len, uint8_t* bytes) override {
    ++parcels;
    return read(addr, len, bytes);
  }
  bool ibex_pte_load(reg_t addr, size_t len, uint8_t* bytes) override {
    ++walks;
    if (len != 4 || (addr & 3))
      throw std::runtime_error("bad PTW transfer");
    return read(addr, len, bytes);
  }
  bool mmio_load(reg_t addr, size_t len, uint8_t* bytes) override {
    ++loads;
    return read(addr, len, bytes);
  }
  bool read(reg_t addr, size_t len, uint8_t* bytes) {
    for (size_t i = 0; i < len; ++i) {
      auto byte = memory.find(addr + i);
      if (byte == memory.end()) return false;
      bytes[i] = byte->second;
    }
    return true;
  }
  bool mmio_store(reg_t addr, size_t len, const uint8_t* bytes) override {
    ++stores;
    if (addr == write_error) return false;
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
  sim.put(base + 12, 0x3202e073); // csrrsi x0,mcountinhibit,5
  sim.put(base + 16, 0x3202f073); // csrrci x0,mcountinhibit,5
  const auto old_cycles = s->mcycle->read();
  cpu.step(1);
  check(s->minstret->read() == 0x13 && s->mcycle->read() == old_cycles + 1,
        "inhibit set takes effect after retirement");
  cpu.step(1);
  check(s->minstret->read() == 0x13 && s->mcycle->read() == old_cycles + 1,
        "inhibit clear takes effect after retirement");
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

static void test_landing_pads(ibex_test_sim_t& sim)
{
  isa_parser_t isa("rv32imc_zicfilp", "MU");
  processor_t cpu(&isa, DEFAULT_VARCH, &sim, 0, false, nullptr, std::cerr);
  cpu.set_mmu_capability(IMPL_MMU_SBARE);
  cpu.set_pmp_num(0);
  auto* s = cpu.get_state();
  constexpr reg_t dst = base + 0x200;
  constexpr reg_t handler = base + 0x400;
  constexpr uint32_t lpad = 0x12345017;
  const auto expected = elp_t::LP_EXPECTED;
  const auto clear = elp_t::NO_LP_EXPECTED;
  check(cpu.extension_enabled('S'), "independent S and U landing pad controls");
  cpu.put_csr(CSR_MSECCFG, MSECCFG_MLPE);
  s->mtvec->write(handler);
  auto jump = [&](unsigned rs1, reg_t target) {
    sim.put(base, (rs1 << 15) | 0xe7); // jalr x1,0(rs1)
    s->XPR.write(rs1, target);
    s->pc = base;
    cpu.step(1);
    check(s->last_inst_pc == base && s->pc == target, "JALR");
  };
  for (unsigned rs1 : {1, 5, 7}) {
    jump(rs1, dst);
    check(s->elp == clear, "exempt JALR source");
  }
  s->XPR.write(7, 0x123455a5);
  for (uint32_t word : {lpad, 0x17u}) {
    sim.put(dst, word);
    jump(28, dst);
    check(s->elp == expected, "protected indirect call");
    sim.parcels = 0;
    cpu.step(1);
    check(s->last_inst_pc == dst && s->elp == clear && sim.parcels == 2,
          "matching or wildcard LPAD fetch");
  }
  for (uint32_t word : {0x23456017u, 0x00150513u, 0xffffffffu}) {
    sim.put(dst, word);
    jump(28, dst);
    cpu.step(1);
    check(s->last_inst_pc == PC_INVALID && s->ibex_trap && s->ibex_trap->pc == dst &&
          s->ibex_trap->cause == 18 && s->ibex_trap->tval == 2 &&
          s->mepc->read() == dst && s->mtval->read() == 2 && s->XPR[10] == 0 &&
          s->elp == clear && (s->mstatus->read() & MSTATUS_MPELP), "landing pad fault");
    // Enter an NMI while the outer handler owns MPELP.
    s->nmi = true;
    cpu.step(1);
    check(!(s->mstatus->read() & MSTATUS_MPELP), "NMI overwrites MPELP");
    sim.put(handler + 4 * 31, MATCH_MRET);
    cpu.step(1);
    check(s->pc == handler && s->elp == clear && (s->mstatus->read() & MSTATUS_MPELP),
          "NMI restores saved MPELP");
    sim.put(handler, MATCH_MRET);
    cpu.step(1);
    check(s->pc == dst && s->elp == expected && !(s->mstatus->read() & MSTATUS_MPELP),
          "MRET restores ELP");
    sim.put(dst, lpad);
    cpu.step(1);
    check(s->elp == clear && s->last_inst_pc == dst, "repaired LPAD");
  }
  sim.put(dst + 2, lpad);
  jump(28, dst + 2);
  cpu.step(1);
  check(s->mcause->read() == 18 && s->mepc->read() == dst + 2,
        "halfword-aligned LPAD is invalid");
  jump(28, dst + 0x10000);
  cpu.step(1);
  check(s->mcause->read() == CAUSE_FETCH_ACCESS && (s->mstatus->read() & MSTATUS_MPELP),
        "fetch error takes priority over software check");

  sim.put(dst, lpad);
  jump(28, dst);
  sim.put(0x80000000, 0x000e0067); // jr x28 in debug
  s->XPR.write(28, 0x80000004);
  sim.put(0x80000004, MATCH_DRET);
  cpu.halt_request = processor_t::HR_REGULAR;
  cpu.step(1);
  cpu.halt_request = processor_t::HR_NONE;
  check(s->debug_mode && s->dcsr->pelp == expected && s->elp == clear,
        "debug entry and debug-mode JALR");
  cpu.step(1);
  check(!s->debug_mode && s->pc == dst && s->elp == expected, "DRET restores ELP");
  cpu.step(1);
  check(s->elp == clear && s->last_inst_pc == dst, "DRET retry");

  // With S implemented, senvcfg controls U regardless of menvcfg.LPE.
  // Trap from U to S and return to the repaired instruction.
  s->nonvirtual_stvec->write(handler);
  cpu.put_csr(CSR_MEDELEG, 1u << CAUSE_SOFTWARE_CHECK_FAULT);
  cpu.put_csr(CSR_MENVCFG, 0);
  cpu.put_csr(CSR_SENVCFG, SENVCFG_LPE);
  cpu.set_privilege(PRV_U, false);
  sim.put(dst, 0x00150513);
  jump(28, dst);
  cpu.step(1);
  check(s->prv == PRV_S && s->pc == handler && s->scause->read() == 18 &&
        s->sepc->read() == dst && s->stval->read() == 2 &&
        (s->sstatus->read() & SSTATUS_SPELP) && s->elp == clear, "delegated U LPAD fault");
  sim.put(handler, MATCH_SRET);
  cpu.step(1);
  check(s->prv == PRV_U && s->elp == expected && !(s->sstatus->read() & SSTATUS_SPELP),
        "SRET consumes saved SPELP");
  sim.put(dst, lpad);
  cpu.step(1);
  check(s->last_inst_pc == dst && s->elp == clear, "SRET retry");
  cpu.put_csr(CSR_SENVCFG, 0);
  cpu.put_csr(CSR_MENVCFG, MENVCFG_LPE);
  jump(28, dst);
  check(s->elp == clear, "U landing pads disabled");
  cpu.set_privilege(PRV_S, false);
  jump(28, dst);
  check(s->elp == expected, "S landing pads enabled independently");
  cpu.step(1);
  check(s->elp == clear, "S landing pad consumed");
  for (unsigned op : {0x8e02u, 0x9e02u}) { // c.jr t3 and c.jalr t3
    sim.put(base, op);
    s->pc = base;
    s->XPR.write(28, dst);
    cpu.step(1);
    check(s->pc == dst && s->elp == expected, "compressed indirect control transfer");
    cpu.step(1);
    check(s->elp == clear && s->last_inst_pc == dst, "compressed transfer LPAD");
  }

  // The target privilege may have disabled LPE while servicing a fault.
  s->pc = handler;
  s->mstatus->write(MSTATUS_SPELP);
  s->sepc->write(dst);
  cpu.step(1);
  check(s->prv == PRV_U && s->elp == clear && !(s->mstatus->read() & MSTATUS_SPELP),
        "return to U with LPE disabled");
}

static void test_lpe_matrix(ibex_test_sim_t& sim)
{
  cfg_t cfg;
  cfg.ibex.emplace();
  cfg.pmpregions = 0;
  processor_t cpu("rv32im_zicfilp", "MSU", &cfg, &sim, 0, false, nullptr, std::cerr);
  auto* s = cpu.get_state();
  sim.put(base, MATCH_MRET);
  sim.put(base + 4, MATCH_SRET);
  sim.put(base + 8, MATCH_DRET);
  for (unsigned lpe = 0; lpe < 8; ++lpe) {
    for (unsigned prv : {PRV_M, PRV_S, PRV_U}) {
      const bool enabled = lpe & (prv == PRV_M ? 4 : prv == PRV_S ? 2 : 1);
      for (bool saved : {false, true}) {
        const auto elp = saved && enabled ? elp_t::LP_EXPECTED : elp_t::NO_LP_EXPECTED;
        cpu.reset();
        cpu.put_csr(CSR_MSECCFG, lpe & 4 ? MSECCFG_MLPE : 0);
        cpu.put_csr(CSR_MENVCFG, lpe & 2 ? MENVCFG_LPE : 0);
        cpu.put_csr(CSR_SENVCFG, lpe & 1 ? SENVCFG_LPE : 0);
        s->pc = base;
        s->mstatus->write((prv << 11) | (saved ? MSTATUS_MPELP : 0));
        cpu.step(1);
        check(s->prv == prv && s->elp == elp && !(s->mstatus->read() & MSTATUS_MPELP),
              "MRET destination LPE");
        s->elp = elp_t::NO_LP_EXPECTED;
        cpu.set_privilege(PRV_M, false);
        s->debug_mode = true;
        s->pc = base + 8;
        cpu.put_csr(CSR_DCSR, prv | (saved ? DCSR_PELP : 0));
        cpu.step(1);
        check(s->prv == prv && s->elp == elp && !s->debug_mode, "DRET destination LPE");
        if (prv == PRV_M) continue;
        s->elp = elp_t::NO_LP_EXPECTED;
        cpu.set_privilege(PRV_S, false);
        s->pc = base + 4;
        s->sstatus->write((prv == PRV_S ? SSTATUS_SPP : 0) | (saved ? SSTATUS_SPELP : 0));
        cpu.step(1);
        check(s->prv == prv && s->elp == elp && !(s->sstatus->read() & SSTATUS_SPELP),
              "SRET destination LPE");
      }
    }
  }
}

template<typename Operation>
static void expect_fault(unsigned cause, uint32_t va, Operation access)
{
  try {
    access();
  } catch (trap_t& t) {
    check(t.cause() == cause && t.get_tval() == va, "wrong trap cause or address");
    return;
  }
  throw std::runtime_error("expected a memory fault");
}

static void test_sv32()
{
  ibex_test_sim_t sim;
  cfg_t cfg;
  cfg.ibex.emplace().page_table = {base, 0xfff00000u};
  cfg.pmpregions = 0;
  processor_t cpu("rv32im_svadu", "MSU", &cfg, &sim, 0, false, nullptr, std::cerr);
  auto* mmu = cpu.get_mmu();
  auto* s = cpu.get_state();
  constexpr uint32_t va = 0x40000000, pa = base + 0x8000, table = base + 0x1000;
  constexpr uint32_t root_pte = base + 0x400;
  cpu.put_csr(CSR_SATP, 0x007fffff);
  check(!cpu.get_csr(CSR_SATP), "Bare clears SATP");
  cpu.put_csr(CSR_SATP, 0xffc00100);
  check(cpu.get_csr(CSR_SATP) == 0x80000100, "ASIDLEN=0");
  cpu.put_csr(CSR_MENVCFGH, UINT32_MAX);
  check(!(s->menvcfg->read() & MENVCFG_ADUE), "read-only walker");
  cpu.put_csr(CSR_SIE, UINT32_MAX);
  cpu.put_csr(CSR_SIP, UINT32_MAX);
  check(cpu.get_csr(CSR_SIE) == 0x222 && !cpu.get_csr(CSR_SIP) &&
        !cpu.get_csr(CSR_MIE), "independent S-mode interrupts");
  cpu.put_csr(CSR_MEDELEG, UINT32_MAX);
  check(cpu.get_csr(CSR_MEDELEG) == 0xb3af, "exception delegation mask");
  cpu.set_privilege(PRV_S, false);
  sim.put(root_pte, (table >> 2) | 1);
  sim.put(table, (pa >> 2) | 0xcf);
  sim.put(pa, 0x02a00093);
  s->pc = va;
  cpu.step(1);
  check(s->last_inst_pc == va && s->XPR[1] == 42 &&
        sim.last_fetch_va == va + 2 && sim.last_fetch_pa == pa + 2 &&
        sim.walks && !sim.loads && !sim.stores, "fetch / PTW / LSU separation");
  check(mmu->ibex_fetch_address(va) == pa && !sim.loads, "virtual code inspection");
  check(mmu->load<uint32_t>(va) == 0x02a00093 && sim.loads == 1, "data read at code address");
  sim.put(pa + 4092, 0x1badcafe);
  sim.put(table + 4, 0);
  auto split = [&] { mmu->store<uint32_t>(va + 4094, 0xaabbccdd); };
  expect_fault(CAUSE_STORE_PAGE_FAULT, va + 4096, split);
  check(!sim.stores && mmu->load<uint32_t>(va + 4092) == 0x1badcafe,
        "split store must translate both beats before writing");
  constexpr uint32_t tail = pa + 8192;
  sim.put(table + 4, (tail >> 2) | 0xc7);
  cpu.set_pmp_num(2);
  cpu.put_csr(CSR_PMPADDR0, tail >> 2);
  cpu.put_csr(CSR_PMPADDR0 + 1, UINT32_MAX);
  cpu.put_csr(CSR_PMPCFG0, 0x1f10);
  expect_fault(CAUSE_STORE_ACCESS, va + 4096, split);
  check(!sim.stores, "second PMP denial must not issue the first store");
  cpu.set_pmp_num(0);
  sim.write_error = tail;
  expect_fault(CAUSE_STORE_ACCESS, va + 4096, split);
  check(mmu->load<uint32_t>(va + 4092) == 0xccddcafe, "bus failure after first store");
  sim.write_error = UINT64_MAX;
  split();
  check(mmu->load<uint32_t>(va + 4094) == 0xaabbccdd, "split store to disjoint pages");
  // Repeat the permission check within a single page. A page-only split
  // would miss a 4-byte PMP boundary at the second beat.
  cpu.set_pmp_num(2);
  cpu.put_csr(CSR_PMPADDR0, (pa + 4) >> 2);
  cpu.put_csr(CSR_PMPADDR0 + 1, UINT32_MAX);
  cpu.put_csr(CSR_PMPCFG0, 0x1f10);
  const unsigned stores = sim.stores;
  expect_fault(CAUSE_STORE_ACCESS, va + 4, [&] { mmu->store<uint32_t>(va + 1, 7); });
  expect_fault(CAUSE_LOAD_ACCESS, va + 4, [&] { mmu->load<uint32_t>(va + 1); });
  check(sim.stores == stores, "PMP-denied store crossed a word boundary");
  cpu.set_pmp_num(0);
  // Software A/D handling must not write a PTE even with Svadu in the
  // supplied ISA. Permissions change only after the software repair.
  sim.put(table, (pa >> 2) | 0x07);
  expect_fault(CAUSE_LOAD_PAGE_FAULT, va, [&] { mmu->load<uint32_t>(va); });
  sim.put(table, (pa >> 2) | 0x47);
  expect_fault(CAUSE_STORE_PAGE_FAULT, va, [&] { mmu->store<uint32_t>(va, 7); });
  check(sim.stores == stores, "walker modified a PTE");
  sim.put(table, (pa >> 2) | 0x400000cf);
  expect_fault(CAUSE_LOAD_ACCESS, va, [&] { mmu->load<uint32_t>(va); });
  sim.put(root_pte, (table >> 2) | 0x40000001);
  const unsigned walks = sim.walks;
  expect_fault(CAUSE_FETCH_ACCESS, va, [&] { mmu->load_insn(va); });
  check(sim.walks == walks + 1, "wide PTE address reached bus");
  cpu.ibex_set_page_table({base + 0x100000, 0xfff00000});
  expect_fault(CAUSE_STORE_ACCESS, va, [&] { mmu->store<uint32_t>(va, 42); });
  check(sim.walks == walks + 1, "walker escaped its RAM window");
  cpu.ibex_set_page_table({base, 0xfff00000});
  sim.put(root_pte, (table >> 2) | 1);
  sim.put(table, (pa >> 2) | 0xcf);
  cpu.put_csr(CSR_MSTATUS, MSTATUS_TVM);
  sim.put(pa, MATCH_SFENCE_VMA);
  s->pc = va;
  cpu.step(1);
  check(s->ibex_trap && s->ibex_trap->cause == CAUSE_ILLEGAL_INSTRUCTION &&
        s->sepc->read() == va, "Supervisor TVM trap");
  cpu.put_csr(CSR_MSTATUS, 0);
  cpu.set_mmu_capability(IMPL_MMU_SBARE);
  check(!cpu.get_csr(CSR_SATP), "disabling translation clears SATP");
  sim.put(base, MATCH_SFENCE_VMA);
  s->pc = base;
  cpu.step(1);
  check(s->last_inst_pc == base && !s->ibex_trap, "SFENCE.VMA on Bare Ibex");
  cpu.set_pmp_num(1);
  cpu.put_csr(CSR_PMPADDR0, base >> 2);
  cpu.put_csr(CSR_PMPCFG0, PMP_NA4 | PMP_R | PMP_W);
  expect_fault(CAUSE_LOAD_ACCESS, base + 4, [&] { mmu->load<uint32_t>(base + 3); });
  expect_fault(CAUSE_STORE_ACCESS, base + 4, [&] { mmu->store<uint32_t>(base + 3, 0x42); });
  check(sim.memory[base + 3] == 0x42, "Bare allows first beat before second PMP fault");
}

static void test_shadow_disassembly()
{
  // SSPUSH uses two encodings in the MOP.RR.7 space. Other encodings
  // remain MOPs, as do the two PUSH encodings on a Zimop-only hart.
  for (bool shadow : {false, true}) {
    isa_parser_t isa(shadow ? "rv32im_zicfiss" : "rv32im_zimop", "MSU", true);
    for (bool strict : {false, true}) {
      disassembler_t disasm(&isa, strict);
      for (uint32_t push : {MATCH_SSPUSH_X1, MATCH_SSPUSH_X5}) {
        const auto* result = disasm.lookup(push);
        check(result && std::string(result->get_name()) == (shadow ? "sspush" : "mop.rr.7"),
              "SSPUSH disassembly must respect Zicfiss");
      }
      const auto* other = disasm.lookup(MATCH_MOP_RR_7 | (6u << 20));
      check(other && std::string(other->get_name()) == "mop.rr.7", "Zimop fallback");
    }
  }
}

static void test_shadow_stack()
{
  ibex_test_sim_t sim;
  cfg_t cfg;
  cfg.ibex.emplace().page_table = {base, 0xfff00000};
  cfg.ibex->shadow_ram = {base, 0xfff00000};
  cfg.pmpregions = 0;
  processor_t cpu("rv32ima_zimop_zicfiss_zicfilp", "MSU", &cfg, &sim, 0, false,
                  nullptr, std::cerr);
  auto* s = cpu.get_state();
  auto* mmu = cpu.get_mmu();
  constexpr uint32_t va = 0x40000000, table = base + 0x1000;
  constexpr uint32_t pa = base + 0x2000, top = va + 4;
  constexpr uint32_t ret = 0x80002468;
  auto page = [&](uint32_t flags) {
    sim.put(table, (pa >> 2) | flags);
    mmu->flush_tlb();
  };
  auto enter = [&](uint32_t insn) {
    sim.put(base + 0x800, insn);
    cpu.set_privilege(PRV_S, false);
    s->pc = base + 0x800;
    cpu.step(1);
  };
  check((s->misa->read() & 0x800001) == 0x800000, "non-atomic Ibex MISA");
  cpu.put_csr(CSR_SSP, top + 3);
  check(cpu.get_csr(CSR_SSP) == top, "aligned SSP");
  cpu.put_csr(CSR_SENVCFG, SENVCFG_SSE | SENVCFG_LPE);
  check(cpu.get_csr(CSR_SENVCFG) == SENVCFG_LPE, "parent SSE gate");
  cpu.put_csr(CSR_MENVCFG, MENVCFG_SSE);
  cpu.put_csr(CSR_SENVCFG, SENVCFG_SSE | SENVCFG_LPE);
  cpu.put_csr(CSR_MENVCFG, 0);
  cpu.put_csr(CSR_MENVCFG, MENVCFG_SSE);
  check(cpu.get_csr(CSR_SENVCFG) == SENVCFG_LPE, "SSE re-enable must not revive U latch");
  s->XPR.write(1, ret);
  enter(MATCH_SSPUSH_X1);
  check(s->mcause->read() == CAUSE_STORE_ACCESS && s->mtval->read() == va &&
        s->ssp->read() == top && !sim.stores, "active push in Bare");

  sim.put(base, 0xcf); // identity-map supervisor code
  sim.put(base + 0x400, (table >> 2) | 1);
  cpu.put_csr(CSR_SATP, 0x80000100);
  page(0xc5);
  enter(MATCH_SSPUSH_X1);
  check(!s->ibex_trap && s->ssp->read() == va && sim.stores == 1 &&
        mmu->load<uint32_t>(va) == ret, "push and ordinary read");
  expect_fault(CAUSE_STORE_ACCESS, va, [&] { mmu->store<uint32_t>(va, 0); });
  expect_fault(CAUSE_FETCH_ACCESS, va, [&] { mmu->load_insn(va); });
  page(0x45);
  s->XPR.write(1, ret + 4);
  enter(MATCH_SSPOPCHK_X1);
  check(s->ibex_trap && s->mcause->read() == 18 && s->mtval->read() == 3 &&
        s->ssp->read() == va && s->log_mem_read.size() == 1, "failed POP keeps SSP");
  s->XPR.write(1, ret);
  enter(MATCH_SSPOPCHK_X1);
  check(!s->ibex_trap && s->ssp->read() == top, "POP needs A but not D");
  enter(MATCH_SSPUSH_X1);
  check(s->mcause->read() == CAUSE_STORE_PAGE_FAULT && s->mtval->read() == va &&
        s->ssp->read() == top && sim.stores == 1, "PUSH requires D");
  cpu.set_privilege(PRV_S, false);
  for (auto flags : {0, 0x05, 0x43, 0x47, 0x49}) {
    page(flags);
    auto cause = (flags == 0x47 || flags == 0x49) ? CAUSE_STORE_ACCESS : CAUSE_STORE_PAGE_FAULT;
    expect_fault(cause, va, [&] { mmu->ss_load<uint32_t>(va); });
    expect_fault(cause, va, [&] { mmu->ss_store<uint32_t>(va, ret); });
  }
  page(0xc5);
  const auto loads = sim.loads;
  cpu.ibex_set_shadow_ram({0x200000, 0xfff00000});
  expect_fault(CAUSE_STORE_ACCESS, va, [&] { mmu->ss_load<uint32_t>(va); });
  expect_fault(CAUSE_STORE_ACCESS, va, [&] { mmu->ss_store<uint32_t>(va, ret); });
  cpu.ibex_set_shadow_ram({base, 0xfff00000});
  cpu.set_pmp_num(2);
  cpu.put_csr(CSR_PMPADDR0, pa >> 2);
  cpu.put_csr(CSR_PMPADDR0 + 1, UINT32_MAX);
  cpu.put_csr(CSR_PMPCFG0, 0x1f11);
  expect_fault(CAUSE_STORE_ACCESS, va, [&] { mmu->ss_load<uint32_t>(va); });
  cpu.put_csr(CSR_PMPCFG0, 0x1f13);
  for (uint32_t op : {MATCH_SSAMOSWAP_W, MATCH_SSAMOSWAP_W | 0x06000000,
                      MATCH_LR_W, MATCH_SC_W, MATCH_AMOADD_W}) {
    enter(op);
    check(s->ibex_trap && s->mcause->read() == CAUSE_ILLEGAL_INSTRUCTION &&
          s->mtval->read() == op && s->ssp->read() == top, "illegal atomic instruction");
  }
  check(sim.stores == 1 && sim.loads == loads, "denied accesses have no bus effects");
}

static void test_pmp_shadow_stack()
{
  ibex_test_sim_t sim;
  cfg_t cfg;
  cfg.ibex.emplace().pmp_shadow_stack = true;
  cfg.pmpregions = 2;
  processor_t cpu("rv32im_zimop_zicfiss_zicfilp", "MSU", &cfg, &sim, 0, false,
                  nullptr, std::cerr);
  auto* mmu = cpu.get_mmu();
  cpu.put_csr(CSR_SATP, 0x80000100);
  check(!cpu.get_csr(CSR_SATP), "legacy shadow backend requires Bare");
  cpu.put_csr(CSR_PMPADDR0, base >> 2);
  cpu.put_csr(CSR_PMPADDR0 + 1, UINT32_MAX);
  cpu.put_csr(CSR_PMPCFG0, 0x1f91);
  cpu.put_csr(CSR_MENVCFG, MENVCFG_SSE);
  cpu.put_csr(CSR_SENVCFG, SENVCFG_SSE);
  cpu.set_privilege(PRV_U, false);
  expect_fault(CAUSE_STORE_ACCESS, base, [&] { mmu->ss_store<uint32_t>(base, 1); });
  cpu.put_csr(CSR_MSHADOWCFG, 0x13);
  expect_fault(CAUSE_STORE_ACCESS, base, [&] { mmu->ss_store<uint32_t>(base, 1); });
  cpu.put_csr(CSR_MSHADOWCFG, 0x80000003);
  cpu.put_csr(CSR_MSHADOWCFG, 0);
  check(cpu.get_csr(CSR_MSHADOWCFG) == 0x80000003, "mshadowcfg lock");
  mmu->ss_store<uint32_t>(base, 42);
  check(mmu->ss_load<uint32_t>(base) == 42 && mmu->load<uint32_t>(base) == 42,
        "locked read-only shadow region");
  expect_fault(CAUSE_STORE_ACCESS, base, [&] { mmu->store<uint32_t>(base, 0); });
  cpu.set_privilege(PRV_S, false);
  expect_fault(CAUSE_STORE_ACCESS, base, [&] { mmu->ss_load<uint32_t>(base); });
  cpu.reset();
  check(!cpu.get_csr(CSR_MSHADOWCFG), "reset clears mshadowcfg");
  cpu.set_pmp_num(0);
  cpu.put_csr(CSR_MENVCFG, MENVCFG_SSE);
  check(!(cpu.get_csr(CSR_MENVCFG) & MENVCFG_SSE) &&
        !cpu.get_state()->csrmap.count(CSR_MSHADOWCFG) &&
        !(cpu.get_csr(CSR_MISA) & 0x800000), "legacy backend without PMP");
  cpu.set_pmp_num(1);
  check(!cpu.get_csr(CSR_MSHADOWCFG), "legacy PMP region count change");
  cpu.set_privilege(PRV_S, false);
  expect_fault(CAUSE_STORE_ACCESS, base, [&] { mmu->ss_load<uint32_t>(base); });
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
    check(cpu.get_csr(CSR_MISA) == 0x40141100, "feat/mmu implements M, S and U");
    check(cpu.get_mmu()->is_misaligned_enabled(), "unaligned LSU support");
    check(cpu.get_mmu()->pmp_ok(0x1000, 4, LOAD, PRV_M), "PMP query");
    test_retirement(sim, cpu);
    test_csrs(cpu);
    test_counters(sim, cpu);
    test_interrupts(sim, cpu);
    test_debug(sim, cpu);
  }
  check(sim.get_harts().empty(), "dangling hart after destruction");
  test_landing_pads(sim);
  test_lpe_matrix(sim);
  test_sv32();
  test_shadow_disassembly();
  test_shadow_stack();
  test_pmp_shadow_stack();
  {
    cfg_t opts;
    opts.ibex.emplace();
    processor_t cpu("rv32imc_zba_zbb_zbs", "MSU", &opts, &sim, 0, false, nullptr, std::cerr);
    check(cpu.get_csr(CSR_MISA) == 0x40941104, "RV32B options expose X rather than B");
  }
  cfg_t cfg;
  processor_t regular("rv32im", "MU", &cfg, &sim, 0, false, stderr, std::cerr);
  check(!regular.is_ibex() && !regular.get_mmu()->is_misaligned_enabled(),
        "normal processor should not inherit Ibex options");
  std::cout << "Ibex co-simulation Unit Tests passed\n";
}
