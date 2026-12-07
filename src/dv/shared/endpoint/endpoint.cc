#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <optional>

#include "tinynocs_dv/packet.hpp"
#include "tinynocs_dv/sim_harness.hpp"
#include "Vendpoint.h"

using tinynocs::dv::NetPacket;
using tinynocs::dv::Packet;
using tinynocs::dv::SimHarness;
using tinynocs::dv::clear_net_packet;
using tinynocs::dv::clear_packet;
using tinynocs::dv::read_net_packet;
using tinynocs::dv::read_packet;
using tinynocs::dv::write_net_packet;
using tinynocs::dv::write_packet;

namespace {

constexpr uint8_t kEndpointX = 3;
constexpr uint8_t kEndpointY = 0;

struct ReqTx {
    Packet pkt{};
    uint8_t dst_x = 0;
    uint64_t payload_comp = 0;
};

struct RspTx {
    Packet pkt{};
    uint8_t orig_src_x = 0;
    uint8_t orig_src_y = 0;
    uint64_t payload_comp = 0;
};

struct RspCompItem {
    bool wen = false;
    uint32_t rob_id = 0;
    uint64_t payload_comp = 0;
};

struct PendingNetPush {
    bool is_response = false;
    NetPacket npkt{};
    RspTx rsp_tx{};
};

} // namespace

