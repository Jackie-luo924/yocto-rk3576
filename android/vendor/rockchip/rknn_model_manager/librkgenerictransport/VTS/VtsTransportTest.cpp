#include <gtest/gtest.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <aidl/rockchip/hardware/generic/transport/ITransport.h>
#include <aidl/rockchip/hardware/generic/transport/BnTransportCallback.h>
#include <future>
#include <chrono>
#include <unistd.h>
#include <fcntl.h>
#include <vector>
#include <string>

using namespace aidl::rockchip::hardware::generic::transport;
using namespace std::chrono_literals;

const char *json_fmt = R"({
    "host": "127.0.0.1",
    "port": 8090,
    "timeout": 30,
    "models": {
      "%s": {
        "alias": "%s",
        "model": "%s",
        "weight": "%s",
        "model2": "%s",
        "weight2": "%s",
        "model3": "%s",
        "weight3": "%s",
        "vocab": "%s",
        "embed": "%s",
        "mel-filter": "%s",
        "ctx-size": 1024,
        "predict": 512,
        "temp": 0.8,
        "top-k": 1,
        "top-p": 0.8,
        "repeat-penalty": 1.1,
        "presence-penalty": 1.0,
        "frequency-penalty": 1.0,
        "img-start": "%s",
        "img-end": "%s",
        "img-content": "%s",
        "audio-start": "%s",
        "audio-end": "%s",
        "audio-content": "%s",
        "qwenvl": false,
        "chat-template-file": ""
      }
    }
})";
  
static const int INVALID_FD = -1;

static std::string generateJsonAndPackageFds(
        GenericMessage& request,
        const char *name,
        int fd_model, int fd_weight, int fd_model2, int fd_weight2, int fd_model3, int fd_weight3,
        int fd_vocab, int fd_embed, int fd_mel_filter,
        const char *img_start, const char *img_end, const char *img_content,
        const char *audio_start, const char *audio_end, const char *audio_content)
{
    request.pfds.clear();
    int fd_placeholder_index = 0;
    
    auto process_fd = [&](int fd) {
        if (fd != INVALID_FD) {
            request.pfds.push_back(ndk::ScopedFileDescriptor(dup(fd)));
            return "idx_" + std::to_string(fd_placeholder_index++);
        }
        return std::string("");
    };

    std::string fd_model_str = process_fd(fd_model);
    std::string fd_weight_str = process_fd(fd_weight);
    std::string fd_model2_str = process_fd(fd_model2);
    std::string fd_weight2_str = process_fd(fd_weight2);
    std::string fd_model3_str = process_fd(fd_model3);
    std::string fd_weight3_str = process_fd(fd_weight3);
    std::string fd_vocab_str = process_fd(fd_vocab);
    std::string fd_embed_str = process_fd(fd_embed);
    std::string fd_mel_filter_str = process_fd(fd_mel_filter);

    char str[2048];
    sprintf(str, json_fmt, name, name, 
            fd_model_str.c_str(), fd_weight_str.c_str(), 
            fd_model2_str.c_str(), fd_weight2_str.c_str(), 
            fd_model3_str.c_str(), fd_weight3_str.c_str(), 
            fd_vocab_str.c_str(), fd_embed_str.c_str(), 
            fd_mel_filter_str.c_str(),
            img_start, img_end, img_content, 
            audio_start, audio_end, audio_content);

    return std::string(str);
}

