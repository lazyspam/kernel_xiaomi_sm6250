// SPDX-License-Identifier: GPL-2.0-only
/*
 * /proc/shell-temp for ColorOS.
 *
 * horae, the ColorOS thermal daemon, estimates the temperature of the phone's
 * front, frame and back and stores it here as "<index> <millidegrees>". Reading
 * gives the hottest of the three; the storage defragmenter and fsck use it.
 *
 * Based on horae_shell_temp.c, Copyright (C) 2019-2021 Oplus, without its
 * thermal zones, which nothing on this device uses.
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#define SHELL_PARTS 3	/* front, frame, back */

static int shell_temp[SHELL_PARTS];

static ssize_t shell_temp_write(struct file *file, const char __user *ubuf,
				size_t count, loff_t *pos)
{
	unsigned int part;
	char buf[32];
	size_t len = min(count, sizeof(buf) - 1);
	int temp;

	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';

	if (sscanf(buf, "%u %d", &part, &temp) != 2 || part >= SHELL_PARTS)
		return -EINVAL;

	WRITE_ONCE(shell_temp[part], temp);
	return count;
}

static int shell_temp_show(struct seq_file *m, void *v)
{
	int part, temp = INT_MIN;

	for (part = 0; part < SHELL_PARTS; part++)
		temp = max(temp, READ_ONCE(shell_temp[part]));
	seq_printf(m, "%d", temp);
	return 0;
}

static int shell_temp_open(struct inode *inode, struct file *file)
{
	return single_open(file, shell_temp_show, NULL);
}

static const struct file_operations shell_temp_fops = {
	.open		= shell_temp_open,
	.read		= seq_read,
	.write		= shell_temp_write,
	.llseek		= seq_lseek,
	.release	= single_release,
};

static int __init shell_temp_init(void)
{
	struct proc_dir_entry *entry;

	entry = proc_create("shell-temp", 0644, NULL, &shell_temp_fops);
	if (!entry)
		return -ENOMEM;
	/* horae runs as system */
	proc_set_user(entry, KUIDT_INIT(1000), KGIDT_INIT(1000));
	return 0;
}
late_initcall(shell_temp_init);
