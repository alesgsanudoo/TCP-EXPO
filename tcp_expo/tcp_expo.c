/*
 * TCP Expo congestion control (Reno-based)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <net/tcp.h>

/*
 * Per-connection state for TCP Expo.
 * clean_rtts: number of consecutive RTTs (window fills) without loss.
 *             Used to accelerate congestion avoidance growth over time.
 */
struct tcp_expo_data {
	u32 clean_rtts;
};

static inline bool tcp_expo_in_slow_start(const struct tcp_sock *tp);
static inline bool tcp_expo_in_phase1(const struct tcp_sock *tp);
static inline bool tcp_expo_in_phase2(const struct tcp_sock *tp);
static inline bool tcp_expo_is_cwnd_limited(const struct sock *sk);
u32 tcp_expo_phase1(struct tcp_sock *tp, u32 acked);
void tcp_expo_phase2(struct tcp_sock *tp, u32 acked);
void tcp_expo_cong_avoid_phase(struct sock *sk, struct tcp_sock *tp, u32 acked);


/*
 * Check if we're congestion window limited for TCP Expo.
 */
static inline bool tcp_expo_is_cwnd_limited(const struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);

	if (tp->is_cwnd_limited)
		return true;

	/* If in slow start, ensure cwnd grows to twice what was ACKed. */
	if (tcp_expo_in_slow_start(tp))
		return tp->snd_cwnd < 2 * tp->max_packets_out;

	return false;
}

/*
 * Check if we're in slow start phase (Phase 1 or Phase 2).
 */
static inline bool tcp_expo_in_slow_start(const struct tcp_sock *tp)
{
	return tp->snd_cwnd < tp->snd_ssthresh;
}

/*
 * Phase 1: Exponential slow start.
 * Active when cwnd < ssthresh/2.
 * Growth: +1 per ACK → doubles cwnd per RTT.
 */
static inline bool tcp_expo_ss_phase1(const struct tcp_sock *tp)
{
	return tp->snd_cwnd < (tp->snd_ssthresh >> 1);
}

/*
 * Phase 2: Incremental slow start.
 * Active when ssthresh/2 <= cwnd < ssthresh.
 * Growth: +1 per RTT (linear).
 */
static inline bool tcp_expo_ss_phase2(const struct tcp_sock *tp)
{
	return tp->snd_cwnd >= (tp->snd_ssthresh >> 1) &&
	       tp->snd_cwnd < tp->snd_ssthresh;
}

/*
 * Phase 1 (Exponential Slow Start):
 *   Grow cwnd by number of ACKed packets, capped at ssthresh/2.
 *   Returns leftover acked packets to be handled by Phase 2.
 */
u32 tcp_expo_phase1(struct tcp_sock *tp, u32 acked)
{
	u32 midpoint = tp->snd_ssthresh >> 1;
	u32 cwnd = min(tp->snd_cwnd + acked, midpoint);

	acked -= cwnd - tp->snd_cwnd;
	tp->snd_cwnd = min(cwnd, tp->snd_cwnd_clamp);

	return acked;
}

/*
 * Phase 2 (Incremental Slow Start):
 *   Linear growth: +1 cwnd per RTT.
 *   Uses snd_cwnd_cnt to count ACKs until a full window's worth is reached.
 */
void tcp_expo_phase2(struct tcp_sock *tp, u32 acked)
{
	u32 window_size = tp->snd_cwnd;

	tp->snd_cwnd_cnt += acked;

	if (tp->snd_cwnd_cnt >= window_size) {
		u32 delta = tp->snd_cwnd_cnt / window_size;
		tp->snd_cwnd_cnt -= delta * window_size;
		tp->snd_cwnd += delta;
	}

	// Cap cwnd at ssthresh so we don't skip into CA territory
	tp->snd_cwnd = min(tp->snd_cwnd, tp->snd_ssthresh);
	tp->snd_cwnd = min(tp->snd_cwnd, tp->snd_cwnd_clamp);
}

/*
 * Phase 3 (Accelerating Congestion Avoidance):
 *   Base growth: +1 cwnd per RTT (same as Reno).
 *   Bonus: the longer we go without loss, the faster we grow.
 *   Growth per RTT = 1 + (clean_rtts / 16)
 *     - RTTs 0-15:  +1/RTT  (standard linear)
 *     - RTTs 16-31: +2/RTT  (accelerating)
 *     - RTTs 32-47: +3/RTT  (faster)
 *     - etc.
 *   This rewards stable connections — ideal for streaming.
 */
