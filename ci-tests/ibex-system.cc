// See LICENSE for license details.
// Drive Spike with the Simple System memory map, without a pk or a boot ROM.
#include <riscv/mmu.h>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

class simple_system_t : public simif_t {
public:
  static constexpr uint32_t base = 0x100000;
  std::vector<uint8_t> ram = std::vector<uint8_t>(0x100000);
  bool done = false;
  bool timer_armed = false;
  uint32_t timecmp_lo = UINT32_MAX;
  uint32_t timecmp_hi = UINT32_MAX;
  unsigned walks = 0;
  std::string output;

  char* addr_to_mem(reg_t) override { return nullptr; }
  bool ibex_pte_load(reg_t addr, size_t len, uint8_t* bytes) override {
    if (len != 4 || (addr & 3) || !in_ram(addr, len))
      throw std::runtime_error("invalid walker read");
    ++walks;
    return mmio_load(addr, len, bytes);
  }
  bool mmio_load(reg_t addr, size_t len, uint8_t* bytes) override {
    if (addr == 0x30000 && len == 4) {
      std::memset(bytes, 0, len);
      return true;
    }
    if (!in_ram(addr, len)) return false;
    std::memcpy(bytes, &ram[addr - base], len);
    return true;
  }
  bool mmio_store(reg_t addr, size_t len, const uint8_t* bytes) override {
    if ((addr == 0x30008 || addr == 0x3000c) && len == 4) {
      // Architectural timer test. Its next WFI advances simulated time
      // to the programmed compare value without modeling bus cycles.
      auto& half = addr == 0x30008 ? timecmp_lo : timecmp_hi;
      std::memcpy(&half, bytes, sizeof(half));
      half = from_le(half);
      timer_armed = timecmp_lo != UINT32_MAX && !timecmp_hi;
      return true;
    }
    if (addr == 0x20000 && len == 1) {
      output += char(bytes[0]);
      return true;
    }
    if (addr == 0x20008 && len == 4) {
      done = bytes[0] == 1;
      return true;
    }
    if (!in_ram(addr, len)) return false;
    std::memcpy(&ram[addr - base], bytes, len);
    return true;
  }
  void proc_reset(unsigned) override {}
  const char* get_symbol(uint64_t) override { return nullptr; }

private:
  bool in_ram(reg_t addr, size_t len) const {
    return addr >= base && addr < base + ram.size() && len <= ram.size() - (addr - base);
  }
};

int main(int argc, char** argv)
{
  if (argc != 6) {
    std::cerr << "usage: ibex-system image.bin isa expected-output pmp-regions bare|sv32|no-zcmop\n";
    return 1;
  }
  simple_system_t sim;
  std::ifstream image(argv[1], std::ios::binary);
  image.read(reinterpret_cast<char*>(sim.ram.data()), sim.ram.size());
  if (!image.gcount() || image.bad() || image.peek() != EOF) {
    std::cerr << "Invalid Simple System image " << argv[1] << '\n';
    return 1;
  }
  cfg_t cfg;
  cfg.ibex.emplace();
  cfg.ibex->secure = true;
  cfg.ibex->icache = true;
  cfg.ibex->page_table = {sim.base, 0xfff00000};
  cfg.ibex->shadow_ram = {sim.base, 0xfff00000};
  cfg.ibex->zcmop = std::string(argv[5]) != "no-zcmop";
  cfg.pmpregions = std::stoul(argv[4]);
  cfg.misaligned = true;
  const bool trace = std::getenv("IBEX_TRACE") != nullptr;
  processor_t cpu(argv[2], "MSU", &cfg, &sim, 0, false, trace ? stderr : nullptr, std::cerr);
  cpu.set_mmu_capability(std::string(argv[5]) == "bare" ? IMPL_MMU_SBARE : IMPL_MMU_SV32);
  auto* s = cpu.get_state();
  s->pc = sim.base + 0x80;
  s->mtvec->write(sim.base + 1);
  if (trace) {
    cpu.enable_log_commits();
    cpu.set_debug(true);
  }
  unsigned steps = 0, traps = 0;
  for (; !sim.done && steps < 200000; ++steps) {
    const bool wake = cpu.is_waiting_for_interrupt() && sim.timer_armed;
    s->mip->write_pre_val(wake ? MIP_MTIP : 0);
    s->mip->write_with_mask(MIP_MTIP, wake ? MIP_MTIP : 0);
    if (wake) sim.timer_armed = false;
    cpu.step(1);
    if (s->ibex_trap) ++traps;
  }
  std::cout << argv[1] << " (" << steps << " steps, " << traps << " traps) " << sim.output;
  if (!sim.done || sim.output != std::string(argv[3]) + "\n" ||
      ((std::string(argv[5]) != "bare") != (sim.walks != 0))) {
    std::cerr << "Unexpected result at PC 0x" << std::hex << s->pc << '\n';
    return 1;
  }
  return 0;
}
