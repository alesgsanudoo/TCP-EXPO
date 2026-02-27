/*
 * TCP EXPO: Phase-Space Trajectory Mapping (PSTM) Edition
 *
 * OVERVIEW
 * --------
 * This is a custom Linux kernel TCP congestion control algorithm for CS536 Networks. 
 * The classic algorithms (Reno, CUBIC) react to *packet loss* as the primary
 * signal of congestion. We have designed EXPO instead watches RTT growth, the delay *
 * signal to detect and respond to congestion earlier, before the buffer overflows and
 * packets are dropped.
 *
 * WHAT IS HRC (High-RTT Congestion)?
 * ------------------------------------
 * HRC tells us that the condition where the Round-Trip Time (RTT) is inflated well
 * above the true propagation delay of the link, because intermediate router
 * buffers are filling up. This is also called "bufferbloat.", which we realized after 
 * testing through flent. The network is not
 * yet dropping packets, but it IS really congested; data is piling up in queues. This 
 * is one of the reasons we had to do the Negative Pulse, to try to fix this issue of 
 * queing delay. We went from 5000ms to almost 130ms of delay when we were doing the 
 * flent tests, which is really amazing, but getting the most throughput.
 * 
 * Classic loss-based algorithms (Reno/CUBIC) don't care of HRC. They keep
 * increasing CWND until a packet is dropped, which can take hundreds of
 * milliseconds of unnecessary delay. EXPO detects HRC early by monitoring
 * *momentum* (the ratio of RTT inflation to CWND size) and throttles growth
 * before the buffer completely fills.
 *
 * WHAT IS PSTM (Phase-Space Trajectory Mapping)?
 * -----------------------------------------------
 * We came up with help of AI idea of reating CWND as a single number to increment, it * treats the connection as a point moving through a 2D phase space defined by (CWND, 
 * RTT). The trajectory of this point reveals the "momentum" of the connection, 
 * whether it's accelerating smoothly, hitting friction from queuing delay, or 
 * spiraling into an HRC event.
 *
 * By watching how RTT changes *relative* to CWND growth, we made EXPO so that it can 
 * classify the connection's trajectory:
 *   - Low momentum  → RTT is stable, CWND growth is healthy. Accelerate.
 *   - High momentum → RTT is rising faster than CWND growth warrants. Slow down.
 *   - Expo event → RTT has spiked suddenly; the buffer is saturated.
 *                     Apply a Negative Pulse (shrink CWND by 1) to probe relief.
 *
 * THREE OPERATIONAL PHASES
 * ------------------------
 * Phase 1 – Exponential Slow Start:
 *   CWND grows rapidly (doubling each RTT) until it reaches half of ssthresh.
 *   This quickly fills an empty pipe.
 *
 * Phase 2 – PSTM Avoidance (the main optimization):
 *   Once past Phase 1, the algorithm enters PSTM-guided avoidance. Growth rate
 *   depends on real-time momentum measurement. This replaces the
 *   "additive increase" of Reno with an adaptive, trajectory policy.
 *
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <net/tcp.h>

/*
 * struct tcp_expo_data
 * --------------------
 * Per-connection private state stored by the kernel for each socket using
 * this congestion algorithm. The kernel allocates this via inet_csk_ca(sk)
 * and it lives for the lifetime of the TCP connection.
 *
 * clean_rtts:
 *   A counter of consecutive RTTs that passed without an expo event.
 *   Used as an acceleration multiplier — the longer the connection has been
 *   clean, the more aggressively EXPO accelerates CWND growth. Resets to 0
 *   whenever a Negative Pulse fires or ssthresh is recalculated (on loss).
 *
 * rtt_min:
 *   The lowest RTT ever observed on this connection, in microseconds (us).
 *   This represents the "physical baseline", the propagation delay of the
 *   link with empty buffers. It is used as the zero-point for momentum
 *   calculations. Any RTT above rtt_min indicates queuing delay is present.
 *
 * momentum:
 *   A signed 32-bit integer representing RTT inflation relative to CWND size.
 *   Computed as: (1024 * (srtt - rtt_min)) / snd_cwnd
 *   Scaled by 1024 to preserve precision in integer-only arithmetic.
 *   - momentum == 0   → no queuing delay at all (ideal)
 *   - momentum < 200  → packets are being returned quickly, healthy growth
 *   - momentum > 800  → high queuing delay, bufferbloat likely → expo event
 *
 * expo_event:
 *   Boolean flag (0 or 1). Set to 1 when momentum exceeds the critical
 *   threshold of 800. Triggers the Negative Pulse on the next call to
 *   tcp_expo_pstm_avoid(). Cleared after the pulse fires.
 */
