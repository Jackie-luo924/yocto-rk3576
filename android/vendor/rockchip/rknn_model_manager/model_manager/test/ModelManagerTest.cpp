#include <gtest/gtest.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <aidl/rockchip/hardware/generic/transport/ITransport.h>
#include <aidl/rockchip/hardware/generic/transport/BnTransportCallback.h>
#include <model_manager.pb.h>
#include <future>
#include <chrono>
#include <unistd.h>
#include <fcntl.h>
#include <vector>
#include <string>
#include <iostream>
#include <dirent.h>
#include <cstring>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>

using namespace aidl::rockchip::hardware::generic::transport;
using namespace rockchip::modelmanager;
using namespace std::chrono_literals;

static const int INVALID_FD = -1;
static std::string gModelDir;

struct ModelFiles {
    std::string model;
    std::string weight;
};

struct ModelArtifacts {
    ModelFiles m1;
    ModelFiles m2;
    ModelFiles m3;
    std::string vocab;
    std::string embed;
    std::string mel_filter;
    bool qwenvl = false;
    std::string img_start;
    std::string img_end;
    std::string img_content;
    std::string audio_start;
    std::string audio_end;
    std::string audio_content;
    std::string model_name;
};

bool endsWith(const std::string& str, const std::string& suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains(const std::string& str, const std::string& substr) {
    return str.find(substr) != std::string::npos;
}

std::string ExtractModelDir(int* argc, char** argv) {
    const std::string flag_prefix = "--model_dir=";
    int dst = 1;
    std::string modelDir;
    for (int i = 1; i < *argc; ++i) {
        std::string arg = argv[i];
        if (arg.find(flag_prefix) == 0) {
            modelDir = arg.substr(flag_prefix.size());
            continue;
        }
        argv[dst++] = argv[i];
    }
    *argc = dst;

    if (modelDir.empty()) {
        const char* env_dir = std::getenv("MODEL_DIR");
        if (env_dir) modelDir = env_dir;
    }

    if (!modelDir.empty() && modelDir.back() != '/') modelDir.push_back('/');
    return modelDir;
}

bool DiscoverArtifacts(const std::string& modelDir, ModelArtifacts* artifacts) {
    if (!artifacts) return false;
    DIR* dir = opendir(modelDir.c_str());
    if (!dir) {
        std::cerr << "Failed to open directory: " << modelDir << std::endl;
        return false;
    }

    std::vector<std::string> rknn_files;
    std::string vocab;
    std::string embed;
    std::string mel_filter;

    struct dirent* ent;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;

        if (endsWith(name, ".rknn")) {
            rknn_files.push_back(name);
        } else if (endsWith(name, "tokenizer.gguf")) {
            vocab = name;
        } else if (endsWith(name, "embed.bin")) {
            embed = name;
        } else if (contains(name, "mel_") && endsWith(name, ".txt")) {
            mel_filter = name;
        }
    }
    closedir(dir);

    for (const auto& f : rknn_files) {
        if (contains(f, "audio")) {
            artifacts->m3.model = f;
        } else if (contains(f, "vision")) {
            artifacts->m2.model = f;
        } else if (contains(f, "llm")) {
            artifacts->m1.model = f;
        }
    }

    if (artifacts->m1.model.empty() && !rknn_files.empty()) {
        for (const auto& f : rknn_files) {
            if (f != artifacts->m3.model && f != artifacts->m2.model) {
                artifacts->m1.model = f;
                break;
            }
        }
    }

    auto findWeight = [&](const std::string& modelFile) -> std::string {
        if (modelFile.empty()) return "";
        std::string base = modelFile.substr(0, modelFile.length() - 5);
        std::string weight = base + ".weight";
        std::string fullPath = modelDir + weight;
        if (access(fullPath.c_str(), F_OK) == 0) return weight;
        return "";
    };

    artifacts->m1.weight = findWeight(artifacts->m1.model);
    artifacts->m2.weight = findWeight(artifacts->m2.model);
    artifacts->m3.weight = findWeight(artifacts->m3.model);

    artifacts->vocab = vocab;
    artifacts->embed = embed;
    artifacts->mel_filter = mel_filter;

    artifacts->img_start.clear();
    artifacts->img_end.clear();
    artifacts->img_content.clear();
    artifacts->audio_start.clear();
    artifacts->audio_end.clear();
    artifacts->audio_content.clear();

    if (!artifacts->m3.model.empty()) {
        artifacts->img_start = "<|vision_bos|>";
        artifacts->img_end = "<|vision_eos|>";
        artifacts->img_content = "<|IMAGE|>";
        artifacts->audio_start = "<|audio_bos|>";
        artifacts->audio_end = "<|audio_eos|>";
        artifacts->audio_content = "<|AUDIO|>";
    } else if (!artifacts->m2.model.empty()) {
        artifacts->img_start = "<|vision_start|>";
        artifacts->img_end = "<|vision_end|>";
        artifacts->img_content = "<|image_pad|>";
    }

    if (modelDir.size() > 1) {
        size_t pos = modelDir.find_last_of('/', modelDir.length() - 2);
        if (pos != std::string::npos) {
            artifacts->model_name = modelDir.substr(pos + 1, modelDir.length() - pos - 2);
        } else {
            artifacts->model_name = modelDir.substr(0, modelDir.length() - 1);
        }
    } else {
        artifacts->model_name = "unknown_model";
    }

    if (!artifacts->m2.model.empty() || !artifacts->m3.model.empty()) {
        std::string modelNameLower = artifacts->model_name;
        std::transform(modelNameLower.begin(), modelNameLower.end(), modelNameLower.begin(), ::tolower);
        if (modelNameLower.find("qwen") != std::string::npos) {
            artifacts->qwenvl = true;
        }
    }

    if (artifacts->m1.model.empty()) {
        std::cerr << "No primary model (.rknn) found in " << modelDir << std::endl;
        return false;
    }

    return true;
}

