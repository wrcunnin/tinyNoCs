#pragma once

#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <iostream>
#include <random>
#include <string_view>
#include <utility>

#include "verilated.h"
#include "verilated_fst_c.h"

#include "tinynocs_dv/cli.hpp"

namespace tinynocs::dv {

namespace detail {
// Async-signal-safe flag set on SIGINT so the main simulation loop can stop and
// flush traces cleanly without touching Verilator/FST state from signal context.
inline volatile std::sig_atomic_t g_sigint_requested = 0;

inline void sigint_handler(int /*signum*/) {
    g_sigint_requested = 1;
}

// Best-effort abort flush hook (used only on fatal SIGABRT, e.g., failed assert()).
// Caveat: closing FST from a signal handler is not strictly async-signal-safe,
// especially under Verilator --threads > 1, so this is reserved strictly for fatal aborts.
inline std::function<void()> g_abort_cleanup = nullptr;

inline void sigabrt_handler(int /*signum*/) {
    if (g_abort_cleanup) {
        g_abort_cleanup();
    }
    std::_Exit(1);
}
} // namespace detail

template <typename Dut>
class SimHarness {
public:
    explicit SimHarness(BaseConfig default_cfg = {})
        : config_(std::move(default_cfg)), cli_(config_) {}

    SimHarness(const SimHarness&) = delete;
    SimHarness& operator=(const SimHarness&) = delete;
    SimHarness(SimHarness&&) = delete;
    SimHarness& operator=(SimHarness&&) = delete;

    virtual ~SimHarness() {
        finalize();
    }

    bool init(int argc, char** argv) {
        if (!cli_.parse(argc, argv)) {
            return false;
        }
        if (config_.trace_depth <= 0) {
            std::cerr << "Error: --trace-depth must be > 0" << std::endl;
            return false;
        }

        rng_.seed(config_.seed);
        print_config();

        if (config_.trace_en) {
            Verilated::traceEverOn(true);
            dut_.trace(&trace_, config_.trace_depth);
            trace_.open(config_.trace_path.c_str());
            if (!trace_.isOpen()) {
                std::cerr << "Error: Failed to open FST trace file '" << config_.trace_path << "'"
                          << std::endl;
                return false;
            }
        }

        detail::g_sigint_requested = 0;
        detail::g_abort_cleanup = [this]() { finalize(); };
        std::signal(SIGINT, detail::sigint_handler);
        std::signal(SIGABRT, detail::sigabrt_handler);

        std::cout << "------------------" << std::endl;
        std::cout << " Simulation Begin" << std::endl;
        std::cout << "------------------" << std::endl;

        start_time_ = std::chrono::high_resolution_clock::now();
        return true;
    }

    bool help_requested() const { return cli_.help_requested(); }

    Dut& dut() { return dut_; }
    const Dut& dut() const { return dut_; }

    BaseConfig& config() { return config_; }
    const BaseConfig& config() const { return config_; }

    CliParser& cli() { return cli_; }

    std::mt19937_64& rng() { return rng_; }
    uint64_t rand_u64() { return rng_(); }
    uint32_t rand_u32() { return static_cast<uint32_t>(rng_()); }
    std::size_t rand_index(std::size_t bound) {
        assert(bound > 0);
        return static_cast<std::size_t>(rng_() % bound);
    }

    uint64_t cycles() const { return cycles_; }
    uint64_t sim_time() const { return sim_time_; }
    bool debug() const { return config_.debug; }

    bool hit_cycle_limit() const { return cycles_ >= config_.cycle_limit; }
    bool interrupted() const { return detail::g_sigint_requested != 0; }
    bool should_stop() const { return hit_cycle_limit() || interrupted(); }

    void set_post_tick(std::function<void(Dut&)> fn) {
        post_tick_fn_ = std::move(fn);
    }

    virtual void log_debug_msg(std::string_view msg) const {
        std::cout << "[DEBUG] [Cycle " << cycles_ << "] " << msg << '\n';
    }

    template <typename... Args>
    void log_debug(std::format_string<Args...> fmt, Args&&... args) const {
        if (config_.debug) {
            log_debug_msg(std::format(fmt, std::forward<Args>(args)...));
        }
    }

