module reset_synchronizer #(
    parameter int unsigned NumOfStages = 3
)(
    input logic  clk,
    input logic  arst,
    output logic rst
);

logic [NumOfStages-1:0] rst_d;

always_ff @(posedge clk) begin
  rst_d <= {rst_d[0+:NumOfStages-1] , arst};
end

assign rst = rst_d[NumOfStages-1];

always_comb
  assert (NumOfStages > 1);

endmodule
