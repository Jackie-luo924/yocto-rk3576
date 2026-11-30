# 模型管理协议（Model Management Protocol）

**Version：v1.0**

---

## Contents

- 全局约定
- 公共数据结构
- 客户端请求
- 服务端回调
- 状态模型
- 设计说明

---

## 全局约定

### 通用响应结构（onResponse）

```json
{
    "code": 0,
    "message": "",
    "basicInfo": <ModelBasicInfo>
}
```

---

### 返回码约定

| code | 含义 |
|----|----|
| 0 | 成功 |
| 1001 | 参数非法 |
| 1002 | 模型未注册 |
| 1003 | 模型已存在 / 已启动 |
| 1004 | 模型未启动 |
| 2001 | 设备不可用 |
| 2002 | 内存不足 |
| 9000 | 内部错误 |

---

## 公共数据结构

### 模型基本信息 ModelBasicInfo

```json
{
    "name": "Qwen2.5-VL-3B",
    "alias": "Qwen2.5-VL-3B",
    "memory": 1000
}
```

### 模型基础结构 ModelInfo

```json
{
    "basicInfo": <ModelBasicInfo>,
    "deviceId": 0,
    "device": "rk1820",
    "timestampStarted": 1765728000000,
    "timestampLastUsed": 1765728000000
}
```

### 模型配置结构 ModelConfig
```json
{
    "host": "127.0.0.1",
    "port": 8090,
    "timeout": 30,
    "models": {
      "Qwen2.5-VL-3B": {
        "alias": "Qwen2.5-VL-3B",
        "model": "fd_0",
        "weight": "fd_1",
        "model2": "fd_2",
        "weight2": "fd_3",
        "model3": "fd_4",
        "weight3": "fd_5",
        "vocab": "fd_6",
        "embed": "fd_7",
        "mel-filter": "fd_8",
        "ctx-size": 1024,
        "predict": 512,
        "temp": 0.8,
        "top-k": 1,
        "top-p": 0.8,
        "repeat-penalty": 1.1,
        "presence-penalty": 1.0,
        "frequency-penalty": 1.0,
        "img-start": "<|vision_start|>",
        "img-end": "<|vision_end|>",
        "img-content": "<|image_pad|>",
        "audio-start": "",
        "audio-end": "",
        "audio-content": "",
        "qwenvl": true,
        "chat-template-file": ""
      }
    }
}
```

### Reason 结构 Reason

```json
{
    "type": "MANUAL",
    "desc": "manual start"
}
```

---

## 客户端请求

### COMMAND_REGISTER

#### Request

```json
{
    "modelConfig": <ModelConfig>
}
```

#### Response

```json
{
    "code": 1001,
    "message": "Invalid model config",
    "result": {}
}
```
---

### COMMAND_START

#### Request
```json
{
    "modelInfo": <ModelInfo>,
    "allow": true, // 是否允许启动模型
    "reason": <Reason> // 启动或不允许启动模型的原因
}
```

#### Response

```json
{
    "code": 2001,
    "message": "Invalid device id",
    "result": {}
}
```
---

### COMMAND_STOP

#### Request
```json
{
    "basicInfo": <ModelBasicInfo>,
    "reason": <Reason>
}
```

#### Response
```json
{
    "code": 2001,
    "message": "Invalid device id",
    "result": {}
}
```
---

### COMMAND_QUERY

#### Request

```json
{
    "type": "ALL" // ALL, REGISTERED, RUNNING
}
```

#### Response
```json
{
    "code": 0,
    "message": "Success",
    "result": {
      "registeredModels": [
        <ModelBasicInfo>,
        <ModelBasicInfo>,
        ...
      ],
      "runningModels": [
        <ModelInfo>,
        <ModelInfo>,
        ...
      ]
    }
}
```
---

## 服务端回调请求

### COMMAND_INIT

服务端在模型启动前，会发送 COMMAND_INIT 请求，客户端确认是否有启动模型的条件，通过 START 命令启动模型。

#### request

```json
{
    "modelInfo": <ModelInfo>,
    "reason": <Reason>,
    "timeout": 30000 // 等待客户端的 START 命令 30 秒，超时立即返回模型启动失败给三方客户端
}
```

#### response

客户端通过 COMMAND_START 发送启动模型的命令。

---

### COMMAND_LAST_USED

#### request
```json
{
    "modelInfo": <ModelInfo>
}
```

#### response

预计不需要后续动作。

---

## 状态模型

### 三方客户端请求流程

```text
三方客户端
  ↓ http
服务端发起 INIT 回调
  ↓ 客户端发起 START 命令
模型启动成功
  ↓
服务端发起 LAST_USED 回调
```