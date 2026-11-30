#include "Transport.h"
#include <android-base/logging.h>
#include <unistd.h>
#include <android/binder_status.h>
#include <limits>

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

// DeathRecipient is a binder object that receives a notification when its
// owner dies. This is used to clean up server-side state when a client
// process exits.
class Transport::AidlDeathRecipient : public std::enable_shared_from_this<AidlDeathRecipient> {
public:
    explicit AidlDeathRecipient(const ndk::SpAIBinder& binder, std::shared_ptr<Transport> transport, int64_t sessionId)
            : binder(binder), recipient(AIBinder_DeathRecipient_new(&binderDiedCallbackAidl)), transport_(transport), sessionId_(sessionId) {}

    binder_status_t linkToDeath() {
        return AIBinder_linkToDeath(binder.get(), recipient.get(), this);
    }

    binder_status_t unlinkToDeath() {
        return AIBinder_unlinkToDeath(binder.get(), recipient.get(), this);
    }

    bool waitForFired(std::chrono::milliseconds timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex);
        return condition.wait_for(lock, timeoutMs, [this]() { return fired; });
    }

private:
    const ndk::SpAIBinder binder;
    const ndk::ScopedAIBinder_DeathRecipient recipient;
    std::mutex mutex;
    std::condition_variable condition;
    bool fired = false;
    std::weak_ptr<Transport> transport_;
    int64_t sessionId_;

    void binderDied() {
        // Hold a shared_ptr to self to ensure we stay alive even if removed from the map
        auto self = shared_from_this();
        {
            std::unique_lock<std::mutex> lock(mutex);
            fired = true;
            condition.notify_one();
        }
        if (auto transport = transport_.lock()) {
            transport->onClientDied(sessionId_);
        } else {
            LOG(WARNING) << "Transport died before client death notification processed.";
        }
    };

    static void binderDiedCallbackAidl(void* cookie) {
        AidlDeathRecipient* self = static_cast<AidlDeathRecipient*>(cookie);
        self->binderDied();
    }
};


Transport::Transport(std::shared_ptr<IMessageHandler> handler) : handler_(handler) {}