class TransportCallback : public BnTransportCallback {
public:
    ndk::ScopedAStatus onResponse(const GenericMessage& in_reply) override {
        // GenericMessage contains a move-only type (ScopedFileDescriptor),
        // so we can't copy it directly into the promise.
        // We must manually construct a new one, duplicating any file descriptors
        // to create new, unique owners.
        GenericMessage movable_reply;
        movable_reply.sessionId = in_reply.sessionId;
        movable_reply.data = in_reply.data;

        if (!in_reply.pfds.empty()) {
            std::vector<ndk::ScopedFileDescriptor> new_pfds;
            for (const auto& pfd : in_reply.pfds) {
                new_pfds.emplace_back(dup(pfd.get()));
            }
            movable_reply.pfds = std::move(new_pfds);
        }

        response_promise_.set_value(std::move(movable_reply));
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus onRegistered(int64_t in_sessionId) override {
        session_id_promise_.set_value(in_sessionId);
        return ndk::ScopedAStatus::ok();
    }

    // Unused
    ndk::ScopedAStatus flush() override {
        return ndk::ScopedAStatus::ok();
    }

    int64_t getSessionId() {
        auto future = session_id_promise_.get_future();
        EXPECT_EQ(future.wait_for(5s), std::future_status::ready);
        return future.get();
    }

    GenericMessage getResponse() {
        auto future = response_promise_.get_future();
        EXPECT_EQ(future.wait_for(5s), std::future_status::ready);
        return future.get();
    }

    void resetResponsePromise() {
        response_promise_ = std::promise<GenericMessage>();
    }

private:
    std::promise<int64_t> session_id_promise_;
    std::promise<GenericMessage> response_promise_;
};

class TransportVtsTest : public ::testing::Test {
public:
    void SetUp() override {
        const std::string instance = std::string(ITransport::descriptor) + "/rknn_model";
        auto binder = ndk::SpAIBinder(AServiceManager_waitForService(instance.c_str()));
        ASSERT_NE(nullptr, binder.get());

        service_ = ITransport::fromBinder(binder);
        ASSERT_NE(service_, nullptr);

        callback_ = ::ndk::SharedRefBase::make<TransportCallback>();
    }

protected:
    std::shared_ptr<ITransport> service_;
    std::shared_ptr<TransportCallback> callback_;
};

TEST_F(TransportVtsTest, RegisterAndUnregister) {
    ASSERT_TRUE(service_->registerCallback(callback_).isOk());
    
    int64_t session_id = callback_->getSessionId();
    ASSERT_GT(session_id, 0);

    ASSERT_TRUE(service_->unregisterCallback(session_id).isOk());
}

TEST_F(TransportVtsTest, RequestAndResponse) {
    ASSERT_TRUE(service_->registerCallback(callback_).isOk());
    
    int64_t session_id = callback_->getSessionId();
    ASSERT_GT(session_id, 0);

    GenericMessage request;
    request.sessionId = session_id;
    std::string data_str = "Hello vts";
    request.data = std::vector<uint8_t>(data_str.begin(), data_str.end());
    request.command = GenericMessage::COMMAND_TYPE::COMMAND_INIT;

    ASSERT_TRUE(service_->request(request).isOk());

    GenericMessage response = callback_->getResponse();
    ASSERT_EQ(response.sessionId, session_id);

    // Any response is valid, we don't know what the service will return.
    ASSERT_GT(response.data.size(), 0);

    ASSERT_TRUE(service_->unregisterCallback(session_id).isOk());
}

TEST_F(TransportVtsTest, RKLLMServerStartAndStop) {
    ASSERT_TRUE(service_->registerCallback(callback_).isOk());
    
    int64_t session_id = callback_->getSessionId();
    ASSERT_GT(session_id, 0);

    // Open model file
    const char name[32] = "Qwen3-1.7B";
    int fd_model = open("/data/local/tmp/qwen3-1.7b/Qwen3-1.7B.rknn", O_RDONLY);
    int fd_weight = open("/data/local/tmp/qwen3-1.7b/Qwen3-1.7B.weight", O_RDONLY);
    int fd_model2 = -1;
    int fd_weight2 = -1;
    int fd_model3 = -1;
    int fd_weight3 = -1;
    int fd_vocab = open("/data/local/tmp/qwen3-1.7b/Qwen3-1.7B.tokenizer.gguf", O_RDONLY);
    int fd_embed = open("/data/local/tmp/qwen3-1.7b/Qwen3-1.7B.embed.bin", O_RDONLY);
    int fd_mel_filter = -1;
    const char *img_start = "";
    const char *img_end = "";
    const char *img_content = "";
    const char *audio_start = "";
    const char *audio_end = "";
    const char *audio_content = "";

    GenericMessage request;
    request.sessionId = session_id;
    
    std::string json_str = generateJsonAndPackageFds(request, name, 
        fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3, 
        fd_vocab, fd_embed, fd_mel_filter,
        img_start, img_end, img_content, 
        audio_start, audio_end, audio_content);

    request.data = std::vector<uint8_t>(json_str.begin(), json_str.end());
    request.command = GenericMessage::COMMAND_TYPE::COMMAND_RESERVED_1;

    // The transport service will handle fd closing, so we can close them here.
    if (fd_model != -1) close(fd_model);
    if (fd_weight != -1) close(fd_weight);
    if (fd_vocab != -1) close(fd_vocab);
    if (fd_embed != -1) close(fd_embed);

    ASSERT_TRUE(service_->request(request).isOk());

    GenericMessage response = callback_->getResponse();
    ASSERT_EQ(response.sessionId, session_id);

    // Any response is valid, we don't know what the service will return.
    ASSERT_GT(response.data.size(), 0);

#if 0
    // Legacy request, directly start model.
    // Reset the response promise to avoid the response from the previous request.
    // Next response would be initialed
    callback_->resetResponsePromise();

    sleep(15);
    response = callback_->getResponse();
    ASSERT_EQ(response.sessionId, session_id);

    // Model init completed
    ASSERT_GT(response.data.size(), 0);
#endif

    // sleep 1min, stop
    sleep(60);
    callback_->resetResponsePromise();
    request.command = GenericMessage::COMMAND_TYPE::COMMAND_STOP;
    ASSERT_TRUE(service_->request(request).isOk());

    response = callback_->getResponse();
    ASSERT_EQ(response.sessionId, session_id);
    ASSERT_GT(response.data.size(), 0);

    ASSERT_TRUE(service_->unregisterCallback(session_id).isOk());
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    return RUN_ALL_TESTS();
}