int openFdInDir(const std::string& dir, const std::string& fname) {
    if (fname.empty()) return INVALID_FD;
    std::string path = dir + fname;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) std::cerr << "Failed to open " << path << std::endl;
    return fd;
}

void fillLLMConfig(LLMConfig* config,
                   const std::string& name,
                   int fd_model, int fd_weight, int fd_model2, int fd_weight2, int fd_model3, int fd_weight3,
                   int fd_vocab, int fd_embed, int fd_mel_filter,
                   const std::string& img_start, const std::string& img_end, const std::string& img_content,
                   const std::string& audio_start, const std::string& audio_end, const std::string& audio_content,
                   bool qwenvl,
                   GenericMessage& request, int& fd_index) {
    auto process_fd = [&](int fd) {
        if (fd != INVALID_FD) {
            request.pfds.push_back(ndk::ScopedFileDescriptor(dup(fd)));
            return "idx_" + std::to_string(fd_index++);
        }
        return std::string("");
    };

    config->set_alias(name);
    config->set_model(process_fd(fd_model));
    config->set_weight(process_fd(fd_weight));
    config->set_model2(process_fd(fd_model2));
    config->set_weight2(process_fd(fd_weight2));
    config->set_model3(process_fd(fd_model3));
    config->set_weight3(process_fd(fd_weight3));
    config->set_vocab(process_fd(fd_vocab));
    config->set_embed(process_fd(fd_embed));
    config->set_mel_filter(process_fd(fd_mel_filter));

    config->set_ctx_size(1024);
    config->set_predict(512);
    config->set_temp(0.8);
    config->set_top_k(1);
    config->set_top_p(0.8);
    config->set_repeat_penalty(1.1);
    config->set_presence_penalty(1.0);
    config->set_frequency_penalty(1.0);

    config->set_img_start(img_start);
    config->set_img_end(img_end);
    config->set_img_content(img_content);

    config->set_audio_start(audio_start);
    config->set_audio_end(audio_end);
    config->set_audio_content(audio_content);

    config->set_qwenvl(qwenvl);
    config->set_chat_template_file("");
}

