#!/bin/bash
set -e

# Configuration
HOST="100.53.68.244"
DURATION=60
PLOTS_BASE="/home/hw3/plots"

# Colors for output
GREEN='\033[0;32m'
BLUE='\033[0;34m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

echo -e "${BLUE}========================================${NC}"
echo -e "${BLUE}  Flent TCP Congestion Control Test${NC}"
echo -e "${BLUE}========================================${NC}"
echo ""

# Clean previous results
echo -e "${YELLOW}[*] Cleaning previous test results...${NC}"
rm -rf "${PLOTS_BASE}/reno" "${PLOTS_BASE}/expo" "${PLOTS_BASE}/bbr" "${PLOTS_BASE}/cubic"
echo -e "${GREEN}    ✓ Cleaned${NC}"
echo ""

# Function to run test for a specific congestion control
run_test() {
    local cong=$1
    local plot_dir="${PLOTS_BASE}/${cong}"
    
    echo -e "${GREEN}[*] Testing ${cong}...${NC}"
    
    # Create plot directory
    mkdir -p "$plot_dir"
    cd "$plot_dir"
    
    # Set congestion control
    echo -e "${YELLOW}    Setting congestion control to ${cong}${NC}"
    sudo sysctl -w net.ipv4.tcp_congestion_control=$cong >/dev/null
    
    # Run flent test
    echo -e "${YELLOW}    Running tcp_8up test (${DURATION}s)...${NC}"
    flent tcp_8up -H $HOST -l $DURATION \
        --socket-stats \
        -t "${cong^^} - 8 Stream Stress Test" \
        -o "${cong}_full_load.flent.gz"
    
    echo -e "${GREEN}    ✓ Test complete${NC}"
    echo ""
}

# Function to generate plots
generate_plots() {
    local cong=$1
    local plot_dir="${PLOTS_BASE}/${cong}"
    
    echo -e "${GREEN}[*] Generating plots for ${cong}...${NC}"
    cd "$plot_dir"
    
    # Throughput plot
    echo -e "${YELLOW}    → throughput.png${NC}"
    MPLBACKEND=Agg flent -i ./tcp_8up-*.flent.gz \
        -p upload \
        --figure-width 14 --figure-height 8 \
        --legend-placement "right" \
        -o throughput.png 2>/dev/null
    
    # CWND plot
    echo -e "${YELLOW}    → cwnd.png${NC}"
    MPLBACKEND=Agg flent -i ./tcp_8up-*.flent.gz \
        -p tcp_cwnd \
        --figure-width 14 --figure-height 8 \
        --legend-placement "right" \
        -o cwnd.png 2>/dev/null
    
    # RTT plot
    echo -e "${YELLOW}    → rtt.png${NC}"
    MPLBACKEND=Agg flent -i ./tcp_8up-*.flent.gz \
        -p tcp_rtt \
        --figure-width 14 --figure-height 8 \
        --legend-placement "right" \
        -o rtt.png 2>/dev/null
    
    # Combined diagnosis plot
    echo -e "${YELLOW}    → diagnosis.png${NC}"
    MPLBACKEND=Agg flent -i ./tcp_8up-*.flent.gz \
        -p upload_with_ping_and_tcp_rtt \
        --figure-width 18 --figure-height 10 \
        --legend-placement "upper right" \
        -o diagnosis.png 2>/dev/null
    
    echo -e "${GREEN}    ✓ Plots generated in ${plot_dir}/${NC}"
    echo ""
}

# Main execution
echo -e "${BLUE}Step 1: Running Tests${NC}"
echo "-----------------------------------"

# Test Reno
run_test "reno"

# Test BBr
run_test "bbr"

# Test Cubic
run_test "cubic"

# Test Expo
run_test "expo"

echo -e "${BLUE}Step 2: Generating Plots${NC}"
echo "-----------------------------------"

# Generate plots for Reno
generate_plots "reno"

# Generate plots for BBr
generate_plots "bbr" 

# Generate plots for Cubic
generate_plots "cubic"

# Generate plots for Expo
generate_plots "expo"

echo -e "${GREEN}========================================${NC}"
echo -e "${GREEN}  All tests complete!${NC}"
echo -e "${GREEN}========================================${NC}"
echo ""
echo "Results:"
echo "  Reno: ${PLOTS_BASE}/reno/"
echo "  BBR: ${PLOTS_BASE}/bbr/"
echo "  Cubic: ${PLOTS_BASE}/cubic/"
echo "  Expo: ${PLOTS_BASE}/expo/"
echo ""
echo "Generated plots:"
echo "  - throughput.png (upload throughput over time)"
echo "  - cwnd.png (congestion window over time)"
echo "  - rtt.png (round-trip time over time)"
echo "  - diagnosis.png (combined view)"
echo ""
