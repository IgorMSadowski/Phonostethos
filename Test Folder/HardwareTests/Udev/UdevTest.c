/**
 * UdevTest.c - checks Udev Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - clock_gettime(): read elapsed time to limit the monitor run.
 * - list_devices(): list devices.
 * - watch_devices(): watch devices.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// libudev contexts, device properties, enumeration and hotplug monitoring:
// https://www.freedesktop.org/software/systemd/man/latest/libudev.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Observe the same block-device event API that Main uses, without mounting anything.
// Reference: https://www.freedesktop.org/software/systemd/man/latest/udev_monitor_receive_device.html
// Include Linux device enumeration and hotplug event monitoring.
#include <libudev.h>
// Include bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// Include errno and symbolic system-call error codes.
#include <errno.h>
// Include clock_gettime() and timespec to limit the test duration.
#include <time.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include process exit, allocation and numeric conversion helpers.
#include <stdlib.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>

static const char* text(const char* value) {
    // Test the condition value == NULL. If true, return "unknown" to the caller.
    if (value == NULL) return "unknown";
    // Return value to the caller.
    return value;
}

static int list_devices(struct udev* context) {
    // API: udev_enumerate_* takes a snapshot of current devices in the block subsystem.
    // Group the related fields in one plain data record.
    struct udev_enumerate* list = udev_enumerate_new(context);
    // Test the condition list == NULL. If true, return 1 to the caller.
    if (list == NULL) return 1;
    // Test the condition udev_enumerate_add_match_subsystem(list, "block") < 0 ||.
    // Call udev_enumerate_scan_devices with the arguments shown here.
    if (udev_enumerate_add_match_subsystem(list, "block") < 0 || udev_enumerate_scan_devices(list) < 0) {
        // Call udev_enumerate_unref with the arguments shown here.
        udev_enumerate_unref(list);
        // Return 1 to the caller.
        return 1;
    }
    // Group the related fields in one plain data record.
    struct udev_list_entry* entry;
    // Initialize count to 0.
    int count = 0;
    // Call udev_list_entry_foreach with the arguments shown here.
    udev_list_entry_foreach(entry, udev_enumerate_get_list_entry(list)) {
        // Group the related fields in one plain data record.
        struct udev_device* device = udev_device_new_from_syspath(context, udev_list_entry_get_name(entry));
        // Test the condition device == NULL. If true, skip the rest of this pass and check the next loop iteration.
        if (device == NULL) continue;
        /* API: udev_device_get_devnode
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the block-device path, for example /dev/sda1. Check nullptr before building the FileIO request.
         */
        // Print the diagnostic or test result for the operator.
        // Call text with the arguments shown here.
        // Call text with the arguments shown here.
        printf("%s  type=%s  filesystem=%s\n", text(udev_device_get_devnode(device)),
                    text(udev_device_get_devtype(device)),
                    /* API: udev_device_get_property_value
                     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
                     * Read a named property such as ID_FS_TYPE. The returned string is borrowed; copy it into the mailbox request before unref.
                     */
                    text(udev_device_get_property_value(device, "ID_FS_TYPE")));
        // Advance this index/counter for the next item.
        count++;
        /* API: udev_device_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the event-device reference after copying the required fields. Do not keep borrowed strings after this point.
         */
        // Call udev_device_unref with the arguments shown here.
        udev_device_unref(device);
    }
    // Call udev_enumerate_unref with the arguments shown here.
    udev_enumerate_unref(list);
    // Print the diagnostic or test result for the operator.
    printf("PASS: libudev enumeration completed (%d block-device entries)\n", count);
    // Return 0 to the caller.
    return 0;
}

