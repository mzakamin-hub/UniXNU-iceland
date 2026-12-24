/*
 * The OnePlus Pad 4's (iceland) audio DSP as a shared platform layer for sound and the sensors
 * (bsd/dev/hakios_iceland_adsp.c).
 */
#ifndef _HAKIOS_ICELAND_ADSP_H_
#define _HAKIOS_ICELAND_ADSP_H_

#include <stdbool.h>
#include <stdint.h>

/*
 * The one source of every file the layer takes from outside the kernel: "adsp.mbn", "adsp_dtb.mbn" (from the linked pack, else
 * from /chosen), the sensor tree's files. *ptr stays valid for the whole boot; those two only until the DSP runs (P123-T4), after
 * that they are unpacked anew when asked for. false: not there.
 */
bool iceadsp_image(const char *name, const uint8_t **ptr, uint64_t *len);

/*
 * P123-60: sound around the system's sleep, for the sleep driver (called by nobody yet).
 * _down, before the sleep, from a thread that may wait: 0 = the amplifiers are powered down, a monitor's stream and a recording are
 * closed and nothing of sound runs on the DSP any more, nor starts again before _up (also when there is no sound service at all;
 * within 0.4 s, about 0.8 when the DSP has crashed). ETIMEDOUT = not so after 6 s: the request is withdrawn, sound goes on, the
 * system should not sleep now.
 * _up, after the sleep or when it was called off: sound as before; what macOS wrote in between is not played.
 * The bit clock's vote stays at the DSP all the time (snd_graphs in hakios_iceland_adsp.c says why).
 */
int hakios_iceland_snd_down(void);
void hakios_iceland_snd_up(void);

/*
 * The run's end. _stop: from a thread (reset-after, loader_return_after, "xl stop"): the DSP's clients stop, GLINK
 * closes, the DSP is shut down, then the apps-SMMU banks 8 and 7. _quiesce: from loader_return (a panic's end, A3),
 * before U-Boot's UFS slot is given back and before pcie_quiesce, with a panic's rules (no message, no sleep, no lock
 * waited for). Both do nothing without icedsp= / iceadsp=.
 */
void hakios_iceland_adsp_stop(void);
void hakios_iceland_adsp_quiesce(void);

/*
 * ---- the ADSP service (boot-arg iceadsp=1; refused together with the kit's icedsp=) ---------------------------------
 * One DSP start shared by every client (sound, the sensors), reference counted: the first iceadsp_acquire() starts it
 * (PAS, GLINK, the IPC router), the last iceadsp_release() stops it (clients, GLINK, PAS shutdown, banks 8 / 7). One
 * long-lived thread pumps GLINK; every callback runs on that thread, and iceadsp_qrtr_send() is accepted only there.
 * The client structure stays valid until iceadsp_release() returns (release waits for a callback in progress).
 */
struct iceadsp_client {
	const char *name;
	void (*ready)(struct iceadsp_client *c);        /* GLINK up, IPCRTR open, HELLO exchanged (again after a restart) */
	void (*tick)(struct iceadsp_client *c);         /* every pass of the pump (2-10 ms) while ready: state machines */
	void (*stop)(struct iceadsp_client *c);         /* the stop: messages allowed; 500 ms for all clients together */
	void (*crashed)(struct iceadsp_client *c);      /* the DSP went down by itself: look up again after ready */
	bool is_ready;                                  /* (the layer's) */
};
typedef void (*iceadsp_server_t)(struct iceadsp_client *c, uint32_t service, uint32_t instance, uint32_t node,
    uint32_t port, bool gone);
typedef void (*iceadsp_packet_t)(struct iceadsp_client *c, uint32_t node, uint32_t port, const uint8_t *data,
    uint32_t len);

int iceadsp_acquire(struct iceadsp_client *c);         /* 0; ENODEV (no service), EBUSY (stopping / quarantined), ENOSPC */
void iceadsp_release(struct iceadsp_client *c);
/*
 * A QRTR client port of c's for service (QMI service id): on_server for every NEW_SERVER / DEL_SERVER of it (also
 * those heard before the registration), on_packet for every data packet to the port (RESUME_TX is the layer's).
 * The port goes when c is released; the layer sends DEL_CLIENT for it at the stop.
 */
int iceadsp_qrtr_register(struct iceadsp_client *c, uint32_t service, iceadsp_server_t on_server,
    iceadsp_packet_t on_packet, uint32_t *our_port);
bool iceadsp_qrtr_send(uint32_t our_port, uint32_t node, uint32_t port, const void *buf, uint32_t len);
/*
 * The layer's FastRPC: bank 8 (SMR 11/12, inside the UFS census), "fastrpcglink-apps-dsp", the sensors PD attached and
 * kept, and its apps_std calls served read-only from root (NULL: icefrpc_root's default) -- files iceadsp_image()
 * knows first, then the volume. Done once the DSP is ready (again after a restart).
 */
int iceadsp_frpc_serve(struct iceadsp_client *c, const char *root);

/*
 * The sensors client's samples (hakios_iceland_sensors.c) into this file's sysctls: kern.iceaccel_x/_y/_z/_seq (mm/s2)
 * and kern.icelux/_acc/_seq (milli-lux). _test_read: the accelerometer's z (0) or the light (1), for icesns_test.
 */
void iceadsp_sns_accel(int x, int y, int z);
void iceadsp_sns_lux(int mlux, int accuracy);
int iceadsp_sns_test_read(int what);

/*
 * laneD: iceadsp_share=1 (or the lane's umbrella iceld=<ids> holding '2'): the service's clients ride the audio kit's
 * running DSP (icedsp=10) instead of being refused beside it; alone (no icedsp=) it is iceadsp=1. 0 = off (install65).
 */
int iceadsp_share_on(void);

#endif /* _HAKIOS_ICELAND_ADSP_H_ */
