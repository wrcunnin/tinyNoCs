/*

Author: William Cunningham
Date  : 02/11/2026

Description:
    Reorder Buffer FIFO. Entries are allocated and committed in-order, while
    issued entries may be completed out-of-order by ROB ID.

    Internal storage is split into two strictly 1R1W arrays plus a 1-bit
    completion scoreboard:
      - meta_buf         (1R1W): stores request metadata (wen, id, addr)
                                 written on alloc, read on commit.
      - comp_payload_buf (1R1W): stores completion payload written on comp,
                                 read on commit.
      - comp_vec         (FFs) : tracks completed entries.

    Alloc and issue are coupled at the ROB core (0-cycle pass-through when
    IssueFifoDepth == 0). Setting IssueFifoDepth > 0 inserts a 1R1W issue
    buffer between the ROB core and the issue interface to decouple alloc
    from downstream issue backpressure.

*/

import packet_pkg::*;

module fifo_rob #(
    parameter bit RegisterAllocInterface  = 1'b0,
    parameter bit RegisterCommitInterface = 1'b0,
    parameter bit RegisterIssueInterface  = 1'b0,
    parameter bit RegisterCompInterface   = 1'b0,
    parameter int Depth          = 8,
    parameter int IssueFifoDepth = 0,

    localparam int DepthBits     = $clog2(Depth)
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

  // Internal signals (post interface registering)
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

  // Core issue signals (before optional issue FIFO)
  logic    issue_valid_core;
  packet_t issue_data_core;
  logic    issue_ready_core;

  typedef struct packed {
    logic  wen;
    id_t   id;
    addr_t addr;
  } fifo_rob_meta_t;

  // 1R1W metadata buffer (W: alloc_ptr, R: commit_ptr)
  fifo_rob_meta_t [Depth-1:0] meta_buf, next_meta_buf;

  // 1R1W completion payload buffer (W: comp_id, R: commit_ptr)
  payload_t [Depth-1:0] comp_payload_buf, next_comp_payload_buf;

  // Completion scoreboard (clear: alloc_ptr, set: comp_id, read: commit_ptr)
  logic [Depth-1:0] comp_vec, next_comp_vec;

  // Allocate and Commit pointers
  logic [DepthBits-1:0] alloc_ptr, next_alloc_ptr;
  logic [DepthBits-1:0] commit_ptr, next_commit_ptr;

  logic next_fifo_rob_full, next_fifo_rob_empty;
  logic alloc, commit, comp;
  logic [DepthBits-1:0] comp_id;

