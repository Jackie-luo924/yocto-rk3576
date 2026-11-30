#ifndef VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_ITRANSPORTSERVER_H_
#define VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_ITRANSPORTSERVER_H_

#include "TransportMessage.h"

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

// An interface that allows the message handler to send messages to clients.
// This interface is platform-agnostic and does not depend on Android types.
class ITransportServer {
public:
    virtual ~ITransportServer() = default;

    // Sends a message to a specific client, identified by session ID.
    virtual bool sendMessage(long sessionId, const TransportMessage& message) = 0;

    // Sends a message to all connected clients.
    virtual bool broadcastMessage(const TransportMessage& message) = 0;

    // Sends a message to all connected clients except the one identified by session ID.
    virtual bool sendMessageToAllExcept(long sessionId, const TransportMessage& message) = 0;
};

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl

#endif  // VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_ITRANSPORTSERVER_H_
