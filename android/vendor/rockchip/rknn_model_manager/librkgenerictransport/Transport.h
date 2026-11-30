#ifndef VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORT_H_
#define VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORT_H_

#include <aidl/rockchip/hardware/generic/transport/BnTransport.h>
#include <mutex>
#include <memory>
#include <map>
#include "IMessageHandler.h"
#include "ITransportServer.h"
#include "TransportMessage.h"

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

class Transport : public BnTransport, public ITransportServer {
public:
    explicit Transport(std::shared_ptr<IMessageHandler> handler);

    // ITransport interface
    ndk::ScopedAStatus registerCallback(const std::shared_ptr<ITransportCallback>& callback) override;
    ndk::ScopedAStatus unregisterCallback(int64_t sessionId) override;
    ndk::ScopedAStatus request(const GenericMessage& message) override;

    // ITransportServer interface
    bool sendMessage(long sessionId, const TransportMessage& message) override;
    bool broadcastMessage(const TransportMessage& message) override;
    bool sendMessageToAllExcept(long sessionId, const TransportMessage& message) override;

    // dumpsys
    binder_status_t dump(int fd, const char** args, uint32_t numArgs) override;

    void onClientDied(int64_t sessionId);

private:
    class AidlDeathRecipient;

    std::mutex mtx_;
    std::shared_ptr<IMessageHandler> handler_;
    std::map<int64_t, std::shared_ptr<ITransportCallback>> clients_;
    std::map<int64_t, std::shared_ptr<AidlDeathRecipient>> death_recipients_;
    int64_t next_session_id_ = 1;
};

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl

#endif  // VENDOR_ROCKCHIP_RKNN_MODEL_SERVICE_TRANSPORT_H_
