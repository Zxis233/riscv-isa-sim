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
  std::string output;

  char* addr_to_mem(reg_t) override { return nullptr; }
  bool mmio_load(reg_t addr, size_t len, uint8_t* bytes) override {
    if (!in_ram(addr, len)) return false;
    std::memcpy(bytes, &ram[addr - base], len);
    return true;
  }
  bool mmio_store(reg_t addr, size_t len, const uint8_t* bytes) override {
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
    std::cerr << "usage: ibex-system image.bin isa expected-output pmp-regions bare|sv32\n";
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
  cfg.pmpregions = std::stoul(argv[4]);
  cfg.misaligned = true;
  const bool trace = std::getenv("IBEX_TRACE") != nullptr;
  processor_t cpu(argv[2], "MSU", &cfg, &sim, 0, false, trace ? stderr : nullptr, std::cerr);
  cpu.set_mmu_capability(std::string(argv[5]) == "bare" ? IMPL_MMU_SBARE : IMPL_MMU_SV32);
  cpu.set_impl(IMPL_MMU_ASID, false);
  auto* s = cpu.get_state();
  s->pc = sim.base + 0x80;
  s->mtvec->write(sim.base + 1);
  if (trace) {
    cpu.enable_log_commits();
    cpu.set_debug(true);
  }
  unsigned steps = 0, traps = 0;
  for (; !sim.done && steps < 200000; ++steps) {
    cpu.step(1);
    if (s->ibex_trap) ++traps;
  }
  std::cout << argv[1] << " (" << steps << " steps, " << traps << " traps) " << sim.output;
  if (!sim.done || sim.output != std::string(argv[3]) + "\n") {
    std::cerr << "Unexpected result at PC 0x" << std::hex << s->pc << '\n';
    return 1;
  }
  return 0;
}
