/**
 * ModelRegisterTools - 模型注册命令行工具
 *
 * 支持两种配置方式：
 * 1. 命令行参数直接指定模型文件及配置
 * 2. 从 config.json 文件读取配置
 *
 * 使用示例:
 *   # 使用配置文件
 *   ModelRegisterTools --config=/path/to/config.json
 *
 *   # 使用模型目录（自动发现文件）
 *   ModelRegisterTools --model_dir=/path/to/models/
 *
 *   # 使用命令行参数
 *   ModelRegisterTools --model=/path/to/model.rknn --vocab=/path/to/tokenizer.gguf --name=my_model
 *
 *   # 查询已注册模型
 *   ModelRegisterTools --query
 */

#include <TransportClient.h>
#include <TransportMessage.h>
#include <model_manager.pb.h>
#include <json/json.h>
#include <chrono>
#include <unistd.h>
#include <fcntl.h>
#include <vector>
#include <string>
#include <iostream>
#include <fstream>
#include <sstream>
#include <dirent.h>
#include <cstring>
#include <cerrno>
#include <sys/stat.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <getopt.h>

#include <android/binder_manager.h>
#include <android/binder_process.h>

using namespace aidl::rockchip::hardware::generic::transport;
using namespace rockchip::modelmanager;
using namespace std::chrono_literals;

static const int INVALID_FD = -1;
static const int8_t COMMAND_QUERY = 3;
static const int8_t COMMAND_REGISTER = 4;
static const int8_t COMMAND_CLIENT_CONNECTED = 101;
static const int8_t COMMAND_CLIENT_DISCONNECTED = 102;

// ============================================================================
// 数据结构定义
// ============================================================================

struct ModelFiles {
    std::string model;
    std::string weight;
};

struct ToolModelConfig {
    std::string model_dir;
    std::string name;

    // 模型文件
    ModelFiles m1;  // 主模型 (LLM)
    ModelFiles m2;  // 视觉模型
    ModelFiles m3;  // 音频模型

    std::string vocab;
    std::string embed;
    std::string mel_filter;
    std::string chat_template_file;
    int img_width = 0;
    int img_height = 0;
    bool embedding = false;

    // LLM 参数
    int ctx_size = 1024;
    int predict = 512;
    float temp = 0.8f;
    int top_k = 1;
    float top_p = 0.8f;
    float repeat_penalty = 1.1f;
    float presence_penalty = 1.0f;
    float frequency_penalty = 1.0f;

    // 多模态标记
    std::string img_start;
    std::string img_end;
    std::string img_content;
    std::string audio_start;
    std::string audio_end;
    std::string audio_content;

    bool qwenvl = false;

    // 服务器配置
    std::string host = "127.0.0.1";
    int port = 8090;
    int timeout = 30;
};

struct ToolOptions {
    std::string config_file;
    std::string model_dir;
    ToolModelConfig config;
    bool query_mode = false;
    bool verbose = false;
    bool help = false;
};

// ============================================================================
// 工具函数
// ============================================================================

bool endsWith(const std::string& str, const std::string& suffix) {
    return str.size() >= suffix.size() &&
           str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains(const std::string& str, const std::string& substr) {
    return str.find(substr) != std::string::npos;
}

std::string toLower(const std::string& str) {
    std::string result = str;
    std::transform(result.begin(), result.end(), result.begin(), ::tolower);
    return result;
}

int openFdInDir(const std::string& dir, const std::string& fname) {
    if (fname.empty()) return INVALID_FD;
    std::string path = dir + fname;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        std::cerr << "警告: 无法打开文件 " << path << std::endl;
    }
    return fd;
}

int openFdPath(const std::string& path) {
    if (path.empty()) return INVALID_FD;
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        std::cerr << "警告: 无法打开文件 " << path << std::endl;
    }
    return fd;
}

// ============================================================================
// 模型发现
// ============================================================================

