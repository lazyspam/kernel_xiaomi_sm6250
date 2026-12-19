/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2018-2020 Oplus. All rights reserved.
 *
 * HANS: kernel side of the ColorOS app freezer. The hans native daemon
 * freezes background apps; the kernel tells it when something needs a
 * frozen app (binder call, fatal signal, incoming packet) so it can thaw it.
 *
 * Ported from the 4.14 Oplus staging driver. The daemon picks the raw
 * netlink protocol below on kernels older than 5.10.
 *
 * Kept off other ROMs at two levels:
 *  - only the hans daemon (uid system, process "hans") may open a netlink
 *    socket on NETLINK_OPLUS_HANS; everyone else gets EPROTONOSUPPORT, as
 *    if the protocol didn't exist. Xiaomi's millet uses 29 on some kernels,
 *    so a HyperOS millet client sees exactly what it sees without hans.
 *  - every hook is gated on hans_active(): nothing is reported, and no
 *    extra locks are taken, until that daemon has done its handshake.
 * /sys/module/hans/parameters/enabled=0 turns all of it off at runtime.
 */
#ifndef _LINUX_HANS_H
#define _LINUX_HANS_H

#include <linux/types.h>

#define NETLINK_OPLUS_HANS	29

#define HANS_NOERROR		(0)
#define HANS_ERROR		(-1)
#define MIN_USERAPP_UID		(10000)
#define HANS_SYSTEM_UID		(1000)
#define INTERFACETOKEN_BUFF_SIZE (140)
#define PARCEL_OFFSET		(16) /* sync with writeInterfaceToken */
#define CPUCTL_VERSION		(2)

struct task_struct;

/* message to and from the hans native daemon */
struct hans_message {
	int type;
	int port;		/* daemon pid */
	int caller_uid;
	int caller_pid;
	int target_pid;
	int target_uid;
	int pkg_cmd;		/* add/remove monitored uid */
	int code;
	char rpc_name[INTERFACETOKEN_BUFF_SIZE];
};

enum message_type {
	/* kernel --> daemon */
	ASYNC_BINDER,
	SYNC_BINDER,
	FROZEN_TRANS,
	SIGNAL,
	PKG,
	/* cpuctl solution */
	SYNC_BINDER_CPUCTL,
	SIGNAL_CPUCTL,
	CPUCTL_TRANS,
	/* kernel <--> daemon handshake */
	LOOP_BACK,
	TYPE_MAX
};

enum pkg_cmd {
	ADD_ONE_UID,
	DEL_ONE_UID,
	DEL_ALL_UID,
	PKG_CMD_MAX
};

#ifdef CONFIG_OPLUS_HANS
#include <linux/freezer.h>
#include <linux/cgroup.h>
#include <linux/sched/jobctl.h>

extern bool hans_daemon_connected;
extern bool hans_enabled;

static inline bool hans_active(void)
{
	return unlikely(READ_ONCE(hans_daemon_connected)) &&
	       READ_ONCE(hans_enabled);
}

bool hans_is_daemon(void);

/* frozen by the cgroup v2 freezer or the v1 freezer */
static inline bool is_frozen_tg(struct task_struct *task)
{
	struct task_struct *leader = task->group_leader;

	return (cgroup_task_frozen(leader) &&
		(leader->jobctl & JOBCTL_TRAP_FREEZE)) ||
	       frozen(leader) || freezing(leader);
}

int hans_report(enum message_type type, int caller_pid, int caller_uid,
		int target_pid, int target_uid, const char *rpc_name, int code);
void hans_network_cmd_parse(uid_t uid, enum pkg_cmd cmd);
void hans_check_frozen_transcation(uid_t uid, enum message_type type);
int hans_netfilter_init(void);
void hans_netfilter_deinit(void);
void hans_check_signal(struct task_struct *p, int sig);
#else
static inline bool hans_active(void) { return false; }
static inline bool hans_is_daemon(void) { return false; }
static inline void hans_check_signal(struct task_struct *p, int sig) { }
#endif /* CONFIG_OPLUS_HANS */

#endif /* _LINUX_HANS_H */
