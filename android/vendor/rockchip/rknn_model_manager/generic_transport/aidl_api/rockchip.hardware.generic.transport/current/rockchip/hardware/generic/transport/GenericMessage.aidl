///////////////////////////////////////////////////////////////////////////////
// THIS FILE IS IMMUTABLE. DO NOT EDIT IN ANY CASE.                          //
///////////////////////////////////////////////////////////////////////////////

// This file is a snapshot of an AIDL file. Do not edit it manually. There are
// two cases:
// 1). this is a frozen version file - do not edit this in any case.
// 2). this is a 'current' file. If you make a backwards compatible change to
//     the interface (from the latest frozen version), the build system will
//     prompt you to update this file with `m <name>-update-api`.
//
// You must not make a backward incompatible change to any AIDL file built
// with the aidl_interface module type with versions property set. The module
// type is used to build AIDL files in a way that they can be used across
// independently updatable components of the system. If a device is shipped
// with such a backward incompatible change, it has a high risk of breaking
// later when a module using the interface is updated, e.g., Mainline modules.

package rockchip.hardware.generic.transport;
@VintfStability
parcelable GenericMessage {
  long sessionId;
  rockchip.hardware.generic.transport.GenericMessage.COMMAND_TYPE command = rockchip.hardware.generic.transport.GenericMessage.COMMAND_TYPE.COMMAND_UNKNOWN;
  rockchip.hardware.generic.transport.GenericMessage.MESSAGE_TYPE direction = rockchip.hardware.generic.transport.GenericMessage.MESSAGE_TYPE.IN;
  byte[] data;
  ParcelFileDescriptor[] pfds;
  @Backing(type="int")
  enum MESSAGE_TYPE {
    IN = 0,
    OUT = 1,
  }
  @Backing(type="int")
  enum COMMAND_TYPE {
    COMMAND_UNKNOWN = (-1) /* -1 */,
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
    COMMAND_RESERVED_10,
  }
}
