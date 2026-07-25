# TCP Expo

**A delay-based TCP congestion control experiment implemented as a Linux kernel module for CS536.**

![Linux kernel 5.15](https://img.shields.io/badge/Linux_kernel-5.15-2F363D?style=flat-square&logo=linux&logoColor=white)
![Ubuntu 22.04](https://img.shields.io/badge/Ubuntu-22.04-E95420?style=flat-square&logo=ubuntu&logoColor=white)
![Flent](https://img.shields.io/badge/testing-Flent-3B82F6?style=flat-square)
![Research prototype](https://img.shields.io/badge/status-research_prototype-6B7280?style=flat-square)

[How it works](#how-it-works) · [Results](#results) · [Kernel module setup](#kernel-module-setup) · [Experiment suite](#experiment-suite) · [Full report](./report/TCP%20Expo%20Report.pdf)

TCP Expo uses round-trip time as an early congestion signal. It compares the current RTT with the lowest RTT observed for the connection, then adjusts congestion-window growth according to how much the RTT has increased. A large increase triggers a small **Negative Pulse** instead of waiting for packet loss.

In the reported 60-second, eight-stream test, Expo reached **112.52 Mbps** total throughput and a **0.9998 Jain's fairness index**. These measurements came from a controlled setup with one bottleneck link and no cross-traffic. They are useful proof-of-concept results, not evidence that Expo outperforms CUBIC, Reno, or BBR in general networks.

## Contents

- [How it works](#how-it-works)
- [Results](#results)
- [Kernel module setup](#kernel-module-setup)
- [Experiment suite](#experiment-suite)
- [Generated output](#generated-output)
- [Repository map](#repository-map)
- [Report](#report)

## How it works

Expo divides RTT inflation into three operating zones:

| Zone | RTT inflation | Response |
| --- | ---: | --- |
| Clean | Below 30% | Grow the congestion window quickly |
| Build | 30–75% | Continue growing, but more carefully |
| Expo event | Above 75% | Apply a Negative Pulse of about 3% |

```mermaid
flowchart TD
    A["Observe current RTT"] --> B["Compare with lowest observed RTT"]
    B --> C{"RTT inflation"}
    C -->|"Below 30%"| D["Clean zone<br/>Grow quickly"]
    C -->|"30–75%"| E["Build zone<br/>Grow carefully"]
    C -->|"Above 75%"| F["Expo event<br/>Trigger Negative Pulse"]
    F --> G["Reduce congestion window<br/>by about 3%"]
    D --> H["Continue control loop"]
    E --> H
    G --> H
    H --> A
```

The module starts with an initial window of 20 segments instead of the default 10. While RTT remains in the clean zone, `clean_rtts` acceleration increases the growth rate over time, up to 16 times the base rate. The 60-second experiments give this acceleration and `rtt_min` aging more time to ramp up than the 20-second runs.

## Results

The experiment suite compared Expo with CUBIC, Reno, and BBR using Flent. It ran both a single TCP upload and an eight-stream upload at 20- and 60-second durations.

> [!IMPORTANT]
> The test environment was small, used a single bottleneck link, and had no cross-traffic. The tables report what happened in that setup only. They do not establish that Expo is better than the other algorithms under broader network conditions.

### 60-second tests

#### Single stream

| Algorithm | Throughput (Mbps) | RTT avg (ms) | Ping avg (ms) |
| --- | ---: | ---: | ---: |
| CUBIC | 100.24 | 38.55 | 34.33 |
| RENO | 97.02 | 37.98 | 33.31 |
| **EXPO** | **96.41** | **39.56** | **35.33** |
| BBR | 84.46 | 45.33 | 40.24 |

#### Eight streams

| Algorithm | Total throughput (Mbps) | Jain's fairness | Ping avg (ms) | Avg RTT (ms) |
| --- | ---: | ---: | ---: | ---: |
| CUBIC | 114.64 | 0.9904 | 48.77 | 53.56 |
| **EXPO** | **112.52** | **0.9998** | **53.63** | **59.69** |
| RENO | 97.19 | 0.9931 | 52.90 | 59.63 |
| BBR | 89.79 | 0.9884 | 50.60 | 57.93 |

Expo finished close to CUBIC in total throughput and recorded the highest fairness value in this table. Its eight flows ranged from 13.68 to 14.43 Mbps.

### 20-second tests

The shorter runs leave less time for `rtt_min` aging and `clean_rtts` acceleration to warm up.

#### Single stream

| Algorithm | Throughput (Mbps) | RTT avg (ms) | Ping avg (ms) |
| --- | ---: | ---: | ---: |
| EXPO | 92.43 | 50.43 | 32.84 |
| BBR | 92.40 | 48.47 | 33.49 |
| CUBIC | 91.28 | 40.80 | 27.08 |
| RENO | 90.25 | 42.53 | 26.83 |

#### Eight streams

| Algorithm | Total throughput (Mbps) | Jain's fairness | Ping avg (ms) | Avg RTT (ms) |
| --- | ---: | ---: | ---: | ---: |
| RENO | 98.71 | 0.9810 | 36.46 | 58.07 |
| CUBIC | 97.80 | 0.8498 | 37.76 | 63.19 |
| EXPO | 83.41 | 0.9682 | 45.03 | 72.50 |
| BBR | 77.32 | 0.9935 | 37.62 | 59.89 |

Expo led the 20-second single-stream table by 0.03 Mbps over BBR. In the eight-stream run, it fell behind Reno and CUBIC in total throughput. Its 0.9682 fairness score was above CUBIC's 0.8498 and below Reno's 0.9810 and BBR's 0.9935.

## Kernel module setup

The project used Ubuntu 22.04 and Linux kernel source version 5.15.0.

### Prerequisites

```bash
sudo apt update
sudo apt install -y \
  build-essential libncurses-dev libelf-dev libssl-dev \
  bison flex pkg-config dwarves

sudo apt install -y linux-source-5.15.0
```

Extract the kernel source:

```bash
cd /usr/src
sudo tar xf linux-source-5.15.0.tar.bz2
sudo chown -R $USER:$USER linux-source-5.15.0
```

### Connect Expo to the kernel tree

This is a one-time setup.

1. Inside the `if TCP_CONG_ADVANCED` block in `net/ipv4/Kconfig`, add:

   ```text
   source "net/ipv4/tcp_expo/Kconfig.fragment"
   ```

2. In `net/ipv4/Makefile`, add:

   ```makefile
   obj-$(CONFIG_TCP_EXPO) += tcp_expo/
   ```

3. Open the kernel configuration:

   ```bash
   make menuconfig
   ```

4. Go to `Networking support → Networking options → TCP: advanced congestion control → TCP Expo congestion control`, then select `<M>`.

5. From the kernel source root, prepare the build:

   ```bash
   make oldconfig
   make prepare
   make modules_prepare
   ```

### Build, load, and select Expo

> [!WARNING]
> `build.sh` unloads the running module. That unload step terminates active TCP connections, including the SSH connection used to run it. Be ready to reconnect before starting the build.

Set `LOCAL_DIR` in `build.sh` to the location of the `tcp_expo` source, then run:

```bash
./build.sh
```

After reconnecting, load the compiled module and select Expo:

```bash
./change.sh
```

Check the active congestion control algorithm:

```bash
sysctl net.ipv4.tcp_congestion_control
```

## Experiment suite

Install Flent, iperf3, and netperf:

```bash
sudo apt install -y flent iperf3 netperf
```

The Ubuntu package can contain an older Flent version that lacks features used by this suite. If needed, install a newer version:

```bash
pip3 install --user flent
```

The original tests used a netserver supplied for the course on control port `4444`. `run_flent_tests.sh` loops through Reno, BBR, CUBIC, and Expo, then runs:

- `flent tcp_upload` for a single stream
- `flent tcp_8up` for eight streams
- Socket-stat capture with `--socket-stats`
- Throughput, congestion-window, and RTT plot generation

Set the duration at the top of the script. The reported long run used `DURATION=60`.

```bash
./run_flent_tests.sh
```

```mermaid
flowchart LR
    A["Select algorithm<br/>Reno · BBR · CUBIC · Expo"] --> B{"Flent workload"}
    B -->|"1 stream"| C["tcp_upload"]
    B -->|"8 streams"| D["tcp_8up"]
    C --> E["Capture socket stats"]
    D --> E
    E --> F["Generate throughput,<br/>cwnd, and RTT plots"]
    F --> G["Run generate_comparison.py"]
    G --> H["Write comparison CSVs"]
```

To rebuild the comparison CSVs without rerunning the network tests:

```bash
python3 generate_comparison.py
```

## Generated output

The comparison script writes three CSV files and groups plots by algorithm and stream count:

```text
plots/
  single_stream_comparison.csv
  multi_stream_comparison.csv
  multi_stream_per_flow.csv
  reno/
    1tcp/   (throughput.png, cwnd.png, rtt.png)
    8tcp/   (throughput.png, cwnd.png, rtt.png, diagnosis.png)
  bbr/
    1tcp/
    8tcp/
  cubic/
    1tcp/
    8tcp/
  expo/
    1tcp/
    8tcp/
```

## Repository map

| Path | Purpose |
| --- | --- |
| `tcp_expo/` | TCP Expo source used by the kernel build |
| `build.sh` | Syncs the source, compiles the module, and unloads the running version |
| `change.sh` | Loads the compiled module and selects Expo |
| `run_flent_tests.sh` | Runs the algorithm/workload matrix and generates plots |
| `generate_comparison.py` | Builds the comparison CSV files from test results |
| `report/TCP Expo Report.pdf` | Detailed experiments and analysis |

## Report

The [TCP Expo Report](./report/TCP%20Expo%20Report.pdf) contains the detailed experiment setup and analysis behind this repository.
