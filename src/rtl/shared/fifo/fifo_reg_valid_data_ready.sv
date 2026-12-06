module fifo_reg_valid_data_ready #(
    parameter int unsigned Width
)(
  // clock and sync reset
  input logic clk,
  input logic rst,

  // Push Interface
  input logic              push_valid,
  input logic [Width-1:0]  push_data,
  output logic             push_ready,

  // Pop interface
  output logic             pop_valid,
  output logic [Width-1:0] pop_data,
  input logic              pop_ready
);

logic             reg_valid;
logic [Width-1:0] reg_data;
logic [Width-1:0] reg_data_stale;  // used when reg_ready is NOT set
logic             reg_ready;

// helper latch for coming out of reset
logic has_been_reset;

// reg valid+data
always_ff @( posedge clk ) begin : valid_data_flops
  if (rst) begin
    reg_valid <= '0;
    reg_data  <= '0;
  end else if (push_ready) begin
    reg_valid <= push_valid;
    reg_data  <= push_data;
  end
end

assign push_ready = has_been_reset ? (reg_ready | ~reg_valid) : 1'b0;

// reg ready
always_ff @( posedge clk ) begin : ready_flops
  if (rst) begin
    reg_ready <= '1;
  end else begin
    reg_ready <= pop_ready | ~pop_valid;
  end
end

// reg data_stale
always_ff @( posedge clk ) begin : data_stale_flops
  if (rst) begin
    reg_data_stale <= '0;
  end else if (reg_ready & reg_valid & ~pop_ready) begin
    reg_data_stale <= reg_data;
  end
end

// reset latch
always_ff @( posedge clk ) begin : has_been_reset_latch
  if (rst) begin
    has_been_reset <= '1;
  end else begin
    has_been_reset <= has_been_reset;
  end
end

assign pop_valid = has_been_reset ? (reg_valid | ~reg_ready) : 1'b0;
assign pop_data = reg_ready ? reg_data : reg_data_stale;



// asserts
always_comb begin : assertions
  no_pop_transaction_in_reset_A: assert (rst ? ~(pop_valid & pop_ready) : 1'b1);
  no_push_transaction_in_reset_A: assert (rst ? ~(push_valid & push_ready) : 1'b1);
end

endmodule
