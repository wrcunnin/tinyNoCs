/*

Author: William Cunningham
Date  : 02/11/2026

Description:
    Reorder Buffer FIFO. Entries are allocated and committed in-order, while
    issued entries may be completed out-of-order by ROB ID.

*/

import packet_pkg::*;

module fifo_rob #(
    parameter bit RegisterAllocInterface  = 1'b0,
    parameter bit RegisterCommitInterface = 1'b0,
    parameter bit RegisterIssueInterface  = 1'b0,
    parameter bit RegisterCompInterface   = 1'b0,

    parameter int Depth = 8,
    localparam int DepthBits = $clog2(Depth)
) (
    // Clock, sync reset
    input logic clk,
    input logic rst,

    // Indicating if the buffer is full and empty
    output logic fifo_rob_full,
    output logic fifo_rob_empty,

    ////////////////////////////////////////////////////////
    // Allocate (in-order enqueue)
    input  logic    alloc_valid,
    input  packet_t alloc_data,
    output logic    alloc_ready,

    // Commit (in-order retire)
    output logic    commit_valid,
    output packet_t commit_data,
    input  logic    commit_ready,


    ////////////////////////////////////////////////////////
    // Issue (in-order dispatch with ROB ID)
    output logic    issue_valid,
    output packet_t issue_data,
    input  logic    issue_ready,

    // Complete (out-of-order writeback by ROB ID)
    input  logic    comp_valid,
    input  packet_t comp_data,
    output logic    comp_ready
);

  // Internal signals
  logic    alloc_valid_internal;
  packet_t alloc_data_internal;
  logic    alloc_ready_internal;
  logic    commit_valid_internal;
  packet_t commit_data_internal;
  logic    commit_ready_internal;

  logic    issue_valid_internal;
  packet_t issue_data_internal;
  logic    issue_ready_internal;
  logic    comp_valid_internal;
  packet_t comp_data_internal;
  logic    comp_ready_internal;

  typedef struct packed {
    logic comp;
    logic issued;
    packet_t packet;
  } fifo_rob_entry_t;

  // FIFO buffer
  fifo_rob_entry_t [Depth-1:0] fifo_rob_buffer, next_fifo_rob_buffer;

  // Allocate, Commit, and Issue pointers within buffer
  // TODO: Is there any way for this to work without a 3rd pointer?
  //       I'm not sure there is. If I end up muxing the return packets, then no.
  //       We need to stall the issuing, but we can still commit entries.
  logic [DepthBits-1:0] alloc_ptr, next_alloc_ptr;
  logic [DepthBits-1:0] commit_ptr, next_commit_ptr;
  logic [DepthBits-1:0] issue_ptr, next_issue_ptr;

  logic next_fifo_rob_full, next_fifo_rob_empty;
  logic alloc, commit, comp, issue;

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

  if (RegisterAllocInterface) begin : gen_alloc_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_alloc_inst (
        .clk,
        .rst,
        .push_ready(alloc_ready),
        .push_valid(alloc_valid),
        .push_data (alloc_data),
        .pop_ready (alloc_ready_internal),
        .pop_valid (alloc_valid_internal),
        .pop_data  (alloc_data_internal)
    );
  end else begin : gen_alloc_assign
    assign alloc_ready = alloc_ready_internal;
    assign alloc_valid_internal = alloc_valid;
    assign alloc_data_internal = alloc_data;
  end

  if (RegisterCommitInterface) begin : gen_commit_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_commit_inst (
        .clk,
        .rst,
        .push_ready(commit_ready_internal),
        .push_valid(commit_valid_internal),
        .push_data (commit_data_internal),
        .pop_ready (commit_ready),
        .pop_valid (commit_valid),
        .pop_data  (commit_data)
    );
  end else begin : gen_commit_assign
    assign commit_ready_internal = commit_ready;
    assign commit_valid = commit_valid_internal;
    assign commit_data = commit_data_internal;
  end

  if (RegisterIssueInterface) begin : gen_issue_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_issue_inst (
        .clk,
        .rst,
        .push_ready(issue_ready_internal),
        .push_valid(issue_valid_internal),
        .push_data (issue_data_internal),
        .pop_ready (issue_ready),
        .pop_valid (issue_valid),
        .pop_data  (issue_data)
    );
  end else begin : gen_issue_assign
    assign issue_ready_internal = issue_ready;
    assign issue_valid = issue_valid_internal;
    assign issue_data = issue_data_internal;
  end

  if (RegisterCompInterface) begin : gen_comp_reg
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_comp_inst (
        .clk,
        .rst,
        .push_ready(comp_ready),
        .push_valid(comp_valid),
        .push_data (comp_data),
        .pop_ready (comp_ready_internal),
        .pop_valid (comp_valid_internal),
        .pop_data  (comp_data_internal)
    );
  end else begin : gen_comp_assign
    assign comp_ready = comp_ready_internal;
    assign comp_valid_internal = comp_valid;
    assign comp_data_internal = comp_data;
  end

  assign alloc  = alloc_valid_internal && alloc_ready_internal;
  assign commit = commit_valid_internal && commit_ready_internal;
  assign comp   = comp_valid_internal && comp_ready_internal;
  assign issue  = issue_valid_internal && issue_ready_internal;

  always_ff @(posedge clk) begin : fifoRobFF
    if (rst) begin
      for (int i = 0; i < Depth; i++) begin
        fifo_rob_buffer[i].comp   <= 1'b0;
        fifo_rob_buffer[i].issued <= 1'b1;
        fifo_rob_buffer[i].packet <= '0;
      end
      fifo_rob_full  <= 0;
      fifo_rob_empty <= 1;
      alloc_ptr      <= '0;
      issue_ptr      <= '0;
      commit_ptr     <= '0;
    end else begin
      fifo_rob_buffer <= next_fifo_rob_buffer;
      fifo_rob_full   <= next_fifo_rob_full;
      fifo_rob_empty  <= next_fifo_rob_empty;
      alloc_ptr       <= next_alloc_ptr;
      issue_ptr       <= next_issue_ptr;
      commit_ptr      <= next_commit_ptr;
    end
  end

  always_comb begin : entryUpdate
    next_fifo_rob_buffer  = fifo_rob_buffer;
    alloc_ready_internal  = ~fifo_rob_full;
    commit_valid_internal = 0;
    commit_data_internal  = '0;
    issue_valid_internal  = '0;
    issue_data_internal   = '0;
    comp_ready_internal   = '1;

    // Allocate a new entry in the ROB
    if (alloc) begin
      next_fifo_rob_buffer[alloc_ptr].comp   = 0;
      next_fifo_rob_buffer[alloc_ptr].issued = 0;
      next_fifo_rob_buffer[alloc_ptr].packet = alloc_data_internal;
    end

    // Complete an entry out-of-order by ROB ID
    if (comp) begin
      // TODO: is it okay not to check for !wen here? putting assertion here for sanity
      assert (!comp_data_internal.wen
          || (fifo_rob_buffer[comp_data_internal.id].packet.payload
              == comp_data_internal.payload));
      next_fifo_rob_buffer[comp_data_internal.id].packet.payload = comp_data_internal.payload;
      next_fifo_rob_buffer[comp_data_internal.id].comp = 1;
    end

    // Issue the next unissued entry with its ROB ID
    if (!rst & !fifo_rob_empty && !fifo_rob_buffer[issue_ptr].issued) begin
      issue_valid_internal = 1;
      issue_data_internal = fifo_rob_buffer[issue_ptr].packet;
      issue_data_internal.id = issue_ptr;
      next_fifo_rob_buffer[issue_ptr].issued = issue_ready_internal;
    end

    // Commit the head entry once completed
    if (!rst & !fifo_rob_empty && fifo_rob_buffer[commit_ptr].comp) begin
      // make sure that if comp is set, so should issued
      assert (fifo_rob_buffer[commit_ptr].issued);
      commit_valid_internal = 1;
      commit_data_internal  = fifo_rob_buffer[commit_ptr].packet;
    end
  end

  always_comb begin : ptrUpdate
    next_alloc_ptr  = alloc_ptr;
    next_commit_ptr = commit_ptr;
    next_issue_ptr  = issue_ptr;

    if (alloc) next_alloc_ptr = updatePointer(alloc_ptr);

    if (issue) next_issue_ptr = updatePointer(issue_ptr);

    if (commit) next_commit_ptr = updatePointer(commit_ptr);
  end

  always_comb begin : controlFullEmpty
    next_fifo_rob_full  = fifo_rob_full;
    next_fifo_rob_empty = fifo_rob_empty;

    if (next_alloc_ptr == next_commit_ptr) begin
      // FIFO will be full if:
      // - entry is allocated
      // - head entry is not committed
      if (alloc && !commit) begin
        next_fifo_rob_full  = 1;
        next_fifo_rob_empty = 0;
      end  // FIFO will be empty if:
           // - no entry is allocated
           // - head entry is committed
      else if (!alloc && commit) begin
        next_fifo_rob_full  = 0;
        next_fifo_rob_empty = 1;
      end  // Otherwise, FIFO remains unchanged and there
           // was neither an allocation nor a commit.
      else begin
        assert (!alloc);
        assert (!commit);
      end
    end else begin
      if (alloc) next_fifo_rob_empty = 0;
      if (commit) next_fifo_rob_full = 0;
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
    if (alloc_ready_internal && alloc_valid_internal) next_occupancy = next_occupancy + 1;

    if (commit_valid_internal && commit_ready_internal) next_occupancy = next_occupancy - 1;
  end
`endif

endmodule