bool BuildRegisterRequest(const std::string& modelDir,
                          const ModelArtifacts& artifacts,
                          int64_t session_id,
                          GenericMessage* out_request) {
    if (!out_request) return false;

    GenericMessage request;
    request.sessionId = session_id;

    RegisterRequest req;
    ModelConfig* modelConfig = req.mutable_model_config();
    modelConfig->set_host("127.0.0.1");
    modelConfig->set_port(8090);
    modelConfig->set_timeout(30);

    LLMConfig& llmConfig = (*modelConfig->mutable_models())[artifacts.model_name];
    int fd_model = openFdInDir(modelDir, artifacts.m1.model);
    int fd_weight = openFdInDir(modelDir, artifacts.m1.weight);
    int fd_model2 = openFdInDir(modelDir, artifacts.m2.model);
    int fd_weight2 = openFdInDir(modelDir, artifacts.m2.weight);
    int fd_model3 = openFdInDir(modelDir, artifacts.m3.model);
    int fd_weight3 = openFdInDir(modelDir, artifacts.m3.weight);
    int fd_vocab = openFdInDir(modelDir, artifacts.vocab);
    int fd_embed = openFdInDir(modelDir, artifacts.embed);
    int fd_mel_filter = openFdInDir(modelDir, artifacts.mel_filter);

    int fd_index = 0;
    request.pfds.clear();
    fillLLMConfig(&llmConfig, artifacts.model_name,
                  fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3,
                  fd_vocab, fd_embed, fd_mel_filter,
                  artifacts.img_start, artifacts.img_end, artifacts.img_content,
                  artifacts.audio_start, artifacts.audio_end, artifacts.audio_content, artifacts.qwenvl,
                  request, fd_index);

    size_t size = req.ByteSizeLong();
    request.data.resize(size);
    bool serialized = req.SerializeToArray((void*)request.data.data(), size);
    request.command = GenericMessage::COMMAND_TYPE::COMMAND_REGISTER;

    // Close local FDs
    for (int fd : {fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3,
                   fd_vocab, fd_embed, fd_mel_filter}) {
        if (fd != -1) close(fd);
    }

    if (!serialized) return false;
    *out_request = std::move(request);
    return true;
}

class TransportCallback : public BnTransportCallback {
public:
    ndk::ScopedAStatus onResponse(const GenericMessage& in_reply) override {
        if (response_received_.exchange(true)) {
            std::cerr << "Duplicate response received, ignoring." << std::endl;
            return ndk::ScopedAStatus::ok();
        }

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

    ndk::ScopedAStatus flush() override {
        return ndk::ScopedAStatus::ok();
    }

    int64_t getSessionId() {
        auto future = session_id_promise_.get_future();
        if (future.wait_for(5s) != std::future_status::ready) return -1;
        return future.get();
    }

    GenericMessage getResponse() {
        auto future = response_promise_.get_future();
        if (future.wait_for(60s) != std::future_status::ready) return GenericMessage();
        return future.get();
    }

    void resetResponsePromise() {
        response_promise_ = std::promise<GenericMessage>();
        response_received_ = false;
    }

private:
    std::promise<int64_t> session_id_promise_;
    std::promise<GenericMessage> response_promise_;
    std::atomic<bool> response_received_{false};
};

class ModelRegisterVtsTest : public ::testing::Test {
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
    int64_t RegisterSession() {
        EXPECT_TRUE(service_->registerCallback(callback_).isOk());
        int64_t session_id = callback_->getSessionId();
        EXPECT_GT(session_id, 0);
        return session_id;
    }

    void UnregisterSession(int64_t session_id) {
        EXPECT_TRUE(service_->unregisterCallback(session_id).isOk());
    }

