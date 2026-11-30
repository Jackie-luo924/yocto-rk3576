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
#pragma once

#include <aidl/rockchip/aidl/rknnmodeltest/BnRknnModelTest.h>
#include <aidl/rockchip/aidl/rknnmodeltest/IRknnModelTestCallback.h>
#include <android/binder_auto_utils.h>
#include <thread>
#include <mutex>
#include <atomic>

namespace aidl {
namespace rockchip {
namespace aidl {
namespace rknnmodeltest {
namespace impl {

class RknnModelTest : public BnRknnModelTest {
public:
    RknnModelTest();
    virtual ~RknnModelTest();

    ::ndk::ScopedAStatus runLlmTest(const LlmConfig& config,
                                    const ::ndk::ScopedFileDescriptor& modelFd,
                                    const ::ndk::ScopedFileDescriptor& weightFd,
                                    const ::ndk::ScopedFileDescriptor& tokenizerFd,
                                    const ::ndk::ScopedFileDescriptor& embeddingFd,
                                    const std::shared_ptr<IRknnModelTestCallback>& callback) override;
    ::ndk::ScopedAStatus runVlmTest(const VlmConfig& config,
                                    const ::ndk::ScopedFileDescriptor& visionModelFd,
                                    const ::ndk::ScopedFileDescriptor& visionWeightFd,
                                    const ::ndk::ScopedFileDescriptor& llmModelFd,
                                    const ::ndk::ScopedFileDescriptor& llmWeightFd,
                                    const ::ndk::ScopedFileDescriptor& tokenizerFd,
                                    const ::ndk::ScopedFileDescriptor& embeddingFd,
                                    const ::ndk::ScopedFileDescriptor& imageFd,
                                    const ::ndk::ScopedFileDescriptor& promptIniFd,
                                    const std::shared_ptr<IRknnModelTestCallback>& callback) override;
    ::ndk::ScopedAStatus runCnnTest(const CnnConfig& config,
                                    const ::ndk::ScopedFileDescriptor& modelFd,
                                    const ::ndk::ScopedFileDescriptor& weightFd,
                                    const ::ndk::ScopedFileDescriptor& imageFd,
                                    const std::shared_ptr<IRknnModelTestCallback>& callback) override;

private:
    void llmWorkerThread(LlmConfig config,
                         ::ndk::ScopedFileDescriptor modelFd,
                         ::ndk::ScopedFileDescriptor weightFd,
                         ::ndk::ScopedFileDescriptor tokenizerFd,
                         ::ndk::ScopedFileDescriptor embeddingFd,
                         std::shared_ptr<IRknnModelTestCallback> callback);
    void vlmWorkerThread(VlmConfig config,
                         ::ndk::ScopedFileDescriptor visionModelFd,
                         ::ndk::ScopedFileDescriptor visionWeightFd,
                         ::ndk::ScopedFileDescriptor llmModelFd,
                         ::ndk::ScopedFileDescriptor llmWeightFd,
                         ::ndk::ScopedFileDescriptor tokenizerFd,
                         ::ndk::ScopedFileDescriptor embeddingFd,
                         ::ndk::ScopedFileDescriptor imageFd,
                         ::ndk::ScopedFileDescriptor promptIniFd,
                         std::shared_ptr<IRknnModelTestCallback> callback);
    void cnnWorkerThread(CnnConfig config,
                         ::ndk::ScopedFileDescriptor modelFd,
                         ::ndk::ScopedFileDescriptor weightFd,
                         ::ndk::ScopedFileDescriptor imageFd,
                         std::shared_ptr<IRknnModelTestCallback> callback);

    std::mutex mMutex;
    std::atomic<bool> mBusy;
};

} // namespace impl
} // namespace rknnmodeltest
} // namespace aidl
} // namespace rockchip
} // namespace aidl
