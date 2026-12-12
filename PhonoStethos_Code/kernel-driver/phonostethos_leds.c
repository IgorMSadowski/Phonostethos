/**
 * phonostethos_leds.c - implements the four-LED Linux character device with the classroom-style GPIO register mapping.
 *
 * CONNECTIONS: LedDriver.cpp opens /dev/phonostethos_leds and writes one binary mask byte. This kernel module validates bits 0..3, serializes writes and drives GPIO17/27/24/22. It does not create pulses, timers or feedback measurements.
 *
 * FUNCTIONS:
 * - DEFINE_MUTEX(): DEFINE MUTEX.
 * - set_gpio_function(): change only the selected GPIO's three function-select bits.
 * - set_led_mask(): map the four low mask bits to GPIO 17, 27, 24 and 22.
 * - led_open(): attach the GPIO mapping to the opened kernel file handle.
 * - led_release(): detach the mapping from this closing file handle.
 * - led_write(): copy and validate one user-space mask byte and update the GPIOs under a kernel mutex.
 * - led_init(): map GPIO registers, configure outputs and register the LED character device.
 * - class_destroy(): class destroy.
 * - cdev_del(): cdev del.
 * - unregister_chrdev_region(): unregister chrdev region.
 * - led_exit(): unregister the device, turn off LEDs and release the GPIO mapping.
 */

// API DOCUMENTATION FOR THIS FILE:
// Linux kernel APIs; these differ from user-space C library APIs:
// https://docs.kernel.org/core-api/kernel-api.html
// Kernel MMIO mapping and readl/writel GPIO register access:
// https://docs.kernel.org/driver-api/device-io.html
// Kernel mutex locking, distinct from pthread mutexes:
// https://docs.kernel.org/locking/mutex-design.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Raspberry Pi 4 LED driver, following the classroom character-device example.
// Character-device registration.
#include <linux/cdev.h>
// Device class and /dev node.
#include <linux/device.h>
// struct file and file_operations.
#include <linux/fs.h>
// ioremap, readl and writel.
#include <linux/io.h>
// Module load and unload.
#include <linux/module.h>
// Prevent simultaneous mask writes.
#include <linux/mutex.h>
// Copy data safely from a user process.
#include <linux/uaccess.h>

// Define DEVICE_NAME for the preprocessor.
#define DEVICE_NAME "phonostethos_leds"
// Define CLASS_NAME for the preprocessor.
#define CLASS_NAME "phonostethos"
// BCM2711 GPIO base on Raspberry Pi 4.
#define GPIO_BASE 0xFE200000

// The layout matches the GPIO registers used in the professor's utils.h.
// Group the related fields in one plain data record.
struct GpioRegisters {
    // Three function bits per pin, ten pins per register.
    u32 GPFSEL[6];
    // Declare reserved1 for this operation.
    u32 reserved1;
    // Write a 1 to make the selected output high.
    u32 GPSET[2];
    // Declare reserved2 for this operation.
    u32 reserved2;
    // Write a 1 to make the selected output low.
    u32 GPCLR[2];
};

// Complete this expression or declaration.
static struct GpioRegisters __iomem *gpio;
// Declare device number for this operation.
static dev_t device_number;
// Complete this expression or declaration.
static struct cdev led_cdev;
// Complete this expression or declaration.
static struct class *led_class;
// Complete this expression or declaration.
static const unsigned int led_pins[4] = {17, 27, 24, 22};
// Serialize write() calls.
static DEFINE_MUTEX(led_lock);

// Same calculation as SetGPIOFunction in the lecture.
static void set_gpio_function(unsigned int pin, unsigned int function)
// Begin this local scope; scoped locks release when it ends.
{
    // Complete this expression or declaration.
    unsigned int register_index = pin / 10;
    // Complete this expression or declaration.
    unsigned int shift = (pin % 10) * 3;
/* API: writel
 * Documentation: https://docs.kernel.org/driver-api/device-io.html
 * Write one 32-bit mapped GPIO register. GPSET/GPCLR use one bits to select which output pins change.
 */

    /* API: readl(address) and writel(value, address)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * Read or write one 32-bit hardware register through its mapped address.
     * Clear only this pin's three function bits, then insert its new function.
     */
    // Initialize value to readl(&gpio->GPFSEL[register_index]).
    u32 value = readl(&gpio->GPFSEL[register_index]);
    // Set value to value & ~(7U << shift).
    value = value & ~(7U << shift);
    // Set value to value | (function << shift).
    value = value | (function << shift);
    // Call writel with the arguments shown here.
    writel(value, &gpio->GPFSEL[register_index]);
}

