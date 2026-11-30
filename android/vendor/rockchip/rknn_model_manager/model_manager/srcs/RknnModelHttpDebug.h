#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#ifndef RKNN_MODEL_HTTP_DEBUG
#define RKNN_MODEL_HTTP_DEBUG 0
#endif

class RknnModelHttpDebug {
public:
    RknnModelHttpDebug();

    bool handleRequest(int clientFd, const std::string& requestHeader, const std::string& requestBody);
    bool shouldCapture() const;
    size_t getMaxCaptureBytes() const;
    size_t getMaxLogFiles() const;
    bool saveTransaction(const std::string& requestHeader,
                         const std::string& modelName,
                         const std::string& requestBody,
                         const std::string& responseHeader,
                         const std::string& responseBody,
                         int httpStatus,
                         bool responseTruncated);

private:
    struct DebugLogFile {
        std::string name;
        std::string path;
        uint64_t sizeBytes;
    };

    bool writeAll(int fd, const char* data, size_t size) const;
    std::string getRequestLine(const std::string& requestHeader) const;
    bool isMethodPath(const std::string& requestLine, const std::string& method,
                      const std::string& pathPrefix) const;
    std::string getHeaderValue(const std::string& requestHeader, const std::string& key) const;
    std::string buildHttpHeader(int status, const std::string& contentType, uint64_t contentLength,
                                const std::string& contentDisposition = "") const;
    bool sendJsonResponse(int clientFd, int status, const std::string& jsonBody) const;
    bool sendTextResponse(int clientFd, int status, const std::string& body) const;

#if RKNN_MODEL_HTTP_DEBUG
    std::string buildStatusJsonString(const std::string& message = "",
                                      int deletedCount = -1) const;
    bool validateAuthToken(const std::string& requestHeader) const;
    std::string getAuthToken() const;
    bool parseEnableRequest(const std::string& requestBody, bool* enabled) const;
    bool ensureDebugDirectory();
    std::string buildDebugLogFilePath(uint64_t transactionId, int64_t timestampMs);
    std::vector<DebugLogFile> listDebugLogFilesLocked() const;
    uint64_t calculateArchiveSizeLocked(const std::vector<DebugLogFile>& files) const;
    bool sendTarHeader(int clientFd, const std::string& fileName, uint64_t fileSize) const;
    bool streamDownloadArchive(int clientFd) const;
    bool pruneDebugLogsLocked(size_t incomingFiles);
    bool clearDebugLogs(int* deletedCount, std::string* errorMessage);
#endif

#if RKNN_MODEL_HTTP_DEBUG
    std::atomic<bool> mEnabled;
    mutable std::mutex mFileMutex;
    std::atomic<uint64_t> mSequence;
    std::atomic<uint64_t> mTransactionId;
    static constexpr const char* kDebugRootDir = "/data/vendor/mms";
    static constexpr const char* kDebugLogDir = "/data/vendor/mms/llm_http_debug";
    static constexpr const char* kDebugAuthTokenProp = "ro.vendor.rknn.modelmanager.debug_token";
    static constexpr const char* kDebugMaxFilesProp = "ro.vendor.rknn.modelmanager.debug_max_files";
    static constexpr size_t kMaxCaptureBytes = 8 * 1024 * 1024;
    static constexpr size_t kDefaultMaxLogFiles = 100;
#endif
};