bool DiscoverArtifacts(const std::string& modelDir, ToolModelConfig* config) {
    if (!config) return false;

    DIR* dir = opendir(modelDir.c_str());
    if (!dir) {
        std::cerr << "错误: 无法打开目录 " << modelDir << std::endl;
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

    // 根据文件名分类模型
    for (const auto& f : rknn_files) {
        if (contains(f, "audio")) {
            config->m3.model = f;
        } else if (contains(f, "vision")) {
            config->m2.model = f;
        } else if (contains(f, "llm")) {
            config->m1.model = f;
        }
    }

    // 如果没有找到 LLM 模型，使用第一个未分配的 rknn 文件
    if (config->m1.model.empty() && !rknn_files.empty()) {
        for (const auto& f : rknn_files) {
            if (f != config->m3.model && f != config->m2.model) {
                config->m1.model = f;
                break;
            }
        }
    }

    // 查找对应的权重文件
    auto findWeight = [&](const std::string& modelFile) -> std::string {
        if (modelFile.empty()) return "";
        std::string base = modelFile.substr(0, modelFile.length() - 5);
        std::string weight = base + ".weight";
        std::string fullPath = modelDir + weight;
        if (access(fullPath.c_str(), F_OK) == 0) return weight;
        return "";
    };

    config->m1.weight = findWeight(config->m1.model);
    config->m2.weight = findWeight(config->m2.model);
    config->m3.weight = findWeight(config->m3.model);

    config->vocab = vocab;
    config->embed = embed;
    config->mel_filter = mel_filter;

    // 设置多模态标记
    if (!config->m3.model.empty()) {
        config->img_start = "<|vision_bos|>";
        config->img_end = "<|vision_eos|>";
        config->img_content = "<|IMAGE|>";
        config->audio_start = "<|audio_bos|>";
        config->audio_end = "<|audio_eos|>";
        config->audio_content = "<|AUDIO|>";
    } else if (!config->m2.model.empty()) {
        config->img_start = "<|vision_start|>";
        config->img_end = "<|vision_end|>";
        config->img_content = "<|image_pad|>";
    }

    // 从目录名推断模型名称
    if (config->name.empty() && modelDir.size() > 1) {
        size_t pos = modelDir.find_last_of('/', modelDir.length() - 2);
        if (pos != std::string::npos) {
            config->name = modelDir.substr(pos + 1, modelDir.length() - pos - 2);
        } else {
            config->name = modelDir.substr(0, modelDir.length() - 1);
        }
    }

    // 检测 Qwen VL 模型
    if (!config->m2.model.empty() || !config->m3.model.empty()) {
        std::string modelNameLower = toLower(config->name);
        if (modelNameLower.find("qwen") != std::string::npos) {
            config->qwenvl = true;
        }
    }

    if (config->m1.model.empty()) {
        std::cerr << "错误: 在目录 " << modelDir << " 中未找到主模型(.rknn)" << std::endl;
        return false;
    }

    return true;
}

// 用于 auto 模式的文件发现（不强制要求主模型存在）
bool DiscoverArtifactsForAuto(const std::string& modelDir, ToolModelConfig* config) {
    if (!config) return false;

    DIR* dir = opendir(modelDir.c_str());
    if (!dir) {
        std::cerr << "错误: 无法打开目录 " << modelDir << std::endl;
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

    // 根据文件名分类模型
    for (const auto& f : rknn_files) {
        if (contains(f, "audio")) {
            config->m3.model = f;
        } else if (contains(f, "vision")) {
            config->m2.model = f;
        } else if (contains(f, "llm")) {
            config->m1.model = f;
        }
    }

    // 如果没有找到 LLM 模型，使用第一个未分配的 rknn 文件
    if (config->m1.model.empty() && !rknn_files.empty()) {
        for (const auto& f : rknn_files) {
            if (f != config->m3.model && f != config->m2.model) {
                config->m1.model = f;
                break;
            }
        }
    }

    // 查找对应的权重文件
    auto findWeight = [&](const std::string& modelFile) -> std::string {
        if (modelFile.empty()) return "";
        std::string base = modelFile.substr(0, modelFile.length() - 5);
        std::string weight = base + ".weight";
        std::string fullPath = modelDir + weight;
        if (access(fullPath.c_str(), F_OK) == 0) return weight;
        return "";
    };

    config->m1.weight = findWeight(config->m1.model);
    config->m2.weight = findWeight(config->m2.model);
    config->m3.weight = findWeight(config->m3.model);

    config->vocab = vocab;
    config->embed = embed;
    config->mel_filter = mel_filter;

    // 设置多模态标记
    if (!config->m3.model.empty()) {
        config->img_start = "<|vision_bos|>";
        config->img_end = "<|vision_eos|>";
        config->img_content = "<|IMAGE|>";
        config->audio_start = "<|audio_bos|>";
        config->audio_end = "<|audio_eos|>";
        config->audio_content = "<|AUDIO|>";
    } else if (!config->m2.model.empty()) {
        config->img_start = "<|vision_start|>";
        config->img_end = "<|vision_end|>";
        config->img_content = "<|image_pad|>";
    }

    // 从目录名推断模型名称
    if (config->name.empty() && modelDir.size() > 1) {
        size_t pos = modelDir.find_last_of('/', modelDir.length() - 2);
        if (pos != std::string::npos) {
            config->name = modelDir.substr(pos + 1, modelDir.length() - pos - 2);
        } else {
            config->name = modelDir.substr(0, modelDir.length() - 1);
        }
    }

    // 检测 Qwen VL 模型
    if (!config->m2.model.empty() || !config->m3.model.empty()) {
        std::string modelNameLower = toLower(config->name);
        if (modelNameLower.find("qwen") != std::string::npos) {
            config->qwenvl = true;
        }
    }

    return true;
}

// ============================================================================
// JSON 配置解析
// ============================================================================

// 检查字符串是否为 "auto"（忽略大小写）
static bool isAuto(const std::string& value) {
    std::string lower = toLower(value);
    return lower == "auto";
}

// 从路径中提取目录部分
static std::string getDirectoryFromPath(const std::string& path) {
    size_t pos = path.find_last_of('/');
    if (pos != std::string::npos) {
        return path.substr(0, pos + 1);  // 包含末尾的 '/'
    }
    return "./";  // 当前目录
}

bool LoadConfigFromJson(const std::string& configPath, ToolModelConfig* config) {
    if (!config) return false;

    std::ifstream file(configPath);
    if (!file.is_open()) {
        std::cerr << "错误: 无法打开配置文件 " << configPath << std::endl;
        return false;
    }

    Json::Value root;
    Json::CharReaderBuilder builder;
    std::string errors;
    if (!Json::parseFromStream(builder, file, &root, &errors)) {
        std::cerr << "错误: 解析 JSON 配置失败: " << errors << std::endl;
        return false;
    }

    // 解析模型目录
    if (root.isMember("model_dir")) {
        std::string model_dir_value = root["model_dir"].asString();
        if (isAuto(model_dir_value)) {
            // auto: 使用配置文件所在目录
            config->model_dir = getDirectoryFromPath(configPath);
        } else {
            config->model_dir = model_dir_value;
            if (!config->model_dir.empty() && config->model_dir.back() != '/') {
                config->model_dir.push_back('/');
            }
        }
    }

    // 解析模型名称
    if (root.isMember("name")) {
        config->name = root["name"].asString();
        if (isAuto(config->name)) {
            config->name.clear(); // 清空，后续自动从目录名推断
        }
    }

    // 检查哪些字段需要自动匹配
    bool auto_model = false, auto_weight = false;
    bool auto_model2 = false, auto_weight2 = false;
    bool auto_model3 = false, auto_weight3 = false;
    bool auto_vocab = false, auto_embed = false, auto_mel_filter = false;
    bool auto_qwenvl = false, auto_embedding = false;

    // 解析模型文件，检测 "auto" 值
    if (root.isMember("model")) {
        std::string val = root["model"].asString();
        if (isAuto(val)) {
            auto_model = true;
        } else {
            config->m1.model = val;
        }
    }
    if (root.isMember("weight")) {
        std::string val = root["weight"].asString();
        if (isAuto(val)) {
            auto_weight = true;
        } else {
            config->m1.weight = val;
        }
    }
    if (root.isMember("model2")) {
        std::string val = root["model2"].asString();
        if (isAuto(val)) {
            auto_model2 = true;
        } else {
            config->m2.model = val;
        }
    }
    if (root.isMember("weight2")) {
        std::string val = root["weight2"].asString();
        if (isAuto(val)) {
            auto_weight2 = true;
        } else {
            config->m2.weight = val;
        }
    }
    if (root.isMember("model3")) {
        std::string val = root["model3"].asString();
        if (isAuto(val)) {
            auto_model3 = true;
        } else {
            config->m3.model = val;
        }
    }
    if (root.isMember("weight3")) {
        std::string val = root["weight3"].asString();
        if (isAuto(val)) {
            auto_weight3 = true;
        } else {
            config->m3.weight = val;
        }
    }
    if (root.isMember("vocab")) {
        std::string val = root["vocab"].asString();
        if (isAuto(val)) {
            auto_vocab = true;
        } else {
            config->vocab = val;
        }
    }
    if (root.isMember("embed")) {
        std::string val = root["embed"].asString();
        if (isAuto(val)) {
            auto_embed = true;
        } else {
            config->embed = val;
        }
    }
    if (root.isMember("mel_filter")) {
        std::string val = root["mel_filter"].asString();
        if (isAuto(val)) {
            auto_mel_filter = true;
        } else {
            config->mel_filter = val;
        }
    }
    if (root.isMember("img-width")) {
        config->img_width = root["img-width"].asInt();
    } else if (root.isMember("img_width")) {
        config->img_width = root["img_width"].asInt();
    }
    if (root.isMember("img-height")) {
        config->img_height = root["img-height"].asInt();
    } else if (root.isMember("img_height")) {
        config->img_height = root["img_height"].asInt();
    }
    if (root.isMember("embedding")) {
        if (root["embedding"].isString() && isAuto(root["embedding"].asString())) {
            auto_embedding = true;
        } else {
            config->embedding = root["embedding"].asBool();
        }
    }
    if (root.isMember("chat_template_file")) {
        config->chat_template_file = root["chat_template_file"].asString();
    }

    // 检查多模态标记是否需要自动匹配
    bool auto_img_start = root.isMember("img_start") && isAuto(root["img_start"].asString());
    bool auto_img_end = root.isMember("img_end") && isAuto(root["img_end"].asString());
    bool auto_img_content = root.isMember("img_content") && isAuto(root["img_content"].asString());
    bool auto_audio_start = root.isMember("audio_start") && isAuto(root["audio_start"].asString());
    bool auto_audio_end = root.isMember("audio_end") && isAuto(root["audio_end"].asString());
    bool auto_audio_content = root.isMember("audio_content") && isAuto(root["audio_content"].asString());
    if (root.isMember("qwenvl")) {
        if (root["qwenvl"].isString() && isAuto(root["qwenvl"].asString())) {
            auto_qwenvl = true;
        } else {
            config->qwenvl = root["qwenvl"].asBool();
        }
    }

    // 如果有任何字段需要自动匹配，执行目录扫描
    bool need_discovery = auto_model || auto_weight || auto_model2 || auto_weight2 ||
                          auto_model3 || auto_weight3 || auto_vocab || auto_embed || auto_mel_filter ||
                          auto_img_start || auto_img_end || auto_img_content ||
                          auto_audio_start || auto_audio_end || auto_audio_content;

    auto modelNameHasEmbedding = [](const ToolModelConfig& cfg) -> bool {
        auto hasEmbedding = [](const std::string& name) -> bool {
            return !name.empty() && toLower(name).find("embedding") != std::string::npos;
        };
        return hasEmbedding(cfg.m1.model) || hasEmbedding(cfg.m2.model) || hasEmbedding(cfg.m3.model);
    };

    if (need_discovery) {
        if (config->model_dir.empty()) {
            std::cerr << "错误: 使用 auto 自动匹配需要指定 model_dir" << std::endl;
            return false;
        }

        // 扫描目录获取可用文件
        ToolModelConfig discovered;
        discovered.model_dir = config->model_dir;
        if (!DiscoverArtifactsForAuto(config->model_dir, &discovered)) {
            std::cerr << "警告: 自动发现模型文件时出现问题" << std::endl;
        }

        // 仅填充标记为 auto 的字段
        if (auto_model) config->m1.model = discovered.m1.model;
        if (auto_weight) config->m1.weight = discovered.m1.weight;
        if (auto_model2) config->m2.model = discovered.m2.model;
        if (auto_weight2) config->m2.weight = discovered.m2.weight;
        if (auto_model3) config->m3.model = discovered.m3.model;
        if (auto_weight3) config->m3.weight = discovered.m3.weight;
        if (auto_vocab) config->vocab = discovered.vocab;
        if (auto_embed) config->embed = discovered.embed;
        if (auto_mel_filter) config->mel_filter = discovered.mel_filter;

        // 如果 name 为空，也从 discovered 获取
        if (config->name.empty()) {
            config->name = discovered.name;
        }

        // 填充多模态标记（如果标记为 auto 或有多模态模型且未指定）
        bool has_multimodal = !config->m2.model.empty() || !config->m3.model.empty();
        if (auto_img_start || (has_multimodal && config->img_start.empty())) {
            config->img_start = discovered.img_start;
        }
        if (auto_img_end || (has_multimodal && config->img_end.empty())) {
            config->img_end = discovered.img_end;
        }
        if (auto_img_content || (has_multimodal && config->img_content.empty())) {
            config->img_content = discovered.img_content;
        }

        // 音频标记仅在有音频模型时自动填充
        bool has_audio = !config->m3.model.empty();
        if (auto_audio_start || (has_audio && config->audio_start.empty())) {
            config->audio_start = discovered.audio_start;
        }
        if (auto_audio_end || (has_audio && config->audio_end.empty())) {
            config->audio_end = discovered.audio_end;
        }
        if (auto_audio_content || (has_audio && config->audio_content.empty())) {
            config->audio_content = discovered.audio_content;
        }

        // 自动检测 qwenvl / embedding
        if (auto_qwenvl || (!root.isMember("qwenvl") && discovered.qwenvl)) {
            config->qwenvl = discovered.qwenvl;
        }
        if (auto_embedding) {
            config->embedding = modelNameHasEmbedding(discovered);
        }
    }
    if (!need_discovery) {
        if (auto_qwenvl) {
            bool has_multimodal = !config->m2.model.empty() || !config->m3.model.empty();
            if (has_multimodal && !config->name.empty()) {
                std::string modelNameLower = toLower(config->name);
                config->qwenvl = (modelNameLower.find("qwen") != std::string::npos);
            } else {
                config->qwenvl = false;
            }
        }
        if (auto_embedding) {
            config->embedding = modelNameHasEmbedding(*config);
        }
    }

    // 解析 LLM 参数
    if (root.isMember("ctx_size")) config->ctx_size = root["ctx_size"].asInt();
    if (root.isMember("predict")) config->predict = root["predict"].asInt();
    if (root.isMember("temp")) config->temp = root["temp"].asFloat();
    if (root.isMember("top_k")) config->top_k = root["top_k"].asInt();
    if (root.isMember("top_p")) config->top_p = root["top_p"].asFloat();
    if (root.isMember("repeat_penalty")) config->repeat_penalty = root["repeat_penalty"].asFloat();
    if (root.isMember("presence_penalty")) config->presence_penalty = root["presence_penalty"].asFloat();
    if (root.isMember("frequency_penalty")) config->frequency_penalty = root["frequency_penalty"].asFloat();

    // 解析多模态标记（如果已手动指定则覆盖自动检测的值）
    if (root.isMember("img_start") && !isAuto(root["img_start"].asString())) {
        config->img_start = root["img_start"].asString();
    }
    if (root.isMember("img_end") && !isAuto(root["img_end"].asString())) {
        config->img_end = root["img_end"].asString();
    }
    if (root.isMember("img_content") && !isAuto(root["img_content"].asString())) {
        config->img_content = root["img_content"].asString();
    }
    if (root.isMember("audio_start") && !isAuto(root["audio_start"].asString())) {
        config->audio_start = root["audio_start"].asString();
    }
    if (root.isMember("audio_end") && !isAuto(root["audio_end"].asString())) {
        config->audio_end = root["audio_end"].asString();
    }
    if (root.isMember("audio_content") && !isAuto(root["audio_content"].asString())) {
        config->audio_content = root["audio_content"].asString();
    }
    // 已在上面处理 qwenvl/embedding 的 auto

    // 解析服务器配置
    if (root.isMember("host")) config->host = root["host"].asString();
    if (root.isMember("port")) config->port = root["port"].asInt();
    if (root.isMember("timeout")) config->timeout = root["timeout"].asInt();

    return true;
}

// ============================================================================
// 命令行解析
// ============================================================================

void PrintUsage(const char* prog) {
    std::cout << "使用方法: " << prog << " [选项]\n\n"
              << "模型注册工具，支持命令行参数或配置文件\n\n"
              << "配置方式选项:\n"
              << "  --config=FILE        从 JSON 配置文件读取参数\n"
              << "  --model_dir=DIR      模型目录（自动发现文件）\n\n"
              << "模型文件选项:\n"
              << "  --model=FILE         主模型文件 (.rknn)\n"
              << "  --weight=FILE        主模型权重文件\n"
              << "  --model2=FILE        视觉模型文件\n"
              << "  --weight2=FILE       视觉模型权重文件\n"
              << "  --model3=FILE        音频模型文件\n"
              << "  --weight3=FILE       音频模型权重文件\n"
              << "  --vocab=FILE         词汇表文件 (tokenizer.gguf)\n"
              << "  --embed=FILE         Embedding 文件\n"
              << "  --mel_filter=FILE    Mel filter 文件\n"
              << "  --name=NAME          模型名称\n\n"
              << "LLM 参数选项:\n"
              << "  --ctx_size=N         上下文大小 (默认: 1024)\n"
              << "  --predict=N          预测长度 (默认: 512)\n"
              << "  --temp=F             温度 (默认: 0.8)\n"
              << "  --top_k=N            Top-K (默认: 1)\n"
              << "  --top_p=F            Top-P (默认: 0.8)\n"
              << "  --repeat_penalty=F   重复惩罚 (默认: 1.1)\n"
              << "  --presence_penalty=F 存在惩罚 (默认: 1.0)\n"
              << "  --frequency_penalty=F 频率惩罚 (默认: 1.0)\n\n"
              << "服务器配置选项:\n"
              << "  --host=HOST          服务器地址 (默认: 127.0.0.1)\n"
              << "  --port=PORT          服务器端口 (默认: 8090)\n"
              << "  --timeout=SEC        超时时间 (默认: 30)\n\n"
              << "多模态选项:\n"
              << "  --img_start=STR      图片起始标记\n"
              << "  --img_end=STR        图片结束标记\n"
              << "  --img_content=STR    图片内容标记\n"
              << "  --audio_start=STR    音频起始标记\n"
              << "  --audio_end=STR      音频结束标记\n"
              << "  --audio_content=STR  音频内容标记\n"
              << "  --qwenvl             启用 Qwen VL 模式\n\n"
              << "其他选项:\n"
              << "  --query              查询已注册模型\n"
              << "  --verbose            详细输出\n"
              << "  --help               显示此帮助信息\n\n"
              << "配置文件 auto 支持:\n"
              << "  在 config.json 中，以下字段支持设置为 \"auto\":\n"
              << "  - model_dir: 使用配置文件所在目录作为模型目录\n"
              << "  - name: 从目录名自动推断模型名称\n"
              << "  - model/weight/model2/weight2/model3/weight3: 自动匹配对应模型文件\n"
              << "  - vocab/embed/mel_filter: 自动匹配对应资源文件\n"
              << "  - img_start/img_end/img_content: 根据模型类型自动设置\n"
              << "  - audio_start/audio_end/audio_content: 根据模型类型自动设置\n\n"
              << "示例:\n"
              << "  # 使用配置文件\n"
              << "  " << prog << " --config=/data/model_config.json\n\n"
              << "  # 使用配置文件（全自动模式，配置文件放在模型目录中）\n"
              << "  " << prog << " --config=/data/models/qwen/config.json\n\n"
              << "  # 使用模型目录（自动发现文件）\n"
              << "  " << prog << " --model_dir=/data/models/qwen/\n\n"
              << "  # 指定模型文件\n"
              << "  " << prog << " --model=/data/models/llm.rknn --vocab=/data/models/tokenizer.gguf --name=my_model\n\n"
              << "  # 查询已注册模型\n"
              << "  " << prog << " --query\n";
}

bool ParseCommandLine(int argc, char** argv, ToolOptions* options) {
    static struct option long_options[] = {
        {"config", required_argument, nullptr, 'c'},
        {"model_dir", required_argument, nullptr, 'd'},
        {"model", required_argument, nullptr, 'm'},
        {"weight", required_argument, nullptr, 'w'},
        {"model2", required_argument, nullptr, '2'},
        {"weight2", required_argument, nullptr, '3'},
        {"model3", required_argument, nullptr, '4'},
        {"weight3", required_argument, nullptr, '5'},
        {"vocab", required_argument, nullptr, 'V'},
        {"embed", required_argument, nullptr, 'e'},
        {"mel_filter", required_argument, nullptr, 'M'},
        {"name", required_argument, nullptr, 'n'},
        {"ctx_size", required_argument, nullptr, 'C'},
        {"predict", required_argument, nullptr, 'P'},
        {"temp", required_argument, nullptr, 't'},
        {"top_k", required_argument, nullptr, 'k'},
        {"top_p", required_argument, nullptr, 'p'},
        {"repeat_penalty", required_argument, nullptr, 'r'},
        {"presence_penalty", required_argument, nullptr, 'E'},
        {"frequency_penalty", required_argument, nullptr, 'f'},
        {"host", required_argument, nullptr, 'H'},
        {"port", required_argument, nullptr, 'O'},
        {"timeout", required_argument, nullptr, 'T'},
        {"img_start", required_argument, nullptr, 'I'},
        {"img_end", required_argument, nullptr, 'J'},
        {"img_content", required_argument, nullptr, 'K'},
        {"audio_start", required_argument, nullptr, 'A'},
        {"audio_end", required_argument, nullptr, 'B'},
        {"audio_content", required_argument, nullptr, 'D'},
        {"qwenvl", no_argument, nullptr, 'Q'},
        {"query", no_argument, nullptr, 'q'},
        {"verbose", no_argument, nullptr, 'v'},
        {"help", no_argument, nullptr, 'h'},
        {nullptr, 0, nullptr, 0}
    };

    int opt;
    int option_index = 0;
    while ((opt = getopt_long(argc, argv, "c:d:m:w:n:qvh", long_options, &option_index)) != -1) {
        switch (opt) {
            case 'c': options->config_file = optarg; break;
            case 'd':
                options->model_dir = optarg;
                if (!options->model_dir.empty() && options->model_dir.back() != '/') {
                    options->model_dir.push_back('/');
                }
                break;
            case 'm': options->config.m1.model = optarg; break;
            case 'w': options->config.m1.weight = optarg; break;
            case '2': options->config.m2.model = optarg; break;
            case '3': options->config.m2.weight = optarg; break;
            case '4': options->config.m3.model = optarg; break;
            case '5': options->config.m3.weight = optarg; break;
            case 'V': options->config.vocab = optarg; break;
            case 'e': options->config.embed = optarg; break;
            case 'M': options->config.mel_filter = optarg; break;
            case 'n': options->config.name = optarg; break;
            case 'C': options->config.ctx_size = std::stoi(optarg); break;
            case 'P': options->config.predict = std::stoi(optarg); break;
            case 't': options->config.temp = std::stof(optarg); break;
            case 'k': options->config.top_k = std::stoi(optarg); break;
            case 'p': options->config.top_p = std::stof(optarg); break;
            case 'r': options->config.repeat_penalty = std::stof(optarg); break;
            case 'E': options->config.presence_penalty = std::stof(optarg); break;
            case 'f': options->config.frequency_penalty = std::stof(optarg); break;
            case 'H': options->config.host = optarg; break;
            case 'O': options->config.port = std::stoi(optarg); break;
            case 'T': options->config.timeout = std::stoi(optarg); break;
            case 'I': options->config.img_start = optarg; break;
            case 'J': options->config.img_end = optarg; break;
            case 'K': options->config.img_content = optarg; break;
            case 'A': options->config.audio_start = optarg; break;
            case 'B': options->config.audio_end = optarg; break;
            case 'D': options->config.audio_content = optarg; break;
            case 'Q': options->config.qwenvl = true; break;
            case 'q': options->query_mode = true; break;
            case 'v': options->verbose = true; break;
            case 'h': options->help = true; break;
            default:
                return false;
        }
    }
    return true;
}

// ============================================================================
// 模型注册
// ============================================================================

void fillLLMConfig(LLMConfig* llmConfig,
                   const ToolModelConfig& config,
                   TransportMessage& request,
                   int& fd_index,
                   bool use_model_dir) {
    auto process_fd = [&](int fd) -> std::string {
        if (fd != INVALID_FD) {
            int dup_fd = dup(fd);
            if (dup_fd >= 0) {
                request.addFd(dup_fd);
            } else {
                std::cerr << "警告: dup 文件描述符失败: " << strerror(errno) << std::endl;
            }
            return "idx_" + std::to_string(fd_index++);
        }
        return std::string("");
    };

    // 打开文件描述符
    int fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3;
    int fd_vocab, fd_embed, fd_mel_filter;

    if (use_model_dir) {
        fd_model = openFdInDir(config.model_dir, config.m1.model);
        fd_weight = openFdInDir(config.model_dir, config.m1.weight);
        fd_model2 = openFdInDir(config.model_dir, config.m2.model);
        fd_weight2 = openFdInDir(config.model_dir, config.m2.weight);
        fd_model3 = openFdInDir(config.model_dir, config.m3.model);
        fd_weight3 = openFdInDir(config.model_dir, config.m3.weight);
        fd_vocab = openFdInDir(config.model_dir, config.vocab);
        fd_embed = openFdInDir(config.model_dir, config.embed);
        fd_mel_filter = openFdInDir(config.model_dir, config.mel_filter);
    } else {
        fd_model = openFdPath(config.m1.model);
        fd_weight = openFdPath(config.m1.weight);
        fd_model2 = openFdPath(config.m2.model);
        fd_weight2 = openFdPath(config.m2.weight);
        fd_model3 = openFdPath(config.m3.model);
        fd_weight3 = openFdPath(config.m3.weight);
        fd_vocab = openFdPath(config.vocab);
        fd_embed = openFdPath(config.embed);
        fd_mel_filter = openFdPath(config.mel_filter);
    }

    llmConfig->set_alias(config.name);
    llmConfig->set_model(process_fd(fd_model));
    llmConfig->set_weight(process_fd(fd_weight));
    llmConfig->set_model2(process_fd(fd_model2));
    llmConfig->set_weight2(process_fd(fd_weight2));
    llmConfig->set_model3(process_fd(fd_model3));
    llmConfig->set_weight3(process_fd(fd_weight3));
    llmConfig->set_vocab(process_fd(fd_vocab));
    llmConfig->set_embed(process_fd(fd_embed));
    llmConfig->set_mel_filter(process_fd(fd_mel_filter));

    llmConfig->set_ctx_size(config.ctx_size);
    llmConfig->set_predict(config.predict);
    llmConfig->set_temp(config.temp);
    llmConfig->set_top_k(config.top_k);
    llmConfig->set_top_p(config.top_p);
    llmConfig->set_repeat_penalty(config.repeat_penalty);
    llmConfig->set_presence_penalty(config.presence_penalty);
    llmConfig->set_frequency_penalty(config.frequency_penalty);

    llmConfig->set_img_start(config.img_start);
    llmConfig->set_img_end(config.img_end);
    llmConfig->set_img_content(config.img_content);
    llmConfig->set_audio_start(config.audio_start);
    llmConfig->set_audio_end(config.audio_end);
    llmConfig->set_audio_content(config.audio_content);

    llmConfig->set_qwenvl(config.qwenvl);
    llmConfig->set_chat_template_file(config.chat_template_file);
    llmConfig->set_img_width(config.img_width);
    llmConfig->set_img_height(config.img_height);
    llmConfig->set_embedding(config.embedding);

    // 关闭本地文件描述符
    for (int fd : {fd_model, fd_weight, fd_model2, fd_weight2, fd_model3, fd_weight3,
                   fd_vocab, fd_embed, fd_mel_filter}) {
        if (fd != INVALID_FD) close(fd);
    }
}

bool BuildRegisterRequest(const ToolModelConfig& config,
                          bool use_model_dir,
                          TransportMessage* out_request) {
    if (!out_request) return false;

    TransportMessage request;

    RegisterRequest req;
    rockchip::modelmanager::ModelConfig* modelConfig = req.mutable_model_config();
    modelConfig->set_host(config.host);
    modelConfig->set_port(config.port);
    modelConfig->set_timeout(config.timeout);

    LLMConfig& llmConfig = (*modelConfig->mutable_models())[config.name];

    int fd_index = 0;
    fillLLMConfig(&llmConfig, config, request, fd_index, use_model_dir);

    size_t size = req.ByteSizeLong();
    request.data.resize(size);
    bool serialized = req.SerializeToArray((void*)request.data.data(), size);
    request.command = COMMAND_REGISTER;

    if (!serialized) return false;
    *out_request = std::move(request);
    return true;
}

bool BuildQueryRequest(TransportMessage* out_request) {
    if (!out_request) return false;

    TransportMessage request;

    QueryRequest queryReq;
    queryReq.set_type(QueryRequest::QUERY_ALL);

    size_t size = queryReq.ByteSizeLong();
    request.data.resize(size);
    bool serialized = queryReq.SerializeToArray((void*)request.data.data(), size);
    request.command = COMMAND_QUERY;

    if (!serialized) return false;
    *out_request = std::move(request);
    return true;
}

bool ReceiveResponse(TransportClient& client,
                     int8_t expected_command,
                     TransportMessage* out_response,
                     bool verbose) {
    if (!out_response) return false;

    while (true) {
        TransportMessage msg;
        if (!client.receiveMessage(&msg)) {
            std::cerr << "错误: 接收响应失败，可能连接已断开" << std::endl;
            return false;
        }

        if (msg.command == expected_command) {
            *out_response = std::move(msg);
            return true;
        }

        if (msg.command == COMMAND_CLIENT_CONNECTED || msg.command == COMMAND_CLIENT_DISCONNECTED) {
            if (verbose) {
                std::cout << "收到客户端连接状态回调，已忽略" << std::endl;
            }
            continue;
        }

        if (msg.command == -1 && !msg.data.empty()) {
            std::string raw(msg.data.begin(), msg.data.end());
            std::cerr << "错误: 收到异常响应: " << raw << std::endl;
            return false;
        }

        if (verbose) {
            std::cout << "收到非预期命令 " << static_cast<int>(msg.command)
                      << "，已忽略" << std::endl;
        }
    }
}

// ============================================================================
// 主函数
// ============================================================================

int main(int argc, char** argv) {
    // Configure thread pool size
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    ToolOptions options;

    if (!ParseCommandLine(argc, argv, &options)) {
        PrintUsage(argv[0]);
        return 1;
    }

    if (options.help) {
        PrintUsage(argv[0]);
        return 0;
    }

    // 1. 从配置文件加载
    if (!options.config_file.empty()) {
        if (!LoadConfigFromJson(options.config_file, &options.config)) {
            std::cerr << "错误: 加载配置文件失败" << std::endl;
            return 1;
        }
        // 如果配置文件中有 model_dir，更新到 options
        if (!options.config.model_dir.empty()) {
            options.model_dir = options.config.model_dir;
        }
    }

    // 2. 从模型目录发现文件
    if (!options.model_dir.empty()) {
        options.config.model_dir = options.model_dir;
        if (!DiscoverArtifacts(options.model_dir, &options.config)) {
            std::cerr << "错误: 在目录中发现模型文件失败" << std::endl;
            return 1;
        }
    }

    // 验证配置
    if (!options.query_mode && options.config.m1.model.empty() && options.config.name.empty()) {
        std::cerr << "错误: 未指定模型文件或模型名称" << std::endl;
        std::cerr << "使用 --help 查看帮助信息" << std::endl;
        return 1;
    }

    // 如果没有名称，使用模型文件名
    if (options.config.name.empty() && !options.config.m1.model.empty()) {
        std::string modelFile = options.config.m1.model;
        size_t pos = modelFile.find_last_of('/');
        if (pos != std::string::npos) {
            modelFile = modelFile.substr(pos + 1);
        }
        if (endsWith(modelFile, ".rknn")) {
            modelFile = modelFile.substr(0, modelFile.length() - 5);
        }
        options.config.name = modelFile;
    }

    if (options.verbose) {
        std::cout << "=== 配置信息 ===" << std::endl;
        std::cout << "模型名称: " << options.config.name << std::endl;
        std::cout << "模型目录: " << options.config.model_dir << std::endl;
        std::cout << "主模型: " << options.config.m1.model << std::endl;
        std::cout << "权重: " << options.config.m1.weight << std::endl;
        if (!options.config.m2.model.empty()) {
            std::cout << "视觉模型: " << options.config.m2.model << std::endl;
        }
        if (!options.config.m3.model.empty()) {
            std::cout << "音频模型: " << options.config.m3.model << std::endl;
        }
        std::cout << "词汇表: " << options.config.vocab << std::endl;
        std::cout << "Embedding: " << options.config.embed << std::endl;
        std::cout << "上下文大小: " << options.config.ctx_size << std::endl;
        std::cout << "预测长度: " << options.config.predict << std::endl;
        std::cout << "服务器: " << options.config.host << ":" << options.config.port << std::endl;
        std::cout << "=================" << std::endl;
    }

    // 连接服务
    TransportClient client;
    if (!client.connect("rknn_model")) {
        std::cerr << "错误: 无法连接到传输服务 rknn_model" << std::endl;
        return 1;
    }

    std::cout << "已连接到 rknn_model 服务" << std::endl;

    int result = 0;

    if (options.query_mode) {
        // 查询模式
        TransportMessage queryRequest;
        if (!BuildQueryRequest(&queryRequest)) {
            std::cerr << "错误: 构建查询请求失败" << std::endl;
            result = 1;
        } else {
            client.sendMessage(queryRequest);
            TransportMessage response;
            if (!ReceiveResponse(client, COMMAND_QUERY, &response, options.verbose)) {
                result = 1;
            } else {
                QueryResponse queryResp;
                if (queryResp.ParseFromArray(response.data.data(), response.data.size())) {
                    std::cout << "\n=== 查询结果 ===" << std::endl;
                    std::cout << "返回码: " << queryResp.code() << std::endl;
                    if (!queryResp.message().empty()) {
                        std::cout << "消息: " << queryResp.message() << std::endl;
                    }

                    std::cout << "\n已注册模型 (" << queryResp.result().registered_models_size() << "):" << std::endl;
                    for (const auto& info : queryResp.result().registered_models()) {
                        std::cout << "  - " << info.name();
                        if (!info.alias().empty() && info.alias() != info.name()) {
                            std::cout << " (别名: " << info.alias() << ")";
                        }
                        if (info.memory() > 0) {
                            std::cout << " [内存: " << info.memory() << " MB]";
                        }
                        std::cout << std::endl;
                    }

                    std::cout << "\n运行中模型 (" << queryResp.result().running_models_size() << "):" << std::endl;
                    for (const auto& info : queryResp.result().running_models()) {
                        std::cout << "  - " << info.basic_info().name();
                        std::cout << " [设备: " << info.device() << "]";
                        std::cout << std::endl;
                    }
                    std::cout << "=================" << std::endl;
                } else {
                    std::cerr << "错误: 解析查询响应失败" << std::endl;
                    result = 1;
                }
            }
        }
    } else {
        // 注册模式
        bool use_model_dir = !options.config.model_dir.empty();

        TransportMessage registerRequest;
        if (!BuildRegisterRequest(options.config, use_model_dir, &registerRequest)) {
            std::cerr << "错误: 构建注册请求失败" << std::endl;
            result = 1;
        } else {
            std::cout << "正在注册模型: " << options.config.name << "..." << std::endl;

            client.sendMessage(registerRequest);
            TransportMessage response;
            if (!ReceiveResponse(client, COMMAND_REGISTER, &response, options.verbose)) {
                result = 1;
            } else {
                CommonResponse resp;
                if (resp.ParseFromArray(response.data.data(), response.data.size())) {
                    if (resp.code() == 0) {
                        std::cout << "✓ 模型注册成功!" << std::endl;
                        std::cout << "  名称: " << resp.basic_info().name() << std::endl;
                        std::cout << "  别名: " << resp.basic_info().alias() << std::endl;
                        if (resp.basic_info().memory() > 0) {
                            std::cout << "  内存: " << resp.basic_info().memory() << " MB" << std::endl;
                        }
                    } else {
                        std::cerr << "✗ 模型注册失败" << std::endl;
                        std::cerr << "  错误码: " << resp.code() << std::endl;
                        if (!resp.message().empty()) {
                            std::cerr << "  错误信息: " << resp.message() << std::endl;
                        }
                        result = 1;
                    }
                } else {
                    std::string raw(response.data.begin(), response.data.end());
                    if (!raw.empty()) {
                        Json::Value root;
                        Json::CharReaderBuilder builder;
                        std::string errors;
                        std::istringstream iss(raw);
                        if (Json::parseFromStream(builder, iss, &root, &errors)) {
                            std::cerr << "错误: 解析注册响应失败（收到 JSON 响应）" << std::endl;
                            if (root.isMember("code")) {
                                std::cerr << "  错误码: " << root["code"] << std::endl;
                            }
                            if (root.isMember("message")) {
                                std::cerr << "  错误信息: " << root["message"].asString() << std::endl;
                            }
                        } else {
                            std::cerr << "错误: 解析注册响应失败（原始响应: " << raw << "）" << std::endl;
                        }
                    } else {
                        std::cerr << "错误: 解析注册响应失败（响应为空）" << std::endl;
                    }
                    result = 1;
                }
            }
        }
    }

    return result;
}
