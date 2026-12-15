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
  spike_cosim_release(dut);
  std::cout << "Ibex DPI initialization passed\n";
}
