// See LICENSE for license details.
#include "processor.h"
#include "mmu.h"
#include <iostream>
#include <stdexcept>

// Match the subset of simif_t implemented in Ibex dv/cosim/spike_cosim.h.
class ibex_test_sim_t : public simif_t {
public:
  char* addr_to_mem(reg_t) override { return nullptr; }
  bool mmio_load(reg_t, size_t, uint8_t*) override { return false; }
  bool mmio_store(reg_t, size_t, const uint8_t*) override { return false; }
  void proc_reset(unsigned) override {}
  const char* get_symbol(uint64_t) override { return nullptr; }
};

static void check(bool ok, const char* what)
{
  if (!ok)
    throw std::runtime_error(what);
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
  }
  check(sim.get_harts().empty(), "dangling hart after destruction");
  cfg_t cfg;
  processor_t regular("rv32im", "MU", &cfg, &sim, 0, false, stderr, std::cerr);
  check(!regular.is_ibex() && !regular.get_mmu()->is_misaligned_enabled(),
        "normal processor should not inherit Ibex options");
  std::cout << "Ibex co-simulation Unit Tests passed\n";
}
