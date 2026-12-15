// See LICENSE for license details.
#ifndef RISCV_IBEX_COSIM_H
#define RISCV_IBEX_COSIM_H

#include "decode.h"

// Compatibility with lowRISC's ibex_cosim API. Vector configuration has
// since moved to the ISA string. The Ibex adapter only passes this default.
inline constexpr char DEFAULT_VARCH[] = "vlen:128,elen:64";
inline constexpr reg_t PC_INVALID = 1;
inline constexpr unsigned CSR_CPUCTRLSTS = 0x7c0;
inline constexpr unsigned CSR_SECURESEED = 0x7c1;
inline constexpr unsigned CSR_MSHADOWCFG = 0x7c2;
inline constexpr reg_t IBEX_IRQ_MASK = 0x7fff0888;
inline constexpr reg_t IBEX_NMI = 0x8000001f;
inline constexpr reg_t IBEX_NMI_INTERNAL = 0xffffffe0;

// Same base/mask comparison as the RTL. The zero mask selects all of
// the 32-bit address space. The external bus never truncates a 34-bit PA.
struct ibex_window_t {
  uint32_t base = 0;
  uint32_t mask = 0;
  bool contains_word(reg_t pa) const {
    return pa <= UINT32_MAX && !(mask & 3) && (pa & mask) == base;
  }
};

struct ibex_cfg_t {
  bool secure = false;
  bool icache = false;
  unsigned mhpm_count = 0;
  unsigned mhpm_width = 40;
  reg_t debug_entry = 0x80000000;
  reg_t debug_tvec = 0x80000008;
  reg_t debug_start = 0;
  reg_t debug_end = 0; // exclusive
  ibex_window_t page_table;
  ibex_window_t shadow_ram;
  // With Zicfiss in the ISA, default to IBEX_SV32_SHSTK. The earlier
  // IBEX_ZICFI core uses locked PMP memory instead of shadow PTEs.
  bool pmp_shadow_stack = false;
  bool zcmop = true;
};

struct ibex_trap_t {
  reg_t pc;
  reg_t cause;
  reg_t tval;
};

#endif
