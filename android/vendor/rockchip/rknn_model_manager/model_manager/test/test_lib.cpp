#include "rkllm3-server.h"
#include <iostream>
#include <thread>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <vector>

const char *json_fmt = R"({
  "host": "0.0.0.0",
  "port": 11434,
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
      "qwenvl": %s,
      "chat-template-file": ""
    }
  }
})";

char *gen_json(const char *name, int fd_model, int fd_weight, int fd_model2, int fd_weight2, int fd_model3, int fd_weight3, int fd_vocab, int fd_embed, int fd_mel_filter,
               const char *img_start, const char *img_end, const char *img_content, const char *audio_start, const char *audio_end, const char *audio_content, bool qwenvl)
{
    char qwenvl_[32] = "false";
    char fd_model_[32] = "", fd_weight_[32] = "";
    char fd_model2_[32] = "", fd_weight2_[32] = "";
    char fd_model3_[32] = "", fd_weight3_[32] = "";
    char fd_vocab_[32] = "", fd_embed_[32] = "", fd_mel_filter_[32] = "";
    if (fd_model > 0)       sprintf(fd_model_, "%d", fd_model);
    if (fd_weight > 0)      sprintf(fd_weight_, "%d", fd_weight);
    if (fd_model2 > 0)      sprintf(fd_model2_, "%d", fd_model2);
    if (fd_weight2 > 0)     sprintf(fd_weight2_, "%d", fd_weight2);
    if (fd_model3 > 0)      sprintf(fd_model3_, "%d", fd_model3);
    if (fd_weight3 > 0)     sprintf(fd_weight3_, "%d", fd_weight3);
    if (fd_vocab > 0)       sprintf(fd_vocab_, "%d", fd_vocab);
    if (fd_embed > 0)       sprintf(fd_embed_, "%d", fd_embed);
    if (fd_mel_filter > 0)  sprintf(fd_mel_filter_, "%d", fd_mel_filter);
    if (qwenvl)            sprintf(qwenvl_, "true");

    char *str = (char*)malloc(1024);
    sprintf(str, json_fmt, name, name, fd_model_, fd_weight_, fd_model2_, fd_weight2_, fd_model3_, fd_weight3_, fd_vocab_, fd_embed_, fd_mel_filter_,
            img_start, img_end, img_content, audio_start, audio_end, audio_content, qwenvl_);
    return str;
}

class ModelData {
    public:
        ModelData(const char *name, int fd_model, int fd_weight, int fd_model2, int fd_weight2, int fd_model3, int fd_weight3, int fd_vocab, int fd_embed, int fd_mel_filter,
                  const char *img_start, const char *img_end, const char *img_content, const char *audio_start, const char *audio_end, const char *audio_content, bool qwenvl) {
            this->model_name = name;
            this->config_json = gen_json(name, fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3, fd_vocab, fd_embed, fd_mel_filter,
                        img_start, img_end, img_content, audio_start, audio_end, audio_content, qwenvl);
            fds.push_back(fd_model);
            fds.push_back(fd_weight);
            fds.push_back(fd_model2);
            fds.push_back(fd_weight2);
            fds.push_back(fd_model3);
            fds.push_back(fd_weight3);
            fds.push_back(fd_vocab);
            fds.push_back(fd_embed);
            fds.push_back(fd_mel_filter);
        }
        ~ModelData() {
            for (int fd : fds) {
                if (fd > 0) close(fd);
            }
            fds.clear();
        }
        const char *config_json;
        std::string model_name;
        std::vector<int> fds;
};

void status_callback(void* userdata, ServerStatus status) {
    switch (status) {
    case SERVER_MODEL_INITED:
        printf("SERVER_MODEL_INITED\n");
        break;
    case SERVER_EXITED:
        printf("SERVER_EXITED\n");
        break;
    case SERVER_ERROR:
        printf("SERVER_ERROR\n");
        break;
    default:
        printf("UNKNOW\n");
        break;
    }
}

ModelData model_qwen2_5_config() {
    const char name[32] = "Qwen2.5-3B-Instruct";
    int fd_model = open("/data/media/0/Qwen2.5-3B-Instruct/Qwen2.5-3B-Instruct.rknn", O_RDONLY);
    int fd_weight = open("/data/media/0/Qwen2.5-3B-Instruct/Qwen2.5-3B-Instruct.weight", O_RDONLY);
    int fd_model2 = -1;
    int fd_weight2 = -1;
    int fd_model3 = -1;
    int fd_weight3 = -1;
    int fd_vocab = open("/data/media/0/Qwen2.5-3B-Instruct/Qwen2.5-3B-Instruct.tokenizer.gguf", O_RDONLY);
    int fd_embed = open("/data/media/0/Qwen2.5-3B-Instruct/Qwen2.5-3B-Instruct.embed.bin", O_RDONLY);
    int fd_mel_filter = -1;
    const char *img_start = "";
    const char *img_end = "";
    const char *img_content = "";
    const char *audio_start = "";
    const char *audio_end = "";
    const char *audio_content = "";
    return ModelData(name, fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3, fd_vocab, fd_embed, fd_mel_filter,
                     img_start, img_end, img_content, audio_start, audio_end, audio_content, false);
}