struct tcp_expo_data {
    u32 clean_rtts;
    u32 rtt_min;
    s32 momentum;
    u8  expo_event;
};


/* =========================================================================
 * TRAJECTORY ANALYSIS
 * =========================================================================
 *
 * tcp_expo_update_trajectory() is called every time an ACK is processed.
 * It updates the connection's momentum reading and sets expo_event if
 * the trajectory has become unstable, high delay. This acts as a Panic Button that 
 * tells the rest of the code to trigger a Negative Pulse (dropping one packet) to save 
 * the connection from crashing.
 */

static void tcp_expo_update_trajectory(struct sock *sk)
{
    struct tcp_sock *tp = tcp_sk(sk);
    struct tcp_expo_data *ed = inet_csk_ca(sk);

    /*
     * srtt_us is the kernel's smoothed RTT estimate, stored as (RTT * 8)
     * in microseconds to avoid floating-point. Right-shifting by 3 (>> 3)
     * recovers the actual smoothed RTT in microseconds.
     *
     * When a new RTT sample comes in, the kernel only lets it change the "Average" by 
	 * a small percentage (usually 1/8th). (Used by CUBIC, BBR)
	 * It filters out the "noise" so the algorithm only responds to real traffic jams.
     */
    u32 srtt = tp->srtt_us >> 3;

    /*
     * STEP 1: Update rtt_min
     *
     * On the first ACK (rtt_min == 0) or whenever a new lower RTT is seen,
     * update rtt_min. This baseline drifts down over time if the path
     * becomes less congested, but never go up.
     *
     */
    if (ed->rtt_min == 0 || srtt < ed->rtt_min)
        ed->rtt_min = srtt;

    /*
     * STEP 2: Compute momentum (the "how bad is the network delay").
     *
     * Momentum = (1024 * RTT_inflation) / CWND
     *
     * where RTT_inflation = srtt - rtt_min (how much queuing delay is
     * present above the physical propagation minimum).
     *
     * WHY we are dividing by CWND?
     *   A large CWND filling the buffer causes some queuing.
     *   What matters is whether the RTT inflation is disproportionate
     *   to the amount of data moving. If RTT is growing much faster
     *   than CWND is growing, the buffer is getting into saturation.
     *
     * WHY scale by 1024?
     *   Linux kernel code avoids floating point. Scaling by 1024 before the
     *   integer divide preserves two implied decimal places, giving the
     *   momentum value enough resolution to distinguish < 200 from > 800.
     *
     * Guard: only compute when snd_cwnd > 0 to avoid divide-by-zero.
     */
    if (tp->snd_cwnd > 0) {
        ed->momentum = (1024 * (srtt - ed->rtt_min)) / tp->snd_cwnd;
    }

    /*
     * STEP 3: Expo detection.
     *
     * If momentum > 800, the RTT inflation is so large to CWND that
     * we are almost sure that we are in an HRC state — the
     * network buffer is filling up. This is our "expo event" signal, the red flag that 
	 * tells us to fire the Negative Pulse on the next ACK cycle.
     *
     * Threshold of 800 (with the 1024 scaling factor) means:
     *   RTT_inflation > (800/1024) * CWND ≈ 0.78 * CWND (in microseconds)
     *
     * Setting expo_event = 1 signals tcp_expo_pstm_avoid() to fire
     * the Negative Pulse on the very next ACK-processing cycle.
     */
    if (ed->momentum > 800) {
        ed->expo_event = 1;
    }
}


