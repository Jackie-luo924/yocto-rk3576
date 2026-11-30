package rockchip.hardware.generic.transport;

import rockchip.hardware.generic.transport.GenericMessage;

@VintfStability
interface ITransportCallback {
    /**
     * Called by the service to deliver a message to the client.
     */
    oneway void onResponse(in GenericMessage reply);

    /**
     * Called by the service to confirm registration and provide a session ID.
     * A negative sessionId indicates a registration failure.
     */
    oneway void onRegistered(in long sessionId);

    oneway void flush();
}
