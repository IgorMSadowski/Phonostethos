/**
 * SchedulerTest.c - checks Scheduler Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - check_settings(): check settings.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// Linux pthread CPU affinity:
// https://man7.org/linux/man-pages/man3/pthread_setaffinity_np.3.html
// Linux scheduling policies and real-time priorities:
// https://man7.org/linux/man-pages/man7/sched.7.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Request the project's exact thread settings on four short-lived test workers.
// This does not inspect or change the running PhonoStethos server's threads.
// Include POSIX thread creation, mutexes and condition-variable APIs.
#include <pthread.h>
// Include CPU affinity masks and Linux scheduling policies/priorities.
#include <sched.h>
// Include Linux nice-value control, distinct from real-time scheduler priority.
#include <sys/resource.h>
// Include the sys/syscall.h declarations used by this source file.
#include <sys/syscall.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include errno and symbolic system-call error codes.
#include <errno.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>

// Declare struct for this operation.
typedef struct {
    // Declare name for this operation.
    const char* name;
    // Declare core for this operation.
    int core;
    // Declare policy for this operation.
    int policy;
    // Declare priority for this operation.
    int priority;
    // Declare success for this operation.
    bool success;
// Complete this expression or declaration.
} Settings;

static void* check_settings(void* argument) {
    // Initialize wanted to (Settings*)(argument).
    Settings* wanted = (Settings*)(argument);
    // Set wanted->success to true.
    wanted->success = true;
    // Declare cpus for this operation.
    cpu_set_t cpus;
    // Call CPU_ZERO with the arguments shown here.
    CPU_ZERO(&cpus);
    // Call CPU_SET with the arguments shown here.
    CPU_SET(wanted->core, &cpus);
    // API: pthread_setaffinity_np restricts this thread to the selected CPU core.
    /* API: pthread_self
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Return the calling pthread handle, used when setting this worker's affinity or scheduling policy.
     */
    // Initialize result to pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus).
    int result = pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
    // Test the condition result != 0.
    if (result != 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "%s affinity: %s\n", wanted->name, strerror(result));
        // Set wanted->success to false.
        wanted->success = false;
    }
    // Group the related fields in one plain data record.
    struct sched_param parameters = {0};
    // Set parameters.sched priority to wanted->priority.
    parameters.sched_priority = wanted->priority;
    // API: pthread_setschedparam requests a policy and its static RT priority.
    // Set result to pthread_setschedparam(pthread_self(), wanted->policy, &parameters).
    result = pthread_setschedparam(pthread_self(), wanted->policy, &parameters);
    // Test the condition result != 0.
    if (result != 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "%s scheduling: %s\n", wanted->name, strerror(result));
        // Set wanted->success to false.
        wanted->success = false;
    }
    // Test the condition wanted->policy == SCHED_OTHER.
    if (wanted->policy == SCHED_OTHER) {
        // Linux nice is per thread. gettid identifies this worker, not all workers.
        /* API: setpriority
         * Documentation: https://man7.org/linux/man-pages/man2/setpriority.2.html
         * Set the calling Linux thread's nice value with PRIO_PROCESS and ID 0. Nice 0 is normal SCHED_OTHER weight; it is distinct from FIFO priority 50/80. Returns 0 or -1 with errno.
         */
        // Test the condition setpriority(PRIO_PROCESS, syscall(SYS_gettid), 0) != 0.
        if (setpriority(PRIO_PROCESS, syscall(SYS_gettid), 0) != 0) {
            // Call perror with the arguments shown here.
            perror("nice 0");
            // Set wanted->success to false.
            wanted->success = false;
        }
    }
    // Initialize policy to -1.
    int policy = -1;
    // Group the related fields in one plain data record.
    struct sched_param actual = {0};
    // Test the condition pthread_getschedparam(pthread_self(), &policy, &actual) != 0. If true, set wanted->success to false.
    if (pthread_getschedparam(pthread_self(), &policy, &actual) != 0) wanted->success = false;
    // Declare actual cpus for this operation.
    cpu_set_t actual_cpus;
    // Call CPU_ZERO with the arguments shown here.
    CPU_ZERO(&actual_cpus);
    // Test the condition pthread_getaffinity_np(pthread_self(), sizeof(actual_cpus), &actual_cpus) != 0. If true, set wanted->success to false.
    if (pthread_getaffinity_np(pthread_self(), sizeof(actual_cpus), &actual_cpus) != 0) wanted->success = false;
    // Test the condition !CPU_ISSET(wanted->core, &actual_cpus) || CPU_COUNT(&actual_cpus) != 1 ||.
    // Complete this expression or declaration.
    if (!CPU_ISSET(wanted->core, &actual_cpus) || CPU_COUNT(&actual_cpus) != 1 ||
        policy != wanted->policy || actual.sched_priority != wanted->priority) wanted->success = false;
    // Set errno to 0.
    errno = 0;
    // Initialize nice value to getpriority(PRIO_PROCESS, syscall(SYS_gettid)).
    int nice_value = getpriority(PRIO_PROCESS, syscall(SYS_gettid));
    // Test the condition errno != 0 || (wanted->policy == SCHED_OTHER && nice_value != 0). If true, set wanted->success to false.
    if (errno != 0 || (wanted->policy == SCHED_OTHER && nice_value != 0)) wanted->success = false;
    // Initialize policy name to "OTHER/UNEXPECTED".
    const char* policy_name = "OTHER/UNEXPECTED";
    // Test the condition policy == SCHED_OTHER. If true, set policy name to "sched_other".
    if (policy == SCHED_OTHER) policy_name = "SCHED_OTHER";
    // Test the condition policy == SCHED_FIFO. If true, set policy name to "sched_fifo".
    if (policy == SCHED_FIFO) policy_name = "SCHED_FIFO";
    // Print the diagnostic or test result for the operator.
    printf("%s: requested core %d; actual CPU %d, %s priority %d, nice %d -> %s\n",
                wanted->name, wanted->core, sched_getcpu(), policy_name,
                actual.sched_priority, nice_value, wanted->success ? "PASS" : "FAIL");
    // A FIFO test worker performs no endless loop or audio processing.
    return NULL;
}

