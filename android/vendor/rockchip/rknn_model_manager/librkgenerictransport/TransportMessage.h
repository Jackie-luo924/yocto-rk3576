#ifndef VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORTMESSAGE_H_
#define VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORTMESSAGE_H_

#include <vector>
#include <cstdint>
#include <string>
#include <unistd.h>
#include <cstdio>
#include <cerrno>
#include <cstring>

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

// A platform-agnostic structure to hold message data and file descriptors.
class TransportMessage {
public:
    int8_t command = -1;
    int8_t direction = -1;
    std::vector<uint8_t> data;

    TransportMessage() = default;

    ~TransportMessage() {
        cleanup();
    }

    // Copy constructor
    TransportMessage(const TransportMessage& other) {
        copyFrom(other);
    }

    // Copy assignment
    TransportMessage& operator=(const TransportMessage& other) {
        if (this != &other) {
            cleanup();
            copyFrom(other);
        }
        return *this;
    }

    // Move constructor
    TransportMessage(TransportMessage&& other) noexcept
        : command(other.command), direction(other.direction), data(std::move(other.data)), fds(std::move(other.fds)) {
        // Vector move usually clears the source, but we explicitly clear to be safe against double close
        other.fds.clear();
    }

    // Move assignment
    TransportMessage& operator=(TransportMessage&& other) noexcept {
        if (this != &other) {
            cleanup();
            command = other.command;
            direction = other.direction;
            data = std::move(other.data);
            fds = std::move(other.fds);
            other.fds.clear();
        }
        return *this;
    }

    void addFd(int fd) {
        if (fd >= 0) {
            fds.push_back(fd);
        }
    }

    const std::vector<int>& getFds() const {
        return fds;
    }

private:
    std::vector<int> fds;

    void cleanup() {
        for (int fd : fds) {
            if (fd >= 0) close(fd);
        }
        fds.clear();
    }

    void copyFrom(const TransportMessage& other) {
        // Try to duplicate all file descriptors first to ensure we don't end up with partial state
        std::vector<int> new_fds;
        new_fds.reserve(other.fds.size());
        for (int fd : other.fds) {
            int new_fd = dup(fd);
            if (new_fd < 0) {
                fprintf(stderr, "TransportMessage: Failed to dup fd %d: %s\n", fd, strerror(errno));
                // Close any fds we successfully duplicated so far
                for (int f : new_fds) close(f);

                // Ensure object is in a safe empty state
                // Note: fds is already empty from caller (operator= calls cleanup, or constructor)
                command = -1;
                direction = -1;
                data.clear();
                return;
            }
            new_fds.push_back(new_fd);
        }

        // If successful, commit the changes
        command = other.command;
        direction = other.direction;
        data = other.data;
        fds = std::move(new_fds);
    }
};

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl
#endif  // VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORTMESSAGE_H_