::ndk::ScopedAStatus Transport::registerCallback(const std::shared_ptr<ITransportCallback>& callback) {
    if (callback == nullptr) {
        LOG(ERROR) << "registerCallback received a null callback.";
        return ndk::ScopedAStatus::fromServiceSpecificError(STATUS_BAD_VALUE);
    }

    std::unique_lock<std::mutex> lock(mtx_);

    if (next_session_id_ == std::numeric_limits<int64_t>::max()) {
        LOG(ERROR) << "Session ID counter has reached its limit. Cannot create new sessions.";
        return ndk::ScopedAStatus::fromServiceSpecificError(STATUS_UNKNOWN_ERROR);
    }
    
    int64_t sessionId = next_session_id_++;
    
    auto binder = callback->asBinder();
    // Use ref<Transport>() to pass a shared_ptr<Transport> to the death recipient
    auto deathRecipient = std::make_shared<AidlDeathRecipient>(binder, ref<Transport>(), sessionId);

    if (deathRecipient->linkToDeath() != STATUS_OK) {
        LOG(ERROR) << "Failed to link to death for session ID: " << sessionId;
        return ndk::ScopedAStatus::fromServiceSpecificError(STATUS_UNKNOWN_ERROR);
    }

    clients_[sessionId] = callback;
    death_recipients_[sessionId] = deathRecipient;

    // Unlock before notifying handler and client to avoid deadlocks
    lock.unlock();

    if (handler_) {
        handler_->onClientConnected(*this, sessionId);
    }

    LOG(INFO) << "Client registered with session ID: " << sessionId << ". Notifying client.";
    callback->onRegistered(sessionId);

    return ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Transport::unregisterCallback(int64_t sessionId) {
    LOG(INFO) << "Unregistering client with session ID: " << sessionId;
    std::unique_lock<std::mutex> lock(mtx_);

    auto it = clients_.find(sessionId);
    if (it != clients_.end()) {
        auto recipient_it = death_recipients_.find(sessionId);
        if (recipient_it != death_recipients_.end()) {
            if (recipient_it->second->unlinkToDeath() != STATUS_OK) {
                LOG(WARNING) << "UnlinkToDeath failed for session ID: " << sessionId;
            }
            death_recipients_.erase(recipient_it);
        }
        clients_.erase(it);

        lock.unlock(); // Unlock before notifying handler
        if (handler_) {
            handler_->onClientDisconnected(*this, sessionId);
        }
    } else {
        LOG(WARNING) << "Attempted to unregister non-existent session ID: " << sessionId;
    }
    return ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus Transport::request(const GenericMessage& message) {
    if (handler_) {
        // Convert Android-specific types to the platform-agnostic TransportMessage.
        TransportMessage transport_msg;
        transport_msg.command = static_cast<int8_t>(message.command);
        transport_msg.data = message.data;

        if (!message.pfds.empty()) {
            for (const auto& pfd : message.pfds) {
                int fd = dup(pfd.get());
                if (fd < 0) {
                    LOG(ERROR) << "Failed to dup file descriptor: " << strerror(errno);
                    return ndk::ScopedAStatus::fromServiceSpecificError(STATUS_UNKNOWN_ERROR);
                }
                transport_msg.addFd(fd);
            }
        }
        handler_->handleRequest(*this, message.sessionId, std::move(transport_msg));
    } else {
        LOG(WARNING) << "No message handler set, dropping message for sessionId: " << message.sessionId;
    }
    return ndk::ScopedAStatus::ok();
}

bool Transport::sendMessage(long sessionId, const TransportMessage& message) {
    std::shared_ptr<ITransportCallback> callback;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        auto it = clients_.find(sessionId);
        if (it != clients_.end()) {
            callback = it->second;
        }
    }

    if (callback != nullptr) {
        // Convert the platform-agnostic TransportMessage to the Android-specific GenericMessage.
        GenericMessage generic_msg;
        generic_msg.sessionId = sessionId;
        generic_msg.data = message.data;
        generic_msg.command = static_cast<GenericMessage::COMMAND_TYPE>(message.command);
        generic_msg.direction = static_cast<GenericMessage::MESSAGE_TYPE>(message.direction);

        std::vector<::ndk::ScopedFileDescriptor> pfds;
        bool dup_failed = false;
        for (int fd : message.getFds()) {
            int dup_fd = dup(fd);
            if (dup_fd < 0) {
                 LOG(ERROR) << "Failed to dup file descriptor for sending: " << strerror(errno);
                 dup_failed = true;
                 break;
            }
            pfds.emplace_back(dup_fd);
        }

        if (!dup_failed) {
            generic_msg.pfds = std::move(pfds);
            callback->onResponse(generic_msg);
        } else {
            LOG(ERROR) << "Failed to dup file descriptor for sending.";
            return false;
        }
    } else {
        LOG(WARNING) << "Failed to send message to non-existent session ID: " << sessionId;
        return false;
    }
    return true;
}
bool Transport::broadcastMessage(const TransportMessage& message) {
    LOG(INFO) << "Broadcasting message to all clients.";
    return sendMessageToAllExcept(-1, message);
}

bool Transport::sendMessageToAllExcept(long sessionId, const TransportMessage& message) {
    if (sessionId != -1) {
        LOG(INFO) << "Sending message to all clients except session ID: " << sessionId;
    }

    std::vector<std::pair<int64_t, std::shared_ptr<ITransportCallback>>> active_clients;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (clients_.empty()) {
            LOG(INFO) << "No clients connected to broadcast to.";
            return false;
        }
        // Copy clients to local vector to release lock early
        for (const auto& pair : clients_) {
            if (pair.first != sessionId) {
                active_clients.push_back(pair);
            }
        }
    }

    bool all_success = true;
    for (const auto& pair : active_clients) {
        GenericMessage generic_msg;
        generic_msg.sessionId = pair.first; // Set the correct session ID for each client
        generic_msg.data = message.data;
        generic_msg.command = static_cast<GenericMessage::COMMAND_TYPE>(message.command);

        std::vector<::ndk::ScopedFileDescriptor> pfds;
        bool dup_failed = false;
        for (int fd : message.getFds()) {
            // It's crucial to dup the fd for each client, as each ParcelFileDescriptor
            // will take ownership and close it.
            int dup_fd = dup(fd);
            if (dup_fd < 0) {
                 LOG(ERROR) << "Failed to dup file descriptor for broadcast: " << strerror(errno);
                 dup_failed = true;
                 break;
            }
            pfds.emplace_back(dup_fd);
        }

        if (!dup_failed) {
            generic_msg.pfds = std::move(pfds);
            pair.second->onResponse(generic_msg);
        } else {
            LOG(ERROR) << "Failed to dup file descriptor for broadcast. Skipping client " << pair.first;
            all_success = false;
            // Continue to next client instead of returning immediately
            pfds.clear();
        }
    }
    return all_success;
}


void Transport::onClientDied(int64_t sessionId) {
    LOG(WARNING) << "Client with session ID " << sessionId << " has died.";
    std::unique_lock<std::mutex> lock(mtx_);

    bool removed = (clients_.erase(sessionId) > 0);
    death_recipients_.erase(sessionId);

    lock.unlock(); // Unlock before notifying handler
    if (removed && handler_) {
        handler_->onClientDisconnected(*this, sessionId);
    }
}

binder_status_t Transport::dump(int fd, const char** args, uint32_t numArgs) {
    if (handler_) {
        handler_->dump(fd, args, numArgs);
    }
    return STATUS_OK;
}

}  // namespace transport
}  // namespace generic
}  // namespace hardware
}  // namespace rockchip
}  // namespace aidl
