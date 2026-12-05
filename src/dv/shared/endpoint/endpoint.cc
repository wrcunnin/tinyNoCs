#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <getopt.h>
#include <iostream>
#include <optional>
#include <thread>
#include <unistd.h>

#include "verilated.h"
#include "verilated_fst_c.h"
#include "Vendpoint.h"

#define TRACE_NAME "waveform.fst"
#define DUT_TYPE Vendpoint
#define ENDPOINT_ADDR 0x80001000
#define DEST_ADDR 0xFFC00000
#define REQUEST_LIMIT 100
#define RESPONSE_LIMIT 100

#define GET_PACKET_WEN(packet) (packet[4UL] & 0x1)
#define GET_PACKET_ID(packet) (packet[3UL])
#define GET_PACKET_ADDR(packet) (packet[2UL])
#define GET_PACKET_PAYLOAD(packet) \
    (((uint64_t)((uint64_t)(packet[1UL])) << 32UL) | ((uint64_t)(packet[0UL])))
#define SET_PACKET_WEN(packet, wen) \
    packet[4UL] = (wen & 0x1);
#define SET_PACKET_ID(packet, id) \
    packet[3UL] = id;
#define SET_PACKET_ADDR(packet, addr) \
    packet[2UL] = addr;
#define SET_PACKET_PAYLOAD(packet, payload) \
    packet[1UL] = (((uint64_t) payload) >> 32) & 0xFFFFFFFF; \
    packet[0UL] = (((uint64_t) payload)) & 0xFFFFFFFF;


#define GET_NET_PACKET_REQUEST(packet) \
    ( (packet[5UL] >> 1) & 0x1 )
#define GET_NET_PACKET_START_ADDR(packet) \
    ( (packet[5UL] << 31) | ((packet[4UL] & ~0x1) >> 1) )
#define GET_NET_PACKET_WEN(packet) (packet[4UL] & 0x1)
#define GET_NET_PACKET_ID(packet) (packet[3UL])
#define GET_NET_PACKET_ADDR(packet) (packet[2UL])
#define GET_NET_PACKET_PAYLOAD(packet) \
    (((uint64_t)((uint64_t)(packet[1UL])) << 32UL) | ((uint64_t)(packet[0UL])))

#define SET_NET_PACKET_REQUEST(packet, request) \
    packet[5UL] = ((request & 0x1) << 1) | (packet[5UL] & 0xFFFFFFFD);
#define SET_NET_PACKET_START_ADDR(packet, start_addr) \
    packet[5UL] = (packet[5UL] & 0xFFFFFFFE) | (start_addr >> 31); \
    packet[4UL] = (start_addr << 1) | (packet[4UL] & 0x1);
#define SET_NET_PACKET_WEN(packet, wen) \
    packet[4UL] = (packet[4UL] & ~0x1) | (wen & 0x1);
#define SET_NET_PACKET_ID(packet) \
    packet[3UL] = id;
#define SET_NET_PACKET_ADDR(packet) \
    packet[2UL] = addr;
#define SET_NET_PACKET_PAYLOAD(packet) \
    packet[1UL] = (((uint64_t) payload) >> 32) & 0xFFFFFFFF; \
    packet[0UL] = (((uint64_t) payload)) & 0xFFFFFFFF;

struct TBCfg {
    bool trace_en;
    unsigned long cycle_limit;
    DUT_TYPE *dutp;
    VerilatedFstC *tracep;
};

struct netPacket {
    // net_packet_t fiels
    bool request;
    uint32_t start_addr;

    // packet_t fields
    bool wen;
    uint32_t id;
    uint32_t addr;
    uint64_t payload;
    uint64_t payload_comp;
};

const TBCfg default_config {
    .trace_en = false,
    .cycle_limit = 100000,
    .dutp = NULL,
    .tracep = NULL
};

static TBCfg config;

std::deque<netPacket> requestBufferQueue = {};
std::deque<netPacket> responseBufferQueue = {};
std::deque<netPacket> networkQueue = {};

vluint64_t sim_time = 0;
vluint64_t cycles = 0;

void print_config(TBCfg& config);
void print_help();
auto parse_cli(int argc, char **argv) -> std::optional<TBCfg>;
void signal_handler (int signum);
void tick (DUT_TYPE& dut, VerilatedFstC& trace);
void reset (DUT_TYPE& dut, VerilatedFstC& trace);
void req_reset (DUT_TYPE& dut);
void resp_reset (DUT_TYPE& dut);
void net_reset_tx (DUT_TYPE& dut);
void net_reset_rx (DUT_TYPE& dut);
void req_send (
    DUT_TYPE& dut,
    int& requests_sent,
    bool ren,
    bool wen,
    uint32_t addr,
    uint64_t payload
);