void tcp_expo_cong_avoid_phase(struct sock *sk, struct tcp_sock *tp, u32 acked)
{
	struct tcp_expo_data *ed = inet_csk_ca(sk);
	u32 window_size = tp->snd_cwnd;

	// Acceleration factor: grows by 1 for every 16 clean RTTs
	u32 accel = 1 + (ed->clean_rtts >> 4);

	// Cap acceleration at 8x to prevent runaway growth
	if (accel > 8)
		accel = 8;

	tp->snd_cwnd_cnt += acked * accel;

	if (tp->snd_cwnd_cnt >= window_size) {
		u32 delta = tp->snd_cwnd_cnt / window_size;
		tp->snd_cwnd_cnt -= delta * window_size;
		tp->snd_cwnd += delta;

		// Each time we grow cwnd, count as a clean RTT
		ed->clean_rtts++;
	}

	tp->snd_cwnd = min(tp->snd_cwnd, tp->snd_cwnd_clamp);
}

// ack: the sequence number of the ACK received
// acked: the number of packets acknowledged by this ACK
void tcp_expo_cong_avoid(struct sock *sk, u32 ack, u32 acked)
{
	struct tcp_sock *tp = tcp_sk(sk);

	// Don't grow cwnd if we're not sending enough to fill the window
	if (!tcp_expo_is_cwnd_limited(sk))
		return;

	/* ── Phase 1: Exponential slow start (cwnd < ssthresh/2) ── */
	if (tcp_expo_ss_phase1(tp)) {
		acked = tcp_expo_phase1(tp, acked);
		if (!acked)
			return;
		// If there are leftover ACKs, fall through to Phase 2
	}

	/* ── Phase 2: Incremental slow start (ssthresh/2 <= cwnd < ssthresh) ── */
	if (tcp_expo_ss_phase2(tp)) {
		tcp_expo_phase2(tp, acked);
		return;
	}

	/* ── Phase 3: Congestion Avoidance (cwnd >= ssthresh) ── */
	tcp_expo_cong_avoid_phase(sk, tp, acked);
}

/* 
 * Gentle decrease: reduce cwnd to 7/8 on congestion (min 2).
 * Standard Reno halves cwnd (50% drop). We only drop 12.5%,
 * keeping throughput more stable for streaming workloads.
 *
 * Also resets the clean_rtts counter since we hit congestion.
 */
u32 tcp_expo_ssthresh(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	struct tcp_expo_data *ed = inet_csk_ca(sk);

	// Reset acceleration — we just hit congestion
	ed->clean_rtts = 0;

	// cwnd * 7/8 = cwnd - cwnd/8
	return max(tp->snd_cwnd - (tp->snd_cwnd >> 3U), 2U);
}

/*
 * Undo cwnd reduction on spurious congestion detection
 */
u32 tcp_expo_undo_cwnd(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	return max(tp->snd_cwnd, tp->prior_cwnd);
}

/* 
 * Initialize TCP Expo connection state.
 * - cwnd = 20 (double the standard initial window)
 * - clean_rtts = 0 (no acceleration until we've been stable)
 */
static void tcp_expo_init(struct sock *sk)
{
	struct tcp_sock *tp = tcp_sk(sk);
	struct tcp_expo_data *ed = inet_csk_ca(sk);

	tp->snd_cwnd = 20;
	ed->clean_rtts = 0;
}

static struct tcp_congestion_ops tcp_expo = {
	.flags		= TCP_CONG_NON_RESTRICTED,
	.name		= "expo",
	.init 		= tcp_expo_init,
	.owner		= THIS_MODULE,
	.ssthresh	= tcp_expo_ssthresh,
	.cong_avoid	= tcp_expo_cong_avoid,
	.undo_cwnd	= tcp_expo_undo_cwnd,
};

static int __init tcp_expo_register(void)
{
	BUILD_BUG_ON(sizeof(struct tcp_expo_data) > ICSK_CA_PRIV_SIZE);
	return tcp_register_congestion_control(&tcp_expo);
}

static void __exit tcp_expo_unregister(void)
{
	tcp_unregister_congestion_control(&tcp_expo);
}

module_init(tcp_expo_register);
module_exit(tcp_expo_unregister);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Dylan Boyer & Alejandro Griffith");
MODULE_DESCRIPTION("TCP Expo congestion control");
