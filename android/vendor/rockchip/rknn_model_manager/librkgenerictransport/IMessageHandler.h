#ifndef VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_IMESSAGEHANDLER_H_
#define VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_IMESSAGEHANDLER_H_

#include "TransportMessage.h"

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

class ITransportServer; // Forward declaration

// This interface is platform-agnostic and does not depend on Android types.
class IMessageHandler {
public:
    virtual ~IMessageHandler() = default;

    // Called on a binder thread when a client sends a message.
    virtual void handleRequest(ITransportServer& server, long sessionId, TransportMessage message) = 0;

    // Called when a new client connects and is assigned a session ID.
    virtual void onClientConnected(ITransportServer& server, long sessionId) = 0;

    // Called when a client disconnects.
    virtual void onClientDisconnected(ITransportServer& server, long sessionId) = 0;

    // Called when dumpsys
    virtual void dump(int fd, const char** args, uint32_t numArgs) = 0;
};

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl

#endif  // VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_IMESSAGEHANDLER_H_
