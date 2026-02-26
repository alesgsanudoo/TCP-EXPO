/*
 * TCP Expo congestion control (Reno-based)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <net/tcp.h>

static inline bool tcp_expo_in_slow_start(const struct tcp_sock *tp);
static inline bool tcp_expo_is_cwnd_limited(const struct sock *sk);
u32 tcp_expo_slow_start(struct tcp_sock *tp, u32 acked);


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
 * Check if we're in slow start phase for TCP Expo.
 */
static inline bool tcp_expo_in_slow_start(const struct tcp_sock *tp)
{
	return tp->snd_cwnd < tp->snd_ssthresh;
}

/*
 * Check if we're in slow start phase for TCP Expo.
 */
u32 tcp_expo_slow_start(struct tcp_sock *tp, u32 acked)
{
	u32 cwnd = min(tp->snd_cwnd + acked, tp->snd_ssthresh);

	acked -= cwnd - tp->snd_cwnd;
	tp->snd_cwnd = min(cwnd, tp->snd_cwnd_clamp);

	return acked;
}

// ack: the sequence number of the ACK received
// acked: the number of packets acknowledged by this ACK
void tcp_expo_cong_avoid(struct sock *sk, u32 ack, u32 acked)
{
	struct tcp_sock *tp = tcp_sk(sk);

	// Check if we should grow the congestion window, if we are not sending enough to fill the window, don't grow it.
	if (!tcp_expo_is_cwnd_limited(sk))
		return;

	// Slow start phase
	if (tcp_expo_in_slow_start(tp)) {
		acked = tcp_expo_slow_start(tp, acked);
		if (!acked)
			return;
	}

	// Current window size
	u32 window_size = tp->snd_cwnd;

	// if the count of ACKed packets since the last congestion window increase reaches the current congestion window size, we can increase the congestion window by 1 and reset the count. This allows us to increase the congestion window by 1 for every window's worth of ACKed packets.
	if (tp->snd_cwnd_cnt >= window_size) {
		tp->snd_cwnd_cnt = 0;
		// Increase the congestion window by 1 for every w ACKed packets
		tp->snd_cwnd++;
	}

	// Add the ACKed packets to the congestion window count and check if we can increase the congestion window

	// The counter tracks the number of ACKed packets since the last congestion window increase. 
	tp->snd_cwnd_cnt += acked;

	// Check if we can increase
	if (tp->snd_cwnd_cnt >= window_size) {
		// Calculate how many times we can increase the congestion window based on the count of ACKed packets
		u32 delta = tp->snd_cwnd_cnt / window_size;

		// The congestion window count is reduced by the number of increases we've applied, and the congestion window size is increased by the number of increases.
		tp->snd_cwnd_cnt -= delta * window_size;
		tp->snd_cwnd += delta;

	}

	// Ensure the congestion window does not exceed the clamp
	// clamp is the maximum congestion window size, which is typically set based on the receiver's advertised window and other factors. This prevents the sender from overwhelming the network or the receiver.
	tp->snd_cwnd = min(tp->snd_cwnd, tp->snd_cwnd_clamp);
}

/* 
 * Slow start threshold: halve cwnd on congestion (min 2)
 */
u32 tcp_expo_ssthresh(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	return max(tp->snd_cwnd >> 1U, 2U);
}

/*
 * Undo cwnd reduction on spurious congestion detection
 */
u32 tcp_expo_undo_cwnd(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	return max(tp->snd_cwnd, tp->prior_cwnd);
}

static struct tcp_congestion_ops tcp_expo = {
	.flags		= TCP_CONG_NON_RESTRICTED,
	.name		= "expo",
	.owner		= THIS_MODULE,
	.ssthresh	= tcp_expo_ssthresh,
	.cong_avoid	= tcp_expo_cong_avoid,
	.undo_cwnd	= tcp_expo_undo_cwnd,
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
MODULE_AUTHOR("Dylan Boyer & Alejandro Griffith");
MODULE_DESCRIPTION("TCP Expo congestion control");
