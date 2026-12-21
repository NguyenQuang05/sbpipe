// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#include <linux/sched/signal.h>

#define SBPIPE_NUM_DEVICES 2
#define SBPIPE_ATOMIC_MAX  64u

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Ring buffer capacity in bytes per device (default: 4096)");

static const char *const dev_names[SBPIPE_NUM_DEVICES] = {
	"sbpipe0",
	"sbpipel",
};

struct sbpipe_dev {
	unsigned char *buf;
	size_t capacity;
	size_t head;
	size_t tail;
	size_t count;

	unsigned int readers;
	unsigned int writers;

	spinlock_t lock;
	wait_queue_head_t read_wq;
	wait_queue_head_t write_wq;

	struct cdev cdev;
	struct device *device;
	bool cdev_added;
};

static dev_t sbpipe_dev_base;
static struct class *sbpipe_class;
static struct sbpipe_dev sbpipe_devs[SBPIPE_NUM_DEVICES];

static bool can_write_locked(const struct sbpipe_dev *dev, size_t req_len)
{
	size_t free_space = dev->capacity - dev->count;

	if (req_len <= SBPIPE_ATOMIC_MAX)
		return free_space >= req_len;
	return free_space > 0;
}

static int sbpipe_open(struct inode *inode, struct file *file)
{
	struct sbpipe_dev *dev = container_of(inode->i_cdev, struct sbpipe_dev, cdev);
	unsigned long flags;
	int ret;

	ret = stream_open(inode, file);
	if (ret)
		return ret;

	file->private_data = dev;

	spin_lock_irqsave(&dev->lock, flags);
	if (file->f_mode & FMODE_READ)
		dev->readers++;
	if (file->f_mode & FMODE_WRITE)
		dev->writers++;
	spin_unlock_irqrestore(&dev->lock, flags);

	return 0;
}

static int sbpipe_release(struct inode *inode, struct file *file)
{
	struct sbpipe_dev *dev = file->private_data;
	unsigned long flags;
	bool last_writer = false;

	spin_lock_irqsave(&dev->lock, flags);
	if (file->f_mode & FMODE_READ && dev->readers > 0)
		dev->readers--;
	if (file->f_mode & FMODE_WRITE && dev->writers > 0) {
		dev->writers--;
		if (dev->writers == 0)
			last_writer = true;
	}
	spin_unlock_irqrestore(&dev->lock, flags);

	if (last_writer)
		wake_up_interruptible_all(&dev->read_wq);

	return 0;
}

static ssize_t sbpipe_read(struct file *file, char __user *ubuf, size_t len, loff_t *ppos)
{
	struct sbpipe_dev *dev = file->private_data;
	unsigned char *kbuf;
	size_t chunk, to_read = 0, i;
	unsigned long flags;
	int ret = 0;

	if (len == 0)
		return 0;

	chunk = min(len, dev->capacity);
	kbuf = kmalloc(chunk, GFP_KERNEL);
	if (!kbuf)
		return -ENOMEM;

	for (;;) {
		bool wake_writers = false;

		spin_lock_irqsave(&dev->lock, flags);
		if (dev->count > 0) {
			to_read = min(chunk, dev->count);
			for (i = 0; i < to_read; i++) {
				kbuf[i] = dev->buf[dev->tail];
				dev->tail = (dev->tail + 1) % dev->capacity;
			}
			dev->count -= to_read;
			wake_writers = true;
			spin_unlock_irqrestore(&dev->lock, flags);

			if (wake_writers)
				wake_up_interruptible(&dev->write_wq);
			break;
		}

		if (dev->writers == 0) {
			spin_unlock_irqrestore(&dev->lock, flags);
			kfree(kbuf);
			return 0;
		}

		if (file->f_flags & O_NONBLOCK) {
			spin_unlock_irqrestore(&dev->lock, flags);
			kfree(kbuf);
			return -EAGAIN;
		}

		{
			DEFINE_WAIT(wait);

			prepare_to_wait(&dev->read_wq, &wait, TASK_INTERRUPTIBLE);
			if (dev->count == 0 && dev->writers > 0) {
				spin_unlock_irqrestore(&dev->lock, flags);
				if (signal_pending(current)) {
					finish_wait(&dev->read_wq, &wait);
					kfree(kbuf);
					return -ERESTARTSYS;
				}
				schedule();
				finish_wait(&dev->read_wq, &wait);
				continue;
			}
			finish_wait(&dev->read_wq, &wait);
			spin_unlock_irqrestore(&dev->lock, flags);
		}
	}

	if (copy_to_user(ubuf, kbuf, to_read)) {
		ret = -EFAULT;
		goto out;
	}

	ret = (ssize_t)to_read;
out:
	kfree(kbuf);
	return ret;
}

