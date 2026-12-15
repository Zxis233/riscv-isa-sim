Spike RISC-V ISA Simulator
============================

About
-------------

Spike, the RISC-V ISA Simulator, implements a functional model of one or more
RISC-V harts.  It is named after the golden spike used to celebrate the
completion of the US transcontinental railway.

Spike supports the following RISC-V ISA features:
  - RV32I and RV64I base ISAs, v2.1
  - RV32E and RV64E base ISAs, v1.9
  - Zifencei extension, v2.0
  - Zicsr extension, v2.0
  - Zicntr extension, v2.0
  - M extension, v2.0
  - A extension, v2.1
  - B extension, v1.0
  - F extension, v2.2
  - D extension, v2.2
  - Q extension, v2.2
  - C extension, v2.0
  - Zbkb, Zbkc, Zbkx, Zknd, Zkne, Zknh, Zksed, Zksh scalar cryptography extensions (Zk, Zkn, and Zks groups), v1.0
  - Zkr virtual entropy source emulation, v1.0
  - V extension, v1.0 (_requires a 64-bit host_)
  - P extension, v0.9.2
  - Zba extension, v1.0
  - Zbb extension, v1.0
  - Zbc extension, v1.0
  - Zbs extension, v1.0
  - Zfh and Zfhmin half-precision floating-point extensions, v1.0
  - Zfa extension, v1.0
  - Zfinx extension, v1.0
  - Zmmul integer multiplication extension, v1.0
  - Zicbom, Zicbop, Zicboz cache-block maintenance extensions, v1.0
  - Conformance to both RVWMO and RVTSO (Spike is sequentially consistent)
  - Machine, Supervisor, and User modes, v1.11
  - Hypervisor extension, v1.0
  - Svnapot extension, v1.0
  - Svpbmt extension, v1.0
  - Svinval extension, v1.0
  - Svadu extension, v1.0
  - Svade extension, v1.0
  - Sdext extension, v1.0-STABLE
  - Sdtrig extension, v1.0-STABLE
  - Smepmp extension v1.0
  - Smstateen extension, v1.0
  - Smdbltrp extension, v1.0
  - Sscofpmf v0.5.2
  - Ssdbltrp extension, v1.0
  - Ssqosid extension, v1.0
  - Zaamo extension, v1.0
  - Zalrsc extension, v1.0
  - Zabha extension, v1.0
  - Zacas extension, v1.0
  - Zawrs extension, v1.0
  - Zicfiss extension, v1.0
  - Zicfilp extension, v1.0
  - Zca extension, v1.0
  - Zcb extension, v1.0
  - Zcf extension, v1.0
  - Zcd extension, v1.0
  - Zcmp extension, v1.0
  - Zcmt extension, v1.0
  - Zfbfmin extension, v0.6
  - Zvfbfmin extension, v0.6
  - Zvfbfwma extension, v0.6
  - Zvbb extension, v1.0
  - Zvbc extension, v1.0
  - Zvkg extension, v1.0
  - Zvkned extension, v1.0
  - Zvknha, Zvknhb extension, v1.0
  - Zvksed extension, v1.0
  - Zvksh extension, v1.0
  - Zvkt  extension, v1.0
  - Zvkn, Zvknc, Zvkng extension, v1.0
  - Zvks, Zvksc, Zvksg extension, v1.0 
  - Zicond extension, v1.0
  - Zilsd extension, v1.0
  - Zclsd extension, v1.0
  - Zimop extension, v1.0

Versioning and APIs
-------------------

