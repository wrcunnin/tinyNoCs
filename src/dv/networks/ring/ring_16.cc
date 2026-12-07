#include "tinynocs_dv/network_tb.hpp"
#include "Vring_16.h"

int main(int argc, char** argv) {
    return tinynocs::dv::run_network_tb<Vring_16>(argc, argv, {
        .style = "Ring",
        .num_endpoints = 16,
        .total_requests = 10000,
    });
}
