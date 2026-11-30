/* Copyright (C) 2026 Rockchip Electronics Co., Ltd. */
#pragma once

#include <functional>

namespace android::system::suspend::V1_0 {

// The caller must serialize the full transaction, including host suspend and recovery.
bool suspendWithRk182x(const std::function<bool()>& suspendHost);

}  // namespace android::system::suspend::V1_0
