/*

Author: William Cunningham
Date  : 02/11/2026

Description:
    Reorder Buffer FIFO for endpoints. Endpoints produce/commit requests in-order, but the
    network can complete requests out of order.

*/

import packet_pkg::*;

module fifo_rob #(
    parameter bit RegisterReqInterface = 1'b1,
    parameter bit RegisterNetInterface = 1'b1,

    parameter int Depth = 8,
    localparam int DepthBits = $clog2(Depth)
) (
    // Clock, async reset
    input logic clk,
    input logic rst,

    // Indicating if the buffer is full and empty
    output logic fifo_rob_full,
    output logic fifo_rob_empty,

    ////////////////////////////////////////////////////////
    // Requester sending data
    input  logic    req_push_valid,
    input  packet_t req_push_data,
    output logic    req_push_ready,

    // Requester receiving data
    output logic    req_pop_valid,
    output packet_t req_pop_data,
    input  logic    req_pop_ready,


    ////////////////////////////////////////////////////////
    // Network sending data
    output logic    net_pop_valid,
    output packet_t net_pop_data,
    input  logic    net_pop_ready,

    // Network receiving data
    input  logic    net_push_valid,
    input  packet_t net_push_data,
    output logic    net_push_ready
);

  // Internal signals
  logic    req_push_valid_internal;
  packet_t req_push_data_internal;
  logic    req_push_ready_internal;
  logic    req_pop_valid_internal;
  packet_t req_pop_data_internal;
  logic    req_pop_ready_internal;

  logic    net_pop_valid_internal;
  packet_t net_pop_data_internal;
  logic    net_pop_ready_internal;
  logic    net_push_valid_internal;
  packet_t net_push_data_internal;
  logic    net_push_ready_internal;

  typedef struct packed {
    logic comp;
    logic sent;
    packet_t packet;
  } fifo_rob_entry_t;

  // FIFO buffer
  fifo_rob_entry_t [Depth-1:0] fifo_rob_buffer, next_fifo_rob_buffer;

  // Requester and Network pointers within buffer
  // TODO: Is there any way for this to work without a 3rd pointer?
  //       I'm not sure there is. If I end up muxing the return packets, then no.
  //       We need to stall the issuing, but we can still commit entries.
  logic [DepthBits-1:0] req_push_ptr, next_req_push_ptr;
  logic [DepthBits-1:0] req_pop_ptr, next_req_pop_ptr;
  logic [DepthBits-1:0] net_pop_ptr, next_net_pop_ptr;

  logic next_fifo_rob_full, next_fifo_rob_empty;
  logic req_push, req_pop, net_push, net_pop;

  function automatic logic [DepthBits-1:0] updatePointer;
    input logic [DepthBits-1:0] pointer;

    // Depth is a power of 2
    if ($clog2(Depth) != $clog2(Depth - 1)) updatePointer = pointer + 1;

    // Depth is not a power of two, so we must do extra control
    else begin
      if (pointer == (Depth - 1)) updatePointer = 0;
      else updatePointer = pointer + 1;
    end
  endfunction

  if (RegisterReqInterface) begin : gen_req_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_req_push_inst (
        .clk,
        .rst,
        .push_ready(req_push_ready),
        .push_valid(req_push_valid),
        .push_data (req_push_data),
        .pop_ready (req_push_ready_internal),
        .pop_valid (req_push_valid_internal),
        .pop_data  (req_push_data_internal)
    );

    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_req_pop_inst (
        .clk,
        .rst,
        .push_ready(req_pop_ready_internal),
        .push_valid(req_pop_valid_internal),
        .push_data (req_pop_data_internal),
        .pop_ready (req_pop_ready),
        .pop_valid (req_pop_valid),
        .pop_data  (req_pop_data)
    );
  end else begin : gen_req_assign
    assign req_push_ready = req_push_ready_internal;
    assign req_push_valid_internal = req_push_valid;
    assign req_push_data_internal = req_push_data;

    assign req_pop_ready_internal = req_pop_ready;
    assign req_pop_valid = req_pop_valid_internal;
    assign req_pop_data = req_pop_data_internal;
  end

  if (RegisterNetInterface) begin : gen_net_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_net_push_inst (
        .clk,
        .rst,
        .push_ready(net_push_ready),
        .push_valid(net_push_valid),
        .push_data (net_push_data),
        .pop_ready (net_push_ready_internal),
        .pop_valid (net_push_valid_internal),
        .pop_data  (net_push_data_internal)
    );

    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_net_pop_inst (
        .clk,
        .rst,
        .push_ready(net_pop_ready_internal),
        .push_valid(net_pop_valid_internal),
        .push_data (net_pop_data_internal),
        .pop_ready (net_pop_ready),
        .pop_valid (net_pop_valid),
        .pop_data  (net_pop_data)
    );
  end else begin : gen_net_assign
    assign net_push_ready = net_push_ready_internal;
    assign net_push_valid_internal = net_push_valid;
    assign net_push_data_internal = net_push_data;

    assign net_pop_ready_internal = net_pop_ready;
    assign net_pop_valid = net_pop_valid_internal;
    assign net_pop_data = net_pop_data_internal;
  end

  assign req_push = req_push_valid_internal && req_push_ready_internal;
  assign req_pop  = req_pop_valid_internal && req_pop_ready_internal;
  assign net_push = net_push_valid_internal && net_push_ready_internal;
  assign net_pop  = net_pop_valid_internal && net_pop_ready_internal;

  always_ff @(posedge clk) begin : fifoRouterFF
    if (rst) begin
      for (int i = 0; i < Depth; i++) begin
        fifo_rob_buffer[i].comp   <= 1'b0;
        fifo_rob_buffer[i].sent   <= 1'b1;
        fifo_rob_buffer[i].packet <= '0;
      end
      fifo_rob_full  <= 0;
      fifo_rob_empty <= 1;
      req_push_ptr   <= '0;
      net_pop_ptr    <= '0;
      req_pop_ptr    <= '0;
    end else begin
      fifo_rob_buffer <= next_fifo_rob_buffer;
      fifo_rob_full   <= next_fifo_rob_full;
      fifo_rob_empty  <= next_fifo_rob_empty;
      req_push_ptr    <= next_req_push_ptr;
      net_pop_ptr     <= next_net_pop_ptr;
      req_pop_ptr     <= next_req_pop_ptr;
    end
  end

  always_comb begin : entryUpdate
    next_fifo_rob_buffer = fifo_rob_buffer;
    req_push_ready_internal = ~fifo_rob_full;
    req_pop_valid_internal = 0;
    req_pop_data_internal = '0;
    net_pop_valid_internal = '0;
    net_pop_data_internal = '0;
    net_push_ready_internal = '1;

    // The requester is requesting and it can write to the FIFO
    if (req_push) begin
      next_fifo_rob_buffer[req_push_ptr].comp   = 0;
      next_fifo_rob_buffer[req_push_ptr].sent   = 0;
      next_fifo_rob_buffer[req_push_ptr].packet = req_push_data_internal;
    end

    // Updating the buffer from the network
    if (net_push) begin
      // TODO: is it okay not to check for !wen here? putting assertion here for sanity
      assert (!net_push_data_internal.wen
          || (fifo_rob_buffer[net_push_data_internal.id].packet.payload
              == net_push_data_internal.payload));
      next_fifo_rob_buffer[net_push_data_internal.id].packet.payload =
          net_push_data_internal.payload;
      next_fifo_rob_buffer[net_push_data_internal.id].comp = 1;
    end

    // Issuing to the network
    if (!rst & !fifo_rob_empty && !fifo_rob_buffer[net_pop_ptr].sent) begin
      net_pop_valid_internal = 1;
      net_pop_data_internal = fifo_rob_buffer[net_pop_ptr].packet;
      net_pop_data_internal.id = net_pop_ptr;
      next_fifo_rob_buffer[net_pop_ptr].sent = net_pop_ready_internal;
    end

    // Commiting the request back to the requester
    // Requester MUST detect the completed data within a clock cycle
    if (!rst & !fifo_rob_empty && fifo_rob_buffer[req_pop_ptr].comp) begin
      // make sure that if comp is set, so should sent
      assert (fifo_rob_buffer[req_pop_ptr].sent);
      req_pop_valid_internal = 1;
      req_pop_data_internal  = fifo_rob_buffer[req_pop_ptr].packet;
    end
  end

  always_comb begin : ptrUpdate
    next_req_push_ptr = req_push_ptr;
    next_req_pop_ptr  = req_pop_ptr;
    next_net_pop_ptr  = net_pop_ptr;

    if (req_push) next_req_push_ptr = updatePointer(req_push_ptr);

    if (net_pop) next_net_pop_ptr = updatePointer(net_pop_ptr);

    if (req_pop) next_req_pop_ptr = updatePointer(req_pop_ptr);
  end

  always_comb begin : controlFullEmpty
    next_fifo_rob_full  = fifo_rob_full;
    next_fifo_rob_empty = fifo_rob_empty;

    if (next_req_push_ptr == next_req_pop_ptr) begin
      // FIFO will be full if:
      // - requester makes a request
      // - request is not completed
      if (req_push && !req_pop) begin
        next_fifo_rob_full  = 1;
        next_fifo_rob_empty = 0;
      end  // FIFO will be empty if:
           // - requester does not make a request
           // - request is completed
      else if (!req_push && req_pop) begin
        next_fifo_rob_full  = 0;
        next_fifo_rob_empty = 1;
      end  // Otherwise, FIFO remains unchanged and there
           // was not a request created nor completed.
      else begin
        assert (!req_push);
        assert (!req_pop);
      end
    end else begin
      if (req_push) next_fifo_rob_empty = 0;
      if (req_pop) next_fifo_rob_full = 0;
    end
  end

`ifndef SYNTHESIS
  logic [DepthBits:0] occupancy, next_occupancy;
  always_ff @(posedge clk) begin
    if (rst) occupancy <= '0;
    else occupancy <= next_occupancy;
  end
  always_comb begin
    next_occupancy = occupancy;
    if (req_push_ready_internal && req_push_valid_internal) next_occupancy = next_occupancy + 1;

    if (req_pop_valid_internal && req_pop_ready_internal) next_occupancy = next_occupancy - 1;
  end
`endif

endmodule
