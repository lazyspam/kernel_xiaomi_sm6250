// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2018-2020 Oplus. All rights reserved.
 *
 * HANS netlink channel to the ColorOS hans native daemon. See
 * include/linux/hans.h.
 */
#define pr_fmt(fmt) "hans: " fmt

#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/netlink.h>
#include <linux/skbuff.h>
#include <linux/sched/signal.h>
#include <linux/moduleparam.h>
#include <linux/cred.h>
#include <linux/string.h>
#include <net/sock.h>
#include <linux/hans.h>

#define NETLINK_PORT_HANS	(0x15356)

bool hans_daemon_connected;
bool hans_enabled = true;
module_param_named(enabled, hans_enabled, bool, 0644);
MODULE_PARM_DESC(enabled, "report events to the ColorOS hans daemon");

/* the ColorOS hans daemon: system uid, process named "hans" */
bool hans_is_daemon(void)
{
	return READ_ONCE(hans_enabled) &&
	       uid_eq(current_uid(), KUIDT_INIT(HANS_SYSTEM_UID)) &&
	       !strncmp(current->group_leader->comm, "hans", TASK_COMM_LEN);
}
static struct sock *sock_handle;
static atomic_t hans_daemon_port = ATOMIC_INIT(-1);

/*
 * Tell the daemon about an event for a frozen uid. Unused ids are -1.
 * Called from binder, signal and netfilter paths, so it must not sleep.
 */
int hans_report(enum message_type type, int caller_pid, int caller_uid,
		int target_pid, int target_uid, const char *rpc_name, int code)
{
	struct hans_message *data;
	struct sk_buff *skb;
	struct nlmsghdr *nlh;
	int port = atomic_read(&hans_daemon_port);
	int len = sizeof(struct hans_message);
	int ret;

	if (port == -1 || !sock_handle || type >= TYPE_MAX)
		return HANS_ERROR;

	skb = nlmsg_new(len, GFP_ATOMIC);
	if (!skb)
		return HANS_ERROR;

	nlh = nlmsg_put(skb, 0, 0, 0, len, 0);
	if (!nlh) {
		kfree_skb(skb);
		return HANS_ERROR;
	}

	data = nlmsg_data(nlh);
	data->type = type;
	data->port = NETLINK_PORT_HANS;
	data->caller_pid = caller_pid;
	data->caller_uid = caller_uid;
	data->target_pid = target_pid;
	data->target_uid = target_uid;
	data->pkg_cmd = -1;
	data->code = code;
	strlcpy(data->rpc_name, rpc_name, INTERFACETOKEN_BUFF_SIZE);
	nlmsg_end(skb, nlh);

	/* nlmsg_unicast consumes the skb */
	ret = nlmsg_unicast(sock_handle, skb, (u32)port);
	if (ret < 0) {
		pr_err_ratelimited("unicast type %d failed: %d\n", type, ret);
		return HANS_ERROR;
	}
	return HANS_NOERROR;
}

/* a frozen app is being killed: thaw it so it can exit */
void hans_check_signal(struct task_struct *p, int sig)
{
	if (!hans_active())
		return;
	if (sig != SIGKILL && sig != SIGTERM && sig != SIGABRT && sig != SIGQUIT)
		return;
	if (!is_frozen_tg(p))
		return;
	hans_report(SIGNAL, task_tgid_nr(current), task_uid(current).val,
		    task_tgid_nr(p), task_uid(p).val, "signal", -1);
}

/* messages from the daemon */
static void hans_handler(struct sk_buff *skb)
{
	struct hans_message *data;
	struct nlmsghdr *nlh;
	unsigned int len;

	/* only the daemon may talk to us; input runs in the sender's context */
	if (NETLINK_CREDS(skb)->uid.val != HANS_SYSTEM_UID || !hans_is_daemon())
		return;
	if (skb->len < NLMSG_SPACE(0))
		return;

	nlh = nlmsg_hdr(skb);
	len = NLMSG_PAYLOAD(nlh, 0);
	if (len < sizeof(struct hans_message)) {
		pr_err("short message: %u < %zu\n", len, sizeof(struct hans_message));
		return;
	}
	data = (struct hans_message *)NLMSG_DATA(nlh);
	if (data->port < 0 || data->type < 0 || data->type >= TYPE_MAX)
		return;
	if (atomic_read(&hans_daemon_port) == -1 && data->type != LOOP_BACK)
		return;

	switch (data->type) {
	case LOOP_BACK:
		/* handshake: the daemon (re)starts and tells us its port */
		atomic_set(&hans_daemon_port, data->port);
		WRITE_ONCE(hans_daemon_connected, true);
		hans_report(LOOP_BACK, -1, -1, -1, -1, "loop back", CPUCTL_VERSION);
		pr_info("daemon connected, port %d\n", data->port);
		break;
	case PKG:
		hans_network_cmd_parse(data->target_uid, data->pkg_cmd);
		break;
	case FROZEN_TRANS:
	case CPUCTL_TRANS:
		hans_check_frozen_transcation(data->target_uid, data->type);
		break;
	default:
		break;
	}
}

static int __init hans_core_init(void)
{
	struct netlink_kernel_cfg cfg = {
		.input = hans_handler,
	};

	sock_handle = netlink_kernel_create(&init_net, NETLINK_OPLUS_HANS, &cfg);
	if (!sock_handle) {
		pr_err("netlink socket create failed\n");
		return -ENOMEM;
	}

	if (hans_netfilter_init() != HANS_NOERROR) {
		pr_err("netfilter init failed\n");
		netlink_kernel_release(sock_handle);
		sock_handle = NULL;
		return -EINVAL;
	}
	return 0;
}
late_initcall(hans_core_init);
