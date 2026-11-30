/*
 * Copyright 2026 Rockchip Electronics Co. LTD
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */
#ifndef RKNN3_MODEL_TEST_H
#define RKNN3_MODEL_TEST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ==================== LLM Test ====================

// 定义LLM测试配置结构体
typedef struct {
    const char *model_path;
    const char *weight_path;
    const char *tokenizer_path;
    const char *embedding_path;
    uint32_t core_mask;
    int32_t max_context_len;
    uint64_t n_input_tokens;
    int32_t max_new_tokens;
    uint32_t cnt_loop;
    float time_loop;
    uint32_t device_id;
} RKNN3LLMTestConfig;

// 定义LLM测试结果结构体
typedef struct {
    float ttft_ms;
    float tpot;
    float prefill_per_second;
    float tps;
    float total_time;
    int total_runs;
    float load_model_cost_ms;
    float model_memory_mb;
    char model_name[128];
    char device_id[128];
} RKNN3LLMTestResult;

// 初始化LLM测试
int rknn3_llm_test_init(const RKNN3LLMTestConfig *config);

// 运行LLM测试
int rknn3_llm_test_run();

// 获取LLM测试结果
int rknn3_llm_test_get_result(RKNN3LLMTestResult *result);

// 销毁LLM测试资源
int rknn3_llm_test_destroy();

// ==================== VLM Test ====================

// 定义VLM测试配置结构体
typedef struct {
    const char *vision_model_path;
    const char *vision_weight_path;
    const char *llm_model_path;
    const char *llm_weight_path;
    const char *tokenizer_path;
    const char *embedding_path;
    uint32_t vision_core_mask;
    uint32_t llm_core_mask;
    const char *image_path;
    const char *prompt_ini_path;
    uint32_t vision_loop;
    uint32_t llm_loop;
    float time_loop;
    uint32_t device_id;
} RKNN3VLMTestConfig;

// 定义VLM测试结果结构体
typedef struct {
    float vision_time;
    int gen_tokens;
    float ttft_ms;
    float tps;
    float total_time;
    int total_runs;
    float load_vision_model_ms;
    float load_llm_model_ms;
    float model_memory_mb;
    char model_name[128];
    char device_id[128];
} RKNN3VLMTestResult;

// 初始化VLM测试
int rknn3_vlm_test_init(const RKNN3VLMTestConfig *config);

// 运行VLM测试
int rknn3_vlm_test_run();

// 获取VLM测试结果
int rknn3_vlm_test_get_result(RKNN3VLMTestResult *result);

// 销毁VLM测试资源
int rknn3_vlm_test_destroy();

// ==================== CNN Test ====================

// 定义CNN测试配置结构体
typedef struct {
    const char *model_path;
    const char *weight_path;
    uint32_t core_mask;
    uint32_t cnt_loop;
    float time_loop;
    uint32_t device_id;
    const char *image_path;
    int yuv_input;  // 0=RGB888, 1=YUV420SP_NV12
} RKNN3CNNTestConfig;

// 定义CNN测试结果结构体
typedef struct {
    float total_time;
    float avg_cost;
    float avg_fps;
    float model_memory_mb;
    int infer_cnt;
    char model_name[128];
    char device_id[128];
    char input_format[128];
} RKNN3CNNTestResult;

// 初始化CNN测试
int rknn3_cnn_test_init(const RKNN3CNNTestConfig *config);

// 运行CNN测试
int rknn3_cnn_test_run();

// 获取CNN测试结果
int rknn3_cnn_test_get_result(RKNN3CNNTestResult *result);

// 销毁CNN测试资源
int rknn3_cnn_test_destroy();

#ifdef __cplusplus
}
#endif

#endif