void print_config (TBCfg& config) {
    std::cout << "Configuration: " << std::endl;
    std::cout << "\tTrace: " << ((config.trace_en) ? "Enabled" : "Disabled") << std::endl;
    std::cout << "\tCycle Limit: " << config.cycle_limit << std::endl;
}

void print_help () {
    std::cerr << "Usage: ./Vfifo_rob [flags...]" << std::endl;
    std::cerr << "\t--trace-en: Enable FST wave tracing" << std::endl;
    std::cerr << "\t--cycle-limit n: Set cycle count limit to n" << std::endl;
    std::cerr << "\t--help: Print this" << std::endl;
}

auto parse_cli (int argc, char **argv) -> std::optional<TBCfg> {
    static struct option long_options[] = {
        {"trace-en",        no_argument,        0, 't'},
        {"cycle-limit",     required_argument,  0, 'c'},
        {"help",            no_argument,        0, 'h'},
        {0, 0, 0, 0}
    };

    TBCfg config = default_config;
    int option_index = 0;
    char *endp = NULL;

    for(;;) {
        int c = getopt_long(argc, argv, "t:c:h", long_options, &option_index);
        if(c == -1) {
            break;
        }

        switch(c) {
            case '?':
            case 'h':
                print_help();
                return {};
                break;
            case 't':
                config.trace_en = true;
                break;
            case 'c':
                endp = nullptr;
                errno = 0;
                config.cycle_limit = std::strtoul(optarg, &endp, 0);
                if(errno == ERANGE) {
                    std::cerr << "Error: Input value " << optarg << " for cycle-limit "
                        << " does not fit within an unsigned long" << std::endl;
                    return {};
                } else if(errno == EINVAL) {
                    std::cerr << "Error: Input value " << optarg << " for cycle-limit "
                        << " did not have a valid base" << std::endl;
                    return {};
                }
                break;
        }
    }

    return std::make_optional(std::move(config));
}

void signal_handler (int signum) {
    std::cout << "Got signal " << signum << std::endl;

    config.dutp->final();

    if (config.trace_en)
        config.tracep->close();

    exit(1);
}

void tick (DUT_TYPE& dut, VerilatedFstC& trace) {
    dut.clk = 0;
    dut.eval();
    if (config.trace_en)
        trace.dump(sim_time);
    sim_time++;

    dut.clk = 1;
    dut.eval();
    if (config.trace_en)
        trace.dump(sim_time);
    sim_time++;

    cycles++;

    req_reset(dut);
    resp_reset(dut);
    net_reset_tx(dut);
    net_reset_rx(dut);
}

void reset (DUT_TYPE& dut, VerilatedFstC& trace) {
    // Initialize signals
    dut.clk = 0;
    dut.arst = 0;
    req_reset(dut);
    resp_reset(dut);
    net_reset_tx(dut);
    net_reset_rx(dut);

    tick(dut, trace);
    dut.arst = 1;
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    dut.arst = 0;
    
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
}

void req_reset (DUT_TYPE& dut) {
    // into FIFO buffer
    dut.req_push_valid = 0;
    SET_PACKET_WEN(dut.req_push_data, 0);
    SET_PACKET_ID(dut.req_push_data, 0);
    SET_PACKET_ADDR(dut.req_push_data, 0);
    SET_PACKET_PAYLOAD(dut.req_push_data, 0);

    // for committing requests to FIFO
    dut.req_pop_ready = 0;
}

void resp_reset (DUT_TYPE& dut) {
    // into FIFO buffer
    dut.resp_pop_ready = 0;
    dut.resp_push_valid = 0;
    dut.resp_push_return_addr = 0;
    SET_PACKET_WEN(dut.resp_push_data, 0);
    SET_PACKET_ID(dut.resp_push_data, 0);
    SET_PACKET_ADDR(dut.resp_push_data, 0);
    SET_PACKET_PAYLOAD(dut.resp_push_data, 0);
}

void net_reset_tx (DUT_TYPE& dut) {
    dut.net_pop_ready = 0;
}

void net_reset_rx (DUT_TYPE& dut) {
    dut.net_push_valid = 0;
    SET_PACKET_WEN(dut.net_push_data, 0);
    SET_PACKET_ID(dut.net_push_data, 0);
    SET_PACKET_ADDR(dut.net_push_data, 0);
    SET_PACKET_PAYLOAD(dut.net_push_data, 0);
}

