# RKNN Model Manager

RKNN Model Manager 是 Rockchip 平台上的模型管理与服务框架，旨在为 Android 系统提供统一的 LLM（大语言模型）加载、管理和推理服务接口。该框架通过 HAL 服务与后台守护进程的配合，实现了模型的动态注册、文件描述符（FD）传递以及兼容 Ollama API 的 HTTP 推理服务。

## 架构概览 (Architecture Overview)

系统主要由三个核心组件构成：

1.  **HAL Service (`rockchip.hardware.modelmanager.service`)**
    -   **角色**: 消息代理 (Broker)。
    -   **职责**: 运行在 Vendor HAL 层，作为系统应用与后台服务之间的通信桥梁。它负责接收 AIDL 请求，并将其转发给注册的 Worker（即 Daemon）。
    -   **通信**: 使用 `librkgenerictransport` 库进行 IPC 通信。

2.  **Model Manager Daemon (`modelmanagerd`)**
    -   **角色**: 核心服务 (Core Service / Worker)。
    -   **职责**:
        -   **模型管理**: 接收模型注册请求，管理模型文件的生命周期（持有 FD），支持多模型配置。
        -   **HTTP 服务**: 监听 `11434` 端口，提供兼容 Ollama 的 HTTP 接口。
        -   **推理调度**: 根据 HTTP 请求动态加载模型，启动 `rkllm3-server` 进行推理，并代理流量。

3.  **RKLLM3 Server (`librkllm3-server`)**
    -   **角色**: 推理引擎 (Inference Engine)。
    -   **职责**: 实际执行 NPU 加速的 LLM 推理任务。由 Daemon 动态加载并以线程方式运行。

### 为什么将 Daemon (`modelmanagerd`) 与 HAL 分离？

本架构特意将业务逻辑实体 (`modelmanagerd`) 从 Android HAL 接口层 (`.service`) 中剥离，主要基于以下考量：

1.  **权限限制与合规性 (Permissions & Compliance)**:
    **最核心原因**。Android 平台的安全策略（SELinux 策略）通常严厉限制 HAL 服务进程的网络访问权限（如 `socket` 操作）。HAL 设计初衷是作为硬件抽象层与内核驱动交互，而非充当网络服务器。
    为了提供兼容 Ollama 的 HTTP 服务（监听端口 11434），必须将网络服务逻辑剥离到具有相应网络权限的独立守护进程（Daemon）中，规避 HAL 的权限限制。

2.  **稳定性与故障隔离 (Stability & Isolation)**:
    LLM 推理服务 (`rkllm3-server`) 属于计算和内存密集型任务，且涉及复杂的底层 NPU 驱动调用，存在一定的运行时风险。将推理逻辑隔离在独立的 Daemon 进程中，即使推理引擎崩溃，也不会导致 HAL 服务本身挂起或重启，从而保护了系统层面的 Binder 通信通道稳定性。

3.  **多协议支持 (Multi-Protocol Support)**:
    通过引入 `modelmanagerd`，我们可以额外提供标准的 HTTP 接口 (Port 11434)。这使得模型服务不仅限于 Android App 调用，也允许命令行工具、脚本或其他非 Android 原生组件通过网络接口直接访问大模型能力。

4.  **架构解耦 (Decoupling)**:
    HAL 层保持轻量级，仅负责“控制平面”（命令转发、握手）；而 Daemon 负责“数据平面”（模型加载、推理、HTTP 流量处理）。这种设计使得底层推理引擎的升级维护不影响上层 Android 接口定义。

### 架构图示

```mermaid
graph TD
    Client[Android App / System] -- "AIDL (Transport)" --> HAL[HAL Service]
    HAL -- "Proxy Command" --> Daemon[modelmanagerd]
    
    subgraph "modelmanagerd Process"
        Mgr[RknnModelManager]
        Http[HTTP Server :11434]
        Engine[rkllm3-server Thread]
    end
    
    Client -- "HTTP POST /api/chat" --> Http
    Http -- "Manage" --> Mgr
    Http -- "Proxy Request" --> Engine
    Daemon -- "Register Worker" --> HAL
```

## 核心功能 (Core Features)

