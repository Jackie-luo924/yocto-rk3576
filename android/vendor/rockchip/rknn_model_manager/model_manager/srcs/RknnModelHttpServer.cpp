#include "RknnModelHttpServer.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <android-base/logging.h>
#include <json/json.h>

#include <iostream>
#include <sstream>
#include <cstring>
#include <algorithm>
#include <cerrno>
#include <chrono>

#define BUFFER_SIZE 4096

// Global/Static callback wrapper
void rkllm_status_callback(void* userdata, ServerStatus status) {
    RknnModelHttpServer* server = static_cast<RknnModelHttpServer*>(userdata);
    if (server) {
        std::lock_guard<std::mutex> lock(server->mServerStateMutex);
        server->mServerStatus = status;
        server->mServerStateCv.notify_all();
        if (status == SERVER_MODEL_INITED) {
            server->mModelManager->updateModelStatus(server->mModelManager->getCurrentModelName(),
                                                     RknnEvent::NOTIFY_LOAD_SUCCESS);
        } else if (status == SERVER_EXITED) {
            LOG(INFO) << "RKLLM Server exited callback";
        } else if (status == SERVER_ERROR) {
            server->mModelManager->updateModelStatus(server->mModelManager->getCurrentModelName(),
                                                     RknnEvent::NOTIFY_LOAD_FAILED);
        }
        LOG(INFO) << "RKLLM Server Status Changed: " << status;
    }
}

RknnModelHttpServer::RknnModelHttpServer(std::shared_ptr<RknnModelManager> modelManager) 
    : mServerSocket(-1),
      mPort(11434),
      mRunning(false),
      mModelManager(modelManager),
      mServerStatus(SERVER_EXITED),
      mDebugHandler(std::make_unique<RknnModelHttpDebug>())
{
}

RknnModelHttpServer::~RknnModelHttpServer() {
    stop();
}

void RknnModelHttpServer::start(int port) {
    mPort = port;
    mRunning = true;
    mServerThread = std::thread(&RknnModelHttpServer::serverLoop, this);
}

void RknnModelHttpServer::stop() {
    mRunning = false;
    if (mServerSocket != -1) {
        close(mServerSocket);
        mServerSocket = -1;
    }
    if (mServerThread.joinable()) {
        mServerThread.join();
    }
    
    // Stop RKLLM Server
    {
        std::lock_guard<std::mutex> lock(mModelMutex);
        if (!mModelManager->getCurrentModelName().empty()) {
            for (const auto& model : mModelManager->getRegisteredModelNames()) {
                stopModel(model);
            }
        }
    }
}

bool RknnModelHttpServer::startModel(const std::string& modelName) {
    if (modelName.empty()) {
        LOG(ERROR) << "startModel failed: empty model name";
        return false;
    }
    LOG(INFO) << "startModel called for: " << modelName;
    return ensureModelLoaded(modelName, false);
}

bool RknnModelHttpServer::stopModel(const std::string& modelName) {
    if (mModelManager->isModelLoaded(modelName)) {
        LOG(INFO) << "Stopping rkllm3-server for model: " << modelName;
        stop_server(); // Trigger stop for rkllm3-server
        if (mRkllmThread.joinable()) {
            LOG(INFO) << "Joining rkllm3-server thread";
            mRkllmThread.join();
        }
        mModelManager->updateModelStatus(modelName, RknnEvent::NOTIFY_UNLOAD_COMPLETE);
        mModelManager->unloadModel();
        LOG(INFO) << "Model " << modelName << " unloaded";
        return true;
    }
    LOG(WARNING) << "Model " << modelName << " is not currently loaded";
    return false;
}

