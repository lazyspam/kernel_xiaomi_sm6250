// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2018-2020 Oplus. All rights reserved.
 *
 * HANS network monitor: the daemon registers frozen uids that want to be
 * woken by incoming TCP traffic; the first packet for one is reported and
 * the uid is dropped from the list.
 */
#define pr_fmt(fmt) "hans: " fmt

#include <linux/hans.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <net/rtnetlink.h>
#include <net/sock.h>
#include <net/ip.h>
#include <net/ipv6.h>

#define MAX_SLOT (100)

static uid_t monitored_uids[MAX_SLOT];
static int monitored_count;
static DEFINE_SPINLOCK(uids_lock);

static inline uid_t sock2uid(struct sock *sk)
{
	if (sk && sk->sk_socket)
		return SOCK_INODE(sk->sk_socket)->i_uid.val;
	return 0;
}

static void hans_add_monitored_uid(uid_t target_uid)
{
	int i, slot = MAX_SLOT;
	unsigned long flags;

	spin_lock_irqsave(&uids_lock, flags);
	for (i = 0; i < MAX_SLOT; i++) {
		if (monitored_uids[i] == target_uid)
			goto out;
		if (monitored_uids[i] == 0 && slot == MAX_SLOT)
			slot = i;
	}
	if (slot == MAX_SLOT) {
		pr_err_ratelimited("no slot for uid %u\n", target_uid);
		goto out;
	}
	monitored_uids[slot] = target_uid;
	monitored_count++;
out:
	spin_unlock_irqrestore(&uids_lock, flags);
}

/* returns true if the uid was monitored (and is now removed) */
static bool hans_remove_monitored_uid(uid_t target_uid)
{
	bool found = false;
	unsigned long flags;
	int i;

	spin_lock_irqsave(&uids_lock, flags);
	for (i = 0; i < MAX_SLOT; i++) {
		if (monitored_uids[i] == target_uid) {
			monitored_uids[i] = 0;
			monitored_count--;
			found = true;
			break;
		}
	}
	spin_unlock_irqrestore(&uids_lock, flags);
	return found;
}

static void hans_remove_all_monitored_uid(void)
{
	unsigned long flags;

	spin_lock_irqsave(&uids_lock, flags);
	memset(monitored_uids, 0, sizeof(monitored_uids));
	monitored_count = 0;
	spin_unlock_irqrestore(&uids_lock, flags);
}

void hans_network_cmd_parse(uid_t uid, enum pkg_cmd cmd)
{
	switch (cmd) {
	case ADD_ONE_UID:
		if (uid)
			hans_add_monitored_uid(uid);
		break;
	case DEL_ONE_UID:
		hans_remove_monitored_uid(uid);
		break;
	case DEL_ALL_UID:
		hans_remove_all_monitored_uid();
		break;
	default:
		break;
	}
}

static unsigned int hans_nf_ipv4v6_in(void *priv, struct sk_buff *skb,
				      const struct nf_hook_state *state)
{
	struct sock *sk;
	uid_t uid;

	/* nothing monitored (always the case without the daemon) */
	if (!hans_active() || !READ_ONCE(monitored_count))
		return NF_ACCEPT;

	if (state->pf == NFPROTO_IPV4) {
		if (ip_hdr(skb)->protocol != IPPROTO_TCP)
			return NF_ACCEPT;
#if IS_ENABLED(CONFIG_IPV6)
	} else if (state->pf == NFPROTO_IPV6) {
		unsigned int thoff = 0;
		unsigned short frag_off = 0;

		if (ipv6_find_hdr(skb, &thoff, -1, &frag_off, NULL) != IPPROTO_TCP)
			return NF_ACCEPT;
#endif
	} else {
		return NF_ACCEPT;
	}

	sk = skb_to_full_sk(skb);
	if (!sk || !sk_fullsock(sk))
		return NF_ACCEPT;

	uid = sock2uid(sk);
	if (uid < MIN_USERAPP_UID)
		return NF_ACCEPT;

	if (hans_remove_monitored_uid(uid))
		hans_report(PKG, -1, -1, -1, uid, "PKG", -1);

	return NF_ACCEPT;
}

static struct nf_hook_ops hans_nf_ops[] = {
	{
		.hook     = hans_nf_ipv4v6_in,
		.pf       = NFPROTO_IPV4,
		.hooknum  = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_SELINUX_LAST + 1,
	},
#if IS_ENABLED(CONFIG_IPV6)
	{
		.hook     = hans_nf_ipv4v6_in,
		.pf       = NFPROTO_IPV6,
		.hooknum  = NF_INET_LOCAL_IN,
		.priority = NF_IP6_PRI_SELINUX_LAST + 1,
	},
#endif
};

static int __net_init hans_net_init(struct net *net)
{
	return nf_register_net_hooks(net, hans_nf_ops, ARRAY_SIZE(hans_nf_ops));
}

static void __net_exit hans_net_exit(struct net *net)
{
	nf_unregister_net_hooks(net, hans_nf_ops, ARRAY_SIZE(hans_nf_ops));
}

static struct pernet_operations hans_net_ops = {
	.init = hans_net_init,
	.exit = hans_net_exit,
};

int hans_netfilter_init(void)
{
	return register_pernet_subsys(&hans_net_ops) ? HANS_ERROR : HANS_NOERROR;
}

void hans_netfilter_deinit(void)
{
	unregister_pernet_subsys(&hans_net_ops);
}