int main(int argc, char** argv) {
    SimHarness<Vendpoint> tb;
    uint32_t num_requests = 200;
    uint32_t num_responses = 200;
    tb.cli().add_uint32("requests", 'r', "<n>", "Number of requester transactions", num_requests);
    tb.cli().add_uint32("responses", 'R', "<n>", "Number of responder transactions", num_responses);

    if (!tb.init(argc, argv)) {
        return tb.help_requested() ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    auto& dut = tb.dut();
    dut.strap_endpoint_id_x = kEndpointX;
    dut.strap_endpoint_id_y = kEndpointY;

    tb.set_post_tick([](Vendpoint& d) {
        d.req_push_valid = 0;
        clear_packet(d.req_push_data);
        d.req_pop_ready = 0;

        d.rsp_push_valid = 0;
        clear_packet(d.rsp_push_data);
        d.rsp_pop_ready = 0;

        d.net_pop_ready = 0;
        d.net_push_valid = 0;
        clear_net_packet(d.net_push_data);
    });

    tb.reset();
    tb.tick();

    assert(dut.req_empty);
    assert(dut.rsp_empty);

    // Requester path scoreboards
    std::deque<ReqTx> expected_req_net;
    std::deque<ReqTx> expected_req_commit;
    std::deque<NetPacket> net_in_responses;

    // Responder path scoreboards
    std::deque<RspTx> expected_rsp_issue;
    std::deque<RspTx> expected_rsp_net;
    std::deque<RspCompItem> rsp_comp_pool;

    // Hold driven push transactions stable across backpressure cycles (valid/data stability)
    std::optional<ReqTx> pending_req_push;
    std::optional<PendingNetPush> pending_net_push;
    std::optional<RspCompItem> pending_rsp_comp;

    uint32_t reqs_sent = 0;
    uint32_t reqs_completed = 0;
    uint32_t rsps_injected = 0;
    uint32_t rsps_completed = 0;

    while ((reqs_completed < num_requests || rsps_completed < num_responses) &&
           !tb.should_stop()) {
        // 1. Drive local requester push (held stable until accepted)
        if (!pending_req_push && reqs_sent < num_requests) {
            uint32_t r1 = tb.rand_u32();
            uint32_t r2 = tb.rand_u32();
            uint8_t dst_ep = static_cast<uint8_t>(r1 & 0xFU);
            bool wen = ((r1 >> 4U) & 1U) != 0U;
            uint32_t addr = (static_cast<uint32_t>(dst_ep) << 28U) | (r2 & 0x0FFFFFFFU);
            uint64_t payload = tb.rand_u64();
            pending_req_push = ReqTx{
                .pkt = Packet{.wen = wen, .id = 0, .addr = addr, .payload = payload},
                .dst_x = dst_ep,
                .payload_comp = wen ? payload : tb.rand_u64(),
            };
        }
        if (pending_req_push) {
            dut.req_push_valid = 1;
            write_packet(dut.req_push_data, pending_req_push->pkt);
        }

        // 2. Drive incoming network push (held stable until accepted)
        if (!pending_net_push) {
            if (!net_in_responses.empty() &&
                ((rsps_injected >= num_responses) || (tb.rand_index(2) == 0))) {
                // Pick randomly to exercise out-of-order TX ROB completion
                std::size_t idx = tb.rand_index(net_in_responses.size());
                NetPacket npkt = net_in_responses[idx];
                net_in_responses.erase(net_in_responses.begin() + static_cast<std::ptrdiff_t>(idx));
                pending_net_push = PendingNetPush{.is_response = true, .npkt = npkt, .rsp_tx = {}};
            } else if (rsps_injected < num_responses) {
                uint32_t r1 = tb.rand_u32();
                uint32_t r2 = tb.rand_u32();
                bool wen = (r1 & 1U) != 0U;
                uint8_t src_x = static_cast<uint8_t>((r1 >> 1U) & 0xFU);
                uint8_t src_y = static_cast<uint8_t>((r1 >> 5U) & 0xFU);
                uint32_t addr = (static_cast<uint32_t>(kEndpointX) << 28U) | (r2 & 0x0FFFFFFFU);
                uint64_t payload = tb.rand_u64();
                RspTx rsp_tx{
                    .pkt = Packet{.wen = wen, .id = r1 >> 16U, .addr = addr, .payload = payload},
                    .orig_src_x = src_x,
                    .orig_src_y = src_y,
                    .payload_comp = wen ? payload : tb.rand_u64(),
                };
                pending_net_push = PendingNetPush{
                    .is_response = false,
                    .npkt = NetPacket{
                        .request = true,
                        .src_x = src_x,
                        .src_y = src_y,
                        .dst_x = kEndpointX,
                        .dst_y = kEndpointY,
                        .packet = rsp_tx.pkt,
                    },
                    .rsp_tx = rsp_tx,
                };
            }
        }
        if (pending_net_push) {
            dut.net_push_valid = 1;
            write_net_packet(dut.net_push_data, pending_net_push->npkt);
        }

        // 3. Drive local responder completion push (out-of-order, held stable until accepted)
        if (!pending_rsp_comp && !rsp_comp_pool.empty()) {
            std::size_t idx = tb.rand_index(rsp_comp_pool.size());
            pending_rsp_comp = rsp_comp_pool[idx];
            rsp_comp_pool.erase(rsp_comp_pool.begin() + static_cast<std::ptrdiff_t>(idx));
        }
        if (pending_rsp_comp) {
            dut.rsp_push_valid = 1;
            write_packet(dut.rsp_push_data, Packet{
                .wen = pending_rsp_comp->wen,
                .id = pending_rsp_comp->rob_id,
                .addr = 0,
                .payload = pending_rsp_comp->payload_comp,
            });
        }

        // 4. Drive pop-ready signals (with occasional backpressure)
        dut.req_pop_ready = (tb.rand_index(4) != 0) ? 1 : 0;
        dut.rsp_pop_ready = (tb.rand_index(4) != 0) ? 1 : 0;
        dut.net_pop_ready = (tb.rand_index(4) != 0) ? 1 : 0;

        // Sample all combinational handshakes before the rising clock edge
        tb.tick([&](Vendpoint& d) {
            if (pending_req_push && d.req_push_valid && d.req_push_ready) {
                tb.log_debug(
                    "REQ push accepted: wen={} dst_x={} addr=0x{:x} payload=0x{:x}",
                    pending_req_push->pkt.wen, pending_req_push->dst_x,
                    pending_req_push->pkt.addr, pending_req_push->pkt.payload);
                expected_req_net.push_back(*pending_req_push);
                expected_req_commit.push_back(*pending_req_push);
                pending_req_push.reset();
                reqs_sent++;
            }

            if (pending_net_push && d.net_push_valid && d.net_push_ready) {
                if (pending_net_push->is_response) {
                    const auto& npkt = pending_net_push->npkt;
                    tb.log_debug(
                        "NET push response: id={} payload=0x{:x}",
                        npkt.packet.id, npkt.packet.payload);
                } else {
                    const auto& tx = pending_net_push->rsp_tx;
                    tb.log_debug(
                        "NET push request: src=({},{}) wen={} id=0x{:x} addr=0x{:x} payload=0x{:x}",
                        tx.orig_src_x, tx.orig_src_y, tx.pkt.wen, tx.pkt.id, tx.pkt.addr,
                        tx.pkt.payload);
                    expected_rsp_issue.push_back(tx);
                    expected_rsp_net.push_back(tx);
                    rsps_injected++;
                }
                pending_net_push.reset();
            }

            if (pending_rsp_comp && d.rsp_push_valid && d.rsp_push_ready) {
                tb.log_debug(
                    "RSP push completion: rob_id={} payload=0x{:x}",
                    pending_rsp_comp->rob_id, pending_rsp_comp->payload_comp);
                pending_rsp_comp.reset();
            }

            if (d.net_pop_valid && d.net_pop_ready) {
                NetPacket popped = read_net_packet(d.net_pop_data);
                assert(popped.src_x == kEndpointX);
                assert(popped.src_y == kEndpointY);

                if (popped.request) {
                    assert(!expected_req_net.empty());
                    ReqTx exp = expected_req_net.front();
                    expected_req_net.pop_front();

                    tb.log_debug(
                        "NET pop request: dst=({},{}) id={} wen={} addr=0x{:x} payload=0x{:x}",
                        popped.dst_x, popped.dst_y, popped.packet.id, popped.packet.wen,
                        popped.packet.addr, popped.packet.payload);

                    assert(popped.dst_x == exp.dst_x);
                    assert(popped.dst_y == 0);
                    assert(popped.packet.wen == exp.pkt.wen);
                    assert(popped.packet.addr == exp.pkt.addr);
                    assert(popped.packet.payload == exp.pkt.payload);

                    net_in_responses.push_back(NetPacket{
                        .request = false,
                        .src_x = popped.dst_x,
                        .src_y = popped.dst_y,
                        .dst_x = kEndpointX,
                        .dst_y = kEndpointY,
                        .packet = Packet{
                            .wen = popped.packet.wen,
                            .id = popped.packet.id,
                            .addr = popped.packet.addr,
                            .payload = exp.payload_comp,
                        },
                    });
                } else {
                    assert(!expected_rsp_net.empty());
                    RspTx exp = expected_rsp_net.front();
                    expected_rsp_net.pop_front();

                    tb.log_debug(
                        "NET pop response: dst=({},{}) id=0x{:x} wen={} addr=0x{:x} payload=0x{:x}",
                        popped.dst_x, popped.dst_y, popped.packet.id, popped.packet.wen,
                        popped.packet.addr, popped.packet.payload);

                    assert(popped.dst_x == exp.orig_src_x);
                    assert(popped.dst_y == exp.orig_src_y);
                    assert(popped.packet.wen == exp.pkt.wen);
                    assert(popped.packet.id == exp.pkt.id);
                    assert(popped.packet.addr == exp.pkt.addr);
                    assert(popped.packet.payload == exp.payload_comp);
                    rsps_completed++;
                }
            }

            if (d.rsp_pop_valid && d.rsp_pop_ready) {
                Packet issued = read_packet(d.rsp_pop_data);
                assert(!expected_rsp_issue.empty());
                RspTx exp = expected_rsp_issue.front();
                expected_rsp_issue.pop_front();

                tb.log_debug(
                    "RSP pop issue: rob_id={} wen={} addr=0x{:x} payload=0x{:x}",
                    issued.id, issued.wen, issued.addr, issued.payload);

                assert(issued.wen == exp.pkt.wen);
                assert(issued.addr == exp.pkt.addr);
                assert(issued.payload == exp.pkt.payload);

                rsp_comp_pool.push_back(RspCompItem{
                    .wen = issued.wen,
                    .rob_id = issued.id,
                    .payload_comp = exp.payload_comp,
                });
            }

            if (d.req_pop_valid && d.req_pop_ready) {
                Packet committed = read_packet(d.req_pop_data);
                assert(!expected_req_commit.empty());
                ReqTx exp = expected_req_commit.front();
                expected_req_commit.pop_front();

                tb.log_debug(
                    "REQ pop commit: wen={} addr=0x{:x} payload=0x{:x}",
                    committed.wen, committed.addr, committed.payload);

                assert(committed.wen == exp.pkt.wen);
                assert(committed.addr == exp.pkt.addr);
                assert(committed.payload == exp.payload_comp);
                reqs_completed++;
            }
        });
    }

    tb.print_summary();
    const bool done = (reqs_completed == num_requests && rsps_completed == num_responses);
    if (!done) {
        return EXIT_FAILURE;
    }

    assert(!pending_req_push.has_value());
    assert(!pending_net_push.has_value());
    assert(!pending_rsp_comp.has_value());
    assert(expected_req_net.empty());
    assert(expected_req_commit.empty());
    assert(expected_rsp_issue.empty());
    assert(expected_rsp_net.empty());
    assert(dut.req_empty);
    assert(dut.rsp_empty);

    return EXIT_SUCCESS;
}
