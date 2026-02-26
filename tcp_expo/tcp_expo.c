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

void tcp_expo_cong_avoid(struct sock *sk, u32 ack, u32 acked)
{
	struct tcp_sock *tp = tcp_sk(sk);

	// Check if there's enough cwnd to send more data
	if (!tcp_expo_is_cwnd_limited(sk))
		return;

	// Slow start phase
	if (tcp_expo_in_slow_start(tp)) {
		acked = tcp_expo_slow_start(tp, acked);
		if (!acked)
			return;
	}

	/* Note: this was formerly tcp_cong_avoid_ai(tp, tcp_snd_cwnd(tp), acked);
	 * In theory this is tp->snd_cwnd += 1 / tp->snd_cwnd (or alternative w),
 	 * for every packet that was ACKed.
	 */
	u32 w = tcp_snd_cwnd(tp);
	if (tp->snd_cwnd_cnt >= w) {
		tp->snd_cwnd_cnt = 0;
		tcp_snd_cwnd_set(tp, tcp_snd_cwnd(tp) + 1);
	}

	tp->snd_cwnd_cnt += acked;
	if (tp->snd_cwnd_cnt >= w) {
		u32 delta = tp->snd_cwnd_cnt / w;

		tp->snd_cwnd_cnt -= delta * w;
		tcp_snd_cwnd_set(tp, tcp_snd_cwnd(tp) + delta);
	}
	tcp_snd_cwnd_set(tp, min(tcp_snd_cwnd(tp), tp->snd_cwnd_clamp));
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
