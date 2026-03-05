### TCP Expo Congestion Control

---

#### Prerequisites

```
sudo apt update
sudo apt install -y \
  build-essential libncurses-dev libelf-dev libssl-dev \
  bison flex pkg-config dwarves

sudo apt install -y linux-source-5.15.0
```

Then extract the kernel source:

```
cd /usr/src
sudo tar xf linux-source-5.15.0.tar.bz2
sudo chown -R $USER:$USER linux-source-5.15.0
```

---

#### Kernel tree setup (one-time)

These steps wire the module into the kernel build system. Only need to do this once.

1. Edit `net/ipv4/Kconfig` — inside the `if TCP_CONG_ADVANCED` block, add:

```
source "net/ipv4/tcp_expo/Kconfig.fragment"
```

2. Edit `net/ipv4/Makefile` — add:

```
obj-$(CONFIG_TCP_EXPO) += tcp_expo/
```

3. Enable the module in menuconfig:

```
make menuconfig
```

Go to `Networking support → Networking options → TCP: advanced congestion control → TCP Expo congestion control` and select `<M>`.

4. Prepare the kernel build (from kernel source root):

```
make oldconfig
make prepare
make modules_prepare
```

---

#### Building and loading

We have two scripts that handle building and loading so you don't have to do it manually.

**`build.sh`** — syncs the source into the kernel tree, compiles the module, and unloads the old version. Heads up: this kills active TCP connections since it has to remove the running module, so you'll need to reconnect SSH after.

Make sure to change LOCAL_DIR to where the tcp_expo source is.

```
./build.sh
```

**`change.sh`** — loads the compiled module and switches the system to use expo. Run this after reconnecting.

```
./change.sh
```

You can verify it's active with:

```
sysctl net.ipv4.tcp_congestion_control
```

---

#### Running the flent tests

We need flent and iperf3 installed. The test server was netserver on control port 4444 provided by the Professor.

```
sudo apt install -y flent iperf3 netperf 
```

(Make sure that flent is on the last version — the one in apt is old and doesn't have some features we use. You can install from pip if needed: `pip3 install --user flent`.)

`run_flent_tests.sh` runs everything automatically: it loops through reno, bbr, cubic, and expo, runs both a single-stream (`tcp_upload`) and 8-stream (`tcp_8up`) test for each, generates throughput/cwnd/rtt plots, and builds comparison CSVs.

```
./run_flent_tests.sh
```

The duration is set at the top of the script (`DURATION=60` for 60 seconds). We found that 60 seconds gives expo enough time to converge — shorter tests (20s) don't let the `rtt_min` aging and `clean_rtts` acceleration ramp up fully.

Each test does:
- Sets the congestion control via `sysctl`
- Runs `flent tcp_upload` (single stream) or `flent tcp_8up` (8 streams) against the test server
- Captures socket stats (`--socket-stats`) for cwnd/rtt data
- Generates `.png` plots for throughput, cwnd, and rtt

After all tests finish, `generate_comparison.py` runs and produces three CSVs in `plots/`:
- `single_stream_comparison.csv` — throughput, rtt, ping, cwnd per algorithm
- `multi_stream_comparison.csv` — total throughput, Jain's fairness index, ping per algorithm  
- `multi_stream_per_flow.csv` — per-flow breakdown for the 8-stream test

You can also regenerate the CSVs anytime without re-running tests:

```
python3 generate_comparison.py
```

Output structure:

```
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

