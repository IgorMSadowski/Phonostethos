/**
 * ThreadSupport.cpp implements the shared pthread helpers declared in ThreadSupport.h.
 * Queues, buffers and managers include the header and call these definitions.
 * PthreadLock acquires a mutex at construction and releases it at scope exit.
 */

#include "phonostethos/ThreadSupport.h" // Include the declarations implemented in this file.

#include <cerrno> // Provide errno and ETIMEDOUT for the timing APIs.
#include <cstdio> // Provide std::fprintf and stderr for pthread diagnostics.
#include <cstdlib> // Provide std::exit and EXIT_FAILURE when initialization fails.
#include <cstring> // Provide std::strerror to describe a pthread error number.

#include <time.h> // Provide the POSIX clock, sleep and deadline representation.

namespace {
constexpr long kNanosecondsPerMillisecond = 1000000L; // Convert a millisecond to nanoseconds.

timespec readMonotonicClock() { // Read the same clock used by the condition variables.
    timespec now{}; // Receive a snapshot of the monotonic clock.
    /* API: clock_gettime(CLOCK_MONOTONIC, &now)
     * Documentation: https://man7.org/linux/man-pages/man3/clock_gettime.3.html
     * Read elapsed time independently of calendar-clock changes.
     */
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) phono_app::checkPthread(errno); // Report a clock failure.
    return now; // Return the clock snapshot to the timing helpers.
}
} // namespace

double monotonicMilliseconds(void) { // Let the C USB monitor check its remaining time in milliseconds.
    const auto now = readMonotonicClock(); // Read the monotonic clock.
    return now.tv_sec * 1000.0 + now.tv_nsec / 1000000.0; // Convert both fields to milliseconds.
}

void sleepMilliseconds(double milliseconds) { // Pause audio and test workers without busy waiting.
    const auto seconds = static_cast<time_t>(milliseconds / 1000.0); // Keep the whole seconds.
    const auto remainder = milliseconds - seconds * 1000.0; // Find the remaining milliseconds.
    const timespec pause{seconds, static_cast<long>(remainder * kNanosecondsPerMillisecond)}; // Prepare the relative wait.
    /* API: nanosleep(&pause, nullptr)
     * Documentation: https://man7.org/linux/man-pages/man2/nanosleep.2.html
     * Pause for a relative interval. A signal can interrupt the wait.
     */
    nanosleep(&pause, nullptr); // Sleep once and let the caller recheck its state.
}

namespace phono_app {

// pthread functions return the error number themselves (not through errno).
void checkPthread(int error) { // Handle pthread error numbers directly instead of reading errno.
    if (error != 0) { // Test the condition error != 0.
        // Startup cannot continue with an uninitialized mutex or condition variable.
        std::fprintf(stderr, "pthread: %s\n", std::strerror(error)); // Print the diagnostic or test result for the operator.
        std::exit(EXIT_FAILURE); // Complete the call above with these remaining arguments.
    } // End this block, declaration or argument list.
} // End this block, declaration or argument list.

void initializeMutex(pthread_mutex_t& mutex) { // Initialize one pthread mutex and reject initialization failure.
    /* API: pthread_mutex_init
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Initialize the mutex at the supplied address; nullptr attributes select defaults. Returns 0 or an error number directly. Initialize once before sharing it.
     */
    checkPthread(pthread_mutex_init(&mutex, nullptr)); // Handle pthread error numbers directly instead of reading errno.
} // End this block, declaration or argument list.

void initializeCondition(pthread_cond_t& condition) { // Initialize a condition variable that uses CLOCK_MONOTONIC deadlines.
    pthread_condattr_t attributes; // Declare attributes for this operation.
    /* API: pthread_condattr_init
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Initialize attributes used to create a condition variable. Check its returned pthread error number before using the attributes.
     */
    checkPthread(pthread_condattr_init(&attributes)); // Handle pthread error numbers directly instead of reading errno.
    /* API: pthread_condattr_setclock
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Select CLOCK_MONOTONIC for condition deadlines. This keeps elapsed-time waits independent of wall-clock/calendar adjustments.
     */
    const int clock_error = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC); // Initialize clock error to pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC).
    int init_error = clock_error; // Initialize init error to clock_error.
    if (clock_error == 0) { // Test the condition clock_error == 0.
        /* API: pthread_cond_init
         * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
         * Initialize the condition variable with its configured attributes. It wakes waiters; protected fields/queue records hold the actual state/data.
         */
        init_error = pthread_cond_init(&condition, &attributes); // Set init error to pthread_cond_init(&condition, &attributes).
    } // End this block, declaration or argument list.
    /* API: pthread_condattr_destroy
     * Documentation: https://man7.org/linux/man-pages/man7/pthreads.7.html
     * Release the temporary condition attributes after condition creation; it does not destroy the initialized condition variable.
     */
    pthread_condattr_destroy(&attributes); // Call pthread_condattr_destroy with the arguments shown here.
    checkPthread(init_error); // Handle pthread error numbers directly instead of reading errno.
} // End this block, declaration or argument list.

std::chrono::nanoseconds waitDeadline(long milliseconds) { // Calculate the end time once for this wait.
    const auto now = readMonotonicClock(); // Read the same clock that pthreads uses.
    return std::chrono::seconds(now.tv_sec) + std::chrono::nanoseconds(now.tv_nsec)
           + std::chrono::milliseconds(milliseconds); // Add the budget without rounding the clock.
}

bool waitUntil(pthread_cond_t& condition, pthread_mutex_t& mutex,
               std::chrono::nanoseconds deadline) {
    const auto seconds = std::chrono::floor<std::chrono::seconds>(deadline); // Split out the whole seconds.
    const auto nanoseconds = deadline - seconds; // Keep a fraction within the current second.
    const timespec end{static_cast<time_t>(seconds.count()), static_cast<long>(nanoseconds.count())}; // Build the POSIX deadline.
    /* API: pthread_cond_timedwait
     * Documentation: https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html
     * Wait for a signal or the deadline. The caller holds the mutex on entry.
     * Pthreads releases it while waiting and reacquires it before returning.
     */
    const int result = pthread_cond_timedwait(&condition, &mutex, &end); // Wait without holding the mutex.
    if (result == ETIMEDOUT) return false; // The caller can stop waiting.
    checkPthread(result); // Handle unexpected errors before shared state is accessed.
    return true; // Recheck the protected condition after a wake-up.
}

PthreadLock::PthreadLock(pthread_mutex_t& mutex) : mutex_(mutex) { // Keep a reference to the caller's mutex.
    /* API: pthread_mutex_lock
     * Documentation: https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
     * Lock the mutex before reading or changing the associated shared data. Pair it with unlock after the protected work. Pthread errors are returned directly.
     */
    checkPthread(pthread_mutex_lock(&mutex_)); // Acquire the mutex before accessing the associated shared state.
}

/* API: pthread_mutex_unlock
 * Documentation: https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
 * Release the mutex so another thread can use the shared object. The caller must own the mutex.
 */
PthreadLock::~PthreadLock() { // Release the mutex even when the caller returns early.
    pthread_mutex_unlock(&mutex_); // Let another thread enter the protected section.
}

} // namespace phono_app
