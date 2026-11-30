package rockchip.aidl.rknnsmi;

import rockchip.aidl.rknnsmi.RknnSmiResponse;

@VintfStability
interface IRknnSmiCallback {
    // 原有回调（保持向后兼容）
    void onCallback(in RknnSmiResponse response);
    
    // 异步请求完成回调
    void onAsyncComplete(in long requestId, in RknnSmiResponse response);
    
    // 异步请求错误回调
    void onAsyncError(in long requestId, in int errorCode, in String errorMessage);
    
    // 异步请求进度回调（可选）
    void onAsyncProgress(in long requestId, in int progress);
}



