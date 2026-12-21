// SPDX-License-Identifier: GPL-2.0
/*
 * simplebuf - Modern character driver:
 * alloc_chrdev_region + cdev + class + device_create (node /dev/simplebuf0)
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/minmax.h>
#include <linux/overflow.h>
#include <linux/version.h>

#define DEVICE_NAME  "simplebuf"    /* ten trong /proc/devices */
#define CLASS_NAME   "simplebuf"    /* /sys/class/simplebuf */
#define NODE_NAME    "simplebuf0"   /* /dev/simplebuf0 */
#define BUFFER_SIZE  128

static dev_t devno;
static struct cdev simplebuf_cdev;
static struct class *simplebuf_class;
static char device_buffer[BUFFER_SIZE];
static size_t data_size;

static int simplebuf_open(struct inode *inode, struct file *filp)
{
    pr_info("simplebuf: device opened (major=%d, minor=%d)\n",
            imajor(inode), iminor(inode));
    return 0;
}

static int simplebuf_release(struct inode *inode, struct file *filp)
{
    pr_info("simplebuf: device released\n");
    return 0;
}

static ssize_t simplebuf_write(struct file *filp, const char __user *ubuf,
                               size_t count, loff_t *ppos)
{
    char tmp[BUFFER_SIZE];
    size_t n, not_copied;

    if (count == 0)
        return 0;
    if (*ppos < 0)
        return -EINVAL;
    if (*ppos >= BUFFER_SIZE)
        return -ENOSPC;

    n = min_t(size_t, count, BUFFER_SIZE - (size_t)*ppos);

    not_copied = copy_from_user(tmp, ubuf, n);
    if (not_copied == n)
        return -EFAULT;

    n -= not_copied;
    memcpy(device_buffer + *ppos, tmp, n);
    *ppos += n;
    if ((size_t)*ppos > data_size)
        data_size = *ppos;

    pr_info("simplebuf: write %zu byte(s), offset=%lld, data_size=%zu\n",
            n, *ppos, data_size);
    return n;
}

static ssize_t simplebuf_read(struct file *filp, char __user *ubuf,
                              size_t count, loff_t *ppos)
{
    size_t n, not_copied;

    if (count == 0)
        return 0;
    if (*ppos < 0)
        return -EINVAL;
    if ((size_t)*ppos >= data_size)
        return 0;

    n = min_t(size_t, count, data_size - (size_t)*ppos);

    not_copied = copy_to_user(ubuf, device_buffer + *ppos, n);
    if (not_copied == n)
        return -EFAULT;

    n -= not_copied;
    *ppos += n;

    pr_info("simplebuf: read %zu byte(s), offset=%lld, data_size=%zu\n",
            n, *ppos, data_size);
    return n;
}

static loff_t simplebuf_llseek(struct file *filp, loff_t offset, int whence)
{
    loff_t newpos;

    switch (whence) {
    case SEEK_SET:
        newpos = offset;
        break;
    case SEEK_CUR:
        if (check_add_overflow(filp->f_pos, offset, &newpos))
            return -EINVAL;
        break;
    case SEEK_END:
        if (check_add_overflow((loff_t)data_size, offset, &newpos))
            return -EINVAL;
        break;
    default:
        return -EINVAL;
    }

    if (newpos < 0 || newpos > (loff_t)data_size)
        return -EINVAL;

    filp->f_pos = newpos;
    return newpos;
}

static const struct file_operations simplebuf_fops = {
    .owner   = THIS_MODULE,
    .open    = simplebuf_open,
    .release = simplebuf_release,
    .write   = simplebuf_write,
    .read    = simplebuf_read,
    .llseek  = simplebuf_llseek,
};

/* Cho phep moi nguoi dung doc/ghi /dev/simplebuf0 (khong can sudo) */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 2, 0)
static char *simplebuf_devnode(const struct device *dev, umode_t *mode)
#else
static char *simplebuf_devnode(struct device *dev, umode_t *mode)
#endif
{
    if (mode)
        *mode = 0666;
    return NULL;
}

static int __init simplebuf_init(void)
{
    struct device *dev;
    int ret;

    data_size = 0;

    /* 1. Xin cap major dong, minor bat dau tu 0, 1 thiet bi */
    ret = alloc_chrdev_region(&devno, 0, 1, DEVICE_NAME);
    if (ret < 0) {
        pr_err("simplebuf: alloc_chrdev_region failed (%d)\n", ret);
        return ret;
    }

    /* 2. Gan file_operations vao cdev va dang ky voi kernel */
    cdev_init(&simplebuf_cdev, &simplebuf_fops);
    simplebuf_cdev.owner = THIS_MODULE;
    ret = cdev_add(&simplebuf_cdev, devno, 1);
    if (ret < 0) {
        pr_err("simplebuf: cdev_add failed (%d)\n", ret);
        goto err_region;
    }

    /* 3. Tao class (/sys/class/simplebuf) */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    simplebuf_class = class_create(CLASS_NAME);
#else
    simplebuf_class = class_create(THIS_MODULE, CLASS_NAME);
#endif
    if (IS_ERR(simplebuf_class)) {
        ret = PTR_ERR(simplebuf_class);
        pr_err("simplebuf: class_create failed (%d)\n", ret);
        goto err_cdev;
    }
    simplebuf_class->devnode = simplebuf_devnode;

    /* 4. Tao device: sysfs + node /dev/simplebuf0 tu dong */
    dev = device_create(simplebuf_class, NULL, devno, NULL, NODE_NAME);
    if (IS_ERR(dev)) {
        ret = PTR_ERR(dev);
        pr_err("simplebuf: device_create failed (%d)\n", ret);
        goto err_class;
    }

    pr_info("simplebuf: registered, major=%d minor=%d, node /dev/%s\n",
            MAJOR(devno), MINOR(devno), NODE_NAME);
    return 0;

err_class:
    class_destroy(simplebuf_class);
err_cdev:
    cdev_del(&simplebuf_cdev);
err_region:
    unregister_chrdev_region(devno, 1);
    return ret;
}

static void __exit simplebuf_exit(void)
{
    /* Huy theo thu tu nguoc voi luc tao */
    device_destroy(simplebuf_class, devno);
    class_destroy(simplebuf_class);
    cdev_del(&simplebuf_cdev);
    unregister_chrdev_region(devno, 1);
    pr_info("simplebuf: unregistered major=%d\n", MAJOR(devno));
}

module_init(simplebuf_init);
module_exit(simplebuf_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Sinh vien");
MODULE_DESCRIPTION("simplebuf modern character driver");