static void set_led_mask(u8 mask)
// Begin this local scope; scoped locks release when it ends.
{
    // Complete this expression or declaration.
    unsigned int index;
    // Visit the specified items/indexes in order.
    for (index = 0; index < 4; index++) {
        // Complete this expression or declaration.
        unsigned int pin = led_pins[index];
        // All selected pins are below GPIO32.
        unsigned int gpio_bit = 1U << pin;
        // Test the condition mask & (1U << index).
        if (mask & (1U << index)) {
            // Call writel with the arguments shown here.
            writel(gpio_bit, &gpio->GPSET[0]);
        // Follow the alternative path when the previous condition is false.
        } else {
            // Call writel with the arguments shown here.
            writel(gpio_bit, &gpio->GPCLR[0]);
        }
    }
}

// open() connects this file handle with the mapped GPIO registers.
static int led_open(struct inode *inode, struct file *file)
// Begin this local scope; scoped locks release when it ends.
{
    // Set file->private data to gpio.
    file->private_data = gpio;
    // Return 0 to the caller.
    return 0;
}

static int led_release(struct inode *inode, struct file *file)
// Begin this local scope; scoped locks release when it ends.
{
    // Set file->private data to NULL.
    file->private_data = NULL;
    // Return 0 to the caller.
    return 0;
}

// Declare length for this operation.
static ssize_t led_write(struct file *file, const char __user *buffer, size_t length, loff_t *offset)
// Begin this local scope; scoped locks release when it ends.
{
    // Declare mask for this operation.
    u8 mask;
    // Test the condition file->private_data == NULL. If true, return -enodev to the caller.
    if (file->private_data == NULL) return -ENODEV;
    // Test the condition length != 1. If true, return -einval to the caller.
    if (length != 1) return -EINVAL;

    /* API: copy_from_user(destination, user_address, byte_count)
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * The user buffer belongs to a process. Copy its single binary byte into
     * the kernel. A nonzero return means the copy failed.
     */
    // Test the condition copy_from_user(&mask, buffer, 1) != 0. If true, return -efault to the caller.
    if (copy_from_user(&mask, buffer, 1) != 0) return -EFAULT;
    // Only four LED bits are defined.
    if (mask > 0x0F) return -EINVAL;

    /* API: mutex_lock / mutex_unlock
     * Documentation: https://docs.kernel.org/locking/mutex-design.html
     * Only one caller can change the complete LED mask at a time.
     */
    // Call mutex_lock with the arguments shown here.
    mutex_lock(&led_lock);
    // Map the four low mask bits to GPIO 17, 27, 24 and 22.
    set_led_mask(mask);
    // Call mutex_unlock with the arguments shown here.
    mutex_unlock(&led_lock);
    // One byte was accepted.
    return 1;
}

// These callbacks have the signatures required by the Linux kernel.
static const struct file_operations led_operations = {
    // Set .owner to THIS_MODULE,.
    .owner = THIS_MODULE,
    // Set .open to led_open,.
    .open = led_open,
    // Set .release to led_release,.
    .release = led_release,
    // Set .write to led_write,.
    .write = led_write,
    // Set .llseek to noop_llseek,.
    .llseek = noop_llseek,
};

