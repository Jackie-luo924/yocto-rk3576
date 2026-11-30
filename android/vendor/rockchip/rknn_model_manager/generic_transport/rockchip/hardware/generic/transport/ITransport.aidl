// ITransport.aidl
package rockchip.hardware.generic.transport;

import rockchip.hardware.generic.transport.ITransportCallback;
import rockchip.hardware.generic.transport.GenericMessage;
import android.os.ParcelFileDescriptor;

/**
 * Main interface for the TransportService.
 */
@VintfStability
interface ITransport {
    /**
     * Client asynchronously registers with the service.
     * The service will call ITransportCallback.onRegistered() with a session ID.
     */
    oneway void registerCallback(in ITransportCallback callback);

    /**
     * Client unregisters from the service using its session ID.
     */
    oneway void unregisterCallback(in long sessionId);

    /**
     * Send a message from a client to the server.
     * The GenericMessage must contain the client's session ID.
     */
    oneway void request(in GenericMessage message);
}
