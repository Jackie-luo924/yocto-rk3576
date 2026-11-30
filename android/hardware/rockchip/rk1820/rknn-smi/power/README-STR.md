# RK182x STR power management

Both host suspend paths use `rockchip.aidl.rknnsmi.IRknnSmi/default` V2.
The vendor SMI daemon alone links the existing prebuilt
`rknn-smi/default/lib/librknnsmi.a` and owns its initialization and device access.
No extra prebuilt archive or STR executable is needed.

## Integration

Enable `BOARD_RK182X_POWER_CONTROL := true` in the product's `BoardConfig.mk`.
Only this flag enables STR integration in native SystemSuspend and AAOS CarService.
An unset or false flag retains the original host-only suspend paths and omits
their SMI client library dependencies. `BOARD_RK1820_SUPPORT` still installs the
normal SMI service, but does not enable STR. `BOARD_RK182X_WAKEUP` does not enable STR.
The power flag installs the SMI daemon, VINTF declaration, compatibility matrix
and STR policy on products that do not enable full RK1820 support.
CarService-specific Binder rules live in
`packages/services/Car/car_product/sepolicy/rknnsmi` and are included only when
`TARGET_BOARD_PLATFORM_PRODUCT=car`, matching the Rockchip Car product policy.
Ordinary AOSP builds omit every `carservice_app` reference while retaining
SystemSuspend and `system_app` access. `BOARD_ROCKCHIP_VEHICLE` is not used to
select Car policy because both AOSP and AAOS can run on the same vehicle board.

* Native SystemSuspend calls `librk182x_suspend` under `mAutosuspendLock`.
  The wrapper is a C++ AIDL client, with no direct dependency on `librknnsmi`.
* AAOS `SystemPowerControlHelper.forceDeepSleep()` calls the Java
  `Rk182xPowerController`, linked against `rockchip.aidl.rknnsmi-V2-java`.
  It performs the original Java `mem` write between the AIDL power operations.
  There is no ProcessBuilder invocation or `/system/bin/rknn-str` dependency.

The sequence is:

1. Query `CMD_GET_DEVICE_LIST`; save every reported device/chip pair.
2. Issue `CMD_SUSPEND_DEVICE` with mode 0 and wait for successful callbacks.
3. Write `mem` to `/sys/power/state` only after preparation succeeds.
4. After host resume, or a failed host write, issue `CMD_WAKEUP_DEVICE`
   for the saved targets. Do not enumerate sleeping devices again.

AAOS selects its enabled or disabled Java implementation at build time from the
same Soong flag as native SystemSuspend. Merely declaring a SMI service does not
enable STR. With power control enabled, a missing, unavailable or pre-V2 service
fails preparation instead of bypassing the coprocessors. Each asynchronous command
has a five-second callback timeout;
Binder death and error callbacks also report failure. Preparation failure aborts
host suspend and attempts wakeup for every attempted target, including a target
whose suspend result was uncertain. Wakeup continues if another target fails.
The same Binder is retained so queued oneway suspend/wakeup requests stay ordered.
Interruption does not bypass recovery; the interrupt flag is restored afterward.
Hibernate remains unchanged.

## Validation

Build for the selected product with the complete topic, including the SMI V2
interface/library update. `CarServiceUpdatable` packages the Java AIDL bindings
inside `com.android.car.framework`; no separate Java library installation is needed.

`Rk182xPowerControllerTest` covers command order, dynamic device/chip IDs,
partial failure, host write failure, callback errors/timeouts, Binder exceptions,
invalid lists and interruption. `SystemPowerControlHelperTest` covers delegation
to the AIDL transaction and the non-RK182x host path.

On the board, use `dumpsys car_service suspend` and inspect
`Rk182xPowerController`, `RK182xPower` and SMI daemon logs. Verify both devices
run inference after resume, including repeated STR cycles and kernel suspend
failure. The updated AAOS AIDL path still requires this board validation.
