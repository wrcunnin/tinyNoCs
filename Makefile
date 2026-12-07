

###################################
# Ring Test Benches
###################################
ring-16:
	fusesoc --cores-root . run --build --target tb_ring_16 tinynocs:src:dv-ring
	build/tinynocs_src_dv-ring_0.0.1/tb_ring_16-verilator/Vring_16
	build/tinynocs_src_dv-ring_0.0.1/tb_ring_16-verilator/Vring_16 --split-endpoints
	build/tinynocs_src_dv-ring_0.0.1/tb_ring_16-verilator/Vring_16 --perfect-mapping
	@echo "Built and ran a 16-endpoint ring network with basic params\n"

ring-all: ring-16
	@echo "Built and ran all Ring Network test benches\n"


###################################
# Mesh Test Benches
###################################
mesh-4x4:
	fusesoc --cores-root . run --build --target tb_mesh_4x4 tinynocs:src:dv-mesh
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_4x4-verilator/Vmesh
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_4x4-verilator/Vmesh --split-endpoints
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_4x4-verilator/Vmesh --perfect-mapping
	@echo "Built and ran a 16-endpoint 4x4 mesh network with basic params\n"

mesh-5x3:
	fusesoc --cores-root . run --build --target tb_mesh_5x3 tinynocs:src:dv-mesh
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_5x3-verilator/Vmesh
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_5x3-verilator/Vmesh --split-endpoints
	build/tinynocs_src_dv-mesh_0.0.1/tb_mesh_5x3-verilator/Vmesh --perfect-mapping
	@echo "Built and ran a 16-endpoint 5x3 mesh network with basic params\n"

mesh-all: mesh-4x4 mesh-5x3
	@echo "Built and ran all Mesh Network test benches\n"


###################################
# Torus Test Benches
###################################
torus-4x4:
	fusesoc --cores-root . run --build --target tb_torus_4x4 tinynocs:src:dv-torus
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_4x4-verilator/Vtorus
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_4x4-verilator/Vtorus --split-endpoints
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_4x4-verilator/Vtorus --perfect-mapping
	@echo "Built and ran a 16-endpoint 4x4 torus network with basic params\n"

torus-5x3:
	fusesoc --cores-root . run --build --target tb_torus_5x3 tinynocs:src:dv-torus
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_5x3-verilator/Vtorus
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_5x3-verilator/Vtorus --split-endpoints
	build/tinynocs_src_dv-torus_0.0.1/tb_torus_5x3-verilator/Vtorus --perfect-mapping
	@echo "Built and ran a 16-endpoint 5x3 torus network with basic params\n"

torus-all: torus-4x4 torus-5x3
	@echo "Built and ran all Torus Network test benches\n"


###################################
# Endpoint Test Benches
###################################
endpoint:
	fusesoc --cores-root . run --build --target tb_endpoint tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_endpoint-verilator/Vendpoint --trace-en --trace-file waveform_endpoint.fst
	@echo "Built and ran Endpoint test bench\n"


###################################
# FIFO Basic Test Benches
###################################
fifo-basic:
	fusesoc --cores-root . run --build --target tb_fifo_basic tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_basic-verilator/Vfifo_basic --trace-en --trace-file waveform_fifo_basic.fst
	@echo "Built and ran Basic FIFO with its default depth\n"

fifo-basic-10:
	fusesoc --cores-root . run --build --target tb_fifo_basic_10 tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_basic_10-verilator/Vfifo_basic --trace-en --trace-file waveform_fifo_basic_10.fst
	@echo "Built and ran Basic FIFO with a depth of 10 entries\n"

fifo-basic-64:
	fusesoc --cores-root . run --build --target tb_fifo_basic_64 tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_basic_64-verilator/Vfifo_basic --trace-en --trace-file waveform_fifo_basic_64.fst
	@echo "Built and ran Basic FIFO with a depth of 64 entries\n"

fifo-basic-all: fifo-basic fifo-basic-10 fifo-basic-64
	@echo "Built and ran all Basic FIFO test benches\n"


###################################
# FIFO Router Test Benches
###################################
fifo-rob:
	fusesoc --cores-root . run --build --target tb_fifo_rob tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_rob-verilator/Vfifo_rob --trace-en --trace-file waveform_fifo_rob.fst
	@echo "Built and ran FIFO Router with its default depth\n"

fifo-rob-10:
	fusesoc --cores-root . run --build --target tb_fifo_rob_10 tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_rob_10-verilator/Vfifo_rob --trace-en --trace-file waveform_fifo_rob_10.fst
	@echo "Built and ran FIFO Router with a depth of 10 entries\n"

fifo-rob-64:
	fusesoc --cores-root . run --build --target tb_fifo_rob_64 tinynocs:src:dv-shared
	build/tinynocs_src_dv-shared_0.0.1/tb_fifo_rob_64-verilator/Vfifo_rob --trace-en --trace-file waveform_fifo_rob_64.fst
	@echo "Built and ran FIFO Router with a depth of 64 entries\n"

fifo-rob-all: fifo-rob fifo-rob-10 fifo-rob-64
	@echo "Built and ran all FIFO Router test benches\n"

###################################
# Utility
###################################
clean:
	rm -rf build waveform*.fst waveform*.fst.hier

clean-synth: clean
	rm -rf scripts/**/runs verilog-*
