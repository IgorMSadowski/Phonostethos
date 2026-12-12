/**
 * TcpTest.c - checks Tcp Test with a small repeatable program.
 *
 * CONNECTIONS: The includes below identify the real project APIs/libraries under test. Its Makefile or app/CMakeLists.txt builds this test separately from the production server. Read the neighboring README before running a hardware test.
 *
 * FUNCTIONS:
 * - set_timeouts(): set timeouts.
 * - send_all(): retry partial TCP sends using an offset and a cumulative deadline.
 * - receive_all(): receive all.
 * - serve(): serve.
 * - connect_client(): connect client.
 * - main(): run this standalone test and return success only if its checks pass.
 */

// API DOCUMENTATION FOR THIS FILE:
// POSIX TCP socket API; follow the related bind/listen/accept/send/recv pages:
// https://man7.org/linux/man-pages/man2/socket.2.html
// POSIX descriptor open/flags; related read/write/close system calls:
// https://man7.org/linux/man-pages/man2/open.2.html
// These links document external library/OS APIs; project class methods are
// implemented in the corresponding project headers and source files.


// Include C bool, true and false.
#include <stdbool.h>
// Two-terminal TCP check. Uses port 9090 so it is separate from the real server.
// Include fixed-width PCM and protocol integer types.
#include <stdint.h>
// Include IPv4 text/binary conversion and network byte order.
#include <arpa/inet.h>
// Include TCP socket creation, connection, sending, receiving and options.
#include <sys/socket.h>
// Include bounded descriptor-readiness checks for sockets and udev.
#include <poll.h>
// Include POSIX descriptor read/write/close and synchronization calls.
#include <unistd.h>
// Include errno and symbolic system-call error codes.
#include <errno.h>
// Include printf/fprintf/puts console diagnostics.
#include <stdio.h>
// Include process exit, allocation and numeric conversion helpers.
#include <stdlib.h>
// Include memory/string copying, comparisons and strerror diagnostics.
#include <string.h>

static bool set_timeouts(int fd) {
    // Group the related fields in one plain data record.
    struct timeval timeout = {3, 0};
    /* API: setsockopt
     * Documentation: https://man7.org/linux/man-pages/man2/setsockopt.2.html
     * Set the named socket option using a pointer and its exact byte size. Check the return; options here configure reuse and per-call send/receive timeouts.
     */
    // Return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 && to the caller.
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
           // Call setsockopt with the arguments shown here.
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0;
}

