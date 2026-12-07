# `tinynocs:src:dv-lib` — C++23 Verilator Testbench Library

Header-only C++23 testbench library exported via FuseSoC (`tinynocs:src:dv-lib:0.0.1`) for all Verilator testbenches in `tinyNoCs`.

## FuseSoC Integration

Add `tinynocs:src:dv-lib:0.0.1` to `depend:` in your DV `.core` fileset and ensure your Verilator target compiles with `-CFLAGS "-std=c++23"`, `--trace`, and `--trace-fst`:

```yaml
filesets:
  my_unit:
    depend:
      - tinynocs:src:rtl-shared:0.0.1
      - tinynocs:src:dv-lib:0.0.1
    files:
      - my_unit/my_unit.cc : {file_type: cppSource}
    file_type: systemVerilogSource
```

Include headers with the `tinynocs_dv/` prefix:
- `tinynocs_dv/cli.hpp` — `BaseConfig` & extensible `CliParser` (`--trace-en`, `--trace-file`, `--trace-depth`, `--cycle-limit`, `--debug`, `--seed`, `--help`)
- `tinynocs_dv/sim_harness.hpp` — `SimHarness<Dut>` (RAII FST tracing, async-signal-safe `SIGINT` stop flag, `std::mt19937_64` RNG, auto `arst`/`rst` `reset()`, `step_low()`/`step_high()`/`tick(before_posedge)`, `log_debug(...)`)
- `tinynocs_dv/packet.hpp` — `Packet`, `NetPacket`, typed `VlWide<N>` accessors aligned with `src/rtl/shared/packages/packet_pkg.sv`, and `get_bit`/`set_bit` (scalar and `VlWide`)
- `tinynocs_dv/network_tb.hpp` — `NetworkTBSpec`, `NetworkTB<Dut>`, and `run_network_tb<Dut>` (unified requester/responder/scoreboard with `--split-endpoints`, `--perfect-mapping`, `--requests`, and Average/Min/Max Packet RTT stats)

## Quick Examples

### Unit Testbench
```cpp
#include <cassert>
#include <cstdlib>
#include "tinynocs_dv/sim_harness.hpp"
#include "Vmy_unit.h"

int main(int argc, char** argv) {
    tinynocs::dv::SimHarness<Vmy_unit> tb;
    if (!tb.init(argc, argv)) {
        return tb.help_requested() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    auto& dut = tb.dut();
    tb.set_post_tick([](Vmy_unit& d) {
        d.push_valid = 0;
        d.pop_ready = 0;
    });

    tb.reset();
    tb.tick();

    // Drive inputs, then sample combinational outputs before the rising edge
    dut.pop_ready = 1;
    tb.tick([&](Vmy_unit& d) {
        if (d.pop_valid && d.pop_ready) {
            tb.log_debug("Popped 0x{:x}", static_cast<uint32_t>(d.pop_data));
        }
    });

    tb.print_summary();
    return EXIT_SUCCESS;
}
```

### Network Topology Testbench
```cpp
#include "tinynocs_dv/network_tb.hpp"
#include "Vmesh.h"

int main(int argc, char** argv) {
    return tinynocs::dv::run_network_tb<Vmesh>(argc, argv, {
        .style = "Mesh",
        .num_endpoints = 16,
        .total_requests = 10000,
    });
}
```

### Customizing Behavior via Subclassing
Key methods on `SimHarness<Dut>` (`print_config`, `clear_inputs`, `step_low`, `step_high`, `tick`, `reset`, `log_debug_msg`, `print_summary`) and `NetworkTB<Dut>` (`pick_dest_endpoint`, `req_send`, `rsp_send`, `req_comp`, `is_done`, `print_network_stats`, `run`) are `virtual` and can be overridden in subclasses:

```cpp
class HotspotMeshTB : public tinynocs::dv::NetworkTB<Vmesh> {
public:
    using NetworkTB::NetworkTB;

protected:
    int pick_dest_endpoint(int src_ep) override {
        return (src_ep == 0) ? 1 : 0;
    }
};
```

## Notes & Constraints
- **Unregistered vs. registered interfaces**: Use `tb.tick([&](auto& d) { ... })` to sample combinational outputs before the rising edge (essential for unregistered interfaces like default `fifo_basic` / `fifo_rob`). `NetworkTB::run()` assumes `RegisterReqRspInterface = 1'b1` on network endpoints.
- **Packet layout coupling**: `packet.hpp` mirrors `packet_pkg.sv` (`ifndef SYNTHESIS`: 160-bit `packet_t`, 177-bit `net_packet_t`). Because 177 bits is not 32-bit word-aligned, `net_packet_t` helpers operate on single packets only.
- **Endpoint counts**: `NetworkTB` uses upper-bit address decoding (power-of-2 endpoint counts); `--split-endpoints` and `--perfect-mapping` require an even `num_endpoints >= 2`.
- **Single active harness**: `SimHarness` assumes one active instance per process for signal handling; subclasses overriding `clear_inputs()` should call `Base::clear_inputs()` if `set_post_tick(...)` may also be used.