// Run this standalone test and return success only if its checks pass.
int main(void) {
    // Initialize tests to {.
    Settings tests[4] = {
        {"th_Main", 0, SCHED_OTHER, 0, false},
        {"th_Network", 3, SCHED_OTHER, 0, false},
        {"th_AudioDSP", 1, SCHED_FIFO, 80, false},
        {"th_FileIO", 2, SCHED_FIFO, 50, false}
    };
    // Initialize success to true.
    bool success = true;
    // Visit the specified items/indexes in order.
    for (int i = 0; i < 4; i++) {
        // Declare worker for this operation.
        pthread_t worker;
        // Initialize result to pthread_create(&worker, NULL, check_settings, &tests[i]).
        int result = pthread_create(&worker, NULL, check_settings, &tests[i]);
        // Test the condition result != 0.
        if (result != 0) {
            // Print the diagnostic or test result for the operator.
            fprintf(stderr, "FAIL: create worker: %s\n", strerror(result));
            // Return 1 to the caller.
            return 1;
        }
        // Test the condition pthread_join(worker, NULL) != 0 || !tests[i].success. If true, set success to false.
        if (pthread_join(worker, NULL) != 0 || !tests[i].success) success = false;
    }
    // Test the condition !success.
    if (!success) {
        // Call puts with the arguments shown here.
        puts("FAIL: check permissions (root/CAP_SYS_NICE), CPU availability and RT limits on the Pi.");
        // Return 1 to the caller.
        return 1;
    }
    // Call puts with the arguments shown here.
    puts("PASS: all four scheduling requests/readbacks match the design");
    // Return 0 to the caller.
    return 0;
}
