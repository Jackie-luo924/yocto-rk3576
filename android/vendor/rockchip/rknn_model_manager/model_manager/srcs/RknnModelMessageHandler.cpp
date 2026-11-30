#include "RknnModelMessageHandler.h"

#include <log/log.h>
#include <unistd.h>
#include <cstring>
#include <string>
#include <vector>

RknnModelMessageHandler::RknnModelMessageHandler() {
    ALOGI("RknnModelMessageHandler created.");
}

RknnModelMessageHandler::~RknnModelMessageHandler() {
    ALOGI("RknnModelMessageHandler destroyed.");
}

void RknnModelMessageHandler::handleRequest(ITransportServer& server, long sessionId, TransportMessage message) {
    ALOGI("RknnModelMessageHandler received request from sessionId: %ld command: %d", sessionId, static_cast<int>(message.command));

    TransportMessage response_msg;

    // Private command, only for worker register
    if (message.command == static_cast<int8_t>(COMMAND_REGISTER_WORKER)) {
        ALOGI("Received COMMAND_REGISTER_WORKER from sessionId: %ld", sessionId);
        mWorkerSessionId = sessionId;
        std::string okStr = "ok";
        response_msg.data.assign(okStr.begin(), okStr.end());
        server.sendMessage(sessionId, response_msg);
        return;
    }

    // Handle messages FROM Worker (Proxy Response)
    if (mWorkerSessionId > 0 && sessionId == mWorkerSessionId) {
        if (message.data.size() < sizeof(long)) {
            ALOGE("Received message from worker too short to contain target sessionId");
            return;
        }

        ALOGI("Proxying response from Worker to other Client");

        TransportMessage forwardMsg = message;

        // Forward to the other client
        server.sendMessageToAllExcept(mWorkerSessionId, forwardMsg);
        return;
    }

    // Handle messages FROM Client (Proxy Request)
    if (mWorkerSessionId > 0 && sessionId != mWorkerSessionId) {
        ALOGI("Forwarding command %d from Client %ld to Worker", static_cast<int>(message.command), sessionId);

        TransportMessage forwardMsg = message;

        server.sendMessage(mWorkerSessionId, forwardMsg);
        return;
    }

    // If we reach here, it means no worker is registered but we received a command
    ALOGE("No worker registered to handle command: %d", static_cast<int>(message.command));
    std::string errStr = "error: service unavailable";
    response_msg.data.assign(errStr.begin(), errStr.end());
    server.sendMessage(sessionId, response_msg);
}

void RknnModelMessageHandler::onClientConnected(ITransportServer& server, long sessionId) {
    ALOGI("Client connected with sessionId: %ld", sessionId);

    // Broadcast to all clients that a new client connected
    TransportMessage broadcastMsg;
    broadcastMsg.command = static_cast<int8_t>(COMMAND_CLIENT_CONNECTED);
    broadcastMsg.data.resize(sizeof(long));
    memcpy(broadcastMsg.data.data(), &sessionId, sizeof(long));
    server.broadcastMessage(broadcastMsg);
}

void RknnModelMessageHandler::onClientDisconnected(ITransportServer& server, long sessionId) {
    ALOGI("Client disconnected with sessionId: %ld", sessionId);

    // Broadcast to all clients that a client disconnected
    TransportMessage broadcastMsg;
    broadcastMsg.command = static_cast<int8_t>(COMMAND_CLIENT_DISCONNECTED);
    broadcastMsg.data.resize(sizeof(long));
    memcpy(broadcastMsg.data.data(), &sessionId, sizeof(long));
    server.broadcastMessage(broadcastMsg);
}

void RknnModelMessageHandler::dump(int fd, const char** args, uint32_t numArgs) {
    if (fd < 0) return;

    std::string msg = "RknnModelMessageHandler Status:\n";
    if (mWorkerSessionId > 0) {
        msg += "Worker: Connected (SessionId: " + std::to_string(mWorkerSessionId) + ")\n";
    } else {
        msg += "Worker: Disconnected\n";
    }
    write(fd, msg.c_str(), msg.length());
}
