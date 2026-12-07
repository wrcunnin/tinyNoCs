#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "tinynocs_dv/packet.hpp"
#include "tinynocs_dv/sim_harness.hpp"

namespace tinynocs::dv {

struct NetworkTBSpec {
    std::string style = "Network";
    std::size_t num_endpoints = 16;
    uint32_t total_requests = 10000;
    uint64_t default_cycle_limit = 1000000;
    std::vector<uint32_t> perfect_mapping{};
};

struct PendingRequest {
    uint32_t start_addr = 0;
    Packet pkt{};
    uint64_t payload_comp = 0;
    uint64_t send_cycle = 0;
};

template <typename Dut>
class NetworkTB : public SimHarness<Dut> {
public:
    using Base = SimHarness<Dut>;

    explicit NetworkTB(NetworkTBSpec spec = {})
        : Base(make_default_config(spec)),
          spec_(std::move(spec)),
          total_requests_(spec_.total_requests),
          request_buffer_queue_(spec_.num_endpoints),
          expected_request_queue_(spec_.num_endpoints),
          requests_sent_(spec_.num_endpoints, 0),
          requests_completed_(spec_.num_endpoints, 0) {
        init_address_map();

        this->cli_.add_flag(
            "split-endpoints", 's', "Split endpoints into requester/responder halves",
            split_endpoints_);
        this->cli_.add_flag(
            "perfect-mapping", 'p',
            "Split endpoints into requester/responder & assign a 1-to-1 perfect mapping",
            [this]() {
                perfect_mapping_ = true;
                split_endpoints_ = true;
            });
        this->cli_.add_uint32(
            "requests", 'r', "<n>", "Number of requests to send per requester endpoint",
            total_requests_);
    }

    ~NetworkTB() override = default;

    void print_config() const override {
        Base::print_config();
        std::cout << "\tNetwork Style: " << spec_.style << std::endl;
        std::cout << "\tEndpoints: " << spec_.num_endpoints << std::endl;
        std::cout << "\tRequests Per Endpoint: " << total_requests_ << std::endl;
        std::cout << "\tSplit Endpoints: " << (split_endpoints_ ? "Enabled" : "Disabled")
                  << std::endl;
        std::cout << "\tPerfect Mapping: " << (perfect_mapping_ ? "Enabled" : "Disabled")
                  << std::endl;
    }

    void clear_inputs() override {
        auto& d = this->dut_;
        for (std::size_t i = 0; i < spec_.num_endpoints; ++i) {
            set_bit(d.req_push_valid, i, false);
            clear_packet(d.req_push_data, i);
            set_bit(d.req_pop_ready, i, false);

            set_bit(d.rsp_pop_ready, i, false);
            set_bit(d.rsp_push_valid, i, false);
            clear_packet(d.rsp_push_data, i);
        }
        Base::clear_inputs();
    }

    virtual int run() {
        if (split_endpoints_ && (spec_.num_endpoints < 2 || (spec_.num_endpoints % 2 != 0))) {
            std::cerr << "Error: --split-endpoints requires an even num_endpoints >= 2 (got "
                      << spec_.num_endpoints << ")" << std::endl;
            return EXIT_FAILURE;
        }

        this->reset();
        this->tick();

        const uint64_t start_cycle = this->cycles();
        const int endpoints_to_check =
            split_endpoints_ ? static_cast<int>(spec_.num_endpoints / 2)
                             : static_cast<int>(spec_.num_endpoints);

        bool done = is_done(endpoints_to_check);
        while (!done && !this->should_stop()) {
            for (std::size_t i = 0; i < spec_.num_endpoints; ++i) {
                int ep = static_cast<int>(i);
                if (!split_endpoints_ || i < (spec_.num_endpoints / 2)) {
                    req_send(ep);
                }
                if (!split_endpoints_ || i >= (spec_.num_endpoints / 2)) {
                    rsp_send(ep);
                }
                req_comp(ep);
            }

            this->tick();
            done = is_done(endpoints_to_check);
        }

        this->print_summary();
        if (done) {
            for (std::size_t i = 0; i < spec_.num_endpoints; ++i) {
                assert(request_buffer_queue_[i].empty());
                assert(expected_request_queue_[i].empty());
            }
            print_network_stats(start_cycle, endpoints_to_check);
        }

        return done ? EXIT_SUCCESS : EXIT_FAILURE;
    }

protected:
    virtual int pick_dest_endpoint(int src_ep) {
        const std::size_t n = spec_.num_endpoints;
        if (perfect_mapping_) {
            return static_cast<int>(perfect_mapping_table_[static_cast<std::size_t>(src_ep)]);
        }
        if (split_endpoints_) {
            return static_cast<int>(this->rand_index(n / 2) + (n / 2));
        }
        int dest = static_cast<int>(this->rand_index(n));
        if (n > 1 && dest == src_ep) {
            dest = (dest == static_cast<int>(n) - 1) ? 0 : (dest + 1);
        }
        return dest;
    }