-   **动态模型注册 (Dynamic Model Registration)**: 
    -   客户端可以通过文件描述符（FD）直接注册模型，无需文件路径拷贝，安全且高效。
    -   支持复杂的模型结构（Model, Weights, Vocab 等分离文件）。
-   **按需加载 (On-Demand Loading)**:
    -   服务根据 HTTP 请求中的模型名称自动切换底层模型。
    -   支持卸载闲置模型以释放 NPU 和内存资源。
-   **标准接口 (Standard Interface)**:
    -   对外暴露标准 HTTP 接口（端口 11434），兼容常见 LLM 客户端（如 Ollama 协议）。

## 工作流程 (Workflow)

### 1. 服务启动 (Startup)
1.  系统 `init` 进程启动 HAL Service 和 `modelmanagerd`。
2.  `modelmanagerd` 启动 HTTP Server。
3.  `modelmanagerd` 连接 HAL Service 并发送 `COMMAND_REGISTER_WORKER`，建立双向通信通道。

### 2. 模型注册 (Model Registration)
1.  客户端打开模型文件，获取 FD。
2.  客户端连接 HAL Service，发送 `COMMAND_REGISTER_MODEL` 命令，附带 JSON 配置和 FD 列表。
3.  HAL Service 将请求转发给 `modelmanagerd`。
4.  `modelmanagerd` 复制 FD，记录模型元数据（不立即加载模型），返回成功响应。

### 3. 推理调用 (Inference)
1.  用户/应用向 `http://localhost:11434/api/chat` 发送请求，Body 中包含 `"model": "Qwen2.5"`。
2.  `modelmanagerd` 解析模型名称，检查当前是否已加载。
3.  如果未加载：
    -   停止当前运行的 `rkllm3-server`。
    -   使用注册时保存的 FD 生成配置文件。
    -   启动新的 `rkllm3-server` 线程。
4.  `modelmanagerd` 将 HTTP 请求透传给内部的 `rkllm3-server`。
5.  推理结果通过 HTTP 返回给用户。

## 通信协议 (Protocol)

### AIDL Transport 命令

| ID | 命令名称 | 描述 |
|----|----------|------|
| 3  | `COMMAND_REGISTER_MODEL` | 注册模型。Payload 为 JSON 配置，辅助数据为 FD 列表。 |

**注册模型 JSON 示例**:
```json
{
  "name": "Qwen2.5-0.5B",
  "files": {
    "model": 0,    // 对应 FD 列表中的索引 0
    "weight": 1    // 对应 FD 列表中的索引 1
  }
}
```

### HTTP 接口

-   **GET /v1/models**: 列出已注册的模型。
-   **POST /api/chat** (及其他): 转发至推理引擎，通常兼容 Ollama API。

## 编译与部署 (Build & Deployment)

本项目采用 **Android APEX (Android Pony EXpress)** 容器化部署方式，以支持组件的独立更新与维护。

-   **APEX 模块名称**: `com.rockchip.modelmanager`
-   **编译系统**: Android.bp (Soong)

### 依赖库 (Dependencies)
-   `librkgenerictransport`: 通用传输库
-   `librkllm3-server`: RKLLM 推理服务库
-   `libjsoncpp`: JSON 解析
-   `libbinder_ndk`: Android Binder

### 产物与路径 (Artifacts)

所有服务二进制文件均打包在 APEX 中，运行时挂载于 `/apex/com.rockchip.modelmanager/`：

-   **HAL Service**: `/apex/com.rockchip.modelmanager/bin/hw/rockchip.hardware.modelmanager.service`
-   **Daemon**: `/apex/com.rockchip.modelmanager/bin/modelmanagerd`

> **注意**: 对应的 `.rc` 启动脚本会在编译时自动生成，并将二进制路径修改为 APEX 挂载路径。

### 安装与调试 (Installation & Debug)

1.  **编译 APEX**:
    ```bash
    m com.rockchip.modelmanager
    ```

2.  **安装/更新**:
    生成的 APEX 包通常位于 `$OUT/vendor/apex/`。调试时可直接推送覆盖：
    ```bash
    adb root && adb remount
    adb push $OUT/vendor/apex/com.rockchip.modelmanager.apex /vendor/apex/
    adb reboot
    ```

