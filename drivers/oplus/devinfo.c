// SPDX-License-Identifier: GPL-2.0-only
/*
 * /proc/devinfo/ufs and ufs_version for ColorOS.
 *
 * ColorOS reads the storage chip's name and firmware from these files. Without
 * them its storage service throws on every screen on/off and skips the rest of
 * its work. OnePlus's own driver needs OnePlus boards and bootloader data, so
 * this one prints the UFS device's INQUIRY strings in the same format.
 *
 * Based on oplus_devinfo.c from github.com/MeizIshanDev/zeus-kernel-6.6.
 */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <scsi/scsi_device.h>

#include "../scsi/ufs/ufshcd.h"

/* UFS is probed asynchronously, so look it up when the file is read. */
static struct scsi_device *ufs_device(void)
{
	struct scsi_device *sdev = NULL;
	struct platform_device *pdev;
	struct device_node *np;
	struct ufs_hba *hba;
	struct Scsi_Host *host;

	for_each_compatible_node(np, NULL, "qcom,ufshc") {
		if (!of_device_is_available(np))
			continue;
		pdev = of_find_device_by_node(np);
		if (!pdev)
			continue;
		hba = platform_get_drvdata(pdev);
		host = hba ? hba->host : NULL;
		/* LUN 0 carries the same strings and can be looked up safely */
		if (host)
			sdev = scsi_device_lookup(host, 0, 0, 0);
		put_device(&pdev->dev);
		if (sdev) {
			of_node_put(np);
			break;
		}
	}
	return sdev;
}

static int devinfo_show(struct seq_file *m, void *v)
{
	bool version = m->private;
	struct scsi_device *sdev = ufs_device();

	if (!sdev)
		return -ENODEV;

	if (version)
		seq_printf(m, "Device version:\t\t%.4s\n", sdev->rev);
	else
		seq_printf(m, "Device version:\t\t%.16s\n", sdev->model);
	seq_printf(m, "Device manufacture:\t\t%.8s\n", sdev->vendor);

	scsi_device_put(sdev);
	return 0;
}

static int devinfo_open(struct inode *inode, struct file *file)
{
	return single_open(file, devinfo_show, PDE_DATA(inode));
}

static const struct file_operations devinfo_fops = {
	.open		= devinfo_open,
	.read		= seq_read,
	.llseek		= seq_lseek,
	.release	= single_release,
};

static int __init oplus_devinfo_init(void)
{
	struct proc_dir_entry *dir = proc_mkdir("devinfo", NULL);

	if (!dir)
		return -ENOMEM;
	if (!proc_create_data("ufs", 0444, dir, &devinfo_fops, NULL) ||
	    !proc_create_data("ufs_version", 0444, dir, &devinfo_fops, (void *)1)) {
		proc_remove(dir);
		return -ENOMEM;
	}
	return 0;
}
late_initcall(oplus_devinfo_init);