    virtual void req_send(int ep) {
        auto& d = this->dut_;
        const auto idx = static_cast<std::size_t>(ep);
        if (!get_bit(d.req_push_ready, idx) || requests_sent_[idx] >= total_requests_) {
            return;
        }

        const uint32_t addr_offset = this->rand_u32() % endpoint_gran_;
        const bool wen = (this->rand_u32() & 1U) != 0U;
        const int dest_ep = pick_dest_endpoint(ep);
        const auto dest_idx = static_cast<std::size_t>(dest_ep);

        const uint32_t addr = endpoint_start_addrs_[dest_idx] + addr_offset;
        const uint64_t payload = this->rand_u64();
        const uint64_t payload_comp = wen ? payload : this->rand_u64();

        const Packet pkt{
            .wen = wen,
            .id = 0,
            .addr = addr,
            .payload = payload,
        };

        this->log_debug(
            "Creating Request to FIFO Router in Endpoint {}\n"
            "       req_push_valid        : true\n"
            "       req_push_data.wen     : {}\n"
            "       req_push_data.addr    : 0x{:x}\n"
            "       req_push_data.payload : 0x{:x}",
            ep, pkt.wen, pkt.addr, pkt.payload);

        set_bit(d.req_push_valid, idx, true);
        write_packet(d.req_push_data, pkt, idx);

        const PendingRequest pending{
            .start_addr = endpoint_start_addrs_[idx],
            .pkt = pkt,
            .payload_comp = payload_comp,
            .send_cycle = this->cycles(),
        };

        request_buffer_queue_[idx].push_back(pending);
        expected_request_queue_[dest_idx].push_back(pending);
        requests_sent_[idx]++;
    }

    virtual void rsp_send(int ep) {
        auto& d = this->dut_;
        const auto idx = static_cast<std::size_t>(ep);
        if (!get_bit(d.rsp_pop_valid, idx) || !get_bit(d.rsp_push_ready, idx)) {
            return;
        }

        const Packet req = read_packet(d.rsp_pop_data, idx);

        this->log_debug(
            "Responding to Request in Endpoint {}\n"
            "       wen          : {}\n"
            "       addr         : 0x{:x}\n"
            "       payload      : 0x{:x}",
            ep, req.wen, req.addr, req.payload);

        assert((req.addr & endpoint_mask_) == endpoint_start_addrs_[idx]);

        auto& expected = expected_request_queue_[idx];
        auto it = std::find_if(expected.begin(), expected.end(), [&](const PendingRequest& p) {
            return p.pkt.wen == req.wen && p.pkt.addr == req.addr && p.pkt.payload == req.payload;
        });
        assert(it != expected.end());

        const PendingRequest matched = *it;
        expected.erase(it);

        set_bit(d.rsp_pop_ready, idx, true);
        set_bit(d.rsp_push_valid, idx, true);
        write_packet(d.rsp_push_data, Packet{
            .wen = req.wen,
            .id = req.id,
            .addr = 0,
            .payload = matched.payload_comp,
        }, idx);

        this->log_debug(
            "       start_addr   : 0x{:x}\n"
            "       payload_comp : 0x{:x}",
            matched.start_addr, matched.payload_comp);
    }

    virtual void req_comp(int ep) {
        auto& d = this->dut_;
        const auto idx = static_cast<std::size_t>(ep);
        if (!get_bit(d.req_pop_valid, idx)) {
            return;
        }

        const Packet comp = read_packet(d.req_pop_data, idx);
        assert(!request_buffer_queue_[idx].empty());
        const PendingRequest expected = request_buffer_queue_[idx].front();
        request_buffer_queue_[idx].pop_front();

        this->log_debug(
            "Committing Request from FIFO Router in Endpoint {}\n"
            "       req_wen_comp     : {}\n"
            "       expected wen     : {}\n"
            "       req_addr_comp    : 0x{:x}\n"
            "       expected addr    : 0x{:x}\n"
            "       req_payload_comp : 0x{:x}\n"
            "       expected payload : 0x{:x}",
            ep, comp.wen, expected.pkt.wen, comp.addr, expected.pkt.addr, comp.payload,
            expected.payload_comp);

        assert(expected.pkt.wen == comp.wen);
        assert(expected.pkt.addr == comp.addr);
        assert(expected.payload_comp == comp.payload);

        const uint64_t rtt = this->cycles() - expected.send_cycle;
        total_rtt_cycles_ += rtt;
        min_rtt_cycles_ = std::min(min_rtt_cycles_, rtt);
        max_rtt_cycles_ = std::max(max_rtt_cycles_, rtt);
        total_completed_packets_++;

        set_bit(d.req_pop_ready, idx, true);
        requests_completed_[idx]++;
    }