// Retry partial TCP sends using an offset and a cumulative deadline.
static bool send_all(int fd, const uint8_t* bytes, size_t length) {
    // Initialize offset to 0.
    size_t offset = 0;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (offset < length) {
        // API: send may accept only part of the bytes. Keep the accepted offset.
        // Initialize count to send(fd, bytes + offset, length - offset, MSG_NOSIGNAL).
        ssize_t count = send(fd, bytes + offset, length - offset, MSG_NOSIGNAL);
        // Test the condition count < 0 && errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
        if (count < 0 && errno == EINTR) continue;
        // Test the condition count <= 0. If true, report failure or no available item to the caller.
        if (count <= 0) return false;
        // Update offset using += (size_t)(count).
        offset += (size_t)(count);
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

static bool receive_all(int fd, uint8_t* bytes, size_t length) {
    // Initialize offset to 0.
    size_t offset = 0;
    // Repeat this block while its condition remains true; recheck shared state on each pass.
    while (offset < length) {
        // API: recv returns bytes, not whole protocol packets. Zero means disconnection.
        // Initialize count to recv(fd, bytes + offset, length - offset, 0).
        ssize_t count = recv(fd, bytes + offset, length - offset, 0);
        // Test the condition count < 0 && errno == EINTR. If true, skip the rest of this pass and check the next loop iteration.
        if (count < 0 && errno == EINTR) continue;
        // Test the condition count <= 0. If true, report failure or no available item to the caller.
        if (count <= 0) return false;
        // Update offset using += (size_t)(count).
        offset += (size_t)(count);
    }
    // Report success, readiness or an available result to the caller.
    return true;
}

static int serve(uint16_t port) {
    // API: socket -> bind -> listen prepares a TCP listening endpoint.
    // Initialize listener to socket(AF_INET, SOCK_STREAM, 0).
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    // Test the condition listener < 0.
    if (listener < 0) { perror("socket"); return 1; }
    // Initialize reuse to 1.
    int reuse = 1;
    // Call setsockopt with the arguments shown here.
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    // Group the related fields in one plain data record.
    struct sockaddr_in address = {0};
    // Set address.sin family to AF_INET.
    address.sin_family = AF_INET;
    // Set address.sin addr.s addr to htonl(INADDR_ANY).
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    // Set address.sin port to htons(port).
    address.sin_port = htons(port);
    // Test the condition bind(listener, (struct sockaddr*)&address, sizeof(address)) != 0 ||.
    // Call listen with the arguments shown here.
    if (bind(listener, (struct sockaddr*)&address, sizeof(address)) != 0 || listen(listener, 1) != 0) {
        // Call perror with the arguments shown here.
        perror("FAIL: bind/listen");
        // Call close with the arguments shown here.
        close(listener);
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("Listening on TCP port %u; waiting up to 30 seconds for the test client\n", port);
    // Call fflush with the arguments shown here.
    fflush(stdout);
    // Group the related fields in one plain data record.
    struct pollfd event = {listener, POLLIN, 0};
    // Declare ready for this operation.
    int ready;
    do { ready = poll(&event, 1, 30000); } while (ready < 0 && errno == EINTR);
    // Test the condition ready <= 0 || !(event.revents & POLLIN).
    if (ready <= 0 || !(event.revents & POLLIN)) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: no client arrived within the test window\n");
        // Call close with the arguments shown here.
        close(listener);
        // Return 1 to the caller.
        return 1;
    }
    // API: accept returns a NEW descriptor for the client, separate from listener.
    // Initialize client to accept(listener, NULL, NULL).
    int client = accept(listener, NULL, NULL);
    // Call close with the arguments shown here.
    close(listener);
    // Test the condition client < 0.
    if (client < 0) { perror("accept"); return 1; }
    // Initialize success to set_timeouts(client).
    bool success = set_timeouts(client);
    // Declare bytes for this operation.
    uint8_t bytes[5];
    // The demo sends SET_GAIN (2), value 101 (0.5x), as five big-endian bytes.
    // Initialize expected to {2, 0, 0, 0, 101}.
    const uint8_t expected[5] = {2, 0, 0, 0, 101};
    // Test the condition !success || !receive_all(client, bytes, sizeof(bytes)) ||.
    // Call memcmp with the arguments shown here.
    if (!success || !receive_all(client, bytes, sizeof(bytes)) ||
        memcmp(bytes, expected, sizeof(bytes)) != 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: did not receive the expected five-byte command\n");
        // Call close with the arguments shown here.
        close(client);
        // Return 1 to the caller.
        return 1;
    }
    // Print the diagnostic or test result for the operator.
    printf("Received SET_GAIN code 101 (0.5x)\n");
    // Test StatusPacket response.
    uint8_t reply[5] = {0x02, 1, 1, 1, 0};
    // Set success to send_all(client, reply, sizeof(reply)).
    success = send_all(client, reply, sizeof(reply));
    // Test the condition close(client) != 0. If true, set success to false.
    if (close(client) != 0) success = false;
    // Test the condition !success. If true, print the diagnostic or test result for the operator.
    if (!success) { fprintf(stderr, "FAIL: sending StatusPacket reply\n"); return 1; }
    // Call puts with the arguments shown here.
    puts("PASS: TCP accept, command reception and reply transmission");
    // Return 0 to the caller.
    return 0;
}

static int connect_client(const char* host, uint16_t port) {
    // Initialize fd to socket(AF_INET, SOCK_STREAM, 0).
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    // Test the condition fd < 0.
    if (fd < 0) { perror("socket"); return 1; }
    // Group the related fields in one plain data record.
    struct sockaddr_in address = {0};
    // Set address.sin family to AF_INET.
    address.sin_family = AF_INET;
    // Set address.sin port to htons(port).
    address.sin_port = htons(port);
    /* API: inet_pton
     * Documentation: https://man7.org/linux/man-pages/man3/inet_pton.3.html
     * Convert the textual bind address into binary IPv4 form. AF_INET success returns 1; invalid text returns 0 and a call error returns -1.
     */
    // Test the condition inet_pton(AF_INET, host, &address.sin_addr) != 1 || !set_timeouts(fd).
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1 || !set_timeouts(fd)) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: use an IPv4 address and check socket permissions\n");
        // Call close with the arguments shown here.
        close(fd);
        // Return 1 to the caller.
        return 1;
    }
    // API: connect initiates TCP to the test listener (not the PhonoStethos GUI server).
    // Test the condition connect(fd, (struct sockaddr*)&address, sizeof(address)) != 0.
    if (connect(fd, (struct sockaddr*)&address, sizeof(address)) != 0) {
        // Call perror with the arguments shown here.
        perror("FAIL: connect");
        // Call close with the arguments shown here.
        close(fd);
        // Return 1 to the caller.
        return 1;
    }
    // Initialize bytes to {2, 0, 0, 0, 101}.
    const uint8_t bytes[5] = {2, 0, 0, 0, 101};
    // Deliberately submit the command in two parts. The receiver must assemble it.
    // Initialize success to send_all(fd, bytes, 2).
    bool success = send_all(fd, bytes, 2);
    // Call usleep with the arguments shown here.
    usleep(20000);
    // Set success to success && send_all(fd, bytes + 2, 3).
    success = success && send_all(fd, bytes + 2, 3);
    // Declare reply for this operation.
    uint8_t reply[5];
    // Initialize expected to {0x02, 1, 1, 1, 0}.
    uint8_t expected[5] = {0x02, 1, 1, 1, 0};
    // Test the condition !success || !receive_all(fd, reply, sizeof(reply)) ||.
    // Call memcmp with the arguments shown here.
    if (!success || !receive_all(fd, reply, sizeof(reply)) || memcmp(reply, expected, sizeof(reply)) != 0) {
        // Print the diagnostic or test result for the operator.
        fprintf(stderr, "FAIL: fragmented command or StatusPacket reply differed\n");
        // Call close with the arguments shown here.
        close(fd);
        // Return 1 to the caller.
        return 1;
    }
    // Test the condition close(fd) != 0. If true, return 1 to the caller.
    if (close(fd) != 0) return 1;
    // Call puts with the arguments shown here.
    puts("PASS: TCP connection, split five-byte command and exact StatusPacket reply");
    // Return 0 to the caller.
    return 0;
}

