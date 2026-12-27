/**
 * PhonoStethos LED character device driver for the Raspberry Pi 4.
 *
 * LedDriver.cpp opens /dev/phonostethos_leds and writes one binary mask byte.
 * Bits 0–3 select the Heart, Lung, General and Recording LEDs, respectively.
 *
 * Main functions:
 * - set_gpio_function(): configure a GPIO as an input or output.
 * - set_led_mask(): turn each LED on or off according to the mask.
 * - led_open() / led_release(): associate the opened file with the GPIO mapping.
 * - led_write(): validate a mask and update all four LEDs.
 * - led_init() / led_exit(): register or remove the driver and its resources.
 *
 * References:
 * GPIO registers: https://datasheets.raspberrypi.com/bcm2711/bcm2711-peripherals.pdf
 * Kernel APIs: https://docs.kernel.org/core-api/kernel-api.html
 * MMIO access: https://docs.kernel.org/driver-api/device-io.html
 * Kernel mutexes: https://docs.kernel.org/locking/mutex-design.html
 */

// Character-device registration: struct cdev, cdev_init(), cdev_add().
#include <linux/cdev.h>
// Device class and device creation: class_create(), device_create().
#include <linux/device.h>
// Kernel file types and file_operations callbacks.
#include <linux/fs.h>
// Memory-mapped I/O: ioremap(), readl(), writel(), iounmap().
#include <linux/io.h>
// Module initialization, removal and metadata.
#include <linux/module.h>
// Kernel mutex for concurrent write() requests.
#include <linux/mutex.h>
// Fixed-width kernel integer types: uint8_t and u32.
#include <linux/types.h>
// copy_from_user(): safely copy bytes from an application.
#include <linux/uaccess.h>

// Name of the device node: /dev/phonostethos_leds.
#define DEVICE_NAME "phonostethos_leds"
// Linux device class: /sys/class/phonostethos.
#define CLASS_NAME "phonostethos"
// Physical GPIO base on the Raspberry Pi 4 (BCM2711).
// https://datasheets.raspberrypi.com/bcm2711/bcm2711-peripherals.pdf#page=7
#define GPIO_BASE 0xFE200000

// GPIO register layout defined in the official BCM2711 ARM Peripherals datasheet.
// https://datasheets.raspberrypi.com/bcm2711/bcm2711-peripherals.pdf#page=67
struct GpioRegisters {
    // Function select: 3 bits per GPIO, 10 GPIOs per register (offsets 0x00–0x14).
    u32 GPFSEL[6];
    // Reserved 4-byte gap at offset 0x18, so GPSET starts at 0x1C.
    u32 reserved1;
    // Output set: write a 1 to set the corresponding GPIO high (0x1C–0x20).
    u32 GPSET[2];
    // Reserved 4-byte gap at offset 0x24, so GPCLR starts at 0x28.
    u32 reserved2;
    // Output clear: write a 1 to set the corresponding GPIO low (0x28–0x2C).
    u32 GPCLR[2];
};

// Pointer to the GPIO registers mapped by ioremap(); __iomem marks I/O memory.
static struct GpioRegisters __iomem *gpio;
// Device identifier containing the major and minor numbers.
static dev_t device_number;
// Character-device structure linking the device number to its file operations.
static struct cdev led_cdev;
// Device class created with class_create() and used by device_create().
static struct class *led_class;
// GPIOs in mask-bit order: Heart, Lung, General, Recording.
static const unsigned int led_pins[4] = {17, 27, 24, 22};
// Declare and initialize the kernel mutex protecting complete LED-mask updates.
static DEFINE_MUTEX(led_lock);

// Configure a GPIO function (000 = input, 001 = output).
static void set_gpio_function(unsigned int pin, unsigned int function)
{
    // Select the GPFSEL register containing this pin.
    unsigned int register_index = pin / 10;
    
    // Select the first bit of the pin's three-bit function field.
    unsigned int shift = (pin % 10) * 3;

    /* API: readl(address) / writel(value, address)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * readl() reads a 32-bit hardware register through its mapped I/O address.
     * writel() writes a 32-bit value to that address.
     * The address is obtained from the register field using &.
     */

    // Read the current function settings of all pins in this register.
    u32 value = readl(&gpio->GPFSEL[register_index]);

    // Shift 111 into the GPIO's three-bit field, then invert it to 000.
    // AND clears that field (e.g. 101 & 000 = 000) and preserves all other bits.
    value = value & ~(0b111U << shift);

    // OR inserts the new function (e.g. 000 | 001 = 001 for output).
    value = value | (function << shift);

    // Apply the updated function-select register.
    writel(value, &gpio->GPFSEL[register_index]);
}