static int watch_devices(struct udev* context, int seconds) {
    /* API: udev_monitor_new_from_netlink
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Subscribe to processed udev events, filter block devices, enable reception,
     * then poll the monitor descriptor. This needs a running udev daemon.
     */
    // Group the related fields in one plain data record.
    struct udev_monitor* monitor = udev_monitor_new_from_netlink(context, "udev");
    // Test the condition monitor == NULL. If true, return 1 to the caller.
    if (monitor == NULL) return 1;
    /* API: udev_monitor_filter_add_match_subsystem_devtype
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Filter monitor events to the required subsystem/device type before receiving. A negative return indicates failure.
     */
    // Test the condition udev_monitor_filter_add_match_subsystem_devtype(monitor, "block", NULL) < 0 ||.
    // Call udev_monitor_enable_receiving with the arguments shown here.
    if (udev_monitor_filter_add_match_subsystem_devtype(monitor, "block", NULL) < 0 ||
        /* API: udev_monitor_enable_receiving
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Enable delivery to the configured monitor. Check the return before asking for its descriptor.
         */
        udev_monitor_enable_receiving(monitor) < 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: cannot enable the udev monitor\n");
        /* API: udev_monitor_unref
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Release the monitor during teardown, after Main has stopped checking its descriptor.
         */
        // Call udev_monitor_unref with the arguments shown here.
        udev_monitor_unref(monitor);
        // Return 1 to the caller.
        return 1;
    }
    /* API: udev_monitor_get_fd
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Get the monitor's file descriptor for poll(). Poll with zero timeout in Main so USB checking does not block command dispatch.
     */
    // Initialize fd to udev_monitor_get_fd(monitor).
    int fd = udev_monitor_get_fd(monitor);
    // Test the condition fd < 0.
    if (fd < 0) {
        // Call udev_monitor_unref with the arguments shown here.
        udev_monitor_unref(monitor);
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("Monitor ready for %d seconds. Insert the test USB drive; safely unmount it before removal.\n", seconds);
    // Call fflush with the arguments shown here.
    fflush(stdout);
    // Initialize added to 0.
    int added = 0;
    // Initialize removed to 0.
    int removed = 0;
    // Initialize failed to false.
    bool failed = false;
    // Set the end time on the monotonic clock.
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
        perror("FAIL: udev clock");
        udev_monitor_unref(monitor);
        return 1;
    }
    deadline.tv_sec += seconds;
    while (true) {
        // Check the deadline before polling for the next event.
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
            perror("FAIL: udev clock");
            failed = true;
            break;
        }
        if (now.tv_sec > deadline.tv_sec ||
            (now.tv_sec == deadline.tv_sec && now.tv_nsec >= deadline.tv_nsec)) {
            break;
        }
        // Group the related fields in one plain data record.
        struct pollfd event = {fd, POLLIN, 0};
        // Initialize ready to poll(&event, 1, 250).
        int ready = poll(&event, 1, 250);
        // Test the condition ready < 0.
        if (ready < 0) {
            // Test the condition errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
            if (errno == EINTR) continue;
            // Call perror with the arguments shown here.
            perror("FAIL: udev poll");
            // Set failed to true.
            failed = true;
            // Leave the current loop or switch branch.
            break;
        }
        // Test the condition event.revents & (POLLERR | POLLHUP | POLLNVAL).
        if (event.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            // Set failed to true.
            failed = true;
            // Leave the current loop or switch branch.
            break;
        }
        // Test the condition ready == 0 || !(event.revents & POLLIN). If true, skip the rest of this pass and check the next loop iteration.
        if (ready == 0 || !(event.revents & POLLIN)) continue;
        // API: receive_device returns one event object; unref releases that object.
        // Group the related fields in one plain data record.
        struct udev_device* device = udev_monitor_receive_device(monitor);
        // Test the condition device == NULL. If true, skip the rest of this pass and check the next loop iteration.
        if (device == NULL) continue;
        /* API: udev_device_get_action
         * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
         * Read the event action string such as add/remove/change. The borrowed string may be nullptr and remains tied to this udev device.
         */
        // Initialize action to udev_device_get_action(device).
        const char* action = udev_device_get_action(device);
        // Print the diagnostic or test result for the operator.
        // Call text with the arguments shown here.
        // Call text with the arguments shown here.
        printf("%s  %s  type=%s  filesystem=%s\n", text(action),
                    text(udev_device_get_devnode(device)), text(udev_device_get_devtype(device)),
                    text(udev_device_get_property_value(device, "ID_FS_TYPE")));
        // Call fflush with the arguments shown here.
        fflush(stdout);
        // Test the condition action != NULL && strcmp(action, "add") == 0. If true, advance this index/counter for the next item.
        if (action != NULL && strcmp(action, "add") == 0) added++;
        // Test the condition action != NULL && strcmp(action, "remove") == 0. If true, advance this index/counter for the next item.
        if (action != NULL && strcmp(action, "remove") == 0) removed++;
        // Call udev_device_unref with the arguments shown here.
        udev_device_unref(device);
    }
    // Call udev_monitor_unref with the arguments shown here.
    udev_monitor_unref(monitor);
    // Test the condition failed. If true, return 1 to the caller.
    if (failed) return 1;
    // Test the condition added == 0 || removed == 0.
    if (added == 0 || removed == 0) {
        // Print the diagnostic or test result for the operator.
        printf("INCONCLUSIVE: add=%d remove=%d. Repeat and perform both actions.\n", added, removed);
        // Return 3 to the caller.
        return 3;
    }
    // Call puts with the arguments shown here.
    puts("PASS: add/remove block events received. Check that the printed nodes belong to your USB drive.");
    // Return 0 to the caller.
    return 0;
}

// Run this standalone test and return success only if its checks pass.
int main(int argc, char** argv) {
    // Initialize list to argc == 2 && strcmp(argv[1], "list") == 0.
    bool list = argc == 2 && strcmp(argv[1], "list") == 0;
    // Initialize seconds to 60.
    int seconds = 60;
    // Test the condition !list.
    if (!list) {
        // Test the condition (argc != 2 && argc != 3) || strcmp(argv[1], "watch") != 0.
        if ((argc != 2 && argc != 3) || strcmp(argv[1], "watch") != 0) {
            // Call puts with the arguments shown here.
            puts("Usage: UdevTest list\n       UdevTest watch [SECONDS: 1..300]");
            // Return 2 to the caller.
            return 2;
        }
        // Test the condition argc == 3.
        if (argc == 3) {
            // Initialize end to NULL.
            char* end = NULL;
            // Initialize value to strtol(argv[2], &end, 10).
            long value = strtol(argv[2], &end, 10);
            // Test the condition *argv[2] == '\0' || *end != '\0' || value < 1 || value > 300. If true, return 2 to the caller.
            if (*argv[2] == '\0' || *end != '\0' || value < 1 || value > 300) return 2;
            // Set seconds to (int)(value).
            seconds = (int)(value);
        }
    }
    // API: udev_new/unref create and release the userspace udev context.
    // Group the related fields in one plain data record.
    struct udev* context = udev_new();
    // Test the condition context == NULL.
    if (context == NULL) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: udev_new\n");
        // Return 1 to the caller.
        return 1;
    }
    // Declare result for this operation.
    int result;
    // Test the condition list. If true, set result to list_devices(context).
    if (list) result = list_devices(context);
    // Follow the alternative path when the previous condition is false.
    else result = watch_devices(context, seconds);
    /* API: udev_unref
     * Documentation: https://www.freedesktop.org/software/systemd/man/latest/libudev.html
     * Release the libudev context after its monitor is released.
     */
    // Call udev_unref with the arguments shown here.
    udev_unref(context);
    // Return result to the caller.
    return result;
}
