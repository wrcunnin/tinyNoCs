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
#include "Vfifo_rob.h"

#define TRACE_NAME "waveform.fst"
#define DUT_TYPE Vfifo_rob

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

struct netReqPacket {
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

std::deque<netReqPacket> requestBufferQueue = {};
std::deque<netReqPacket> commitBufferQueue = {};
std::deque<netReqPacket> even_net_packet_queue = {};
std::deque<netReqPacket> odd_net_packet_queue = {};

vluint64_t sim_time = 0;
vluint64_t cycles = 0;

void print_config(TBCfg& config);
void print_help();
auto parse_cli(int argc, char **argv) -> std::optional<TBCfg>;
void signal_handler (int signum);
void tick (DUT_TYPE& dut, VerilatedFstC& trace);
void reset (DUT_TYPE& dut, VerilatedFstC& trace);
void alloc_commit_reset (DUT_TYPE& dut);
void issue_comp_reset (DUT_TYPE& dut);
void rob_alloc_drive (
    DUT_TYPE& dut,
    bool wen,
    uint32_t orig_id,
    uint32_t addr,
    uint64_t payload
);
void rob_capture_issue (DUT_TYPE& dut);
void rob_comp (DUT_TYPE& dut, std::deque<netReqPacket>& packet_queue);
void rob_commit (DUT_TYPE& dut, VerilatedFstC& trace, netReqPacket packet);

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

    alloc_commit_reset(dut);
    issue_comp_reset(dut);
}

void reset (DUT_TYPE& dut, VerilatedFstC& trace) {
    // Initialize signals
    dut.clk = 0;
    dut.rst = 0;
    alloc_commit_reset(dut);
    issue_comp_reset(dut);

    tick(dut, trace);
    dut.rst = 1;
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    dut.rst = 0;
    
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
    tick(dut, trace);
}

void alloc_commit_reset (DUT_TYPE& dut) {
    // Allocate interface
    dut.alloc_valid = 0;
    SET_PACKET_WEN(dut.alloc_data, 0);
    SET_PACKET_ID(dut.alloc_data, 0);
    SET_PACKET_ADDR(dut.alloc_data, 0);
    SET_PACKET_PAYLOAD(dut.alloc_data, 0);

    // Commit interface
    dut.commit_ready = 0;
}

void issue_comp_reset (DUT_TYPE& dut){
    // Issue interface
    dut.issue_ready = 0;

    // Complete interface
    dut.comp_valid = 0;
    SET_PACKET_WEN(dut.comp_data, 0);
    SET_PACKET_ID(dut.comp_data, 0);
    SET_PACKET_ADDR(dut.comp_data, 0);
    SET_PACKET_PAYLOAD(dut.comp_data, 0);
}

void rob_alloc_drive (
    DUT_TYPE& dut,
    bool wen,
    uint32_t orig_id,
    uint32_t addr,
    uint64_t payload
) {
    std::cout << "[INFO] Allocating Entry in FIFO ROB" << std::endl;
    std::cout << "       alloc_valid        : 1" << std::endl;
    std::cout << "       alloc_data.wen     : " << wen << std::endl;
    std::cout << "       alloc_data.id      : 0x" << std::hex << orig_id << std::dec << std::endl;
    std::cout << "       alloc_data.addr    : 0x" << std::hex << addr << std::dec << std::endl;
    std::cout << "       alloc_data.payload : 0x" << std::hex << payload << std::dec << "\n" << std::endl;

    dut.alloc_valid = 1;
    SET_PACKET_WEN(dut.alloc_data, wen);
    SET_PACKET_ID(dut.alloc_data, orig_id);
    SET_PACKET_ADDR(dut.alloc_data, addr);
    SET_PACKET_PAYLOAD(dut.alloc_data, payload);
}