void RknnModelHttpServer::serverLoop() {
    LOG(INFO) << "RknnModelHttpServer server loop starting on port " << mPort;

    mServerSocket = socket(AF_INET, SOCK_STREAM, 0);
    if (mServerSocket < 0) {
        LOG(ERROR) << "Failed to create socket";
        return;
    }

    int opt = 1;
    setsockopt(mServerSocket, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in address;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(mPort);

    if (bind(mServerSocket, (struct sockaddr*)&address, sizeof(address)) < 0) {
        LOG(ERROR) << "Bind failed on port " << mPort;
        close(mServerSocket);
        return;
    }

    if (listen(mServerSocket, 10) < 0) {
        LOG(ERROR) << "Listen failed";
        close(mServerSocket);
        return;
    }

    LOG(INFO) << "Listening on port " << mPort;

    while (mRunning) {
        struct sockaddr_in clientAddr;
        socklen_t clientAddrLen = sizeof(clientAddr);
        int clientFd = accept(mServerSocket, (struct sockaddr*)&clientAddr, &clientAddrLen);

        if (clientFd < 0) {
            if (mRunning) {
                LOG(ERROR) << "Accept failed";
            }
            continue;
        }

        // Handle client in a separate thread or detach
        std::thread(&RknnModelHttpServer::handleClient, this, clientFd).detach();
    }
}

// Helper to find case-insensitive substring
static size_t findCaseInsensitive(const std::string& str, const std::string& sub) {
    auto it = std::search(
        str.begin(), str.end(),
        sub.begin(), sub.end(),
        [](char a, char b) { return std::toupper(a) == std::toupper(b); }
    );
    if (it == str.end()) return std::string::npos;
    return it - str.begin();
}

void RknnModelHttpServer::handleClient(int client_fd) {
    // 1. Read Request
    std::vector<char> buffer(BUFFER_SIZE);
    std::string requestHeader;
    std::string requestBody;
    ssize_t bytesRead;

    // Set socket read timeout (30 seconds for large requests)
    struct timeval tv;
    tv.tv_sec = 30;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // Simple state machine to read headers then body
    bool headersFinished = false;
    size_t contentLength = 0;
    std::string rawData;
    size_t headerEndPos = std::string::npos;
    while ((bytesRead = read(client_fd, buffer.data(), buffer.size())) > 0) {
        rawData.append(buffer.data(), bytesRead);

        if (!headersFinished) {
            size_t headerEnd = rawData.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                headersFinished = true;
                headerEndPos = headerEnd;
                requestHeader = rawData.substr(0, headerEnd);

                // Parse Content-Length
                std::string clKey = "Content-Length: ";
                size_t clPos = findCaseInsensitive(requestHeader, clKey);
                if (clPos != std::string::npos) {
                    size_t valStart = clPos + clKey.length();
                    size_t valEnd = requestHeader.find("\r\n", valStart);
                    std::string lenStr;
                    if (valEnd != std::string::npos) {
                        lenStr = requestHeader.substr(valStart, valEnd - valStart);
                    } else {
                        // Content-Length is the last header line (no trailing \r\n in requestHeader)
                        lenStr = requestHeader.substr(valStart);
                    }
                    contentLength = strtoul(lenStr.c_str(), nullptr, 10);
                } else {
                    LOG(WARNING) << "No Content-Length header found";
                }
            }
        }

        if (headersFinished) {
            size_t bodyReceived = rawData.length() - (headerEndPos + 4);
            if (bodyReceived >= contentLength) {
                requestBody = rawData.substr(headerEndPos + 4, contentLength);
                break;
            }
        }
    }

    // Check for read errors
    if (bytesRead < 0) {
        LOG(ERROR) << "Socket read error, errno: " << errno;
    }

    if (rawData.empty()) {
        LOG(WARNING) << "Empty request, closing connection";
        close(client_fd);
        return;
    }

    // DEBUG: print requestHeader
    // LOG(INFO) << "Received Request Header: " << requestHeader;

    if (requestHeader.find("GET /v1/models") != std::string::npos ||
        requestHeader.find("OPTIONS /v1/models") != std::string::npos) {
        std::string response = mModelManager->listModels();
        std::stringstream ss;
        ss << "HTTP/1.1 200 OK\r\n"
           << "Content-Type: application/json\r\n"
           << "Content-Length: " << response.length() << "\r\n"
           << "\r\n"
           << response;
        std::string respStr = ss.str();
        write(client_fd, respStr.c_str(), respStr.length());
        close(client_fd);
        return;
    }

    if (requestHeader.find("GET /rk/dump") != std::string::npos) {
        std::string response = mModelManager->dumpToString();
        // 添加客户端信息
        if (mClientInfoCallback) {
            response += "\n" + mClientInfoCallback();
        }
        std::stringstream ss;
        ss << "HTTP/1.1 200 OK\r\n"
           << "Content-Type: text/plain\r\n"
           << "Content-Length: " << response.length() << "\r\n"
           << "\r\n"
           << response;
        std::string respStr = ss.str();
        write(client_fd, respStr.c_str(), respStr.length());
        close(client_fd);
        return;
    }

    if (handleDebugRequest(client_fd, requestHeader, requestBody)) {
        close(client_fd);
        return;
    }

    // 2. Parse Model Name
    std::string modelName = parseModelName(requestBody);
    if (!modelName.empty()) {
        LOG(INFO) << "Requested model: " << modelName;

        if (!ensureModelLoaded(modelName, true)) {
            sendErrorResponse(client_fd, 500, "Failed to load model " + modelName);
            close(client_fd);
            return;
        }
    } else {
        // LOG(INFO) << "No model specified in request, passing through.";
    }

    // 3. Proxy to rkllm3-server
    proxyRequest(client_fd, rawData, requestHeader, requestBody, modelName);
    // report last requested model
    if (!modelName.empty()) {
        mModelManager->updateModelStatus(modelName, RknnEvent::NOTIFY_LAST_REQUESTED);
    }
    close(client_fd);
}

