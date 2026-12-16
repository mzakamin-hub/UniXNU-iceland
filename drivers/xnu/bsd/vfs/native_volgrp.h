/* SPDX-License-Identifier: APSL-2.0 */
/*
 * APPS1 item 2 (8 Dec 2026), icevolgrp=1 built in: the boot volume group as Spotlight and the Dock's Apps grid expect it.
 * From yzddmr6/onepluspad-2pro-macos PR #135 (wuyi-levard, open, kernel patch SPDX APSL-2.0,
 * bsd/vfs/k27_volgroup_policy.h and iokit/bsddev/k27_apfs_volgroup_policy.h) and f1a4b8e (PR #131, APSL-2.0): the pure
 * policy helpers, renamed native_volgrp_*, logic unchanged. Readers: bsd/vfs/vfs_attrlist.c getvolattrlist,
 * bsd/vfs/vfs_lookup.c vfs_getrealpath_with_vp, bsd/vfs/vfs_syscalls.c vnode_getfromid (state in bsd/vfs/vfs_subr.c),
 * iokit/bsddev/IOKitBSDInit.cpp native_pair_boot_apfs_volgroup; set up by bsd/kern/kern_exec.c native_owner_macos_volgroup.
 */
#ifndef _VFS_NATIVE_VOLGRP_H_
#define _VFS_NATIVE_VOLGRP_H_

#include <stdint.h>

/*
 * SURV11 D6 d6-2 (13 Dec 2026). A/B fnd1b / fnd1c: with icevolgrp=1 Finder dies 20 times a boot (libdispatch "trying to lock
 * recursively" in DesktopServicesPriv TGlobalNodes::SystemApplicationsNode, raw/finder-crash.md); icevolgrp=0 has none. getvolattrlist
 * told every client that the root union carries MNT_ROOTFS and that "/" and Data are an APFS volume group (VOL_CAP_FMT_VOL_GROUPS)
 * although the volumes are in no APFS group ("nx_volume_group_update: ... is not in a volume group" at boot) and the union's file
 * IDs are not in a group's ID ranges. CoreServices/Finder believe such a claim and key nodes by (group, file ID). 0 = getvolattrlist
 * tells the truth again (the volumes' own flags and capabilities); everything else of icevolgrp stays: MNTK_SYSTEM / MNTK_SYSTEMDATA,
 * the volfs redirect and peer fallback, the AppleAPFSVolume roles. icevolgrp=0 still switches all of it off.
 */
#ifndef NATIVE_VOLGRP_CLAIM_ATTRLIST
#define NATIVE_VOLGRP_CLAIM_ATTRLIST 0
#endif

/*
 * APFS object-ID namespaces inside a volume group: a sealed System volume hands out file IDs at or above the system mark
 * (26C5035r's: /System 0x0fffffff00000017), the Data volume's user IDs start at 16, so the two never collide.
 */
#define NATIVE_VOLGRP_SYSTEM_OBJ_ID_MARK  0x0fffffff00000000ULL
#define NATIVE_VOLGRP_MIN_USER_INO_NUM    16ULL
#define NATIVE_VOLGRP_ROOT_DIR_INO_NUM    2ULL

/* Apple File System Reference, apfs_superblock_t.apfs_role (uint16_t) */
#define NATIVE_VOLGRP_ROLE_NONE   0x0000u
#define NATIVE_VOLGRP_ROLE_SYSTEM 0x0001u
#define NATIVE_VOLGRP_ROLE_DATA   0x0040u
#define NATIVE_VOLGRP_ROLE_BITS   16u
#define NATIVE_VOLGRP_NIL_UUID    "00000000-0000-0000-0000-000000000000"

static inline uint32_t
native_volgrp_mountflags(uint32_t mnt_flag, uint32_t visflags, uint32_t mnt_rootfs)
{
	return mnt_flag | (visflags & mnt_rootfs);
}

static inline int
native_volgrp_has_boot_volgroup(uint32_t mnt_kern_flag, uint32_t visflags,
    uint32_t mnt_rootfs, uint32_t mntk_system, uint32_t mntk_systemdata)
{
	return ((mnt_kern_flag & mntk_systemdata) != 0) ||
	       (((visflags & mnt_rootfs) != 0) && ((mnt_kern_flag & mntk_system) != 0));
}

static inline int
native_volgrp_can_pair_volfsids(int sys_volfsid, int data_volfsid)
{
	return sys_volfsid > 0 && data_volfsid > 0 && sys_volfsid != data_volfsid;
}

/* Both paired volfs IDs in one word, so a reader sees one consistent pair. */
static inline uint64_t
native_volgrp_pack_volfsids(int sys_volfsid, int data_volfsid)
{
	return ((uint64_t)(uint32_t)sys_volfsid << 32) | (uint64_t)(uint32_t)data_volfsid;
}

static inline int
native_volgrp_packed_sys(uint64_t packed)
{
	return (int)(uint32_t)(packed >> 32);
}

static inline int
native_volgrp_packed_data(uint64_t packed)
{
	return (int)(uint32_t)packed;
}

/*
 * Pre-lookup redirect: in a single-container APFS volume group the group's root (file ID 2 looked up through the Data volume)
 * is the System root. With System and Data on separate devices, Data's file ID 2 goes to the System root when !realfsid, so
 * file:///.file/id=<vg>.2 resolves to '/'; FSOPT_ISREALFSID keeps the Data root.
 */
static inline int
native_volgrp_redirect_volfsid(int volfs_id, uint64_t objid, int realfsid, int sys_volfsid, int data_volfsid)
{
	if (realfsid != 0 || objid != NATIVE_VOLGRP_ROOT_DIR_INO_NUM ||
	    !native_volgrp_can_pair_volfsids(sys_volfsid, data_volfsid)) {
		return 0;
	}
	return volfs_id == data_volfsid ? sys_volfsid : 0;
}

/*
 * Post-ENOENT peer fallback: CoreFoundation resolves every volume-group file reference (file:///.file/id=<vg>.<ino>) through
 * the Data volume's fsid and relies on APFS to send a System file ID to the System volume. With two devices that dispatch is
 * ours: when !realfsid, cross once to the peer boot volume, and only for a file ID in the peer's namespace, so a stale Data
 * ID never lands on an unrelated System file (or the reverse).
 */
static inline int
native_volgrp_fallback_volfsid(int volfs_id, uint64_t objid, int realfsid, int tried_peer, int sys_volfsid, int data_volfsid)
{
	if (realfsid != 0 || tried_peer != 0 || !native_volgrp_can_pair_volfsids(sys_volfsid, data_volfsid)) {
		return 0;
	}
	if (volfs_id == data_volfsid && objid >= NATIVE_VOLGRP_SYSTEM_OBJ_ID_MARK) {
		return sys_volfsid;
	}
	if (volfs_id == sys_volfsid && objid >= NATIVE_VOLGRP_MIN_USER_INO_NUM && objid < NATIVE_VOLGRP_SYSTEM_OBJ_ID_MARK) {
		return data_volfsid;
	}
	return 0;
}

#ifdef KERNEL
/* bsd/vfs/vfs_subr.c; 0 / no change until kern_exec.c's icevolgrp step has run */
extern int native_volgrp_on;
extern void native_volgrp_register_fsids(int sys_volfsid, int data_volfsid);
extern int native_volgrp_active(void);
extern int native_volgrp_boot_redirect_volfsid(int volfs_id, uint64_t objid, int realfsid);
extern int native_volgrp_boot_fallback_volfsid(int volfs_id, uint64_t objid, int realfsid, int tried_peer);
#endif
#endif /* _VFS_NATIVE_VOLGRP_H_ */
