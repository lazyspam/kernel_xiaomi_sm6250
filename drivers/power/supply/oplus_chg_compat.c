// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only /sys/class/oplus_chg view of the qcom "battery" and "usb" power
 * supplies, for ColorOS's charger HAL. It never touches charger state: writes
 * are only remembered, so HyperOS/AOSP (which never read these nodes) are
 * unaffected.
 */

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/power_supply.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/wait.h>

enum src { BATT, USB, NONE };

struct oc_attr {
	struct device_attribute dev_attr;
	enum src src;
	enum power_supply_property prop;
	int div;	/* scale the psy value down (uV -> mV ...) */
	int val;	/* constant, or last written value */
	bool stored;	/* a node the HAL writes: echo back what it wrote */
};

#define to_oc(a) container_of(a, struct oc_attr, dev_attr)

static int psy_int(enum src src, enum power_supply_property prop, int *out)
{
	union power_supply_propval v = { 0 };
	struct power_supply *psy;
	int rc;

	psy = power_supply_get_by_name(src == BATT ? "battery" : "usb");
	if (!psy)
		return -ENODEV;
	rc = power_supply_get_property(psy, prop, &v);
	power_supply_put(psy);
	*out = v.intval;
	return rc;
}

static ssize_t oc_show(struct device *dev, struct device_attribute *a, char *buf)
{
	struct oc_attr *oc = to_oc(a);
	int v = oc->val;

	if (oc->src != NONE && !oc->stored && psy_int(oc->src, oc->prop, &v) == 0)
		v /= oc->div;
	return scnprintf(buf, PAGE_SIZE, "%d\n", v);
}

static ssize_t oc_store(struct device *dev, struct device_attribute *a,
			const char *buf, size_t count)
{
	int v;

	if (kstrtoint(buf, 0, &v))
		return count;	/* the HAL writes strings to some nodes; accept them */
	to_oc(a)->val = v;
	return count;
}

/* usb online: qcom reports 0 on PD adapters, so derive it from "present" */
static ssize_t usb_online_show(struct device *dev, struct device_attribute *a,
			       char *buf)
{
	int present = 0, online = 0;

	psy_int(USB, POWER_SUPPLY_PROP_PRESENT, &present);
	psy_int(USB, POWER_SUPPLY_PROP_ONLINE, &online);
	return scnprintf(buf, PAGE_SIZE, "%d\n", present || online);
}

static ssize_t fast_charge_show(struct device *dev, struct device_attribute *a,
				char *buf)
{
	int pd = 0, qc = 0;

	psy_int(USB, POWER_SUPPLY_PROP_PD_ACTIVE, &pd);
	psy_int(USB, POWER_SUPPLY_PROP_QUICK_CHARGE_TYPE, &qc);
	return scnprintf(buf, PAGE_SIZE, "%d\n", pd > 0 || qc > 0);
}

static DECLARE_WAIT_QUEUE_HEAD(mutual_wq);

/* oplus' driver blocks here until it has a command for the HAL; we never do */
static ssize_t mutual_cmd_show(struct device *dev, struct device_attribute *a,
			       char *buf)
{
	if (wait_event_interruptible(mutual_wq, false))
		return -EINTR;
	return 0;
}

static ssize_t accept_store(struct device *dev, struct device_attribute *a,
			    const char *buf, size_t count)
{
	return count;
}

#define PS(_name, _src, _prop, _div) { \
	.dev_attr = __ATTR(_name, 0444, oc_show, NULL), \
	.src = _src, .prop = POWER_SUPPLY_PROP_##_prop, .div = _div }
#define CONST(_name, _val) { \
	.dev_attr = __ATTR(_name, 0444, oc_show, NULL), .src = NONE, .val = _val }
#define RW(_name, _val) { \
	.dev_attr = __ATTR(_name, 0664, oc_show, oc_store), \
	.src = NONE, .val = _val, .stored = true }

static struct oc_attr battery_attrs[] = {
	PS(chip_soc, BATT, CAPACITY, 1),
	PS(gauge_vbat, BATT, VOLTAGE_NOW, 1000),
	PS(normal_current_now, BATT, CURRENT_NOW, 1000),
	PS(battery_cc, BATT, CYCLE_COUNT, 1),
	PS(battery_fcc, BATT, CHARGE_FULL, 1000),
	PS(battery_rm, BATT, CHARGE_COUNTER, 1000),
	CONST(charge_technology, 0),
	CONST(voocchg_ing, 0),
	CONST(chargerid_volt, 0),
	CONST(authenticate, 1),
	CONST(battery_notify_code, 0),
	CONST(short_c_hw_feature, 0),
	CONST(short_c_hw_status, 0),
	CONST(short_ic_otp_status, 0),
	CONST(sub_current, 0),
	CONST(ppschg_ing, 0),
	CONST(ppschg_power, 0),
	CONST(bcc_current, 0),
	CONST(bcc_exception, 0),
	CONST(dual_chan_info, 0),
	CONST(get_quick_mode_percent_gain, 0),
	CONST(get_quick_mode_time_gain, 0),
	CONST(screen_off_by_batt_temp, 0),
	CONST(parallel_chg_mos_status, 0),
	RW(mmi_charging_enable, 1),
	RW(cool_down, 0),
	RW(normal_cool_down, 0),
	RW(em_mode, 0),
	RW(ship_mode, 0),
	RW(soc_ajust, 0),
	RW(slow_chg_en, 0),
	RW(gsm_call_ongoing, 0),
	RW(pkg_name, 0),
	RW(bms_heat_temp_compensation, 0),
	RW(parallel_chg_mos_test, 0),
	RW(bcc_parms, 0),
};