static int __init led_init(void)
// Begin this local scope; scoped locks release when it ends.
{
    // Declare result for this operation.
    int result;
    // Complete this expression or declaration.
    unsigned int index;
    // Group the related fields in one plain data record.
    struct device *device;

    /* API: ioremap(physical_address, byte_count)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * Map the GPIO registers so the kernel can access them. NULL means failure.
     */
    // Set gpio to ioremap(GPIO_BASE, sizeof(struct GpioRegisters)).
    gpio = ioremap(GPIO_BASE, sizeof(struct GpioRegisters));
    // Test the condition gpio == NULL. If true, return -enomem to the caller.
    if (gpio == NULL) return -ENOMEM;
    // Map the four low mask bits to GPIO 17, 27, 24 and 22.
    set_led_mask(0);
    // Visit the specified items/indexes in order.
    for (index = 0; index < 4; index++) {
        // 001 selects GPIO output.
        set_gpio_function(led_pins[index], 1);
    }

    /* API: alloc_chrdev_region / cdev_init / cdev_add
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Reserve a major/minor number, attach our callbacks, then register them.
     * A failed step jumps to cleanup for the steps that already succeeded.
     */
    // Set result to alloc_chrdev_region(&device_number, 0, 1, DEVICE_NAME).
    result = alloc_chrdev_region(&device_number, 0, 1, DEVICE_NAME);
    // Test the condition result < 0. If true, clean up only the resources acquired before this failed startup step.
    if (result < 0) goto error_gpio;
    // Call cdev_init with the arguments shown here.
    cdev_init(&led_cdev, &led_operations);
    // Set result to cdev_add(&led_cdev, device_number, 1).
    result = cdev_add(&led_cdev, device_number, 1);
    // Test the condition result < 0. If true, clean up only the resources acquired before this failed startup step.
    if (result < 0) goto error_number;

    /* API: class_create / device_create
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Publish the class and character device. devtmpfs/udev creates its node.
     * Our kernel uses class_create(name), unlike the older lecture kernel.
     */
    // Set led class to class_create(CLASS_NAME).
    led_class = class_create(CLASS_NAME);
    // Test the condition IS_ERR(led_class).
    if (IS_ERR(led_class)) {
        // Set result to PTR_ERR(led_class).
        result = PTR_ERR(led_class);
        // Clean up only the resources acquired before this failed startup step.
        goto error_cdev;
    }
    // Set device to device_create(led_class, NULL, device_number, NULL, DEVICE_NAME).
    device = device_create(led_class, NULL, device_number, NULL, DEVICE_NAME);
    // Test the condition IS_ERR(device).
    if (IS_ERR(device)) {
        // Set result to PTR_ERR(device).
        result = PTR_ERR(device);
        // Clean up only the resources acquired before this failed startup step.
        goto error_class;
    }
    // Call pr_info with the arguments shown here.
    pr_info("PhonoStethos: registered /dev/%s\n", DEVICE_NAME);
    // Return 0 to the caller.
    return 0;

// Cleanup entry used after the corresponding initialization step fails.
error_class:
    /* API: class_destroy
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Release a registered kernel device class after its device is removed, including failed-startup cleanup.
     */
    // Call class_destroy with the arguments shown here.
    class_destroy(led_class);
// Cleanup entry used after the corresponding initialization step fails.
error_cdev:
    /* API: cdev_del
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Unregister the character-device callbacks after users can no longer open the published device.
     */
    // Call cdev_del with the arguments shown here.
    cdev_del(&led_cdev);
// Cleanup entry used after the corresponding initialization step fails.
error_number:
    /* API: unregister_chrdev_region
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Return the major/minor range acquired during module initialization. Only release it after successful allocation.
     */
    // Call unregister_chrdev_region with the arguments shown here.
    unregister_chrdev_region(device_number, 1);
// Cleanup entry used after the corresponding initialization step fails.
error_gpio:
    // Map the four low mask bits to GPIO 17, 27, 24 and 22.
    set_led_mask(0);
    // Visit the specified items/indexes in order.
    for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);
    // Call iounmap with the arguments shown here.
    iounmap(gpio);
    // Return result to the caller.
    return result;
}

static void __exit led_exit(void)
// Begin this local scope; scoped locks release when it ends.
{
    // Complete this expression or declaration.
    unsigned int index;
    // Reverse registration, turn LEDs off and return the pins to input.
    /* API: device_destroy
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Remove the character-device node associated with this class and device number before releasing registration.
     */
    // Call device_destroy with the arguments shown here.
    device_destroy(led_class, device_number);
    // Call cdev_del with the arguments shown here.
    cdev_del(&led_cdev);
    // Call class_destroy with the arguments shown here.
    class_destroy(led_class);
    // Call unregister_chrdev_region with the arguments shown here.
    unregister_chrdev_region(device_number, 1);
    // Map the four low mask bits to GPIO 17, 27, 24 and 22.
    set_led_mask(0);
    // Visit the specified items/indexes in order.
    for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);

    /* API: iounmap(mapped_address)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * Release the kernel mapping after the final GPIO access.
     */
    // Call iounmap with the arguments shown here.
    iounmap(gpio);
}

// Register this kernel module's callback or descriptive metadata.
module_init(led_init);
// Register this kernel module's callback or descriptive metadata.
module_exit(led_exit);
// Register this kernel module's callback or descriptive metadata.
MODULE_LICENSE("GPL");
// Register this kernel module's callback or descriptive metadata.
MODULE_DESCRIPTION("Raspberry Pi 4 four-LED mask character driver");
// Register this kernel module's callback or descriptive metadata.
MODULE_AUTHOR("PhonoStethos");
