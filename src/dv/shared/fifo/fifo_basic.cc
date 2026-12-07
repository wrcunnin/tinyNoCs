#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <deque>

#include "tinynocs_dv/sim_harness.hpp"
#include "Vfifo_basic.h"

using tinynocs::dv::SimHarness;

int main(int argc, char** argv) {
    SimHarness<Vfifo_basic> tb;
    if (!tb.init(argc, argv)) {
        return tb.help_requested() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    auto& dut = tb.dut();
    std::deque<uint32_t> producer_queue;

    tb.set_post_tick([](Vfifo_basic& d) {
        d.push_valid = 0;
        d.push_data = 0;
        d.pop_ready = 0;
    });

    auto produce = [&](uint32_t push_data) {
        tb.log_debug(
            "Producer writing data to FIFO\n"
            "       push_data : 0x{:x}",
            push_data);
        dut.push_valid = 1;
        dut.push_data = push_data;
        producer_queue.push_back(push_data);
    };

    auto consume = [&]() {
        dut.pop_ready = 1;
        tb.tick([&](Vfifo_basic& d) {
            assert(!producer_queue.empty());
            uint32_t pop_data = d.pop_data;
            uint32_t expected_pop_data = producer_queue.front();

            tb.log_debug(
                "Consumer reading data from FIFO\n"
                "       pop_data : 0x{:x}\n"
                "       expected : 0x{:x}",
                pop_data, expected_pop_data);

            assert(pop_data == expected_pop_data);
            producer_queue.pop_front();
        });
    };

    tb.reset();
    tb.tick();

    // Should have no data to pop.
    assert(!dut.pop_valid);

    // Fill the buffer.
    while (dut.push_ready && !tb.should_stop()) {
        produce(tb.rand_u32());
        tb.tick();
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    assert(!dut.push_ready);

    // Drain the buffer and verify FIFO ordering.
    while (dut.pop_valid && !tb.should_stop()) {
        consume();
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    assert(producer_queue.empty());

    tb.reset();
    tb.tick();

    tb.print_summary();
    return EXIT_SUCCESS;
}