Projects are versioned primarily to indicate when the API has been extended or
rendered incompatible.  In that spirit, Spike aims to follow the
[SemVer](https://semver.org/spec/v2.0.0.html) versioning scheme, in which
major version numbers are incremented when backwards-incompatible API changes
are made; minor version numbers are incremented when new APIs are added; and
patch version numbers are incremented when bugs are fixed in
a backwards-compatible manner.

Spike's principal public API is the RISC-V ISA.  _The C++ interface to Spike's
internals is **not** considered a public API at this time_, and
backwards-incompatible changes to this interface _will_ be made without
incrementing the major version number.

Build Steps
---------------

We assume that the RISCV environment variable is set to the RISC-V tools
install path.

    $ apt-get install device-tree-compiler libboost-regex-dev libboost-system-dev
    $ mkdir build
    $ cd build
    $ ../configure --prefix=$RISCV
    $ make
    $ [sudo] make install

If your system uses the `yum` package manager, you can substitute
`yum install dtc` for the first step.

### Ibex co-simulation

Use a separate install prefix for the optional lowRISC Ibex DPI interface.
The C++ ABI depends on the configuration. Compile clients against the same
installation they load at runtime. A normal `spike` invocation retains the
standard processor model.

```sh
mkdir build-ibex && cd build-ibex
../configure --enable-ibex-cosim --prefix="$HOME/.local/spike-ibex" \
    --with-target=riscv32-unknown-elf
make -j4
make check
make install
export PKG_CONFIG_PATH="$HOME/.local/spike-ibex/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
IBEX_ROOT="$HOME/ibex" ../ci-tests/ibex-cosim
```

The last command builds and runs the three Ibex DPI sources using the
installed libraries. It needs a C++20 compiler, pkg-config and Verilator's
`svdpi.h` (or set `SVDPI_INCLUDE` to your simulator's include directory).
It does not require a commercial simulator.

The legacy parser-based constructor supplies RV32 misaligned access support
and records commit data even with no trace file. For new integrations set
`cfg.ibex.emplace()` on a `cfg_t` before constructing a processor and call
`ibex_set_mcycle()` with the full RVFI value. Set `mip->write_pre_val()`
for interrupt arbitration and `mip->write_with_mask()` for CSR reads. Call
`step(1)` once per retirement or trap. A trap leaves `last_inst_pc` equal
to `PC_INVALID` and records PC, cause and trap value in `state_t::ibex_trap`.
The co-simulator supplies HPM samples, not a cycle-accurate timing model.
The legacy `SpikeCosim` owns the synchronous exception and double fault
flags. For native `cfg_t` clients Spike maintains them itself.

For standalone instruction experiments, an enabled build also accepts
`spike --ibex-cosim --isa=rv32im_zicsr_zifencei --priv=msu program.elf`.
It uses the Spike platform and boot ROM, not the Ibex testbench memory
map. No interrupt pins are driven unless injected by a simulator client.
The target program must configure PMP before entering a lower privilege
mode when regions are present. Use `--log-commits` to emit a text trace.

Add `_zicfilp` to the ISA to model landing pads. The legacy DPI constructor
selects MSU even if an older feat/mmu client supplies MU. This
allows independent M, S and U enable bits. The application still needs
to configure the relevant CSRs. The Ibex execution path checks the fetched
instruction once and preserves saved ELP across recoverable NMIs.

With the feat/mmu tree and its RV32 compiler on PATH, the following also
runs its actual Simple System test programs against the installed Spike
library. The C callback test needs a compiler with `zicfilp_label` support.
Set `IBEX_TRACE=1` for an instruction trace.

```sh
IBEX_ROOT="$HOME/ibex" ../ci-tests/ibex-system
```

### Sv32 adapter contract

Use MSU privilege and `set_mmu_capability(IMPL_MMU_SV32)` for a core with
the MMU present. SATP resets to Bare. The Ibex model has ASIDLEN=0, a
32-bit physical bus and a read-only walker. Configure `cfg.ibex->page_table`
or call `ibex_set_page_table({base, mask})` with the RTL PageTableBase
and PageTableMask. The zero window defaults to the entire RV32 address
space. The Simple System harness uses the 1 MiB region at 0x00100000.

For a bus checker returning null from `addr_to_mem`, override
`simif_t::ibex_fetch(va, pa, len, bytes)` and
`simif_t::ibex_pte_load(pa, len, bytes)`. These return success and fill
the supplied buffer from the physical memory image. Only `mmio_load` and
`mmio_store` consume LSU observations. A hardware PTW can run speculatively
or hit a different TLB entry than Spike. Use the RTL bus owner to validate
its reads separately against the PTE image, permission and RAM window.
An adapter which only implements the original Bare API must be updated
before enabling translation. The stock DPI test exercises Bare mode.

On cores with an MMU, split stores check both translations and PMP before
the first write. A downstream failure on the second beat can leave the
first beat visible. Bare-only cores check the two beats in sequence.
`ci-tests/ibex-system` includes the two Sv32 system
programs and injects MTIP on WFI after their timer compare is armed.

### Ibex shadow stack subset

An Ibex model with Zicfiss defaults to the `IBEX_SV32_SHSTK` behavior.
The ISA string used with the RV32 GNU toolchain works directly in this
mode. For example, run an ELF linked for Spike with

```sh
spike --ibex-cosim --isa=rv32im_zicsr_zifencei_zicfiss_zicfilp --priv=msu program.elf
```

Only this model implies Zimop for Zicfiss and permits Zca with Zcmop
absent. The regular Spike ISA parser still checks the standard dependencies.
Use `isa_parser_t(isa, "MSU", true)` when constructing a parser explicitly
for this subset. Enable compressed shadow operations by including Zcmop.
Set `cfg.ibex->zcmop = false` to force the corresponding encodings illegal
when the software ISA contains Zcmop but the RTL build omits it.

The subset exposes X in misa, clears A, and rejects all atomic opcodes.
SSPUSH needs A and D in a shadow PTE. SSPOPCHK only needs A. Failures of
either operation use store-class memory traps. A return address mismatch
instead produces cause 18 with tval 3 and preserves SSP. Set
`cfg.ibex->shadow_ram` or call `ibex_set_shadow_ram({base, mask})` with
the idempotent RAM region. The default window covers the 32-bit address
space, so platform integrations should set it explicitly. The reference
requires both read and write permission in the winning PMP entry.

For the legacy `IBEX_ZICFI` configuration, supply
`cfg.ibex->pmp_shadow_stack = true` at construction and include both
Zicfilp and Zicfiss. This selects Bare with the custom locked PMP region
at CSR 0x7c2. With zero PMP regions in this configuration the shadow CSRs
are absent and the shadow instructions use their inactive MOP behavior.
The test programs in `ci-tests/ibex-system` cover the paged subset, copy on
write, task switching, compressed forms, illegal atomics and a compiler
instrumented non-leaf function. The PMP backend is checked by `make check`.

Build Steps on OpenBSD
----------------------

Install bash, gmake, dtc, and use clang.

    $ pkg_add bash gmake dtc
    $ exec bash
    $ export CC=cc; export CXX=c++
    $ mkdir build
    $ cd build
    $ ../configure --prefix=$RISCV
    $ gmake
    $ [doas] make install

Compiling and Running a Simple C Program
-------------------------------------------

Install spike (see Build Steps), riscv-gnu-toolchain, and riscv-pk.

Write a short C program and name it hello.c.  Then, compile it into a RISC-V
ELF binary named hello:

    $ riscv64-unknown-elf-gcc -o hello hello.c

Now you can simulate the program atop the proxy kernel:

    $ spike pk hello

Simulating a New Instruction
------------------------------------

Adding an instruction to the simulator requires two steps:

  1.  Describe the instruction's functional behavior in the file
      riscv/insns/<new_instruction_name>.h.  Examine other instructions
      in that directory as a starting point.

  2.  Add the opcode and opcode mask to riscv/opcodes.h.  Alternatively,
      add it to the riscv-opcodes package, and it will do so for you:
        ```
         $ cd ../riscv-opcodes
         $ vi opcodes       // add a line for the new instruction
         $ make install
        ```

  3.  Add the instruction to riscv/riscv.mk.in. Otherwise, the instruction
      will not be included in the build and will be treated as an illegal instruction.

  4.  Rebuild the simulator.

Interactive Debug Mode
---------------------------

To invoke interactive debug mode, launch spike with -d:

    $ spike -d pk hello

To see the contents of an integer register (0 is for core 0):

    : reg 0 a0

To see the contents of a floating point register:

    : fregs 0 ft0

or:

    : fregd 0 ft0

depending upon whether you wish to print the register as single- or double-precision.

To see the contents of a memory location (physical address in hex):

    : mem 2020

To see the contents of memory with a virtual address (0 for core 0):

    : mem 0 2020

You can advance by one instruction by pressing the enter key. You can also
execute until a desired equality is reached:

    : until pc 0 2020                   (stop when pc=2020)
    : until reg 0 mie a                 (stop when register mie=0xa)
    : until mem 2020 50a9907311096993   (stop when mem[2020]=50a9907311096993)

Alternatively, you can execute as long as an equality is true:

    : while mem 2020 50a9907311096993

You can continue execution indefinitely by:

    : r

At any point during execution (even without -d), you can enter the
interactive debug mode with `<control>-<c>`.

To end the simulation from the debug prompt, press `<control>-<c>` or:

    : q

Debugging With Gdb
------------------

An alternative to interactive debug mode is to attach using gdb. Because spike
tries to be like real hardware, you also need OpenOCD to do that. OpenOCD
doesn't currently know about address translation, so it's not possible to
easily debug programs that are run under `pk`. We'll use the following test
program:
```
$ cat rot13.c 
char text[] = "Vafgehpgvba frgf jnag gb or serr!";

// Don't use the stack, because sp isn't set up.
volatile int wait = 1;

int main()
{
    while (wait)
        ;

    // Doesn't actually go on the stack, because there are lots of GPRs.
    int i = 0;
    while (text[i]) {
        char lower = text[i] | 32;
        if (lower >= 'a' && lower <= 'm')
            text[i] += 13;
        else if (lower > 'm' && lower <= 'z')
            text[i] -= 13;
        i++;
    }

done:
    while (!wait)
        ;
}
$ cat spike.lds 
OUTPUT_ARCH( "riscv" )

SECTIONS
{
  . = 0x10110000;
  .text : { *(.text) }
  .data : { *(.data) }
}
$ riscv64-unknown-elf-gcc -g -Og -o rot13-64.o -c rot13.c
$ riscv64-unknown-elf-gcc -g -Og -T spike.lds -nostartfiles -o rot13-64 rot13-64.o
```

To debug this program, first run spike telling it to listen for OpenOCD:
```
$ spike --rbb-port=9824 -m0x10100000:0x20000 rot13-64
Listening for remote bitbang connection on port 9824.
```

In a separate shell run OpenOCD with the appropriate configuration file:
```
$ cat spike.cfg 
adapter driver remote_bitbang
remote_bitbang host localhost
remote_bitbang port 9824

set _CHIPNAME riscv
jtag newtap $_CHIPNAME cpu -irlen 5 -expected-id 0xdeadbeef

set _TARGETNAME $_CHIPNAME.cpu
target create $_TARGETNAME riscv -chain-position $_TARGETNAME

gdb_report_data_abort enable

init
halt
$ openocd -f spike.cfg
Open On-Chip Debugger 0.10.0-dev-00002-gc3b344d (2017-06-08-12:14)
...
riscv.cpu: target state: halted
```

In yet another shell, start your gdb debug session:
```
tnewsome@compy-vm:~/SiFive/spike-test$ riscv64-unknown-elf-gdb rot13-64
GNU gdb (GDB) 8.0.50.20170724-git
Copyright (C) 2017 Free Software Foundation, Inc.
License GPLv3+: GNU GPL version 3 or later <http://gnu.org/licenses/gpl.html>
This is free software: you are free to change and redistribute it.
There is NO WARRANTY, to the extent permitted by law.  Type "show copying"
and "show warranty" for details.
This GDB was configured as "--host=x86_64-pc-linux-gnu --target=riscv64-unknown-elf".
Type "show configuration" for configuration details.
For bug reporting instructions, please see:
<http://www.gnu.org/software/gdb/bugs/>.
Find the GDB manual and other documentation resources online at:
<http://www.gnu.org/software/gdb/documentation/>.
For help, type "help".
Type "apropos word" to search for commands related to "word"...
Reading symbols from rot13-64...done.
(gdb) target remote localhost:3333
Remote debugging using localhost:3333
0x0000000010010004 in main () at rot13.c:8
8	    while (wait)
(gdb) print wait
$1 = 1
(gdb) print wait=0
$2 = 0
(gdb) print text
$3 = "Vafgehpgvba frgf jnag gb or serr!"
(gdb) b done 
Breakpoint 1 at 0x10110064: file rot13.c, line 22.
(gdb) c
Continuing.
Disabling abstract command writes to CSRs.

Breakpoint 1, main () at rot13.c:23
23	    while (!wait)
(gdb) print wait
$4 = 0
(gdb) print text
...
```
