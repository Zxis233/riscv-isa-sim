// See LICENSE for license details.
#include "processor.h"
#include "simif.h"
#include <stdexcept>

const cfg_t& simif_t::prepare_ibex(const isa_parser_t& isa, uint32_t id)
{
  if (!ibex_harts.empty())
    throw std::logic_error("Ibex DPI expects one processor per simulation");
  if (isa.get_max_xlen() != 32)
    throw std::invalid_argument("Ibex requires an RV32 ISA");

  ibex_isa = isa.get_isa_string();
  ibex_cfg.isa = ibex_isa.c_str();
  ibex_cfg.priv = isa.extension_enabled('S') ? "MSU" :
                  isa.extension_enabled('U') ? "MU" : "M";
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
}
