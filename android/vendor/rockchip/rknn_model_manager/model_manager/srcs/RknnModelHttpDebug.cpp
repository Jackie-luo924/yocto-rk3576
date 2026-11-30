#include "RknnModelHttpDebug.h"

#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <json/json.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

RknnModelHttpDebug::RknnModelHttpDebug()
#if RKNN_MODEL_HTTP_DEBUG
    : mEnabled(false), mSequence(0), mTransactionId(1)
#endif
{
}

bool RknnModelHttpDebug::writeAll(int fd, const char* data, size_t size) const {
    while (size > 0) {
        const ssize_t written = TEMP_FAILURE_RETRY(write(fd, data, size));
        if (written <= 0) {
            return false;
        }
        data += written;
        size -= static_cast<size_t>(written);
    }
    return true;
}

std::string RknnModelHttpDebug::getRequestLine(const std::string& requestHeader) const {
    const size_t lineEnd = requestHeader.find("\r\n");
    if (lineEnd == std::string::npos) {
        return requestHeader;
    }
    return requestHeader.substr(0, lineEnd);
}

bool RknnModelHttpDebug::isMethodPath(const std::string& requestLine, const std::string& method,
                                      const std::string& pathPrefix) const {
    const std::string prefix = method + " " + pathPrefix;
    return requestLine.compare(0, prefix.size(), prefix) == 0;
}

std::string RknnModelHttpDebug::getHeaderValue(const std::string& requestHeader,
                                               const std::string& key) const {
    std::istringstream stream(requestHeader);
    std::string line;
    const std::string prefix = key + ":";
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() < prefix.size()) {
            continue;
        }
        bool matched = true;
        for (size_t i = 0; i < prefix.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(line[i])) !=
                std::tolower(static_cast<unsigned char>(prefix[i]))) {
                matched = false;
                break;
            }
        }
        if (!matched) {
            continue;
        }
        size_t valuePos = prefix.size();
        while (valuePos < line.size() && line[valuePos] == ' ') {
            ++valuePos;
        }
        return line.substr(valuePos);
    }
    return "";
}

std::string RknnModelHttpDebug::buildHttpHeader(int status, const std::string& contentType,
                                                uint64_t contentLength,
                                                const std::string& contentDisposition) const {
    const char* reason = "OK";
    switch (status) {
        case 400: reason = "Bad Request"; break;
        case 403: reason = "Forbidden"; break;
        case 404: reason = "Not Found"; break;
        case 500: reason = "Internal Server Error"; break;
        default: break;
    }

    std::stringstream ss;
    ss << "HTTP/1.1 " << status << " " << reason << "\r\n"
       << "Content-Type: " << contentType << "\r\n";
    if (!contentDisposition.empty()) {
        ss << "Content-Disposition: " << contentDisposition << "\r\n";
    }
    ss << "Content-Length: " << contentLength << "\r\n"
       << "\r\n";
    return ss.str();
}

bool RknnModelHttpDebug::sendJsonResponse(int clientFd, int status, const std::string& jsonBody) const {
    const std::string header = buildHttpHeader(status, "application/json", jsonBody.size());
    return writeAll(clientFd, header.data(), header.size()) &&
           writeAll(clientFd, jsonBody.data(), jsonBody.size());
}

bool RknnModelHttpDebug::sendTextResponse(int clientFd, int status, const std::string& body) const {
    const std::string header = buildHttpHeader(status, "text/plain", body.size());
    return writeAll(clientFd, header.data(), header.size()) &&
           writeAll(clientFd, body.data(), body.size());
}

