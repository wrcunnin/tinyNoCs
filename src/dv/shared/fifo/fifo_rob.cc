#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <optional>

#include "tinynocs_dv/packet.hpp"
#include "tinynocs_dv/sim_harness.hpp"
#include "Vfifo_rob.h"

using tinynocs::dv::Packet;
using tinynocs::dv::SimHarness;
using tinynocs::dv::clear_packet;
using tinynocs::dv::read_packet;
using tinynocs::dv::write_packet;

namespace {

struct RobTransaction {
    Packet pkt{};
    uint64_t payload_comp = 0;
};

} // namespace

int main(int argc, char** argv) {
    SimHarness<Vfifo_rob> tb;
    if (!tb.init(argc, argv)) {
        return tb.help_requested() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    auto& dut = tb.dut();

    std::deque<RobTransaction> request_queue;
    std::deque<RobTransaction> commit_queue;
    std::deque<RobTransaction> even_net_packet_queue;
    std::deque<RobTransaction> odd_net_packet_queue;

    tb.set_post_tick([](Vfifo_rob& d) {
        d.alloc_valid = 0;
        clear_packet(d.alloc_data);
        d.commit_ready = 0;

        d.issue_ready = 0;
        d.comp_valid = 0;
        clear_packet(d.comp_data);
    });

    auto rob_alloc_drive = [&](const Packet& pkt) {
        tb.log_debug(
            "Allocating Entry in FIFO ROB\n"
            "       alloc_valid        : 1\n"
            "       alloc_data.wen     : {}\n"
            "       alloc_data.id      : 0x{:x}\n"
            "       alloc_data.addr    : 0x{:x}\n"
            "       alloc_data.payload : 0x{:x}",
            pkt.wen, pkt.id, pkt.addr, pkt.payload);

        dut.alloc_valid = 1;
        write_packet(dut.alloc_data, pkt);
    };

    auto rob_capture_issue = [&](Vfifo_rob& d) {
        Packet issued = read_packet(d.issue_data);
        uint64_t payload_comp = issued.wen ? issued.payload : tb.rand_u64();

        RobTransaction tx{
            .pkt = issued,
            .payload_comp = payload_comp,
        };

        tb.log_debug(
            "Issuing Entry from FIFO ROB\n"
            "       packet.wen     : {}\n"
            "       packet.id      : {}\n"
            "       packet.addr    : 0x{:x}\n"
            "       packet.payload : 0x{:x}\n"
            "       return payload : 0x{:x}",
            tx.pkt.wen, tx.pkt.id, tx.pkt.addr, tx.pkt.payload, tx.payload_comp);

        if (tx.pkt.id % 2 != 0) {
            odd_net_packet_queue.push_back(tx);
        } else {
            even_net_packet_queue.push_back(tx);
        }

        // Sanity checks against allocated request
        assert(!request_queue.empty());
        RobTransaction request = request_queue.front();
        assert(tx.pkt.wen == request.pkt.wen);
        assert(tx.pkt.addr == request.pkt.addr);
        assert(tx.pkt.payload == request.pkt.payload);

        request.payload_comp = tx.payload_comp;
        commit_queue.push_back(request);
        request_queue.pop_front();
    };

    auto rob_comp = [&](std::deque<RobTransaction>& packet_queue) {
        // Randomly select an index in [1, size) (or 0 if size == 1) so head completes last
        std::size_t idx = 0;
        if (packet_queue.size() > 1) {
            idx = 1 + tb.rand_index(packet_queue.size() - 1);
        }

        const RobTransaction tx = packet_queue[idx];
        bool accepted = false;
        while (!accepted && !tb.should_stop()) {
            assert(!dut.commit_valid);
            dut.comp_valid = 1;
            write_packet(dut.comp_data, Packet{
                .wen = tx.pkt.wen,
                .id = tx.pkt.id,
                .addr = 0,
                .payload = tx.payload_comp,
            });

            tb.tick([&](Vfifo_rob& d) {
                if (d.comp_valid && d.comp_ready) {
                    tb.log_debug(
                        "Completing Entry in FIFO ROB\n"
                        "       comp_data.wen     : {}\n"
                        "       comp_data.id      : {}\n"
                        "       comp_data.payload : 0x{:x}",
                        tx.pkt.wen, tx.pkt.id, tx.payload_comp);
                    packet_queue.erase(packet_queue.begin() + static_cast<std::ptrdiff_t>(idx));
                    accepted = true;
                }
            });
        }
    };

    auto rob_commit = [&](const RobTransaction& expected) {
        // Randomly wait 0 or 1 cycle before accepting
        const int wait_cycles = static_cast<int>(tb.rand_index(2));
        for (int i = 0; i < wait_cycles && !tb.should_stop(); i++) {
            tb.tick();
        }
        if (tb.should_stop()) {
            return;
        }

        dut.commit_ready = 1;
        tb.tick([&](Vfifo_rob& d) {
            Packet committed = read_packet(d.commit_data);

            tb.log_debug(
                "Committing Entry from FIFO ROB\n"
                "       commit_valid     : {}\n"
                "       commit_wen       : {}\n"
                "       commit_id        : 0x{:x} (expected 0x{:x})\n"
                "       commit_addr      : 0x{:x} (expected 0x{:x})\n"
                "       commit_payload   : 0x{:x} (expected 0x{:x})",
                static_cast<bool>(d.commit_valid), committed.wen, committed.id, expected.pkt.id,
                committed.addr, expected.pkt.addr, committed.payload, expected.payload_comp);

            assert(static_cast<bool>(d.commit_valid));
            assert(expected.pkt.wen == committed.wen);
            assert(expected.pkt.id == committed.id);
            assert(expected.pkt.addr == committed.addr);
            assert(expected.payload_comp == committed.payload);
        });
    };

    tb.reset();
    tb.tick();

    // Empty signal should be raised
    assert(dut.fifo_rob_empty);

    // Fill the buffer while issuing entries (works for both IssueFifoDepth == 0 and > 0)
    int depth_measured = 0;
    while (!dut.fifo_rob_full && !tb.should_stop()) {
        uint32_t r1 = tb.rand_u32();
        uint32_t r2 = tb.rand_u32();
        Packet pkt{
            .wen = ((r1 + 1U) % 2U) != 0U,
            .id = r1 & 0xFFFFU,
            .addr = r1 + r2,
            .payload = tb.rand_u64(),
        };

        rob_alloc_drive(pkt);
        dut.issue_ready = 1;

        tb.tick([&](Vfifo_rob& d) {
            if (d.alloc_valid && d.alloc_ready) {
                request_queue.push_back(RobTransaction{.pkt = pkt, .payload_comp = 0});
                depth_measured++;
            }
            if (d.issue_valid && d.issue_ready) {
                rob_capture_issue(d);
            }
        });
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    // Drain any remaining unissued entries if IssueFifoDepth > 0
    while (!request_queue.empty() && !tb.should_stop()) {
        dut.issue_ready = 1;
        tb.tick([&](Vfifo_rob& d) {
            if (d.issue_valid && d.issue_ready) {
                rob_capture_issue(d);
            }
        });
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    // Sanity checks on FIFO being full (alloc_ready must stay low even if issue_ready == 1)
    assert(dut.fifo_rob_full);
    for (int i = 0; i < 5 && !tb.should_stop(); i++) {
        dut.issue_ready = 1;
        tb.tick([&](Vfifo_rob& d) {
            assert(!d.alloc_ready);
        });
        assert(dut.fifo_rob_full);
    }

    // Complete entries out of order; head (id == 0) is the last element popped from even queue
    for (int i = 0;
         (!even_net_packet_queue.empty() || !odd_net_packet_queue.empty()) && !tb.should_stop();
         i++) {
        if ((i % 2) && !even_net_packet_queue.empty()) {
            rob_comp(even_net_packet_queue);
        } else if (!odd_net_packet_queue.empty()) {
            rob_comp(odd_net_packet_queue);
        } else if (!even_net_packet_queue.empty()) {
            rob_comp(even_net_packet_queue);
        }
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    // Commit all entries in-order and verify metadata + completed payload
    while (!commit_queue.empty() && !tb.should_stop()) {
        while (!static_cast<bool>(dut.commit_valid) && !tb.should_stop()) {
            tb.tick();
        }
        if (tb.should_stop()) {
            break;
        }
        rob_commit(commit_queue.front());
        commit_queue.pop_front();
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    assert(dut.fifo_rob_empty);

    // Full-throughput streaming phase: simultaneous alloc + issue + comp + commit
    int stream_total = depth_measured * 4;
    int stream_allocated = 0;
    int stream_committed = 0;
    std::deque<RobTransaction> in_flight_pool;
    std::optional<Packet> pending_alloc;
    std::optional<RobTransaction> pending_comp;

    while (stream_committed < stream_total && !tb.should_stop()) {
        if (!pending_alloc && stream_allocated < stream_total) {
            uint32_t r1 = tb.rand_u32();
            uint32_t r2 = tb.rand_u32();
            pending_alloc = Packet{
                .wen = (r1 % 2U) != 0U,
                .id = (r1 >> 1U) & 0xFFFFU,
                .addr = r1 ^ r2,
                .payload = tb.rand_u64(),
            };
        }

        if (pending_alloc) {
            dut.alloc_valid = 1;
            write_packet(dut.alloc_data, *pending_alloc);
        }

        // Complete an arbitrary in-flight entry out of order, holding stable until comp_ready
        if (!pending_comp && !in_flight_pool.empty()) {
            std::size_t idx = tb.rand_index(in_flight_pool.size());
            pending_comp = in_flight_pool[idx];
            in_flight_pool.erase(in_flight_pool.begin() + static_cast<std::ptrdiff_t>(idx));
        }

        if (pending_comp) {
            dut.comp_valid = 1;
            write_packet(dut.comp_data, Packet{
                .wen = pending_comp->pkt.wen,
                .id = pending_comp->pkt.id,
                .addr = 0,
                .payload = pending_comp->payload_comp,
            });
        }

        dut.issue_ready = 1;
        dut.commit_ready = 1;

        tb.tick([&](Vfifo_rob& d) {
            if (pending_alloc && d.alloc_valid && d.alloc_ready) {
                tb.log_debug(
                    "Stream alloc: wen={} id=0x{:x} addr=0x{:x} payload=0x{:x}",
                    pending_alloc->wen, pending_alloc->id, pending_alloc->addr,
                    pending_alloc->payload);
                request_queue.push_back(RobTransaction{.pkt = *pending_alloc, .payload_comp = 0});
                pending_alloc.reset();
                stream_allocated++;
            }

            if (pending_comp && d.comp_valid && d.comp_ready) {
                tb.log_debug(
                    "Stream comp: wen={} id={} payload=0x{:x}",
                    pending_comp->pkt.wen, pending_comp->pkt.id, pending_comp->payload_comp);
                pending_comp.reset();
            }

            if (d.issue_valid && d.issue_ready) {
                Packet issued = read_packet(d.issue_data);
                uint64_t comp_payload = issued.wen ? issued.payload : tb.rand_u64();

                tb.log_debug(
                    "Stream issue: wen={} id={} addr=0x{:x} payload=0x{:x} comp=0x{:x}",
                    issued.wen, issued.id, issued.addr, issued.payload, comp_payload);

                assert(!request_queue.empty());
                RobTransaction req = request_queue.front();
                assert(issued.wen == req.pkt.wen);
                assert(issued.addr == req.pkt.addr);
                assert(issued.payload == req.pkt.payload);
                req.payload_comp = comp_payload;
                commit_queue.push_back(req);
                request_queue.pop_front();

                in_flight_pool.push_back(RobTransaction{
                    .pkt = issued,
                    .payload_comp = comp_payload,
                });
            }

            if (d.commit_valid && d.commit_ready) {
                assert(!commit_queue.empty());
                RobTransaction exp = commit_queue.front();
                Packet committed = read_packet(d.commit_data);

                tb.log_debug(
                    "Stream commit: wen={} id=0x{:x} addr=0x{:x} payload=0x{:x}",
                    committed.wen, committed.id, committed.addr, committed.payload);

                assert(committed.wen == exp.pkt.wen);
                assert(committed.id == exp.pkt.id);
                assert(committed.addr == exp.pkt.addr);
                assert(committed.payload == exp.payload_comp);
                commit_queue.pop_front();
                stream_committed++;
            }
        });
    }
    if (tb.should_stop()) {
        tb.print_summary();
        return EXIT_FAILURE;
    }

    assert(dut.fifo_rob_empty);

    tb.reset();
    tb.tick();

    tb.print_summary();
    return EXIT_SUCCESS;
}
