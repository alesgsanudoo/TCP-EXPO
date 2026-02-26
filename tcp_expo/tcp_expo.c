/*
 * TCP Expo congestion control (Reno-based)
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <net/tcp.h>

void tcp_expo_cong_avoid(struct sock *sk, u32 ack, u32 acked)
{
	struct tcp_sock *tp = tcp_sk(sk);

	// Check if there's enough cwnd to send more data
	if (!tcp_is_cwnd_limited(sk))
		return;

	// Slow start phase
	if (tcp_in_slow_start(tp)) {
		acked = tcp_slow_start(tp, acked);
		if (!acked)
			return;
	}

	// Replaced: tcp_cong_avoid_ai(tp, tcp_snd_cwnd(tp), acked);
	// This implemented additive increase 
	/* Exponential increase: double cwnd for each ACK (not standard TCP) */
	while (acked > 0) {
		tcp_snd_cwnd_set(tp, tcp_snd_cwnd(tp) * 2, acked);
		acked--;
	}
}

// Slow start threshold: halve cwnd on congestion (min 2)
u32 tcp_expo_ssthresh(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	return max(tcp_snd_cwnd(tp) >> 1U, 2U);
}

/* Undo cwnd reduction on spurious congestion detection */
u32 tcp_expo_undo_cwnd(struct sock *sk)
{
	const struct tcp_sock *tp = tcp_sk(sk);
	return max(tcp_snd_cwnd(tp), tp->prior_cwnd);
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