/* =========================================================================
 * PHASE 2: PSTM AVOIDANCE
 * =========================================================================
 *
 * tcp_expo_pstm_avoid() is the heart of the algorithm. It is called once
 * the connection has exited slow start and entered the PSTM-guided
 * congestion avoidance phase.
 *
 * Parameters:
 *   sk    – the socket (connection) being managed
 *   acked – the number of newly acknowledged bytes in this ACK event
 */
static void tcp_expo_pstm_avoid(struct sock *sk, u32 acked)
{
    struct tcp_sock *tp = tcp_sk(sk);
    struct tcp_expo_data *ed = inet_csk_ca(sk);

    /*
     * The current CWND. We use this as the "window size" divisor
     * in the fractional increment logic below, so we want the value at
     * the start of this ACK event, not a value that may change mid-function.
     */
    u32 window_size = tp->snd_cwnd;

    /* Refresh the momentum and expo events (an expo event is when we go from smooth to chaotic traffic) readings. */
    tcp_expo_update_trajectory(sk);

    /*
     * -----------------------------------------------------------------------
     * NEGATIVE PULSE: Single-packet CWND reduction
     * -----------------------------------------------------------------------
     *
     * If an expo event event was flagged (momentum > 800), we do NOT halve CWND
     * like Reno/CUBIC would on a loss event. Instead, we subtract exactly 1
     * packet. This is a deliberate, try to test the network:
     *
     *   - One packet less in flight reduces the queue by a tiny amount. (This was our * 	 deseparte attempt to fix our issue of queing delay while doing flent tests)  
	 * 	   In order to see if its responsive or saturated.
	 * 
     *   - If the RTT drops on the next sample when removing one, the buffer was 
	 * 	   sensitive to that single packet, the network is near its saturation point, 	
	 * 	   here we will know that we can't continue growing and we need to be more careful
	 * 
	 * 	   is we are going to start panicking. At this point
	 *
     *   - If RTT does not drop, the next trajectory update will detect it
     *     and fire another pulse. Because the RTT is still high, the next time the 	
	 * 	   code checks the "Trajectory," it will see that the Momentum is still over 
	 * 	   800. It will fire another Negative Pulse, dropping one more packet.
     *
     * The minimum CWND floor of 4 when the protocol breaks so badly it can't fix  	
	 * itself  to near-zero in the presence of sustained high latency.
     *
     * After the pulse:
     *   - expo_event is cleared so we don't fire twice.
     *   - clean_rtts is reset so the acceleration counter starts fresh.
     *   - We return immediately, skipping the normal growth logic for this
     *     ACK event (the CWND adjustment is already done).
     */
    if (ed->expo_event) {
        if (tp->snd_cwnd > 4)
            tp->snd_cwnd--;
        ed->expo_event = 0;
        ed->clean_rtts = 0;
        return;
    }

    /*
     * -----------------------------------------------------------------------
     * ACCELERATION: Our Phase-aware CWND growth
     * -----------------------------------------------------------------------
     *
     * Growth rate is determined by the current momentum reading:
     *
     * LOW MOMENTUM (< 200):
     *   Our packets are returning quickly, RTT is stable, buffers are not filling
     *   up. We can will try to grow aggressively. The acceleration factor
     *   starts at 1 and increases with clean_rtts (the number of RTTs that
     *   have passed without an expo event. So we will use this as a "learning"
     *   effect: the longer the connection has been clean, the more confident
     *   that EXPO is that the path can support faster growth. We have set the cap of 8x
     *   so that it prevents unbounded acceleration that would overshoot the bottleneck.
     *
     *   Formula: accel = 1 + (clean_rtts >> 4)
     *     clean_rtts >> 4 means accel increases by 1 for every 16 clean RTTs.
     *     Cap: accel = min(accel, 8)
     *
     * HIGH MOMENTUM (>= 200):
     *   Our packets are returning slow; We think that some queuing delay is present.
     *   So here, we switch to sub-linear growth: accel = 0 for the normal fast-path,
     *   but with a fallback counter (snd_cwnd_cnt) that adds 1 packet every
     *   2 RTTs. This is half the growth rate of Reno's additive increase
     *   (which adds 1 packet per RTT). We thought that the network is not yet
     *   in that bad (momentum < 800, no expo event), but it is telling us 
     *   that the buffer is getting tight. So having this gentle growth allows us to find the
     *   capacity ceiling without triggering a full HRC event.
     */
    u32 accel;
    if (ed->momentum < 200) {
        accel = 1 + (ed->clean_rtts >> 4);
        if (accel > 8) accel = 8;
    } else {
        /*
         * High queing delay slow path.
         * snd_cwnd_cnt is the kernel's standard fractional CWND accumulator.
         * We accumulate into it and only increment snd_cwnd when it exceeds
         * 2 * window_size (after 2 full RTTs of acknowledgement), then
         * reset the counter and return immediately from this branch.
         */
        accel = 0;
        if (tp->snd_cwnd_cnt > window_size * 2) {
            tp->snd_cwnd++;
            tp->snd_cwnd_cnt = 0;
        }
    }

    /*
     * FRACTIONAL INCREMENT (low-momentum path only):
     *
     * snd_cwnd_cnt accumulates (acked * accel) on each ACK. Once it exceeds
     * window_size, we have logically received enough acknowledgement to
     * justify increasing CWND. The integer division delta = cnt / window_size
     * allows multi-packet increments when accel is high (accel=8 means
     * we can increment CWND by up to 8 in a single burst of ACKs). The
     * remainder is kept in snd_cwnd_cnt so fractional progress is not lost.
     *
     * When accel == 0 (high-momentum branch above already returned), this
     * block is still reached but adds nothing, since accel=0 means
     * snd_cwnd_cnt += acked * 0 == no change.
     */
    tp->snd_cwnd_cnt += acked * accel;

    if (tp->snd_cwnd_cnt >= window_size) {
        u32 delta = tp->snd_cwnd_cnt / window_size;
        tp->snd_cwnd_cnt -= delta * window_size;
        tp->snd_cwnd += delta;
        /*
         * Increment clean_rtts only when CWND actually grows. This ensures
         * the acceleration counter reflects "cleans" RTTs, not idle ones.
         */
        ed->clean_rtts++;
    }

    /*
     * Hard clamp: never exceed snd_cwnd_clamp, the kernel-enforced absolute
     * maximum (set by the receive window advertised by the remote host, or
     * by sysctl tcp_max_ssthresh). (This comes from the reno code)
     */
    tp->snd_cwnd = min(tp->snd_cwnd, tp->snd_cwnd_clamp);
}