ModelData model_qwen2_5_vl_3b_config() {
    const char name[32] = "Qwen2.5-VL-3B";
    int fd_model =   open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-llm.rknn", O_RDONLY);
    int fd_weight =  open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-llm.weight", O_RDONLY);
    int fd_model2 =  open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-vision.rknn", O_RDONLY);
    int fd_weight2 = open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-vision.weight", O_RDONLY);
    int fd_model3 = -1;
    int fd_weight3 = -1;
    int fd_vocab =   open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-llm.tokenizer.gguf", O_RDONLY);
    int fd_embed =   open("/data/media/0/Qwen2.5-VL-3B/Qwen2.5-VL-3B-llm.embed.bin", O_RDONLY);
    int fd_mel_filter = -1;
    const char *img_start = "<|vision_start|>";
    const char *img_end = "<|vision_end|>";
    const char *img_content = "<|image_pad|>";
    const char *audio_start = "";
    const char *audio_end = "";
    const char *audio_content = "";
    return ModelData(name, fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3, fd_vocab, fd_embed, fd_mel_filter,
                     img_start, img_end, img_content, audio_start, audio_end, audio_content, true);
}

ModelData model_qwen2_5_omni_3b_config() {
    const char name[32] = "Qwen2.5-Omni-3B";
    int fd_model =   open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-llm.rknn", O_RDONLY);
    int fd_weight =  open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-llm.weight", O_RDONLY);
    int fd_model2 =  open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-vision.rknn", O_RDONLY);
    int fd_weight2 = open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-vision.weight", O_RDONLY);
    int fd_model3 =  open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/audio_2/Qwen2.5-Omni-3B-audio.rknn", O_RDONLY);
    int fd_weight3 = open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/audio_2/Qwen2.5-Omni-3B-audio.weight", O_RDONLY);
    int fd_vocab =   open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-llm.tokenizer.gguf", O_RDONLY);
    int fd_embed =   open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/Qwen2.5-Omni-3B-llm.embed.bin", O_RDONLY);
    int fd_mel_filter = open("/home/dkm/Work/Src/rkllm3-server/rk1820/qwen_omni/mel_128_filters.txt", O_RDONLY);
    const char *img_start = "<|vision_bos|>";
    const char *img_end = "<|vision_eos|>";
    const char *img_content = "<|IMAGE|>";
    const char *audio_start = "<|audio_bos|>";
    const char *audio_end = "<|audio_eos|>";
    const char *audio_content = "<|AUDIO|>";
    return ModelData(name, fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3, fd_vocab, fd_embed, fd_mel_filter,
                     img_start, img_end, img_content, audio_start, audio_end, audio_content, true);
}

void loopStartStopServer() {
    for (int i = 0; i < 100; i++) {
        ModelData model = (i % 2 == 0) ? model_qwen2_5_vl_3b_config() : model_qwen2_5_config();
        StatusCallback callback   = {0};
        callback.status_callback = status_callback;
        callback.status_userdata = NULL;
        int server_result = 0;

        std::cout << "Starting server " << i << "..." << std::endl;
        std::thread server_thread([&]() {
            server_result = start_server(model.config_json, &callback);
        });
        std::this_thread::sleep_for(std::chrono::seconds(60*2));
        stop_server();
        server_thread.join();
    }
}

int main(int argc, char** argv) {
    std::cout << "Starting RKLLM3 Server via dynamic library..." << std::endl;

#if 0
    ModelData model = model_qwen2_5_vl_3b_config();

    StatusCallback callback   = {0};
    callback.status_callback = status_callback;
    callback.status_userdata = NULL;

    int server_result = 0;
    std::thread server_thread([&]() {
        server_result = start_server(model.config_json, &callback);
    });

    std::cout << "Main thread: Waiting 2*60 seconds..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(60*2));
    
    std::cout << "Main thread: Stopping server..." << std::endl;
    stop_server();
    
    std::cout << "Main thread: server_thread.join ..." << std::endl;
    server_thread.join();

    ModelData model = model_qwen2_5_config();
    std::thread server_thread2([&]() {
        server_result = start_server(model.config_json, &callback);
    });

    std::cout << "Main thread: Waiting 2*60 seconds..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(60*2));
    
    std::cout << "Main thread: Stopping server..." << std::endl;
    stop_server();
    
    std::cout << "Main thread: server_thread2.join ..." << std::endl;
    server_thread2.join();

    std::thread server_thread3([&]() {
        server_result = start_server(model.config_json, &callback);
    });

    std::cout << "Main thread: Waiting 2*60 seconds..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(60*2));
    
    std::cout << "Main thread: Stopping server..." << std::endl;
    stop_server();
    
    std::cout << "Main thread: server_thread3.join ..." << std::endl;
    server_thread3.join();
#else
    loopStartStopServer();
#endif

    // free(json);
    // close(fd_model);
    // close(fd_weight);
    // close(fd_model2);
    // close(fd_weight2);
    // close(fd_model3);
    // close(fd_weight3);
    // close(fd_vocab);
    // close(fd_embed);
    // close(fd_mel_filter);

    //std::cout << "Server exited with code: " << server_result << std::endl;
    return 0;
}