    virtual bool is_done(int endpoints_to_check) const {
        for (int i = 0; i < endpoints_to_check; ++i) {
            if (requests_completed_[static_cast<std::size_t>(i)] < total_requests_) {
                return false;
            }
        }
        return true;
    }

    virtual void print_network_stats(uint64_t start_cycle, int endpoints_to_check) const {
        const uint64_t total_cycles = this->cycles() - start_cycle;
        const uint64_t total_reqs =
            static_cast<uint64_t>(total_requests_) * static_cast<uint64_t>(endpoints_to_check);
        const double rcr = (total_cycles > 0)
                               ? (static_cast<double>(total_reqs) / static_cast<double>(total_cycles))
                               : 0.0;
        const double avg_rtt =
            (total_completed_packets_ > 0)
                ? (static_cast<double>(total_rtt_cycles_) /
                   static_cast<double>(total_completed_packets_))
                : 0.0;

        std::cout << "\n[INFO] tinyNoC TB Statistics" << std::endl;
        std::cout << "       Network Style: " << spec_.style << std::endl;
        std::cout << "       Number of Endpoints: " << spec_.num_endpoints << std::endl;
        std::cout << "       Requester/Responder Endpoints: " << endpoints_to_check << std::endl;
        std::cout << "       Total requests (for all endpoints): " << total_reqs << std::endl;
        std::cout << "       Cycles to complete requests: " << total_cycles << std::endl;
        std::cout << "       Request Completion Rate: " << rcr << " requests per cycle"
                  << std::endl;
        if (endpoints_to_check > 0) {
            std::cout << "       Request Completion Rate Per Endpoint: "
                      << (rcr / static_cast<double>(endpoints_to_check)) << " requests per cycle"
                      << std::endl;
        }
        if (rcr > 0.0) {
            std::cout << "       Cycles per Request: " << (1.0 / rcr) << std::endl;
        }
        std::cout << "       Average Packet RTT: " << avg_rtt << " cycles" << std::endl;
        if (total_completed_packets_ > 0) {
            std::cout << "       Min/Max Packet RTT: " << min_rtt_cycles_ << " / "
                      << max_rtt_cycles_ << " cycles" << std::endl;
        }
        std::cout << std::endl;
    }

    static BaseConfig make_default_config(const NetworkTBSpec& spec) {
        BaseConfig cfg;
        cfg.cycle_limit = spec.default_cycle_limit;
        return cfg;
    }

    void init_address_map() {
        const std::size_t n = spec_.num_endpoints;
        assert(n > 0);
        const unsigned ep_bits = (n > 1) ? std::bit_width(n - 1) : 0U;
        endpoint_gran_ = (ep_bits == 0U) ? 0xFFFFFFFFU : (1U << (32U - ep_bits));
        endpoint_mask_ = (ep_bits == 0U) ? 0U : (~0U << (32U - ep_bits));

        endpoint_start_addrs_.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            endpoint_start_addrs_[i] = static_cast<uint32_t>(i) * endpoint_gran_;
        }

        if (!spec_.perfect_mapping.empty()) {
            assert(spec_.perfect_mapping.size() == n);
            for (uint32_t dest : spec_.perfect_mapping) {
                assert(dest < n);
            }
            perfect_mapping_table_ = spec_.perfect_mapping;
        } else {
            perfect_mapping_table_.resize(n);
            for (std::size_t i = 0; i < n; ++i) {
                perfect_mapping_table_[i] = static_cast<uint32_t>((i + (n / 2)) % n);
            }
        }
    }

    NetworkTBSpec spec_;
    uint32_t total_requests_ = 10000;
    bool split_endpoints_ = false;
    bool perfect_mapping_ = false;

    uint32_t endpoint_gran_ = 0;
    uint32_t endpoint_mask_ = 0;
    std::vector<uint32_t> endpoint_start_addrs_;
    std::vector<uint32_t> perfect_mapping_table_;

    std::vector<std::deque<PendingRequest>> request_buffer_queue_;
    std::vector<std::deque<PendingRequest>> expected_request_queue_;
    std::vector<uint32_t> requests_sent_;
    std::vector<uint32_t> requests_completed_;

    uint64_t total_rtt_cycles_ = 0;
    uint64_t min_rtt_cycles_ = std::numeric_limits<uint64_t>::max();
    uint64_t max_rtt_cycles_ = 0;
    uint64_t total_completed_packets_ = 0;
};

template <typename Dut>
inline int run_network_tb(int argc, char** argv, NetworkTBSpec spec) {
    NetworkTB<Dut> tb(std::move(spec));
    if (!tb.init(argc, argv)) {
        return tb.help_requested() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    return tb.run();
}

} // namespace tinynocs::dv