/* =========================================================================
 * LOSS RESPONSE: tcp_expo_ssthresh
 * =========================================================================
 *
 * Called when the kernel detects a loss event (timeout or 3 duplicate ACKs).
 * Must return the new slow-start threshold (ssthresh), the CWND value at
 * which the connection should switch from exponential slow-start back into
 * congestion avoidance after the recovery.
 *
 * This implementation is bit more aggressive than normal Reno (which
 * uses CWND/2). We cut by 12.5% (1/8) instead of 50%, keeping more CWND
 * intact after loss. We thought that EXPO's trajectory monitoring should have
 * already backed off via Negative Pulses before a true loss occurs, so when
 * a loss does happen it is likely a temporary event.
 *
 * Formula: ssthresh = max(snd_cwnd - snd_cwnd/8, 2)
 *
 * clean_rtts is reset here so that acceleration rebuilds from scratch after
 * the recovery period, just as it does after a Negative Pulse.
 */
static u32 tcp_expo_ssthresh(struct sock *sk)
{
    const struct tcp_sock *tp = tcp_sk(sk);
    struct tcp_expo_data *ed = inet_csk_ca(sk);
    ed->clean_rtts = 0;
    return max(tp->snd_cwnd - (tp->snd_cwnd >> 3U), 2U);
}