static struct oc_attr usb_attrs[] = {
	PS(input_current_now, USB, INPUT_CURRENT_NOW, 1000),
	PS(typec_cc_orientation, USB, TYPEC_CC_ORIENTATION, 1),
	PS(primal_type, USB, REAL_TYPE, 1),
	CONST(fast_chg_type, 0),
	CONST(otg_online, 0),
	CONST(usb_status, 0),
	RW(otg_switch, 0),
};

static struct oc_attr ac_attrs[] = {
	CONST(online, 0),
	CONST(type, 0),
};

static struct oc_attr wireless_attrs[] = {
	CONST(online, 0),
	CONST(capacity, 0),
	CONST(current_now, 0),
	CONST(voltage_now, 0),
	CONST(real_type, 0),
	CONST(max_w_power, 0),
	CONST(icon_delay, 0),
	RW(status_keep, 0),
};

static struct oc_attr common_attrs[] = {
	CONST(bob_status, 0),
	CONST(bob_status_reg, 0),
	RW(boot_completed, 0),
	RW(track_hidl, 0),
	RW(time_zone, 0),
	RW(chg_olc_config, 0),
	RW(super_endurance_mode_status, 0),
	RW(super_endurance_mode_count, 0),
	RW(deep_dischg_count_cali, 0),
};

static DEVICE_ATTR(online, 0444, usb_online_show, NULL);
static DEVICE_ATTR(fast_charge, 0444, fast_charge_show, NULL);
static DEVICE_ATTR(mutual_cmd, 0664, mutual_cmd_show, accept_store);

static struct class *oc_class;

static int oc_add(const char *name, struct oc_attr *attrs, int n,
		  struct attribute *extra)
{
	struct attribute **list;
	struct attribute_group *grp;
	const struct attribute_group **groups;
	struct device *dev;
	int i;

	list = kcalloc(n + 2, sizeof(*list), GFP_KERNEL);
	grp = kzalloc(sizeof(*grp), GFP_KERNEL);
	groups = kcalloc(2, sizeof(*groups), GFP_KERNEL);
	if (!list || !grp || !groups)
		goto nomem;
	for (i = 0; i < n; i++) {
		sysfs_attr_init(&attrs[i].dev_attr.attr);
		list[i] = &attrs[i].dev_attr.attr;
	}
	list[i] = extra;
	grp->attrs = list;
	groups[0] = grp;

	dev = device_create_with_groups(oc_class, NULL, MKDEV(0, 0), NULL,
					groups, "%s", name);
	return PTR_ERR_OR_ZERO(dev);
nomem:
	kfree(list);
	kfree(grp);
	kfree(groups);
	return -ENOMEM;
}

static int __init oplus_chg_compat_init(void)
{
	int rc;

	oc_class = class_create(THIS_MODULE, "oplus_chg");
	if (IS_ERR(oc_class))
		return PTR_ERR(oc_class);

	rc = oc_add("battery", battery_attrs, ARRAY_SIZE(battery_attrs),
		    &dev_attr_fast_charge.attr);
	rc = rc ?: oc_add("usb", usb_attrs, ARRAY_SIZE(usb_attrs),
			  &dev_attr_online.attr);
	rc = rc ?: oc_add("ac", ac_attrs, ARRAY_SIZE(ac_attrs), NULL);
	rc = rc ?: oc_add("wireless", wireless_attrs, ARRAY_SIZE(wireless_attrs),
			  NULL);
	rc = rc ?: oc_add("common", common_attrs, ARRAY_SIZE(common_attrs),
			  &dev_attr_mutual_cmd.attr);
	if (rc)
		pr_err("oplus_chg_compat: %d\n", rc);
	return 0;	/* partial nodes are fine; never fail boot over this */
}
late_initcall(oplus_chg_compat_init);

MODULE_DESCRIPTION("oplus_chg sysfs compat for ColorOS ports");
MODULE_LICENSE("GPL v2");