`ifndef SYNTHESIS
  // Simulation-only request payload shadow array for write-completion sanity check
  payload_t [Depth-1:0] sim_req_payload_buf, next_sim_req_payload_buf;
`endif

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

  if (IssueFifoDepth == 0) begin : gen_no_issue_fifo
    assign issue_valid_internal = issue_valid_core;
    assign issue_data_internal  = issue_data_core;
    assign issue_ready_core     = issue_ready_internal;
  end else if (IssueFifoDepth == 1) begin : gen_issue_reg_slice
    fifo_reg_valid_data_ready #(
        .Width($bits(packet_t))
    ) fifo_reg_valid_data_ready_issue_fifo_inst (
        .clk       (clk),
        .rst       (rst),
        .push_ready(issue_ready_core),
        .push_valid(issue_valid_core),
        .push_data (issue_data_core),
        .pop_ready (issue_ready_internal),
        .pop_valid (issue_valid_internal),
        .pop_data  (issue_data_internal)
    );
  end else begin : gen_issue_fifo
    fifo_basic #(
        .RegisterPushInterface(1'b0),
        .RegisterPopInterface (1'b0),
        .Depth                (IssueFifoDepth),
        .Width                ($bits(packet_t))
    ) fifo_basic_issue_inst (
        .clk       (clk),
        .rst       (rst),
        .push_valid(issue_valid_core),
        .push_data (issue_data_core),
        .push_ready(issue_ready_core),
        .pop_valid (issue_valid_internal),
        .pop_data  (issue_data_internal),
        .pop_ready (issue_ready_internal)
    );
  end

  // Coupled alloc -> issue handshake
  assign alloc_ready_internal = !rst && !fifo_rob_full && issue_ready_core;
  assign issue_valid_core     = !rst && !fifo_rob_full && alloc_valid_internal;
  assign comp_ready_internal  = !rst;

  assign alloc   = alloc_valid_internal && alloc_ready_internal;
  assign commit  = commit_valid_internal && commit_ready_internal;
  assign comp    = comp_valid_internal && comp_ready_internal;
  assign comp_id = comp_data_internal.id[DepthBits-1:0];

  always_comb begin : issueDataTag
    issue_data_core    = alloc_data_internal;
    issue_data_core.id = id_t'(alloc_ptr);
  end

  always_ff @(posedge clk) begin : fifoRobFF
    if (rst) begin
      meta_buf         <= '0;
      comp_payload_buf <= '0;
      comp_vec         <= '0;
      fifo_rob_full    <= 1'b0;
      fifo_rob_empty   <= 1'b1;
      alloc_ptr        <= '0;
      commit_ptr       <= '0;
`ifndef SYNTHESIS
      sim_req_payload_buf <= '0;
`endif
    end else begin
      meta_buf         <= next_meta_buf;
      comp_payload_buf <= next_comp_payload_buf;
      comp_vec         <= next_comp_vec;
      fifo_rob_full    <= next_fifo_rob_full;
      fifo_rob_empty   <= next_fifo_rob_empty;
      alloc_ptr        <= next_alloc_ptr;
      commit_ptr       <= next_commit_ptr;
`ifndef SYNTHESIS
      sim_req_payload_buf <= next_sim_req_payload_buf;
`endif
    end
  end

  always_comb begin : entryUpdate
    next_meta_buf         = meta_buf;
    next_comp_payload_buf = comp_payload_buf;
    next_comp_vec         = comp_vec;
    commit_valid_internal = 1'b0;
    commit_data_internal  = '0;
`ifndef SYNTHESIS
    next_sim_req_payload_buf = sim_req_payload_buf;
`endif

    // Allocate a new entry in the ROB (1W to meta_buf)
    if (alloc) begin
      next_meta_buf[alloc_ptr].wen  = alloc_data_internal.wen;
      next_meta_buf[alloc_ptr].id   = alloc_data_internal.id;
      next_meta_buf[alloc_ptr].addr = alloc_data_internal.addr;
      next_comp_vec[alloc_ptr]      = 1'b0;
`ifndef SYNTHESIS
      next_sim_req_payload_buf[alloc_ptr] = alloc_data_internal.payload;
`endif
    end

    // Complete an entry out-of-order by ROB ID (1W to comp_payload_buf)
    if (comp) begin
      next_comp_payload_buf[comp_id] = comp_data_internal.payload;
      next_comp_vec[comp_id]         = 1'b1;
    end

    // Commit the head entry once completed (1R from meta_buf + 1R from comp_payload_buf)
    if (!rst && !fifo_rob_empty && comp_vec[commit_ptr]) begin
      commit_valid_internal        = 1'b1;
      commit_data_internal.wen     = meta_buf[commit_ptr].wen;
      commit_data_internal.id      = meta_buf[commit_ptr].id;
      commit_data_internal.addr    = meta_buf[commit_ptr].addr;
      commit_data_internal.payload = comp_payload_buf[commit_ptr];
    end
  end

  always_comb begin : ptrUpdate
    next_alloc_ptr  = alloc_ptr;
    next_commit_ptr = commit_ptr;

    if (alloc) next_alloc_ptr = updatePointer(alloc_ptr);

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
        next_fifo_rob_full  = 1'b1;
        next_fifo_rob_empty = 1'b0;
      end  // FIFO will be empty if:
           // - no entry is allocated
           // - head entry is committed
      else if (!alloc && commit) begin
        next_fifo_rob_full  = 1'b0;
        next_fifo_rob_empty = 1'b1;
      end  // Otherwise, FIFO remains unchanged and there
           // was neither an allocation nor a commit.
      else begin
        assert (!alloc);
        assert (!commit);
      end
    end else begin
      if (alloc) next_fifo_rob_empty = 1'b0;
      if (commit) next_fifo_rob_full = 1'b0;
    end
  end

`ifndef SYNTHESIS
  logic [DepthBits:0] occupancy, next_occupancy;
  always_ff @(posedge clk) begin : occupancy_state
    if (rst) occupancy <= '0;
    else begin
      occupancy <= next_occupancy;
      if (comp) begin
        // by protocol (really for sanity), we want writes to return the payload it wrote
        comp_write_payload_equal_A: assert (!comp_data_internal.wen
            || (sim_req_payload_buf[comp_id] == comp_data_internal.payload));
        no_allocation_overwrite_on_completion_A: assert (!(alloc && (alloc_ptr == comp_id)));
        comp_id_not_yet_completed_A: assert (!comp_vec[comp_id]);
      end
    end
  end
  always_comb begin : occupancy_state_update
    next_occupancy = occupancy;
    if (alloc) next_occupancy = next_occupancy + 1;

    if (commit) next_occupancy = next_occupancy - 1;
  end
`endif

endmodule