/* =========================================================================
 * MAIN CONGESTION AVOIDANCE ENTRY POINT: tcp_expo_cong_avoid
 * =========================================================================
 *
 * This is the function registered with the kernel and called on every
 * incoming ACK. 
 *
 * Parameters:
 *   sk    – the socket
 *   ack   – the ACK number received (unused here, passed for API compatibility)
 *   acked – the number of bytes newly acknowledged by this ACK
 */
void tcp_expo_cong_avoid(struct sock *sk, u32 ack, u32 acked)
{
    struct tcp_sock *tp = tcp_sk(sk);

    /*
     * is_cwnd_limited: kernel flag that is true only when the sender is
     * actually constrained by CWND (there is more data to send than
     * CWND allows). If the application is not sending enough to fill the
     * window, growing CWND has no effect and we should not inflate it
     * artificially.
     */
    if (!tcp_sk(sk)->is_cwnd_limited) return;

    /*
     * PHASE 1 — Exponential Slow Start
     * ----------------------------------
     * During slow start, CWND grows by the number of newly ACKed bytes
     * each RTT, doubling each RTT. This rapidly fills an
     * empty pipe without waiting for multiple RTTs.
     *
     * We use "ssthresh >> 1" (half of ssthresh) as the Phase 1 ceiling,
     * rather than ssthresh itself. This gives PSTM avoidance a longer
     * way to operate before approaching the expected capacity limit,
     * allowing cleaner momentum measurements.
     *
     * Once CWND reaches half of ssthresh, we fall through to Phase 2.
     */
    if (tp->snd_cwnd < (tp->snd_ssthresh >> 1)) {
        tp->snd_cwnd = min(tp->snd_cwnd + acked, tp->snd_ssthresh >> 1);
        return;
    }

    /*
     * PHASE 2 — PSTM Avoidance
     * -------------------------
     * Full trajectory congestion avoidance. See tcp_expo_pstm_avoid()
     * above for the complete description of momentum-based growth and the
     * Negative Pulse mechanism.
     */
    tcp_expo_pstm_avoid(sk, acked);
}


/* =========================================================================
 * CONNECTION INITIALIZATION: tcp_expo_init
 * =========================================================================
 *
 * Called when a new TCP connection begins using this congestion algorithm.
 * Resets all per-connection EXPO state to clean initial values.
 *
 * snd_cwnd is set to 20 segments as the initial window. The standard Linux
 * default is 10. Using 20 here gives us faster ramp-up on high-BDP
 * links. The Phase-Space Trajectory Mapping monitoring will quickly detect
 * if 20 is too aggressive and apply a Negative Pulse to correct it.
 */
static void tcp_expo_init(struct sock *sk)
{
    struct tcp_expo_data *ed = inet_csk_ca(sk);
    tcp_sk(sk)->snd_cwnd = 20;
    ed->clean_rtts = 0;
    ed->rtt_min = 0;      /* Will be set on the first ACK */
    ed->momentum = 0;
    ed->expo_event = 0;
}


/* =========================================================================
 * KERNEL REGISTRATION
 * =========================================================================
 *
 * tcp_expo is the ops struct that tells the kernel how to call into this
 * module. The .name field is the string used to activate this algorithm
 * (e.g. "sysctl -w net.ipv4.tcp_congestion_control=expo").
 *
 * Note: .undo_cwnd is not registered here. The kernel will fall back to
 * its default undo behavior if a
 * spurious retransmission is detected via TCP SACK or D-SACK. This is
 * acceptable for EXPO since its Negative Pulse mechanism already prevents
 * over-aggressive CWND cuts.
 */
static struct tcp_congestion_ops tcp_expo = {
    .name       = "expo",
    .init       = tcp_expo_init,
    .owner      = THIS_MODULE,
    .ssthresh   = tcp_expo_ssthresh,
    .cong_avoid = tcp_expo_cong_avoid,
};

static int __init tcp_expo_register(void)
{
    return tcp_register_congestion_control(&tcp_expo);
}

static void __exit tcp_expo_unregister(void)
{
    tcp_unregister_congestion_control(&tcp_expo);
}

module_init(tcp_expo_register);
module_exit(tcp_expo_unregister);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("TCP EXPO: The Momentum Engine");