bool RknnModelHttpDebug::handleRequest(int clientFd, const std::string& requestHeader,
                                       const std::string& requestBody) {
    const std::string requestLine = getRequestLine(requestHeader);

#if !RKNN_MODEL_HTTP_DEBUG
    (void)requestBody;
    if (isMethodPath(requestLine, "GET", "/rk/debug") ||
        isMethodPath(requestLine, "POST", "/rk/debug") ||
        isMethodPath(requestLine, "PUT", "/rk/debug")) {
        return sendTextResponse(clientFd, 404, "Debug feature is disabled at build time");
    }
    return false;
#else
    if (isMethodPath(requestLine, "GET", "/rk/debug") ||
        isMethodPath(requestLine, "POST", "/rk/debug") ||
        isMethodPath(requestLine, "PUT", "/rk/debug")) {
        if (!validateAuthToken(requestHeader)) {
            return sendTextResponse(clientFd, 403, "Forbidden");
        }
    }

    if (isMethodPath(requestLine, "GET", "/rk/debug/status")) {
        return sendJsonResponse(clientFd, 200, buildStatusJsonString());
    }

    if (isMethodPath(requestLine, "POST", "/rk/debug/enable")) {
        bool enabled = false;
        if (!parseEnableRequest(requestBody, &enabled)) {
            return sendTextResponse(clientFd, 400, "Invalid debug enable request");
        }
        mEnabled.store(enabled);
        return sendJsonResponse(clientFd, 200,
                                buildStatusJsonString(enabled ? "debug enabled" : "debug disabled"));
    }

    if (isMethodPath(requestLine, "GET", "/rk/debug/download")) {
        return streamDownloadArchive(clientFd);
    }

    if (isMethodPath(requestLine, "POST", "/rk/debug/clear")) {
        int deletedCount = 0;
        std::string errorMessage;
        if (!clearDebugLogs(&deletedCount, &errorMessage)) {
            return sendTextResponse(clientFd, 500, errorMessage);
        }
        return sendJsonResponse(clientFd, 200,
                                buildStatusJsonString("debug logs cleared", deletedCount));
    }

    return false;
#endif
}

bool RknnModelHttpDebug::shouldCapture() const {
#if RKNN_MODEL_HTTP_DEBUG
    return mEnabled.load();
#else
    return false;
#endif
}

size_t RknnModelHttpDebug::getMaxCaptureBytes() const {
#if RKNN_MODEL_HTTP_DEBUG
    return kMaxCaptureBytes;
#else
    return 0;
#endif
}

size_t RknnModelHttpDebug::getMaxLogFiles() const {
#if RKNN_MODEL_HTTP_DEBUG
    const std::string value = android::base::GetProperty(
            kDebugMaxFilesProp, std::to_string(kDefaultMaxLogFiles));
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value.c_str(), &end, 10);
    if (end == value.c_str() || *end != '\0' || parsed == 0) {
        return kDefaultMaxLogFiles;
    }
    return static_cast<size_t>(parsed);
#else
    return 0;
#endif
}

bool RknnModelHttpDebug::saveTransaction(const std::string& requestHeader,
                                         const std::string& modelName,
                                         const std::string& requestBody,
                                         const std::string& responseHeader,
                                         const std::string& responseBody,
                                         int httpStatus,
                                         bool responseTruncated) {
#if !RKNN_MODEL_HTTP_DEBUG
    (void)requestHeader;
    (void)modelName;
    (void)requestBody;
    (void)responseHeader;
    (void)responseBody;
    (void)httpStatus;
    (void)responseTruncated;
    return false;
#else
    if (!mEnabled.load()) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mFileMutex);
    if (!ensureDebugDirectory()) {
        return false;
    }

    const int64_t timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const uint64_t transactionId = mTransactionId.fetch_add(1);
    const std::string filePath = buildDebugLogFilePath(transactionId, timestampMs);

    Json::Value root(Json::objectValue);
    root["transactionId"] = Json::UInt64(transactionId);
    root["timestampMs"] = Json::Int64(timestampMs);
    root["requestLine"] = getRequestLine(requestHeader);
    root["model"] = modelName;
    root["httpStatus"] = httpStatus;
    root["request"]["header"] = requestHeader;
    root["request"]["body"] = requestBody;
    root["response"]["header"] = responseHeader;
    root["response"]["body"] = responseBody;
    root["response"]["truncated"] = responseTruncated;

    Json::StreamWriterBuilder builder;
    builder["indentation"] = "  ";
    const std::string jsonPayload = Json::writeString(builder, root);

    if (!pruneDebugLogsLocked(1)) {
        LOG(ERROR) << "Failed to prune debug logs before saving";
        return false;
    }

    std::ofstream out(filePath, std::ios::out | std::ios::trunc);
    if (!out.is_open()) {
        LOG(ERROR) << "Failed to open debug file " << filePath;
        return false;
    }
    out << jsonPayload;
    out.close();
    return out.good();
#endif
}

