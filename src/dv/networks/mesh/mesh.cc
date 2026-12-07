#include "tinynocs_dv/network_tb.hpp"
#include "Vmesh.h"

int main(int argc, char** argv) {
    return tinynocs::dv::run_network_tb<Vmesh>(argc, argv, {
        .style = "Mesh",
        .num_endpoints = 16,
        .total_requests = 10000,
    });
}