void rob_capture_issue (DUT_TYPE& dut) {
    uint32_t r1 = std::rand();
    uint32_t r2 = std::rand();
    bool wen = (bool) GET_PACKET_WEN(dut.issue_data);
    uint64_t payload = GET_PACKET_PAYLOAD(dut.issue_data);
    uint64_t payload_comp = wen ? payload : ((((uint64_t)(r1)) << 32) | ((uint64_t)(r2)));

    netReqPacket packet {
        .wen = wen,
        .id = GET_PACKET_ID(dut.issue_data),
        .addr = GET_PACKET_ADDR(dut.issue_data),
        .payload = payload,
        .payload_comp = payload_comp
    };

    std::cout << "[INFO] Issuing Entry from FIFO ROB" << std::endl;
    std::cout << "       Generating a payload comp for TB..." << std::endl;
    std::cout << "       packet.wen     : " << packet.wen << std::endl;
    std::cout << "       packet.id      : " << packet.id << std::endl;
    std::cout << "       packet.addr    : 0x" << std::hex << packet.addr << std::dec << std::endl;
    std::cout << "       packet.payload : 0x" << std::hex << packet.payload << std::dec << std::endl;
    std::cout << "       return payload : 0x" << std::hex << packet.payload_comp << std::dec << "\n" << std::endl;

    if (packet.id % 2)
        odd_net_packet_queue.push_back(packet);
    else
        even_net_packet_queue.push_back(packet);

    // sanity checks against allocated request
    assert(!requestBufferQueue.empty());
    netReqPacket request = requestBufferQueue.front();
    assert(packet.wen == request.wen);
    assert(packet.addr == request.addr);
    assert(packet.payload == request.payload);

    request.payload_comp = packet.payload_comp;
    commitBufferQueue.push_back(request);
    requestBufferQueue.pop_front();
}

void rob_comp (
    DUT_TYPE& dut,
    std::deque<netReqPacket>& packet_queue
) {
    // randomly select an index to pop between [1, size)
    // (or [0] if size == 1)
    int idx = 0;
    if (packet_queue.size() > 1)
        idx = 1 + (std::rand() % (packet_queue.size() - 1));

    netReqPacket packet = packet_queue[idx];

    std::cout << "[INFO] Completing Entry in FIFO ROB" << std::endl;
    std::cout << "       comp_data.wen     : " << packet.wen << std::endl;
    std::cout << "       comp_data.id      : " << packet.id << std::endl;
    std::cout << "       comp_data.payload : 0x" << std::hex << packet.payload_comp << std::dec << "\n" << std::endl;

    dut.comp_valid = 1;
    SET_PACKET_WEN(dut.comp_data, packet.wen);
    SET_PACKET_ID(dut.comp_data, packet.id);
    SET_PACKET_PAYLOAD(dut.comp_data, packet.payload_comp);

    packet_queue.erase(packet_queue.begin() + idx);
}


