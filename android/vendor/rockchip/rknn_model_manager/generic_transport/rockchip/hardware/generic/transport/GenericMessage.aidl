package rockchip.hardware.generic.transport;

import android.os.ParcelFileDescriptor;

@VintfStability
parcelable GenericMessage {
    long sessionId;
    COMMAND_TYPE command = COMMAND_TYPE.COMMAND_UNKNOWN;
    MESSAGE_TYPE direction = MESSAGE_TYPE.IN;
    byte[] data;
    ParcelFileDescriptor[] pfds;

    @Backing(type="int")
    enum MESSAGE_TYPE {
        IN = 0,  // For request
        OUT = 1, // For callback response
    }

    @Backing(type="int")
    enum COMMAND_TYPE {
        COMMAND_UNKNOWN = -1,
        COMMAND_INIT = 0,
        COMMAND_START,
        COMMAND_STOP,
        COMMAND_QUERY,
        COMMAND_REGISTER,
        COMMAND_LOW_MEM,
        COMMAND_LAST_USED,
        COMMAND_DUMP,
        COMMAND_RESERVED_1,
        COMMAND_RESERVED_2,
        COMMAND_RESERVED_3,
        COMMAND_RESERVED_4,
        COMMAND_RESERVED_5,
        COMMAND_RESERVED_6,
        COMMAND_RESERVED_7,
        COMMAND_RESERVED_8,
        COMMAND_RESERVED_9,
        COMMAND_RESERVED_10
    }
}