#if RKNN_MODEL_HTTP_DEBUG
std::string RknnModelHttpDebug::buildStatusJsonString(const std::string& message,
                                                      int deletedCount) const {
    Json::Value response(Json::objectValue);
    response["buildEnabled"] = true;
    response["enabled"] = mEnabled.load();
    response["tokenProperty"] = kDebugAuthTokenProp;
    response["rootDir"] = kDebugRootDir;
    response["logDir"] = kDebugLogDir;
    response["maxCaptureBytes"] = Json::UInt64(kMaxCaptureBytes);
    response["maxLogFilesProperty"] = kDebugMaxFilesProp;
    response["maxLogFiles"] = Json::UInt64(getMaxLogFiles());
    if (!message.empty()) {
        response["message"] = message;
    }
    if (deletedCount >= 0) {
        response["deletedCount"] = deletedCount;
    }

    Json::StreamWriterBuilder builder;
    builder["indentation"] = "  ";
    return Json::writeString(builder, response);
}

bool RknnModelHttpDebug::validateAuthToken(const std::string& requestHeader) const {
    const std::string token = getHeaderValue(requestHeader, "X-RK-Debug-Token");
    const std::string expected = getAuthToken();
    return !expected.empty() && token == expected;
}

std::string RknnModelHttpDebug::getAuthToken() const {
    return android::base::GetProperty(kDebugAuthTokenProp, "");
}

bool RknnModelHttpDebug::parseEnableRequest(const std::string& requestBody, bool* enabled) const {
    if (!enabled) {
        return false;
    }

    Json::Value root;
    Json::CharReaderBuilder readerBuilder;
    readerBuilder["collectComments"] = false;
    std::string errors;
    std::istringstream stream(requestBody);
    if (!Json::parseFromStream(readerBuilder, stream, &root, &errors)) {
        LOG(ERROR) << "Failed to parse debug enable request: " << errors;
        return false;
    }
    if (!root.isMember("enabled") || !root["enabled"].isBool()) {
        return false;
    }
    *enabled = root["enabled"].asBool();
    return true;
}

bool RknnModelHttpDebug::ensureDebugDirectory() {
    struct stat st {};
    if (stat(kDebugLogDir, &st) == 0) {
        return S_ISDIR(st.st_mode);
    }

    if (mkdir(kDebugRootDir, 0770) != 0 && errno != EEXIST) {
        LOG(ERROR) << "Failed to create debug root dir " << kDebugRootDir
                   << ", errno=" << errno;
        return false;
    }
    if (mkdir(kDebugLogDir, 0770) != 0 && errno != EEXIST) {
        LOG(ERROR) << "Failed to create debug log dir " << kDebugLogDir
                   << ", errno=" << errno;
        return false;
    }
    return true;
}

std::string RknnModelHttpDebug::buildDebugLogFilePath(uint64_t transactionId, int64_t timestampMs) {
    const time_t seconds = static_cast<time_t>(timestampMs / 1000);
    const int millis = static_cast<int>(timestampMs % 1000);
    struct tm tmValue {};
    localtime_r(&seconds, &tmValue);

    std::ostringstream name;
    name << kDebugLogDir << "/llm_http_"
         << std::put_time(&tmValue, "%Y%m%d_%H%M%S")
         << "_" << std::setw(3) << std::setfill('0') << millis
         << "_" << std::setw(8) << std::setfill('0') << transactionId
         << "_" << std::setw(6) << std::setfill('0') << mSequence.fetch_add(1)
         << ".json";
    return name.str();
}

std::vector<RknnModelHttpDebug::DebugLogFile> RknnModelHttpDebug::listDebugLogFilesLocked() const {
    std::vector<DebugLogFile> files;
    DIR* dir = opendir(kDebugLogDir);
    if (!dir) {
        return files;
    }

    for (dirent* entry = readdir(dir); entry != nullptr; entry = readdir(dir)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        const std::string name = entry->d_name;
        const std::string path = std::string(kDebugLogDir) + "/" + name;
        struct stat st {};
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }
        files.push_back({name, path, static_cast<uint64_t>(st.st_size)});
    }
    closedir(dir);

    std::sort(files.begin(), files.end(),
              [](const DebugLogFile& lhs, const DebugLogFile& rhs) { return lhs.name < rhs.name; });
    return files;
}

uint64_t RknnModelHttpDebug::calculateArchiveSizeLocked(const std::vector<DebugLogFile>& files) const {
    uint64_t total = 1024;
    for (const DebugLogFile& file : files) {
        total += 512;
        total += ((file.sizeBytes + 511) / 512) * 512;
    }
    return total;
}

