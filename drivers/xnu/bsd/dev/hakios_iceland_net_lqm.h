/*
 * iceland w3-net (KERNWA #3): the pure part of en0's BSD link-quality sync, kept apart from the ifnet calls
 * so the host test (build/runs/nmup11/kernwa/hosttest/t-lqm.cpp) builds this very file. The including file
 * provides bool.
 *
 * Method: yzddmr6/onepluspad-2pro-macos PR190 7a02ceffd (BSD-2-Clause-Patent), re-implemented for our
 * carrier, whose authorized link is net_up in hakios_iceland_net.c (the station joined and net_try_up()
 * took the link up) rather than a supplicant snapshot under a lock: the target follows authorization
 * alone, IFF_RUNNING is never consulted (the family can set it on enable while LQM is stale, and a
 * matching flag must not suppress the write), and a write is due exactly when the current value differs
 * (XNU initializes an unset LQM to IFNET_LQM_THRESH_UNKNOWN = -1, which equals neither target).
 * Values: bsd/net/if_private.h:479 IFNET_LQM_THRESH_OFF = -2, :484 IFNET_LQM_THRESH_GOOD = 100
 * (xnu-12377.121.6, the same pin PR190 cites).
 */
#ifndef HAKIOS_ICELAND_NET_LQM_H
#define HAKIOS_ICELAND_NET_LQM_H

enum { kNetLqmOff = -2, kNetLqmGood = 100 };   /* IFNET_LQM_THRESH_OFF / _GOOD */

static inline int
hakios_net_lqm_target(bool authorized)
{
	return authorized ? kNetLqmGood : kNetLqmOff;
}

static inline bool
hakios_net_lqm_should_write(int current, bool authorized)
{
	return current != hakios_net_lqm_target(authorized);
}

/*
 * INST17R7A W-10 (icewifi_rssi5): the quality follows the signal of the authorized link. Off (-2) while unauthorized; 100 (good)
 * from -75 dBm or when no signal is known (0), 50 (poor) from -82 dBm, 20 (minimally viable) below: the stages of yzddmr6/
 * onepluspad-2pro-macos WifiApple80211.h linkQuality() (BSD-2-Clause-Patent; -75 dBm is where macOS roams, -82 dBm the 802.11
 * minimum at MCS 0 in 20 MHz). 3 dB of hysteresis on the way up so a signal on a stage's edge does not flap the value.
 */
static inline int
hakios_net_lqm_quality(bool authorized, int dbm, int current)
{
	int q, up = 0;

	if (!authorized) {
		return kNetLqmOff;
	}
	if (dbm == 0) {
		return kNetLqmGood;
	}
	if (current == 50 || current == 20 || current == kNetLqmGood) {
		up = current == kNetLqmGood ? 0 : 3;     /* the stages below good come back 3 dB later */
	}
	q = dbm >= -75 + up ? kNetLqmGood : dbm >= -82 + (current == 20 ? 3 : 0) ? 50 : 20;
	return q;
}

#endif /* HAKIOS_ICELAND_NET_LQM_H */
