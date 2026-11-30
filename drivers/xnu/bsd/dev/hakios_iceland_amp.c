/*
 * Kit 20aa (its own kernel tree): the Pad 4's CPUs as two clusters, Apple's Edge scheduler, and a small performance
 * controller that puts UI work on the two prime cores.
 *
 * The board config (BCM2837 here) says MAX_CPU_CLUSTERS 2 / __ARM_AMP__, so osfmk/kern/sched.h turns on
 * CONFIG_SCHED_EDGE (Clutch + Edge); the cpu nodes' cluster-type is "E" for the six Oryon-M cores (MPIDR Aff2 0) and "P"
 * for the prime pair (Aff2 1) - from a LOADER_AMP loader (20aa) or, without the property, from ml_parse_cpu_topology's
 * Aff2 fallback (20aa2, osfmk/arm64/machine_routines.c) - which makes clusters 0 (E, the boot cluster) and 1 (P).
 *
 * Edge leaves placement to the performance controller (Apple's CLPC): without one every thread group prefers the boot
 * cluster and nothing runs on P. After data-a-live's patch 0320 (APSL-2.0, same SoC, xnu-8796: "P-spill" through
 * sched_perfcontrol_thread_group_recommend) and UniXNU's zzyf-sheng-amp (BSD-2-Clause-Patent: UI threads on the P
 * cluster) - written here for xnu-12377, where that call panics under Edge and the interface is
 * sched_perfcontrol_thread_group_preferred_clusters_set(): every thread group prefers P for its fixed-priority, UI,
 * user-initiated and default work; utility and background work prefer E. Registering resyncs the groups that already
 * exist (thread_group_resync). The governor's two domains (hakios_iceland_cpu.c, "icecpu: governor: d0 .. d1 ..") are
 * the two clusters, so its 2 s line shows where the work went; this file adds "iceclu:" lines.
 *
 * Boot-arg iceclu=1 (default 0: no controller, Edge defaults - everything on E). Kernels scan20aa and scan39 (20aa2).
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/kern_types.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <arm/machine_routines.h>

#define say(...) printf("iceclu: " __VA_ARGS__)

extern void IOSleep(unsigned int milliseconds);
static uint32_t amp_e = UINT32_MAX, amp_p = UINT32_MAX;
static uint64_t amp_groups;

static void
amp_tg_init(thread_group_data_t data)
{
	uint32_t overrides[PERFCONTROL_CLASS_MAX];

	if (data == NULL || data->thread_group_data == NULL || amp_p == UINT32_MAX) {
		return;
	}
	for (int i = 0; i < PERFCONTROL_CLASS_MAX; i++) {
		overrides[i] = SCHED_PERFCONTROL_PREFERRED_CLUSTER_OVERRIDE_NONE;
	}
	overrides[PERFCONTROL_CLASS_UTILITY] = amp_e;
	overrides[PERFCONTROL_CLASS_BACKGROUND] = amp_e;
	sched_perfcontrol_thread_group_preferred_clusters_set(data->thread_group_data, amp_p, overrides, 0);
	__atomic_fetch_add(&amp_groups, 1, __ATOMIC_RELAXED);
}

static struct sched_perfcontrol_callbacks amp_callbacks = {
	.version = SCHED_PERFCONTROL_CALLBACKS_VERSION_3,       /* up to thread_group_deinit: the init callback is what we want */
	.thread_group_init = amp_tg_init,
};

static void
amp_thread(void *arg __unused, wait_result_t w __unused)
{
	const ml_topology_info_t *t = ml_get_topology_info();

	if (t == NULL) {
		say("no topology\n");
		return;
	}
	say("%u cpus in %u clusters (types mask %#x, boot cluster %u)\n", t->num_cpus, t->num_clusters, t->cluster_types,
	    t->boot_cluster != NULL ? t->boot_cluster->cluster_id : UINT32_MAX);
	for (unsigned i = 0; i < t->num_clusters; i++) {
		const ml_topology_cluster_t *c = &t->clusters[i];

		say("cluster %u: type %u (1 E, 2 P), cpus mask %#llx, first cpu %u\n", c->cluster_id, (unsigned)c->cluster_type,
		    (unsigned long long)c->cpu_mask, c->first_cpu_id);
		if (c->cluster_type == CLUSTER_TYPE_E) {
			amp_e = c->cluster_id;
		} else if (c->cluster_type == CLUSTER_TYPE_P) {
			amp_p = c->cluster_id;
		}
	}
	if (t->num_clusters != 2 || amp_e == UINT32_MAX || amp_p == UINT32_MAX) {
		say("not one E and one P cluster: no controller\n");
		return;
	}
	sched_perfcontrol_register_callbacks(&amp_callbacks, 0);
	say("registered as the performance controller: thread groups prefer P (cluster %u) for fixed / UI / user-initiated / "
	    "default work, E (cluster %u) for utility / background; %llu groups so far\n", amp_p, amp_e,
	    (unsigned long long)__atomic_load_n(&amp_groups, __ATOMIC_RELAXED));
	for (unsigned n = 1; n <= 30; n++) {
		IOSleep(10 * 1000);
		say("%u s: %llu thread groups placed\n", n * 10, (unsigned long long)__atomic_load_n(&amp_groups, __ATOMIC_RELAXED));
	}
}

void hakios_iceland_amp_init(void);

void
hakios_iceland_amp_init(void)
{
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("iceclu", &on, sizeof(on)) || on == 0) {
		const ml_topology_info_t *t = ml_get_topology_info();

		printf("iceclu: off (Edge defaults); %u clusters\n", t != NULL ? t->num_clusters : 0);
		return;
	}
	if (kernel_thread_start(amp_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