std::string RknnModelHttpServer::parseModelName(const std::string& requestBody) {
    if (requestBody.empty()) {
        return "";
    }

    Json::Value root;
    Json::CharReaderBuilder readerBuilder;
    // Allow larger content and relaxed parsing
    readerBuilder["collectComments"] = false;
    readerBuilder["allowComments"] = true;
    readerBuilder["strictRoot"] = false;

    std::string errors;
    std::istringstream stream(requestBody);

    if (!Json::parseFromStream(readerBuilder, stream, &root, &errors)) {
        // Log the error for debugging, but don't fail if body is not JSON
        LOG(WARNING) << "JSON parse failed (body size: " << requestBody.size() << "): " << errors;
        // Truncate body for logging to avoid log overflow
        std::string truncatedBody = requestBody.substr(0, std::min(requestBody.size(), (size_t)512));
        LOG(WARNING) << "Request body (truncated): " << truncatedBody;
        return "";
    }

    if (root.isMember("model") && root["model"].isString()) {
        std::string modelName = root["model"].asString();
        return modelName;
    }

    LOG(ERROR) << "No 'model' field found in request body (size: " << requestBody.size() << ")";
    return "";
}

bool RknnModelHttpServer::handleDebugRequest(int client_fd, const std::string& requestHeader,
                                             const std::string& requestBody) {
    return mDebugHandler->handleRequest(client_fd, requestHeader, requestBody);
}

void RknnModelHttpServer::rkllmServerThread(std::string config) {
    StatusCallback cb;
    cb.status_callback = rkllm_status_callback;
    cb.status_userdata = this;

    // Reset status
    {
        std::lock_guard<std::mutex> lock(mServerStateMutex);
        mServerStatus = SERVER_EXITED; // Start with exited state
    }

    LOG(INFO) << "Calling start_server...";
    int ret = start_server(config.c_str(), &cb);
    LOG(INFO) << "start_server returned with: " << ret;
    
    {
        std::lock_guard<std::mutex> lock(mServerStateMutex);
        mServerStatus = SERVER_EXITED; // If start_server returns, server is gone
        mServerStateCv.notify_all();
    }
}