static ssize_t sbpipe_write(struct file *file, const char __user *ubuf, size_t len, loff_t *ppos)
{
	struct sbpipe_dev *dev = file->private_data;
	unsigned char *kbuf;
	size_t copy_len, to_write = 0, i;
	unsigned long flags;

	if (len == 0)
		return 0;

	copy_len = (len <= SBPIPE_ATOMIC_MAX) ? len : min(len, dev->capacity);
	kbuf = kmalloc(copy_len, GFP_KERNEL);
	if (!kbuf)
		return -ENOMEM;

	if (copy_from_user(kbuf, ubuf, copy_len)) {
		kfree(kbuf);
		return -EFAULT;
	}

	for (;;) {
		spin_lock_irqsave(&dev->lock, flags);
		if (can_write_locked(dev, copy_len)) {
			size_t free_space = dev->capacity - dev->count;

			to_write = min(copy_len, free_space);
			for (i = 0; i < to_write; i++) {
				dev->buf[dev->head] = kbuf[i];
				dev->head = (dev->head + 1) % dev->capacity;
			}
			dev->count += to_write;
			spin_unlock_irqrestore(&dev->lock, flags);

			wake_up_interruptible(&dev->read_wq);
			kfree(kbuf);
			return (ssize_t)to_write;
		}

		if (file->f_flags & O_NONBLOCK) {
			spin_unlock_irqrestore(&dev->lock, flags);
			kfree(kbuf);
			return -EAGAIN;
		}

		{
			DEFINE_WAIT(wait);

			prepare_to_wait(&dev->write_wq, &wait, TASK_INTERRUPTIBLE);
			if (!can_write_locked(dev, copy_len)) {
				spin_unlock_irqrestore(&dev->lock, flags);
				if (signal_pending(current)) {
					finish_wait(&dev->write_wq, &wait);
					kfree(kbuf);
					return -ERESTARTSYS;
				}
				schedule();
				finish_wait(&dev->write_wq, &wait);
				continue;
			}
			finish_wait(&dev->write_wq, &wait);
			spin_unlock_irqrestore(&dev->lock, flags);
		}
	}
}

static __poll_t sbpipe_poll(struct file *file, poll_table *wait)
{
	struct sbpipe_dev *dev = file->private_data;
	__poll_t mask = 0;
	unsigned long flags;

	poll_wait(file, &dev->read_wq, wait);
	poll_wait(file, &dev->write_wq, wait);

	spin_lock_irqsave(&dev->lock, flags);
	if (dev->count > 0 || dev->writers == 0)
		mask |= EPOLLIN | EPOLLRDNORM;
	if (dev->capacity - dev->count > 0)
		mask |= EPOLLOUT | EPOLLWRNORM;
	spin_unlock_irqrestore(&dev->lock, flags);

	return mask;
}

static const struct file_operations sbpipe_fops = {
	.owner   = THIS_MODULE,
	.open    = sbpipe_open,
	.release = sbpipe_release,
	.read    = sbpipe_read,
	.write   = sbpipe_write,
	.poll    = sbpipe_poll,
	.llseek  = noop_llseek,
};

static void sbpipe_cleanup_devs(int count)
{
	int i;

	for (i = count - 1; i >= 0; i--) {
		if (sbpipe_devs[i].device)
			device_destroy(sbpipe_class, MKDEV(MAJOR(sbpipe_dev_base), i));
		if (sbpipe_devs[i].cdev_added)
			cdev_del(&sbpipe_devs[i].cdev);
		kfree(sbpipe_devs[i].buf);
	}
}

static int __init sbpipe_init(void)
{
	int ret, i;

	if (capacity == 0) {
		pr_err("capacity must be greater than 0\n");
		return -EINVAL;
	}

	ret = alloc_chrdev_region(&sbpipe_dev_base, 0, SBPIPE_NUM_DEVICES, "sbpipe");
	if (ret)
		return ret;

	sbpipe_class = class_create("sbpipe");
	if (IS_ERR(sbpipe_class)) {
		ret = PTR_ERR(sbpipe_class);
		unregister_chrdev_region(sbpipe_dev_base, SBPIPE_NUM_DEVICES);
		return ret;
	}

	for (i = 0; i < SBPIPE_NUM_DEVICES; i++) {
		struct sbpipe_dev *dev = &sbpipe_devs[i];
		dev_t devno = MKDEV(MAJOR(sbpipe_dev_base), i);

		dev->capacity = capacity;
		dev->buf = kzalloc(dev->capacity, GFP_KERNEL);
		if (!dev->buf) {
			ret = -ENOMEM;
			goto err_devs;
		}

		spin_lock_init(&dev->lock);
		init_waitqueue_head(&dev->read_wq);
		init_waitqueue_head(&dev->write_wq);

		cdev_init(&dev->cdev, &sbpipe_fops);
		dev->cdev.owner = THIS_MODULE;
		ret = cdev_add(&dev->cdev, devno, 1);
		if (ret) {
			kfree(dev->buf);
			goto err_devs;
		}
		dev->cdev_added = true;

		dev->device = device_create(sbpipe_class, NULL, devno, NULL, "%s", dev_names[i]);
		if (IS_ERR(dev->device)) {
			ret = PTR_ERR(dev->device);
			dev->device = NULL;
			cdev_del(&dev->cdev);
			dev->cdev_added = false;
			kfree(dev->buf);
			goto err_devs;
		}
	}

	pr_info("loaded (major=%d, minors=0..%d, capacity=%u)\n",
		MAJOR(sbpipe_dev_base), SBPIPE_NUM_DEVICES - 1, capacity);
	return 0;

err_devs:
	sbpipe_cleanup_devs(i);
	class_destroy(sbpipe_class);
	unregister_chrdev_region(sbpipe_dev_base, SBPIPE_NUM_DEVICES);
	return ret;
}

static void __exit sbpipe_exit(void)
{
	sbpipe_cleanup_devs(SBPIPE_NUM_DEVICES);
	class_destroy(sbpipe_class);
	unregister_chrdev_region(sbpipe_dev_base, SBPIPE_NUM_DEVICES);
	pr_info("unloaded\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Nguyen Minh Quang");
MODULE_DESCRIPTION("Synchronized pipe character device driver");