bool RknnModelHttpDebug::sendTarHeader(int clientFd, const std::string& fileName,
                                       uint64_t fileSize) const {
    if (fileName.empty() || fileName.size() > 100) {
        return false;
    }

    std::array<char, 512> header {};
    std::snprintf(header.data(), 100, "%s", fileName.c_str());
    std::snprintf(header.data() + 100, 8, "%07o", 0640);
    std::snprintf(header.data() + 108, 8, "%07o", 0);
    std::snprintf(header.data() + 116, 8, "%07o", 1000);
    std::snprintf(header.data() + 124, 12, "%011o", static_cast<unsigned int>(fileSize));
    std::snprintf(header.data() + 136, 12, "%011o", static_cast<unsigned int>(std::time(nullptr)));
    std::memset(header.data() + 148, ' ', 8);
    header[156] = '0';
    std::memcpy(header.data() + 257, "ustar", 5);
    std::memcpy(header.data() + 263, "00", 2);

    unsigned int checksum = 0;
    for (unsigned char c : header) {
        checksum += c;
    }
    std::snprintf(header.data() + 148, 8, "%06o", checksum);
    header[154] = '\0';
    header[155] = ' ';

    return writeAll(clientFd, header.data(), header.size());
}

bool RknnModelHttpDebug::streamDownloadArchive(int clientFd) const {
    std::lock_guard<std::mutex> lock(mFileMutex);
    const std::vector<DebugLogFile> files = listDebugLogFilesLocked();
    const uint64_t archiveSize = calculateArchiveSizeLocked(files);
    const std::string header = buildHttpHeader(
            200, "application/x-tar", archiveSize,
            "attachment; filename=\"llm_http_debug.tar\"");
    if (!writeAll(clientFd, header.data(), header.size())) {
        return false;
    }

    std::array<char, 64 * 1024> buffer {};
    std::array<char, 512> zeros {};
    for (const DebugLogFile& file : files) {
        if (!sendTarHeader(clientFd, file.name, file.sizeBytes)) {
            return false;
        }

        std::ifstream in(file.path, std::ios::in | std::ios::binary);
        if (!in.is_open()) {
            return false;
        }

        uint64_t remaining = file.sizeBytes;
        while (remaining > 0) {
            const size_t chunk = std::min<uint64_t>(buffer.size(), remaining);
            in.read(buffer.data(), static_cast<std::streamsize>(chunk));
            const size_t readBytes = static_cast<size_t>(in.gcount());
            if (readBytes == 0) {
                return false;
            }
            if (!writeAll(clientFd, buffer.data(), readBytes)) {
                return false;
            }
            remaining -= readBytes;
        }

        const size_t padding = static_cast<size_t>((512 - (file.sizeBytes % 512)) % 512);
        if (padding > 0 && !writeAll(clientFd, zeros.data(), padding)) {
            return false;
        }
    }

    return writeAll(clientFd, zeros.data(), zeros.size()) &&
           writeAll(clientFd, zeros.data(), zeros.size());
}

bool RknnModelHttpDebug::pruneDebugLogsLocked(size_t incomingFiles) {
    std::vector<DebugLogFile> files = listDebugLogFilesLocked();
    const size_t maxFiles = getMaxLogFiles();
    if (maxFiles == 0) {
        return false;
    }

    size_t index = 0;
    while (files.size() + incomingFiles > maxFiles + index && index < files.size()) {
        if (unlink(files[index].path.c_str()) != 0) {
            LOG(ERROR) << "Failed to prune debug log file " << files[index].path
                       << ", errno=" << errno;
            return false;
        }
        ++index;
    }

    return files.size() + incomingFiles <= maxFiles + index;
}

bool RknnModelHttpDebug::clearDebugLogs(int* deletedCount, std::string* errorMessage) {
    if (!deletedCount || !errorMessage) {
        return false;
    }

    *deletedCount = 0;
    errorMessage->clear();

    std::lock_guard<std::mutex> lock(mFileMutex);
    if (!ensureDebugDirectory()) {
        *errorMessage = "Failed to prepare debug directory";
        return false;
    }

    const std::vector<DebugLogFile> files = listDebugLogFilesLocked();
    for (const DebugLogFile& file : files) {
        if (unlink(file.path.c_str()) != 0) {
            *errorMessage = "Failed to remove debug log file";
            LOG(ERROR) << "Failed to remove debug log file " << file.path
                       << ", errno=" << errno;
            return false;
        }
        ++(*deletedCount);
    }

    return true;
}
#endif