    std::shared_ptr<ITransport> service_;
    std::shared_ptr<TransportCallback> callback_;
};

TEST_F(ModelRegisterVtsTest, RegisterAndUnregister) {
    int64_t session_id = RegisterSession();
    ASSERT_GT(session_id, 0);
    UnregisterSession(session_id);
}

TEST_F(ModelRegisterVtsTest, RegisterModelFromDirectory) {
    if (gModelDir.empty()) {
        GTEST_SKIP() << "Use --model_dir=... or MODEL_DIR env to provide model files.";
    }

    ModelArtifacts artifacts;
    ASSERT_TRUE(DiscoverArtifacts(gModelDir, &artifacts));
    ASSERT_FALSE(artifacts.model_name.empty());

    int64_t session_id = RegisterSession();
    ASSERT_GT(session_id, 0);

    GenericMessage request;
    ASSERT_TRUE(BuildRegisterRequest(gModelDir, artifacts, session_id, &request));

    ASSERT_TRUE(service_->request(request).isOk());

    GenericMessage response = callback_->getResponse();
    ASSERT_EQ(response.sessionId, session_id);

    CommonResponse resp;
    if (resp.ParseFromArray(response.data.data(), response.data.size())) {
        ASSERT_EQ(resp.code(), 0);
        ASSERT_EQ(resp.basic_info().name(), artifacts.model_name);
        ASSERT_EQ(resp.basic_info().alias(), artifacts.model_name);
        ASSERT_EQ(resp.basic_info().memory(), 0);
    } else {
        ADD_FAILURE() << "Failed to parse response protobuf";
    }

    UnregisterSession(session_id);
}

TEST_F(ModelRegisterVtsTest, QueryAfterRegister) {
    if (gModelDir.empty()) {
        GTEST_SKIP() << "Use --model_dir=... or MODEL_DIR env to provide model files.";
    }

    ModelArtifacts artifacts;
    ASSERT_TRUE(DiscoverArtifacts(gModelDir, &artifacts));
    ASSERT_FALSE(artifacts.model_name.empty());

    int64_t session_id = RegisterSession();
    ASSERT_GT(session_id, 0);

    GenericMessage registerRequest;
    ASSERT_TRUE(BuildRegisterRequest(gModelDir, artifacts, session_id, &registerRequest));
    ASSERT_TRUE(service_->request(registerRequest).isOk());

    GenericMessage registerResponse = callback_->getResponse();
    ASSERT_EQ(registerResponse.sessionId, session_id);
    CommonResponse regResp;
    ASSERT_TRUE(regResp.ParseFromArray(registerResponse.data.data(), registerResponse.data.size()));
    EXPECT_EQ(regResp.code(), 0);

    callback_->resetResponsePromise();
    GenericMessage queryMsg;
    queryMsg.sessionId = session_id;
    QueryRequest queryReq;
    queryReq.set_type(QueryRequest::QUERY_REGISTERED);
    size_t qSize = queryReq.ByteSizeLong();
    queryMsg.data.resize(qSize);
    ASSERT_TRUE(queryReq.SerializeToArray((void*)queryMsg.data.data(), qSize));
    queryMsg.command = GenericMessage::COMMAND_TYPE::COMMAND_QUERY;

    ASSERT_TRUE(service_->request(queryMsg).isOk());

    GenericMessage queryRespMsg = callback_->getResponse();
    ASSERT_EQ(queryRespMsg.sessionId, session_id);

    QueryResponse queryResp;
    ASSERT_TRUE(queryResp.ParseFromArray(queryRespMsg.data.data(), queryRespMsg.data.size()));
    EXPECT_EQ(queryResp.code(), 0);

    EXPECT_EQ(queryResp.result().running_models_size(), 0);
    bool found = false;
    for (const auto& info : queryResp.result().registered_models()) {
        if (info.name() == artifacts.model_name) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found) << "Registered model not found in query result";

    // Query running models only; should not return registered models.
    callback_->resetResponsePromise();
    GenericMessage runningQueryMsg;
    runningQueryMsg.sessionId = session_id;
    QueryRequest runningReq;
    runningReq.set_type(QueryRequest::QUERY_RUNNING);
    size_t runningSize = runningReq.ByteSizeLong();
    runningQueryMsg.data.resize(runningSize);
    ASSERT_TRUE(runningReq.SerializeToArray((void*)runningQueryMsg.data.data(), runningSize));
    runningQueryMsg.command = GenericMessage::COMMAND_TYPE::COMMAND_QUERY;

    ASSERT_TRUE(service_->request(runningQueryMsg).isOk());

    GenericMessage runningRespMsg = callback_->getResponse();
    ASSERT_EQ(runningRespMsg.sessionId, session_id);

    QueryResponse runningResp;
    ASSERT_TRUE(runningResp.ParseFromArray(runningRespMsg.data.data(), runningRespMsg.data.size()));
    EXPECT_EQ(runningResp.code(), 0);
    EXPECT_EQ(runningResp.result().registered_models_size(), 0);

    UnregisterSession(session_id);
}

int main(int argc, char** argv) {
    gModelDir = ExtractModelDir(&argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    return RUN_ALL_TESTS();
}
