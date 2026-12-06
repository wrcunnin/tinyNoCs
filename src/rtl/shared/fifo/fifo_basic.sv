/*

Author: William Cunningham
Date  : 03/16/2026

Description:
    FIFO with basic capabilities. Producing and consuming are in order.

*/

module fifo_basic #(
    parameter bit RegisterPushInterface = 1'b1,
    parameter bit RegisterPopInterface = 1'b1,

    parameter int Depth = 8,
    parameter int Width = 32,
    localparam int DepthBits = $clog2(Depth)
) (
    // Clock, async reset
    input logic              clk,
    input logic              rst,

    // Push Interface
    input logic              push_valid,
    input logic [Width-1:0]  push_data,
    output logic             push_ready,

    // Pop Interface
    output logic             pop_valid,
    output logic [Width-1:0] pop_data,
    input logic              pop_ready
);

  // Internal signals
  logic             push_valid_internal;
  logic [Width-1:0] push_data_internal;
  logic             push_ready_internal;
  logic             pop_valid_internal;
  logic [Width-1:0] pop_data_internal;
  logic             pop_ready_internal;

  // R/W pointers
  logic [DepthBits-1:0] pop_ptr, next_pop_ptr;
  logic [DepthBits-1:0] push_ptr, next_push_ptr;

  // FIFO buffer
  logic [Depth-1:0][Width-1:0] buffer, next_buffer;

  // push_ready_internal/pop_valid_internal next signals
  logic next_push_ready_internal, next_pop_valid_internal;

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

  if (RegisterPushInterface) begin : gen_push_reg
    fifo_reg_valid_data_ready #(
      .Width(Width)
    ) fifo_reg_valid_data_ready_inst (
      .clk,
      .rst,
      .push_ready,
      .push_valid,
      .push_data,
      .pop_ready(push_ready_internal),
      .pop_valid(push_valid_internal),
      .pop_data(push_data_internal)
    );
  end else begin : gen_push_assign
    assign push_ready = push_ready_internal;
    assign push_valid_internal = push_valid;
    assign push_data_internal = push_data;
  end

  if (RegisterPopInterface) begin : gen_pop_reg
    fifo_reg_valid_data_ready #(
      .Width(Width)
    ) fifo_reg_valid_data_ready_inst (
      .clk,
      .rst,
      .push_ready(pop_ready_internal),
      .push_valid(pop_valid_internal),
      .push_data(pop_data_internal),
      .pop_ready,
      .pop_valid,
      .pop_data
    );
  end else begin : gen_pop_assign
    assign pop_ready_internal = pop_ready;
    assign pop_valid = pop_valid_internal;
    assign pop_data = pop_data_internal;
  end

  always_ff @(posedge clk) begin : fifoBasicFF
    if (rst) begin
      buffer     <= '0;
      pop_ptr    <= '0;
      push_ptr   <= '0;
      push_ready_internal <= '1;
      pop_valid_internal  <= '0;
    end else begin
      buffer     <= next_buffer;
      pop_ptr    <= next_pop_ptr;
      push_ptr   <= next_push_ptr;
      push_ready_internal <= next_push_ready_internal;
      pop_valid_internal  <= next_pop_valid_internal;
    end
  end

  always_comb begin : entryUpdate
    next_buffer = buffer;
    next_pop_ptr = pop_ptr;
    next_push_ptr = push_ptr;
    pop_data_internal = buffer[pop_ptr];

    // read the data from the buffer & update pop_ptr
    if (pop_ready_internal && pop_valid_internal) begin
      next_pop_ptr = updatePointer(pop_ptr);
    end

    // write the data to the buffer & update push_ptr
    if (push_valid_internal && push_ready_internal) begin
      next_buffer[push_ptr] = push_data_internal;
      next_push_ptr = updatePointer(push_ptr);
    end
  end

  always_comb begin : controlpush_ready_internalpop_valid_internal
    next_push_ready_internal = push_ready_internal;
    next_pop_valid_internal = pop_valid_internal;

    // if we're pushing valid data  we need assert pop_valid_internal next cycle
    // and push_ready_internal is 0 if ptr's are equal
    if (push_valid_internal && push_ready_internal) begin
      next_push_ready_internal = next_pop_ptr != next_push_ptr;
      next_pop_valid_internal = 1'b1;
    end
    // if pop interface consumes the data, we assert push_ready_internal next cycle
    // and pop_valid_internal to 0 if ptr's are equal
    else if (pop_ready_internal && pop_valid_internal) begin
      next_push_ready_internal = 1'b1;
      next_pop_valid_internal = next_pop_ptr != next_push_ptr;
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
    if (push_valid_internal && push_ready_internal) next_occupancy = next_occupancy + 1;

    if (pop_ready_internal && pop_valid_internal) next_occupancy = next_occupancy - 1;
  end
`endif

endmodule