void req_send (
    DUT_TYPE& dut,
    int& requests_sent,
    bool ren,
    bool wen,
    uint32_t addr,
    uint64_t payload
) {
    if (dut.req_push_ready && requests_sent < REQUEST_LIMIT) {
        std::cout << "[INFO] Creating Request to Endpoint" << std::endl;
        std::cout << "       start_addr            : 0x" << std::hex << ENDPOINT_ADDR << std::dec << std::endl;
        std::cout << "       req_push_valid        : " << (ren || wen) << std::endl;
        std::cout << "       req_push_data.wen     : " << wen << std::endl;
        std::cout << "       req_push_data.addr    : 0x" << std::hex << addr << std::dec << std::endl;
        std::cout << "       req_push_data.payload : 0x" << std::hex << payload << std::dec << "\n" << std::endl;

        netPacket packet {
            .request = true,
            .start_addr = ENDPOINT_ADDR,
            .wen = wen,
            .id = 0,
            .addr = addr,
            .payload = payload,
            .payload_comp = 0,
        };

        dut.req_push_valid = ren || wen;
        SET_PACKET_WEN(dut.req_push_data, wen);
        SET_PACKET_ID(dut.req_push_data, 0);
        SET_PACKET_ADDR(dut.req_push_data, addr);
        SET_PACKET_PAYLOAD(dut.req_push_data, payload);

        requestBufferQueue.push_back(packet);
        requests_sent++;
    }
}

void net_tx (
    DUT_TYPE& dut,
    int& responses_completed
) {
    if (dut.net_pop_valid && accept_counter <= 0) {
        dut.net_pop_ready = 1;

        uint32_t r1 = std::rand();
        uint32_t r2 = std::rand();
        netPacket packet {
            .request = (bool) GET_NET_PACKET_REQUEST(dut.net_pop_data),
            .start_addr = GET_NET_PACKET_START_ADDR(dut.net_pop_data),
            .wen = (bool) GET_NET_PACKET_WEN(dut.net_pop_data),
            .id = GET_NET_PACKET_ID(dut.net_pop_data),
            .addr = GET_NET_PACKET_ADDR(dut.net_pop_data),
            .payload = GET_NET_PACKET_PAYLOAD(dut.net_pop_data),
            .payload_comp = (( (uint64_t)(r1) ) << 32) + ((uint64_t)(r2))
        };
        std::cout << "[INFO] Network Accepting Packet" << std::endl;
        std::cout << "       Generating a payload comp for TB..." << std::endl;
        std::cout << "       packet.wen     : " << packet.wen << std::endl;
        std::cout << "       packet.id      : " << packet.id << std::endl;
        std::cout << "       packet.addr    : 0x" << std::hex << packet.addr << std::dec << std::endl;
        std::cout << "       packet.payload : 0x" << std::hex << packet.payload << std::dec << std::endl;
        std::cout << "       return payload : 0x" << std::hex << packet.payload_comp << std::dec << "\n" << std::endl;

        // If this is a resonse packet, we need to mark it as completed
        if (!packet.request) {
            responses_completed++;
        }
    }
}

int main (int argc, char **argv) {
    if (auto result = parse_cli(argc, argv)) {
        config = *result;
    } else {
        return EXIT_FAILURE;
    }

    print_config(config);

    DUT_TYPE dut;
    VerilatedFstC trace;

    config.dutp = &dut;
    config.tracep = &trace;

    if (config.trace_en) {
        Verilated::traceEverOn(true);
        dut.trace(&trace, 5);
        trace.open(TRACE_NAME);
    }

    signal(SIGINT, signal_handler);
    signal(SIGABRT, signal_handler);

    std::cout << "------------------" << std::endl;
    std::cout << " Simulation Begin" << std::endl;
    std::cout << "------------------" << std::endl;

    std::srand(std::time(0));
    auto tstart = std::chrono::high_resolution_clock::now();

    reset(dut, trace);

    tick(dut, trace);

    int requests_sent = 0;
    int requests_completed = 0;
    int responses_sent = 0;
    int responses_completed = 0;

    uint32_t r1;
    uint32_t r2;
    while ((requests_completed < REQUEST_LIMIT || responses_completed < RESPONSE_LIMIT) && cycles < config.cycle_limit) {
        r1 = std::rand();
        r2 = std::rand();
        req_send(
            dut,
            requests_sent,
            r1 % 2,
            (r1 + 1) % 2,
            r1 + r2,
            (( (uint64_t)(r1) ) << 32) + ((uint64_t)(r2))
        );


        tick(dut, trace);
    }

    req_send(dut, 1, 0, DEST_ADDR, 0xFFFFFFFF0F0F0F0F);
    tick(dut, trace);

    req_send(dut, 0, 1, DEST_ADDR + 0xF00, 0xABABABABABABABAB);
    tick(dut, trace);

    // End test bench
    auto tend = std::chrono::high_resolution_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(tend - tstart);
    std::cout   << "Simulated " << cycles 
                << " cycles in " << ms.count() << "ms" 
                << ", rate of " << (float)cycles / ((float)ms.count() / 1000.0) 
                << " cycles per second." << std::endl;

    if (cycles >= config.cycles)
        std::cout << "WARNING: Hit max cycle limit! Consider increasing cycle limit." << std::endl;
    
    if(config.trace_en)
        trace.close();

    dut.final();

    return EXIT_SUCCESS;
}
