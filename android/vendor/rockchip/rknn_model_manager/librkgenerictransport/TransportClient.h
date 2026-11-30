#pragma once

#include "TransportMessage.h"
#include <string>
#include <memory>

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

class TransportClient {
public:
    TransportClient();
    ~TransportClient();

    // Connects to the transport service with the given instance name.
    // Returns true if connection and registration were successful.
    bool connect(const std::string& instanceName);

    // Sends a message to the server.
    void sendMessage(const TransportMessage& msg);

    // Blocks until a message is received from the server.
    // The message is populated into the provided pointer.
    // Returns true if a message was successfully received.
    // Returns false if the server disconnected or another error occurred.
    bool receiveMessage(TransportMessage* msg);

private:
    // Pimpl pattern to hide AIDL dependencies
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace transport
} // namespace generic
} // namespace hardware
} // namespace rockchip
} // namespace aidl