bool RknnModelHttpServer::ensureModelLoaded(const std::string& modelName, bool needCheckAllow) {
    std::lock_guard<std::mutex> lock(mModelMutex);
    bool currentModelEmpty = mModelManager->getCurrentModelName().empty();
    
    if (mModelManager->isModelLoaded(modelName)) {
        return true;
    }

    LOG(INFO) << "Switching model from " << (currentModelEmpty ? "NONE" : mModelManager->getCurrentModelName()) << " to " << modelName;

    // 0. Check if model is allowed to be loaded
    if (needCheckAllow && !mModelManager->allowModelLoad(modelName)) {
        LOG(ERROR) << "Model " << modelName << " is not allowed to be loaded";
        return false;
    }

    // 1. Stop existing server and unload previous model
    if (!currentModelEmpty && !stopModel(mModelManager->getCurrentModelName())) {
        LOG(ERROR) << "Failed to stop model " << mModelManager->getCurrentModelName();
        return false;
    }

    // 2. Prepare new model files and config
    std::string configStr;
    if (!mModelManager->prepareModel(modelName, mTargetPort, configStr)) {
        LOG(ERROR) << "Failed to prepare model " << modelName;
        return false;
    }

    LOG(INFO) << "Starting rkllm3-server thread with config: " << configStr;

    // 3. Start Server Thread
    mRkllmThread = std::thread(&RknnModelHttpServer::rkllmServerThread, this, configStr);

    // 4. Wait for initialization
    std::unique_lock<std::mutex> stateLock(mServerStateMutex);
    bool ready = mServerStateCv.wait_for(stateLock, std::chrono::seconds(SERVER_START_TIMEOUT_SECONDS), [this] {
        // We only care about initialized and error states
        return mServerStatus == SERVER_MODEL_INITED || mServerStatus == SERVER_ERROR;
    });

    if (!ready || mServerStatus != SERVER_MODEL_INITED) {
        LOG(ERROR) << "Server failed to initialize. Status: " << mServerStatus << ", Timeout: " << !ready;
        // If failed, unload model resources
        mModelManager->unloadModel();
        return false;
    }

    return true;
}

