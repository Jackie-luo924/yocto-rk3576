package rockchip.aidl.rknnsmi;

import rockchip.aidl.rknnsmi.RknnSmiCmd;
import rockchip.aidl.rknnsmi.RknnSmiRequest;
import rockchip.aidl.rknnsmi.RknnSmiResponse;
import rockchip.aidl.rknnsmi.IRknnSmiCallback;

@VintfStability
interface IRknnSmi {
    const int STATUS_FAILED = 1;
    const int STATUS_SUCCESS = 2;
    
    oneway void runOnce(in rockchip.aidl.rknnsmi.RknnSmiRequest request, in rockchip.aidl.rknnsmi.IRknnSmiCallback callback);
    oneway void registerTask(in rockchip.aidl.rknnsmi.RknnSmiRequest request, in rockchip.aidl.rknnsmi.IRknnSmiCallback callback, in int intervalSeconds);
    oneway void unregisterTask(in int registrationId);
}



