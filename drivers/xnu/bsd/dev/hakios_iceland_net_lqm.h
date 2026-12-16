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

#endif /* HAKIOS_ICELAND_NET_LQM_H */
