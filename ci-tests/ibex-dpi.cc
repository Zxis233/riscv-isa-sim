// See LICENSE for license details.
#include "cosim_dpi.h"
#include <iostream>

extern "C" {
void* spike_cosim_init(const char*, svBitVecVal*, svBitVecVal*, const char*,
                       svBitVecVal*, svBitVecVal*, svBitVecVal*, svBit, svBit,
                       svBitVecVal*, svBitVecVal*);
void spike_cosim_release(void*);
}

int main()
{
  svBitVecVal pc = 0x80000080, mtvec = 0x80000001;
  svBitVecVal pmp = 8, granularity = 0, hpm = 10;
  svBitVecVal dm = 0x1a110000, end = dm + 0x1000;
  auto* dut = static_cast<Cosim*>(spike_cosim_init("rv32im", &pc, &mtvec, "",
      &pmp, &granularity, &hpm, true, true, &dm, &end));
  if (!dut || riscv_cosim_get_insn_cnt(dut) || riscv_cosim_get_num_errors(dut))
    return 1;
  auto step = [&](uint32_t word, svBitVecVal rd, svBitVecVal data, bool trap = false) {
    for (unsigned i = 0; i < 4; ++i) {
      svBitVecVal addr = pc + i, byte = (word >> (8 * i)) & 0xff;
      riscv_cosim_write_mem_byte(dut, &addr, &byte);
    }
    bool ok = riscv_cosim_step(dut, &rd, &data, &pc, trap, false);
    pc += 4;
    return ok;
  };
  // Use the unmodified RVFI counter adapter, including both carry cases.
  for (svBitVecVal lo : {0u, 0xfffffffeu, 0xffffffffu, 0x12345678u}) {
    svBitVecVal count[] = {lo, 0x87654321};
    riscv_cosim_set_mcycle(dut, count);
    if (!step(0xb00020f3, 1, lo)) return 2; // csrr x1,mcycle
    riscv_cosim_set_mcycle(dut, count);
    if (!step(0xb80020f3, 1, count[1])) return 3;
  }
  svBitVecVal data = 1234;
  riscv_cosim_set_csr(dut, 0xb03, &data);
  if (!step(0xb03020f3, 1, data)) return 4;
  riscv_cosim_set_ic_scr_key_valid(dut, 1);
  if (!step(0x7c0020f3, 1, 0x100)) return 5;
  if (!step(0x00000073, 0, 0, true)) return 6;
  pc = mtvec & ~0xffu;
  if (!step(0x7c0020f3, 1, 0x140)) return 7;
  if (riscv_cosim_get_insn_cnt(dut) != 11) return 8;
  // Exercise a real two-beat store and load through the DPI scoreboard.
  if (!step(0x00002137, 2, 0x2000) || !step(0x02a00093, 1, 42)) return 9;
  auto notify = [&](bool write, uint32_t addr, uint32_t value, uint32_t mask, bool first) {
    riscv_cosim_notify_dside_access(dut, write, &addr, &value, &mask, false,
                                    first, !first, false, true);
  };
  for (bool write : {true, false}) {
    notify(write, 0x2000, 42u << 8, 0xe, true);
    notify(write, 0x2004, 0, 1, false);
    if (write) {
      if (!step(0x001120a3, 0, 0)) return 10; // sw x1,1(x2)
    } else if (!step(0x00112183, 3, 42)) return 11; // lw x3,1(x2)
  }
  // Deliberately supply an incorrect RTL writeback to verify the checker.
  if (step(0x02a00093, 1, 41) || !riscv_cosim_get_num_errors(dut)) return 12;
  riscv_cosim_clear_errors(dut);
  spike_cosim_release(dut);
  std::cout << "Ibex DPI retirement and negative comparison passed\n";
}