// Run this standalone test and return success only if its checks pass.
int main(int argc, char** argv) {
    // Initialize server to argc >= 2 && strcmp(argv[1], "server") == 0.
    bool server = argc >= 2 && strcmp(argv[1], "server") == 0;
    // Initialize client to argc >= 3 && strcmp(argv[1], "client") == 0.
    bool client = argc >= 3 && strcmp(argv[1], "client") == 0;
    // Test the condition (!server && !client) || (server && argc > 3) || (client && argc > 4).
    if ((!server && !client) || (server && argc > 3) || (client && argc > 4)) {
        // Call puts with the arguments shown here.
        puts("Usage: TcpTest server [PORT]\n       TcpTest client PI_IP [PORT]\nDefault port: 9090");
        // Return 2 to the caller.
        return 2;
    }
    // Initialize port to 9090.
    long port = 9090;
    // Initialize port text to NULL.
    const char* port_text = NULL;
    // Test the condition server && argc == 3. If true, set port text to argv[2].
    if (server && argc == 3) port_text = argv[2];
    // Test the condition client && argc == 4. If true, set port text to argv[3].
    if (client && argc == 4) port_text = argv[3];
    // Test the condition port_text != NULL.
    if (port_text != NULL) {
        // Initialize end to NULL.
        char* end = NULL;
        // Set port to strtol(port_text, &end, 10).
        port = strtol(port_text, &end, 10);
        // Test the condition *port_text == '\0' || *end != '\0' || port < 1 || port > 65535. If true, return 2 to the caller.
        if (*port_text == '\0' || *end != '\0' || port < 1 || port > 65535) return 2;
    }
    // Test the condition server. If true, return serve((uint16_t)(port)) to the caller.
    if (server) return serve((uint16_t)(port));
    // Return connect_client(argv[2], (uint16_t)(port)) to the caller.
    return connect_client(argv[2], (uint16_t)(port));
}
