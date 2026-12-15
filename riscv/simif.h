// See LICENSE for license details.

#ifndef _RISCV_SIMIF_H
#define _RISCV_SIMIF_H

#include <map>
#include <string>
#include "decode.h"
#include "cfg.h"

class processor_t;
class isa_parser_t;
class mmu_t;

// this is the interface to the simulator used by the processors and memory
class simif_t
{
public:
  // should return NULL for MMIO addresses
  virtual char* addr_to_mem(reg_t paddr) = 0;
  virtual bool reservable(reg_t paddr) { return addr_to_mem(paddr); }
  // used for MMIO addresses
  virtual bool mmio_fetch(reg_t paddr, size_t len, uint8_t* bytes) { return mmio_load(paddr, len, bytes); }
  virtual bool mmio_load(reg_t paddr, size_t len, uint8_t* bytes) = 0;
  virtual bool mmio_store(reg_t paddr, size_t len, const uint8_t* bytes) = 0;
  // Callback for processors to let the simulation know they were reset.
  virtual void proc_reset(unsigned id) = 0;

#ifdef RISCV_ENABLE_IBEX_COSIM
  // A translated instruction fetch and a page table read are not LSU
  // transactions. In particular, RTL and Spike may take different TLB
  // misses. A bus scoreboard must handle them independently of mmio_load.
  virtual bool ibex_fetch(reg_t /*vaddr*/, reg_t paddr, size_t len, uint8_t* bytes) {
    return mmio_fetch(paddr, len, bytes);
  }
  virtual bool ibex_pte_load(reg_t paddr, size_t len, uint8_t* bytes) {
    return mmio_load(paddr, len, bytes);
  }

  // The original single-hart DPI adapter predates these two methods.
  // Keep its configuration and hart lookup local to this simulation.
  virtual const cfg_t &get_cfg() const { return ibex_cfg; }
  virtual const std::map<size_t, processor_t*>& get_harts() const { return ibex_harts; }
#else
  virtual const cfg_t &get_cfg() const = 0;
  virtual const std::map<size_t, processor_t*>& get_harts() const = 0;
#endif

  virtual const char* get_symbol(uint64_t paddr) = 0;

  virtual ~simif_t() = default;

  unsigned nprocs() const { return get_cfg().nprocs(); }

  mmu_t* debug_mmu;  // debug port into main memory, for use by debug_module
#ifdef RISCV_ENABLE_IBEX_COSIM
private:
  friend class processor_t;
  const cfg_t& prepare_ibex(const isa_parser_t&, uint32_t);
  cfg_t ibex_cfg;
  std::string ibex_isa;
  std::map<size_t, processor_t*> ibex_harts;
#endif
};

#endif