void rob_commit (DUT_TYPE& dut, VerilatedFstC& trace, netReqPacket packet) {
    // randomly wait at most 2 cycles before accepting
    for (int i = 0; i < std::rand() % 2; i++) {
        tick(dut, trace);
    }

    dut.commit_ready = 1;
    dut.clk = 0;
    dut.eval();
    bool comp_wen = (bool) GET_PACKET_WEN(dut.commit_data);
    uint32_t comp_id = GET_PACKET_ID(dut.commit_data);
    uint32_t comp_addr = GET_PACKET_ADDR(dut.commit_data);
    uint64_t comp_payload = GET_PACKET_PAYLOAD(dut.commit_data);

    std::cout << "[INFO] Committing Entry from FIFO ROB" << std::endl;
    std::cout << "       commit_valid     : " << (bool) dut.commit_valid << std::endl;
    std::cout << "       commit_wen       : " << comp_wen << std::endl;
    std::cout << "       commit_id        : 0x" << std::hex << comp_id << std::dec << std::endl;
    std::cout << "       expected id      : 0x" << std::hex << packet.id << std::dec << std::endl;
    std::cout << "       commit_addr      : 0x" << std::hex << comp_addr << std::dec << std::endl;
    std::cout << "       expected addr    : 0x" << std::hex << packet.addr << std::dec << std::endl;
    std::cout << "       commit_payload   : 0x" << std::hex << comp_payload << std::dec << std::endl;
    std::cout << "       expected payload : 0x" << std::hex << packet.payload_comp << std::dec << "\n" << std::endl;

    assert((bool) dut.commit_valid);
    assert(packet.wen == comp_wen);
    assert(packet.id == comp_id);
    assert(packet.addr == comp_addr);
    assert(packet.payload_comp == comp_payload);
    tick(dut, trace);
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

    // Empty Signal should be raised
    assert(dut.fifo_rob_empty);

    // Fill the buffer while issuing entries (works for both IssueFifoDepth == 0 and > 0)
    int depth_measured = 0;
    while (!dut.fifo_rob_full) {
        uint32_t r1 = std::rand();
        uint32_t r2 = std::rand();
        bool wen = (r1 + 1) % 2;
        uint32_t orig_id = r1 & 0xFFFF;
        uint32_t addr = r1 + r2;
        uint64_t payload = (((uint64_t)(r1)) << 32) | ((uint64_t)(r2));

        rob_alloc_drive(dut, wen, orig_id, addr, payload);
        dut.issue_ready = 1;
        dut.clk = 0;
        dut.eval();

        if (dut.alloc_valid && dut.alloc_ready) {
            requestBufferQueue.push_back(netReqPacket {
                .wen = wen,
                .id = orig_id,
                .addr = addr,
                .payload = payload,
                .payload_comp = 0
            });
            depth_measured++;
        }

        if (dut.issue_valid && dut.issue_ready) {
            rob_capture_issue(dut);
        }

        tick(dut, trace);
    }

    // Drain any remaining unissued entries if IssueFifoDepth > 0
    while (!requestBufferQueue.empty()) {
        dut.issue_ready = 1;
        dut.clk = 0;
        dut.eval();
        if (dut.issue_valid && dut.issue_ready) {
            rob_capture_issue(dut);
        }
        tick(dut, trace);
    }

    // sanity checks on FIFO being full (alloc_ready must stay low even if issue_ready == 1)
    assert(dut.fifo_rob_full);
    for (int i = 0; i < 5; i++) {
        dut.issue_ready = 1;
        dut.clk = 0;
        dut.eval();
        assert(!dut.alloc_ready);
        tick(dut, trace);
        assert(dut.fifo_rob_full);
    }

    // Complete entries out of order; head (id == 0) is the last element popped from even_net_packet_queue
    for (int i = 0; !even_net_packet_queue.empty() || !odd_net_packet_queue.empty(); i++) {
        assert(!dut.commit_valid);

        if ((i % 2) && !even_net_packet_queue.empty())
            rob_comp(dut, even_net_packet_queue);
        else if (!odd_net_packet_queue.empty())
            rob_comp(dut, odd_net_packet_queue);
        else if (!even_net_packet_queue.empty())
            rob_comp(dut, even_net_packet_queue);

        tick(dut, trace);
    }

    // Commit all entries in-order and verify metadata + completed payload
    while (!commitBufferQueue.empty()) {
        while (!((bool) dut.commit_valid)) tick(dut, trace);
        rob_commit(dut, trace, commitBufferQueue.front());
        commitBufferQueue.pop_front();
    }

    assert(dut.fifo_rob_empty);

    // Full-throughput streaming phase: simultaneous alloc + issue + comp + commit
    int stream_total = depth_measured * 4;
    int stream_allocated = 0;
    int stream_committed = 0;
    std::deque<netReqPacket> in_flight_pool = {};

    while (stream_committed < stream_total) {
        bool drive_alloc = (stream_allocated < stream_total);
        uint32_t r1 = std::rand();
        uint32_t r2 = std::rand();
        bool wen = r1 % 2;
        uint32_t orig_id = (r1 >> 1) & 0xFFFF;
        uint32_t addr = r1 ^ r2;
        uint64_t payload = (((uint64_t)(r1)) << 32) | ((uint64_t)(r2));

        if (drive_alloc) {
            dut.alloc_valid = 1;
            SET_PACKET_WEN(dut.alloc_data, wen);
            SET_PACKET_ID(dut.alloc_data, orig_id);
            SET_PACKET_ADDR(dut.alloc_data, addr);
            SET_PACKET_PAYLOAD(dut.alloc_data, payload);
        }

        // Complete an arbitrary in-flight entry out-of-order
        if (!in_flight_pool.empty()) {
            int idx = std::rand() % in_flight_pool.size();
            netReqPacket comp_pkt = in_flight_pool[idx];
            dut.comp_valid = 1;
            SET_PACKET_WEN(dut.comp_data, comp_pkt.wen);
            SET_PACKET_ID(dut.comp_data, comp_pkt.id);
            SET_PACKET_PAYLOAD(dut.comp_data, comp_pkt.payload_comp);
            in_flight_pool.erase(in_flight_pool.begin() + idx);
        }

        dut.issue_ready = 1;
        dut.commit_ready = 1;
        dut.clk = 0;
        dut.eval();

        if (dut.alloc_valid && dut.alloc_ready) {
            requestBufferQueue.push_back(netReqPacket {
                .wen = wen,
                .id = orig_id,
                .addr = addr,
                .payload = payload,
                .payload_comp = 0
            });
            stream_allocated++;
        }

        if (dut.issue_valid && dut.issue_ready) {
            bool i_wen = (bool) GET_PACKET_WEN(dut.issue_data);
            uint32_t i_id = GET_PACKET_ID(dut.issue_data);
            uint32_t i_addr = GET_PACKET_ADDR(dut.issue_data);
            uint64_t i_payload = GET_PACKET_PAYLOAD(dut.issue_data);
            uint64_t i_payload_comp = i_wen ? i_payload : ((((uint64_t)(std::rand())) << 32) | ((uint64_t)(std::rand())));

            assert(!requestBufferQueue.empty());
            netReqPacket req = requestBufferQueue.front();
            assert(i_wen == req.wen);
            assert(i_addr == req.addr);
            assert(i_payload == req.payload);
            req.payload_comp = i_payload_comp;
            commitBufferQueue.push_back(req);
            requestBufferQueue.pop_front();

            in_flight_pool.push_back(netReqPacket {
                .wen = i_wen,
                .id = i_id,
                .addr = i_addr,
                .payload = i_payload,
                .payload_comp = i_payload_comp
            });
        }

        if (dut.commit_valid && dut.commit_ready) {
            assert(!commitBufferQueue.empty());
            netReqPacket exp = commitBufferQueue.front();
            assert((bool) GET_PACKET_WEN(dut.commit_data) == exp.wen);
            assert(GET_PACKET_ID(dut.commit_data) == exp.id);
            assert(GET_PACKET_ADDR(dut.commit_data) == exp.addr);
            assert(GET_PACKET_PAYLOAD(dut.commit_data) == exp.payload_comp);
            commitBufferQueue.pop_front();
            stream_committed++;
        }

        tick(dut, trace);
    }

    assert(dut.fifo_rob_empty);

    reset(dut, trace);
    tick(dut, trace);

    // End test bench
    auto tend = std::chrono::high_resolution_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(tend - tstart);
    std::cout   << "Simulated " << cycles 
                << " cycles in " << ms.count() << "ms" 
                << ", rate of " << (float)cycles / ((float)ms.count() / 1000.0) 
                << " cycles per second." << std::endl;

    if(config.trace_en)
        trace.close();

    dut.final();

    return EXIT_SUCCESS;
}
