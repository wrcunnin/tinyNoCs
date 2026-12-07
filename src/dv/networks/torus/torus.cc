#include "tinynocs_dv/network_tb.hpp"
#include "Vtorus.h"

int main(int argc, char** argv) {
    return tinynocs::dv::run_network_tb<Vtorus>(argc, argv, {
        .style = "Torus",
        .num_endpoints = 16,
        .total_requests = 10000,
    });
}
