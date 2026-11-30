#ifndef RKNN_MODEL_MESSAGE_HANDLER_H
#define RKNN_MODEL_MESSAGE_HANDLER_H

#include <ITransportServer.h>
#include <IMessageHandler.h>
#include <TransportMessage.h>
#include <memory>

using aidl::rockchip::hardware::generic::transport::ITransportServer;
using aidl::rockchip::hardware::generic::transport::IMessageHandler;
using aidl::rockchip::hardware::generic::transport::TransportMessage;

#define COMMAND_REGISTER_WORKER 100
#define COMMAND_CLIENT_CONNECTED 101
#define COMMAND_CLIENT_DISCONNECTED 102

class RknnModelMessageHandler : public IMessageHandler {
public:
    RknnModelMessageHandler();
    ~RknnModelMessageHandler();

    void handleRequest(ITransportServer& server, long sessionId, TransportMessage message) override;
    void onClientConnected(ITransportServer& server, long sessionId) override;
    void onClientDisconnected(ITransportServer& server, long sessionId) override;
    void dump(int fd, const char** args, uint32_t numArgs) override;
private:
    long mWorkerSessionId = -1;
};

#endif // RKNN_MODEL_MESSAGE_HANDLER_H