// Apply the four-bit LED mask. Example: 0x05 turns Heart and General on.
static void set_led_mask(uint8_t mask)
{
    // Index for the four-LED loop.
    unsigned int index;
    // Update each LED.
    for (index = 0; index < 4; index++) {
        // GPIO number corresponding to this mask bit.
        unsigned int pin = led_pins[index];
        // Physical GPIO bit mask; all four pins are in register bank 0 (GPIO 0–31).
        unsigned int gpio_bit = 1U << pin;
        // Test the LED's logical mask bit: 1 = on, 0 = off.
        if (mask & (1U << index)) {
            // Writing a 1 to GPSET raises the selected GPIO to HIGH.
            writel(gpio_bit, &gpio->GPSET[0]);
        } else {
            // Writing a 1 to GPCLR lowers the selected GPIO to LOW.
            writel(gpio_bit, &gpio->GPCLR[0]);
        }
    }
}

// Kernel callback invoked when an application opens the device.
// inode describes the device; file represents this particular open instance.
static int led_open(struct inode *inode, struct file *file)
{
    // private_data is a void * field for driver-specific data associated with this open file.
    // Store the mapped GPIO address there for the validation in led_write().
    file->private_data = gpio;
    // Open succeeded.
    return 0;
}

// Kernel callback invoked when the last reference to the open file is released.
static int led_release(struct inode *inode, struct file *file)
{
    // Remove this open file's reference to the GPIO mapping.
    file->private_data = NULL;
    // Release succeeded.
    return 0;
}

// Kernel write callback: accept exactly one byte containing the four-bit mask.
// ssize_t: signed byte count (nonnegative on success, negative on error).
// __user: marks an address in user space; const means the buffer is read-only here.
// size_t: unsigned byte count requested by the application.
// loff_t *offset: pointer to the file position; unused by this mask-based device.
static ssize_t led_write(struct file *file, const char __user *buffer, size_t length, loff_t *offset)
{
    // LED mask received from the application.
    uint8_t mask;
    // Reject a file without an associated device mapping.
    if (file->private_data == NULL) return -ENODEV;
    // Reject writes that contain more or less than one byte.
    if (length != 1) return -EINVAL;

    /* API: copy_from_user(destination, user_address, byte_count)
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Safely copy data from an application's memory into a kernel variable.
     * Returns the number of bytes that could not be copied (0 = success).
     */
    // Copy the mask into kernel memory or report an invalid user address.
    if (copy_from_user(&mask, buffer, 1) != 0) return -EFAULT;

    // Only the four low bits are valid (0x00–0x0F).
    if (mask > 0x0F) return -EINVAL;

    /* API: mutex_lock(mutex) / mutex_unlock(mutex)
     * Documentation: https://docs.kernel.org/locking/mutex-design.html
     * mutex_lock() acquires the kernel mutex, waiting if another writer owns it.
     * mutex_unlock() releases it so the next writer can update all four LEDs.
     * This prevents two simultaneous mask writes from being mixed together.
     */
    mutex_lock(&led_lock);
    // Apply the complete LED mask while holding the mutex.
    set_led_mask(mask);
    mutex_unlock(&led_lock);
    // Report one byte successfully written to the application.
    return 1;
}

// Register the callbacks used by Linux for operations on the device file.
static const struct file_operations led_operations = {
    // Link the callbacks to this kernel module.
    .owner = THIS_MODULE,
    // Called by open().
    .open = led_open,
    // Called when the open file is released.
    .release = led_release,
    // Called by write().
    .write = led_write,
    // Seeking leaves the current file position unchanged. Useful for audio etc not leds.
    .llseek = noop_llseek,
};

