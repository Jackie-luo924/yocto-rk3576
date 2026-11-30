#include "TransportClient.h"
#include <aidl/rockchip/hardware/generic/transport/ITransport.h>
#include <aidl/rockchip/hardware/generic/transport/ITransportCallback.h>
#include <aidl/rockchip/hardware/generic/transport/BnTransportCallback.h>
#include <aidl/rockchip/hardware/generic/transport/GenericMessage.h>
#include <android/binder_manager.h>
#include <android-base/logging.h>
#include <unistd.h>
#include <mutex>
#include <condition_variable>
#include <queue>

namespace aidl {
namespace rockchip {
namespace hardware {
namespace generic {
namespace transport {

// Internal state shared between Impl and Callback
struct ClientState {
    std::mutex mtx;
    std::condition_variable cv;
    std::queue<TransportMessage> msg_queue;

    std::mutex connect_mtx;
    std::condition_variable connect_cv;
    bool is_registered = false;
    int64_t sessionId = -1;
    bool server_died = false;
};

class ClientCallback : public BnTransportCallback {
public:
    ClientCallback(std::shared_ptr<ClientState> state) : state_(state) {}

    ndk::ScopedAStatus onRegistered(int64_t sessionId) override {
        LOG(INFO) << "TransportClient registered with session ID: " << sessionId;
        if (state_) {
            std::lock_guard<std::mutex> lock(state_->connect_mtx);
            state_->sessionId = sessionId;
            state_->is_registered = true;
            state_->connect_cv.notify_all();
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus onResponse(const GenericMessage& message) override {
        if (state_) {
            TransportMessage transport_msg;
            transport_msg.command = static_cast<int8_t>(message.command);
            transport_msg.data = message.data;

            if (!message.pfds.empty()) {
                bool dup_failed = false;
                for (const auto& pfd : message.pfds) {
                    int fd = dup(pfd.get());
                    if (fd < 0) {
                        LOG(ERROR) << "Failed to dup file descriptor in onResponse: " << strerror(errno);
                        dup_failed = true;
                        break;
                    }
                    transport_msg.addFd(fd);
                }

                if (dup_failed) {
                     // If dup failed, we shouldn't pass a partial message.
                     // However, onResponse cannot return an error to the caller (async oneway in practice, or just status)
                     // that helps the caller recover. We should at least log it.
                     // The message is dropped or we could push a partial/error message.
                     // Here we choose to drop it to avoid processing invalid state.
                     LOG(ERROR) << "Dropping message due to fd dup failure.";
                     return ndk::ScopedAStatus::ok();
                }
            }

            {
                std::lock_guard<std::mutex> lock(state_->mtx);
                state_->msg_queue.push(transport_msg);
            }
            state_->cv.notify_one();
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus flush() override {
        return ndk::ScopedAStatus::ok();
    }

private:
    std::shared_ptr<ClientState> state_;
};

class TransportClient::Impl {
public:
    Impl() {
        state_ = std::make_shared<ClientState>();
    }

    ~Impl() {
        // Unlink death recipient if registered
        if (death_cookie_) {
            if (service_) {
                AIBinder_unlinkToDeath(service_->asBinder().get(), death_recipient_.get(), death_cookie_);
            }
            delete static_cast<std::weak_ptr<ClientState>*>(death_cookie_);
            death_cookie_ = nullptr;
        }

        bool registered = false;
        {
            std::lock_guard<std::mutex> lock(state_->connect_mtx);
            registered = state_->is_registered;
        }

        if (service_ && registered) {
            service_->unregisterCallback(state_->sessionId);
        }
    }

    static void onServiceDied(void* cookie) {
        auto weak_state = static_cast<std::weak_ptr<ClientState>*>(cookie);
        if (auto state = weak_state->lock()) {
            LOG(WARNING) << "Transport service died.";
            {
                std::lock_guard<std::mutex> lock(state->mtx);
                state->server_died = true;
            }
            // Wake up anyone waiting for messages
            state->cv.notify_all();

            // Also notify connection waiters if any
            std::lock_guard<std::mutex> lock(state->connect_mtx);
            state->connect_cv.notify_all();
        } else {
            LOG(WARNING) << "Transport service died, but client state is already gone.";
        }
    }

    bool connect(const std::string& instanceName) {
        {
            std::lock_guard<std::mutex> connect_lock(state_->connect_mtx);
            if (service_ && state_->is_registered) {
                std::lock_guard<std::mutex> lock(state_->mtx);
                if (!state_->server_died) {
                    return true;
                }
            }
        }

        // Clean up any existing death recipient
        if (death_cookie_) {
            if (service_ && death_recipient_.get()) {
                AIBinder_unlinkToDeath(service_->asBinder().get(), death_recipient_.get(), death_cookie_);
            }
            delete static_cast<std::weak_ptr<ClientState>*>(death_cookie_);
            death_cookie_ = nullptr;
        }

        // Reset state
        {
             std::lock_guard<std::mutex> lock(state_->mtx);
             state_->server_died = false;
        }
        {
             std::lock_guard<std::mutex> lock(state_->connect_mtx);
             state_->is_registered = false;
        }

        std::string serviceName = std::string() + ITransport::descriptor + "/" + instanceName;
        ::ndk::SpAIBinder binder(AServiceManager_checkService(serviceName.c_str()));
        if (!binder.get()) {
            LOG(ERROR) << "Could not find service: " << serviceName;
            return false;
        }

        service_ = ITransport::fromBinder(binder);
        if (!service_) {
            LOG(ERROR) << "Failed to get ITransport interface from binder.";
            return false;
        }

        death_recipient_ = ndk::ScopedAIBinder_DeathRecipient(AIBinder_DeathRecipient_new(onServiceDied));
        auto cookie = new std::weak_ptr<ClientState>(state_);
        death_cookie_ = static_cast<void*>(cookie);

        if (AIBinder_linkToDeath(binder.get(), death_recipient_.get(), death_cookie_) != STATUS_OK) {
             LOG(ERROR) << "Failed to link to death.";
             delete cookie;
             death_cookie_ = nullptr;
             return false;
        }

        callback_ = ndk::SharedRefBase::make<ClientCallback>(state_);
        auto status = service_->registerCallback(callback_);

        bool success = false;
        if (status.isOk()) {
            std::unique_lock<std::mutex> lock(state_->connect_mtx);
            if (state_->connect_cv.wait_for(lock, std::chrono::seconds(5), [this] { return state_->is_registered || state_->server_died; })) {
                if (!state_->server_died) {
                    success = true;
                } else {
                    LOG(ERROR) << "Service died during registration.";
                }
            } else {
                LOG(ERROR) << "Timed out waiting for registration.";
            }
        } else {
            LOG(ERROR) << "Failed to register callback: " << status.getDescription();
        }

        if (!success) {
            AIBinder_unlinkToDeath(binder.get(), death_recipient_.get(), death_cookie_);
            delete cookie;
            death_cookie_ = nullptr;
            service_ = nullptr;
        }

        return success;
    }

    void sendMessage(const TransportMessage& msg) {
        if (!service_ || !state_->is_registered) {
            LOG(ERROR) << "Not connected to service.";
            return;
        }

        GenericMessage generic_msg;
        generic_msg.sessionId = state_->sessionId;
        generic_msg.data = msg.data;
        generic_msg.command = static_cast<GenericMessage::COMMAND_TYPE>(msg.command);

        std::vector<::ndk::ScopedFileDescriptor> pfds;
        bool dup_failed = false;
        for (int fd : msg.getFds()) {
            int dup_fd = dup(fd);
            if (dup_fd < 0) {
                 LOG(ERROR) << "Failed to dup file descriptor for sendMessage: " << strerror(errno);
                 dup_failed = true;
                 break;
            }
            pfds.emplace_back(dup_fd);
        }

        if (dup_failed) {
             LOG(ERROR) << "Aborting sendMessage due to fd dup failure.";
             return;
        }

        generic_msg.pfds = std::move(pfds);

        auto status = service_->request(generic_msg);
        if (!status.isOk()) {
            LOG(ERROR) << "Failed to send message: " << status.getDescription();
        }
    }

    bool receiveMessage(TransportMessage* msg) {
        if (!msg) return false;

        std::unique_lock<std::mutex> lock(state_->mtx);
        state_->cv.wait(lock, [this] {
            return !state_->msg_queue.empty() || state_->server_died;
        });

        if (!state_->msg_queue.empty()) {
            *msg = std::move(state_->msg_queue.front());
            state_->msg_queue.pop();
            return true;
        }

        if (state_->server_died) {
             LOG(WARNING) << "receiveMessage returning false because server died.";
             return false;
        }

        return false;
    }

private:
    std::shared_ptr<ITransport> service_;
    std::shared_ptr<ITransportCallback> callback_;
    std::shared_ptr<ClientState> state_;
    ndk::ScopedAIBinder_DeathRecipient death_recipient_;
    void* death_cookie_ = nullptr;
};

TransportClient::TransportClient() : impl_(std::make_unique<Impl>()) {}

TransportClient::~TransportClient() = default;

bool TransportClient::connect(const std::string& instanceName) {
    return impl_->connect(instanceName);
}

void TransportClient::sendMessage(const TransportMessage& msg) {
    impl_->sendMessage(msg);
}

bool TransportClient::receiveMessage(TransportMessage* msg) {
    return impl_->receiveMessage(msg);
}

} // namespace transport
} // namespace generic
} // namespace hardware
} // namespace rockchip
} // namespace aidl