void RknnModelHttpServer::proxyRequest(int client_fd, const std::string& requestData,
                                       const std::string& requestHeader,
                                       const std::string& requestBody,
                                       const std::string& modelName) {
    int targetSock = socket(AF_INET, SOCK_STREAM, 0);
    if (targetSock < 0) {
        sendErrorResponse(client_fd, 502, "Bad Gateway: Cannot create socket");
        return;
    }

    struct sockaddr_in targetAddr;
    targetAddr.sin_family = AF_INET;
    targetAddr.sin_addr.s_addr = inet_addr("127.0.0.1");
    targetAddr.sin_port = htons(mTargetPort);

    if (connect(targetSock, (struct sockaddr*)&targetAddr, sizeof(targetAddr)) < 0) {
        LOG(ERROR) << "Failed to connect to rkllm3-server at port " << mTargetPort;
        sendErrorResponse(client_fd, 502, "Bad Gateway: Backend unavailable");
        close(targetSock);
        return;
    }

    // Send request
    if (send(targetSock, requestData.c_str(), requestData.length(), 0) < 0) {
        LOG(ERROR) << "Failed to send data to backend";
        close(targetSock);
        return;
    }

    // Set read timeout for backend socket (120 seconds for LLM inference)
    struct timeval tv;
    tv.tv_sec = 120;
    tv.tv_usec = 0;
    setsockopt(targetSock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // Relay response with HTTP parsing
    std::vector<char> buffer(BUFFER_SIZE);
    ssize_t bytesRead;
    size_t totalBytes = 0;

    // State for HTTP response parsing
    std::string parseData;
    std::string captureData;
    bool headersFinished = false;
    size_t contentLength = 0;
    bool hasContentLength = false;
    bool isChunked = false;
    size_t headerEndPos = 0;
    size_t captureHeaderEndPos = 0;
    int httpStatus = 0;
    std::string responseHeader;
    std::string responseBody;
    bool responseTruncated = false;
    const bool needCapture = mDebugHandler->shouldCapture();
    const size_t maxCaptureBytes = mDebugHandler->getMaxCaptureBytes();

    while ((bytesRead = read(targetSock, buffer.data(), buffer.size())) > 0) {
        // Forward data to client immediately
        write(client_fd, buffer.data(), bytesRead);
        totalBytes += bytesRead;

        if (!headersFinished || isChunked) {
            parseData.append(buffer.data(), bytesRead);
        }

        if (needCapture && maxCaptureBytes > 0) {
            const size_t appendBytes = std::min(static_cast<size_t>(bytesRead),
                                                maxCaptureBytes > captureData.size()
                                                    ? maxCaptureBytes - captureData.size()
                                                    : static_cast<size_t>(0));
            if (appendBytes > 0) {
                captureData.append(buffer.data(), appendBytes);
            }
            if (appendBytes < static_cast<size_t>(bytesRead)) {
                responseTruncated = true;
            }
        }

        // Parse response headers
        if (!headersFinished) {
            size_t headerEnd = parseData.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                headersFinished = true;
                headerEndPos = headerEnd + 4;
                captureHeaderEndPos = headerEndPos;
                responseHeader = parseData.substr(0, headerEnd);
                std::string headers = responseHeader;

                // Log full response headers for debugging
                LOG(INFO) << "Response headers:\n" << headers;

                std::istringstream statusStream(headers.substr(0, headers.find("\r\n")));
                std::string httpVersion;
                statusStream >> httpVersion >> httpStatus;

                // Check for Transfer-Encoding: chunked (takes priority over Content-Length per HTTP spec)
                if (findCaseInsensitive(headers, "Transfer-Encoding: chunked") != std::string::npos) {
                    isChunked = true;
                    LOG(INFO) << "Response is chunked";
                }

                // Check for Content-Length (ignored if chunked)
                if (!isChunked) {
                    size_t clPos = findCaseInsensitive(headers, "Content-Length: ");
                    if (clPos != std::string::npos) {
                        hasContentLength = true;
                        size_t valStart = clPos + 16;
                        size_t valEnd = headers.find("\r\n", valStart);
                        std::string lenStr;
                        if (valEnd != std::string::npos) {
                            lenStr = headers.substr(valStart, valEnd - valStart);
                        } else {
                            // Content-Length is the last header (no trailing \r\n)
                            lenStr = headers.substr(valStart);
                        }
                        contentLength = strtoul(lenStr.c_str(), nullptr, 10);
                        LOG(INFO) << "Response Content-Length: " << contentLength;
                    }
                }
            }
        }

        // Check if response is complete
        if (headersFinished) {
            if (hasContentLength && contentLength > 0) {
                // Content-Length mode: check if we received all body bytes
                size_t bodyReceived = totalBytes - headerEndPos;
                if (bodyReceived >= contentLength) {
                    LOG(INFO) << "Response complete (Content-Length), body: " << bodyReceived;
                    break;
                }
            } else if (isChunked) {
                // Chunked mode: look for final chunk terminator
                // The proper chunked end sequence is: \r\n0\r\n\r\n (7 bytes)
                // Only check the LAST bytes to avoid false matches in content
                if (parseData.size() >= 7) {
                    std::string tail7 = parseData.substr(parseData.size() - 7);
                    if (tail7 == "\r\n0\r\n\r\n") {
                        LOG(INFO) << "Response complete (chunked terminator at end)";
                        break;
                    }
                }
                // Limit parseData size for chunked to avoid memory issues
                // Keep enough to detect terminator across read boundaries
                if (parseData.size() > BUFFER_SIZE * 2) {
                    parseData = parseData.substr(parseData.size() - 64);
                }
            } else {
                // No Content-Length and not chunked - likely Connection: close
                // Continue reading until connection closes
            }
        }
    }

    close(targetSock);

    if (needCapture && headersFinished) {
        if (captureData.size() >= captureHeaderEndPos) {
            responseBody = captureData.substr(captureHeaderEndPos);
        }
        if (!mDebugHandler->saveTransaction(requestHeader, modelName, requestBody,
                                            responseHeader, responseBody, httpStatus,
                                            responseTruncated)) {
            LOG(WARNING) << "Failed to persist debug transaction";
        }
    }
}

void RknnModelHttpServer::sendErrorResponse(int client_fd, int status, const std::string& message) {
    std::stringstream ss;
    ss << "HTTP/1.1 " << status << " Error\r\n"
       << "Content-Type: text/plain\r\n"
       << "Content-Length: " << message.length() << "\r\n"
       << "\r\n"
       << message;
    std::string response = ss.str();
    write(client_fd, response.c_str(), response.length());
}

void RknnModelHttpServer::setClientInfoCallback(std::function<std::string()> callback) {
    mClientInfoCallback = std::move(callback);
}
