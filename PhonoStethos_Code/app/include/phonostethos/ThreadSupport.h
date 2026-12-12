/**
 * ThreadSupport.h - provides the small pthread helpers shared by queues, buffers and managers.
 *
 * CONNECTIONS: This header declares the pthread helpers implemented in ThreadSupport.cpp. PthreadLock pairs lock/unlock through scope lifetime; it is not a queue or mailbox. Manager .cpp files still call the real pthread creation/scheduling APIs.
 *
 * FUNCTIONS:
 * - checkPthread(): handle pthread error numbers directly instead of reading errno.
 * - initializeMutex(): initialize one pthread mutex and reject initialization failure.
 * - initializeCondition(): initialize a condition variable that uses CLOCK_MONOTONIC deadlines.
 * - monotonicMilliseconds(): read elapsed time from the monotonic clock.
 * - sleepMilliseconds(): pause the calling thread for a short duration.
 * - waitDeadline(): calculate an absolute deadline from a millisecond budget.
 * - waitUntil(): wait for a condition using that same deadline.
 * - PthreadLock(): lock on construction and unlock when leaving scope.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX threads: creation, joining, mutexes and condition variables:
// https://man7.org/linux/man-pages/man7/pthreads.7.html
// pthread mutex lock, try-lock and unlock:
// https://man7.org/linux/man-pages/man3/pthread_mutex_lock.3p.html
// Condition waits: mutex release/reacquisition and absolute timeouts:
// https://man7.org/linux/man-pages/man3/pthread_cond_timedwait.3p.html
// These links document external library/OS APIs; project class methods are
// implemented in ThreadSupport.cpp.


#pragma once // Compile these declarations once per translation unit, even if included repeatedly.

// The standalone C hardware tests also call these two timing helpers.
#ifdef __cplusplus
extern "C" {
#endif
double monotonicMilliseconds(void); // Read the monotonic clock in milliseconds.
void sleepMilliseconds(double milliseconds); // Pause the calling thread.
#ifdef __cplusplus
}

#include <chrono> // Provide a type that preserves the clock's deadline precision.
#include <pthread.h> // Provide pthread mutex and condition variable types.

namespace phono_app {

void checkPthread(int error); // Stop with a diagnostic when pthreads returns an error.
void initializeMutex(pthread_mutex_t& mutex); // Initialize an existing mutex.
void initializeCondition(pthread_cond_t& condition); // Initialize a condition variable with a monotonic clock.

std::chrono::nanoseconds waitDeadline(long milliseconds); // Calculate the end time once.
bool waitUntil(pthread_cond_t& condition, pthread_mutex_t& mutex,
               std::chrono::nanoseconds deadline); // Wait for a signal or return false at the deadline.

// This small scope guard only pairs pthread_mutex_lock with unlock.
// Returning early from a function still releases the mutex.
// READING THE COMMUNICATION CODE: { PthreadLock lock(mutex); ... } locks on entry
// and unlocks at the closing brace. It protects the mailbox/queue/buffer data
// accessed in that scope; it does not itself store or transfer any message.
class PthreadLock { // Declare PthreadLock and its related operations/state.
public: // The class operations callable by other code.
    explicit PthreadLock(pthread_mutex_t& mutex); // Acquire the caller's mutex.
    ~PthreadLock(); // Release the mutex when this guard leaves scope.
    PthreadLock(const PthreadLock&) = delete; // Disallow copying this resource-owning object.
    PthreadLock& operator=(const PthreadLock&) = delete; // Disallow copying this resource-owning object.
private: // Internal helpers and state used by this class.
    pthread_mutex_t& mutex_; // Declare mutex for this class instance.
}; // End this block, declaration or argument list.
}  // namespace phono_app
#endif // __cplusplus