// Initialize the driver when the kernel loads the module (insmod).
static int __init led_init(void)
{
    // Return code from initialization APIs.
    int result;
    // Index for the four-LED loop.
    unsigned int index;
    // Kernel device structure returned by device_create(); represents the published device.
    struct device *device;

    /* API: ioremap(physical_address, byte_count)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * Map the 48-byte GPIO register range described by GpioRegisters
     * into the kernel's virtual address space.
     * Returns a mapped I/O pointer that can be used with readl() and writel(),
     * or NULL if the mapping fails.
     */
    gpio = ioremap(GPIO_BASE, sizeof(struct GpioRegisters));
    // Abort if the GPIO registers could not be mapped.
    if (gpio == NULL) return -ENOMEM;
    // Clear all output latches before configuring the LEDs as outputs.
    set_led_mask(0);
    for (index = 0; index < 4; index++) {
        // Configure each LED GPIO as an output (function 001).
        set_gpio_function(led_pins[index], 1);
    }

    /* API: alloc_chrdev_region() / cdev_init() / cdev_add()
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * alloc_chrdev_region(&number, first_minor, count, name) reserves device numbers.
     * cdev_init(&cdev, &operations) connects the character device to its callbacks.
     * cdev_add(&cdev, number, count) registers that device with the kernel.
     * cdev_del(&cdev) unregisters it; unregister_chrdev_region(number, count)
     * releases the reserved major/minor range.
     * On failure, release the resources that were successfully acquired.
     */
    
    // Allocate one device number, starting at minor 0.
    result = alloc_chrdev_region(&device_number, 0, 1, DEVICE_NAME);
    if (result < 0) {
        // Number allocation failed: restore the GPIOs and release the mapping.
        set_led_mask(0);
        for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);
        iounmap(gpio);
        return result;
    }
    // Associate the device with led_operations.
    cdev_init(&led_cdev, &led_operations);
    // Register the character device for the allocated number.
    result = cdev_add(&led_cdev, device_number, 1);
    if (result < 0) {
        // Character-device registration failed: release the number and GPIO mapping.
        unregister_chrdev_region(device_number, 1);
        set_led_mask(0);
        for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);
        iounmap(gpio);
        return result;
    }

    /* API: class_create() / device_create() / IS_ERR() / PTR_ERR()
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * class_create(name) creates the Linux device class.
     * class_destroy(class) releases a successfully created class.
     * device_create(class, parent, number, data, name) publishes the device;
     * devtmpfs/udev provides the corresponding node in /dev.
     * IS_ERR(pointer) detects an encoded error; PTR_ERR(pointer) extracts its code.
     */

    // Create the PhonoStethos class.
    led_class = class_create(CLASS_NAME);
    if (IS_ERR(led_class)) {
        result = PTR_ERR(led_class);
        // Class creation failed: unregister the character device and release its number.
        cdev_del(&led_cdev);
        unregister_chrdev_region(device_number, 1);
        set_led_mask(0);
        for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);
        iounmap(gpio);
        return result;
    }
    // Publish /dev/phonostethos_leds under the class and device number.
    device = device_create(led_class, NULL, device_number, NULL, DEVICE_NAME);
    if (IS_ERR(device)) {
        result = PTR_ERR(device);
        // Device creation failed: remove the class and release all earlier resources.
        class_destroy(led_class);
        cdev_del(&led_cdev);
        unregister_chrdev_region(device_number, 1);
        set_led_mask(0);
        for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);
        iounmap(gpio);
        return result;
    }
    // pr_info() records a successful registration in the kernel log (dmesg).
    pr_info("PhonoStethos: registered /dev/%s\n", DEVICE_NAME);
    // Module initialization succeeded.
    return 0;

}

// Release the driver's resources when the kernel unloads the module (rmmod).
static void __exit led_exit(void)
{
    // Index for the four-LED loop.
    unsigned int index;

    /* API: device_destroy(class, number)
     * Documentation: https://docs.kernel.org/core-api/kernel-api.html
     * Removes the device published by device_create(), allowing its /dev node
     * to be removed before the character device and class are unregistered.
     */
    device_destroy(led_class, device_number);
    // Release the character-device registration, class and device number.
    cdev_del(&led_cdev);
    class_destroy(led_class);
    unregister_chrdev_region(device_number, 1);
    // Turn off all LEDs and return the pins to input mode.
    set_led_mask(0);
    for (index = 0; index < 4; index++) set_gpio_function(led_pins[index], 0);

    /* API: iounmap(mapped_address)
     * Documentation: https://docs.kernel.org/driver-api/device-io.html
     * Release the virtual I/O mapping created by ioremap() after the final access.
     */
    iounmap(gpio);
}

// Register the module's entry and exit callbacks with the kernel.
module_init(led_init);
module_exit(led_exit);
// Module metadata, available through modinfo.
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Raspberry Pi 4 four-LED mask character driver");
MODULE_AUTHOR("Igor Sadowski");