    virtual void print_config() const {
        std::cout << "Configuration: " << std::endl;
        std::cout << "\tTrace: " << (config_.trace_en ? "Enabled" : "Disabled") << std::endl;
        if (config_.trace_en) {
            std::cout << "\tTrace File: " << config_.trace_path << std::endl;
            std::cout << "\tTrace Depth: " << config_.trace_depth << std::endl;
        }
        std::cout << "\tCycle Limit: " << config_.cycle_limit << std::endl;
        std::cout << "\tSeed: " << config_.seed << std::endl;
    }

    virtual void clear_inputs() {
        if (post_tick_fn_) {
            post_tick_fn_(dut_);
        }
    }

    virtual void step_low() {
        dut_.clk = 0;
        dut_.eval();
        if (trace_.isOpen()) {
            trace_.dump(sim_time_);
        }
        sim_time_++;
    }

    virtual void step_high() {
        dut_.clk = 1;
        dut_.eval();
        if (trace_.isOpen()) {
            trace_.dump(sim_time_);
        }
        sim_time_++;
        cycles_++;
        clear_inputs();
    }

    virtual void tick() {
        step_low();
        step_high();
    }

    // Evaluates the low clock phase, runs `before_posedge(dut)` while combinational
    // outputs have settled and before flip-flops advance, then runs the rising edge.
    template <typename Fn>
    void tick(Fn&& before_posedge) {
        step_low();
        before_posedge(dut_);
        step_high();
    }

    virtual void reset(int hold_cycles = 4, int settle_cycles = 4) {
        dut_.clk = 0;
        set_reset_pin(false);
        clear_inputs();

        tick();
        set_reset_pin(true);
        for (int i = 0; i < hold_cycles; ++i) {
            tick();
        }
        set_reset_pin(false);
        for (int i = 0; i < settle_cycles; ++i) {
            tick();
        }
    }

    virtual void print_summary() const {
        auto end_time = std::chrono::high_resolution_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time_);
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(end_time - start_time_);

        double rate = (us.count() > 0)
                          ? (static_cast<double>(cycles_) / (static_cast<double>(us.count()) / 1e6))
                          : 0.0;

        std::cout << "Simulated " << cycles_ << " cycles in " << ms.count() << "ms";
        if (us.count() > 0) {
            std::cout << ", rate of " << rate << " cycles per second.";
        }
        std::cout << std::endl;

        if (interrupted()) {
            std::cout << "WARNING: Simulation interrupted by SIGINT." << std::endl;
        }
        if (hit_cycle_limit()) {
            std::cout << "WARNING: Hit max cycle limit! Consider increasing cycle limit."
                      << std::endl;
        }
    }

    void finalize() {
        if (finalized_) {
            return;
        }
        finalized_ = true;
        detail::g_abort_cleanup = nullptr;
        if (trace_.isOpen()) {
            trace_.close();
        }
        dut_.final();
    }

protected:
    void set_reset_pin(bool asserted) {
        if constexpr (requires { dut_.arst; }) {
            dut_.arst = asserted ? 1 : 0;
        } else if constexpr (requires { dut_.rst; }) {
            dut_.rst = asserted ? 1 : 0;
        } else if constexpr (requires { dut_.nrst; }) {
            dut_.nrst = asserted ? 0 : 1;
        } else {
            (void)asserted;
            std::cerr << "Error: DUT has neither 'arst', 'rst', or 'nrst' port; "
                         "override reset() in a SimHarness subclass."
                      << std::endl;
            std::abort();
        }
    }

    BaseConfig config_;
    CliParser cli_;
    Dut dut_{};
    VerilatedFstC trace_{};
    std::mt19937_64 rng_{0};
    vluint64_t sim_time_ = 0;
    vluint64_t cycles_ = 0;
    std::chrono::high_resolution_clock::time_point start_time_{};
    std::function<void(Dut&)> post_tick_fn_ = nullptr;
    bool finalized_ = false;
};

} // namespace tinynocs::dv
