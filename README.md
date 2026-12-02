# OpenXInput (PadForge fork)

Fork of [Nemirtingas/OpenXInput](https://github.com/Nemirtingas/OpenXInput) used by [PadForge](https://github.com/hifihedgehog/PadForge) to filter out HIDMaestro virtual controllers from PadForge's own in-process XInput view, without affecting other processes.

## What changed from upstream

The HIDMaestro filter, in [`src/OpenXinput.cpp`](src/OpenXinput.cpp):

- `IsHidMaestroInterface(DevicePath)` answers whether an XUSB interface belongs to a HIDMaestro controller. It looks for `HIDMAESTRO` in the interface path. If the path does not name it, it reads `DEVPKEY_Device_HardwareIds` of five device nodes through cfgmgr32, the node that carries the interface and the four above it, and looks for `HIDMAESTRO` in each ID.
- Two call sites ask it. `EnumerateXInputDevices` skips a HIDMaestro interface before it opens the device, so the interface never takes a user index and the other interfaces fill the indexes from 0 up. `QuickDriverEnum::GetNext`, which the battery and audio quick paths use, skips it as well.
- Five nodes reach the one node HIDMaestro marks when it presents an Xbox One or Series pad on its USB/IP driver: the emulated host controller, four nodes above the HID node that carries the XUSB interface. PadForge mirrors the count in `HidMaestroAncestry.OpenXInputParents`. [`test/hidmaestro_walk.cpp`](test/hidmaestro_walk.cpp) holds the device trees and runs the walk and both enumerations against them.
- The answer is kept per interface path while the list of XUSB interfaces holds (hifihedgehog/SDL#67). Both enumerations read the whole list before they ask, and a list unlike the last one forgets every answer. A walk that a cfgmgr32 failure cut short keeps nothing, and neither does a no from a walk that passed a usbip-win2 host controller without HIDMaestro's hardware ID, which HIDMaestro can add after the persona's interface is listed. A battery read then costs one list read and a table lookup per interface it asks, where a HIDMaestro 2.4.2 Bluetooth pad, whose path does not name HIDMaestro, cost four cfgmgr32 calls and an allocation on each read.

The fork's other changes:

- The CMake default of `OPENXINPUT_XUSER_MAX_COUNT` is 16.
- `XInputPowerOffController` and `XInputGetBatteryInformation` send their request to a device that reports an XUSB version below 1.2, as a Bluetooth Xbox One or Series pad does.
- `OpenXInputGetDeviceIdentityV1`, ordinal 1002, returns the cached identity and interface path of the device in a slot.
- `OpenXInputGetStateExtendedV1`, ordinal 1003, returns the state with the six report bytes that follow `sThumbRY`.

## Why

HIDMaestro (PadForge's virtual-controller backend) spoofs real VID/PIDs by design, so VID/PID can't be used as a classifier. The PnP-ancestor walk for the literal string `HIDMaestro` is the structural signal that's independent of device identity spoofing.

PadForge ships this DLL embedded in its single-file exe; at startup it calls `SetDllDirectory` on the single-file extraction directory so SDL3's `LoadLibrary("xinput1_4.dll")` picks up this fork instead of `System32\xinput1_4.dll`. Only PadForge's process is affected; every other XInput consumer on the system keeps seeing the virtuals.

## Building

PadForge bundles this library for x64 and ARM64. Both builds use the Visual Studio generator and link the static C runtime, so the DLL depends on nothing beyond Windows itself.

```
cmake -S . -B build -A x64
cmake --build build --config Release --target Xinput1_4

cmake -S . -B build-arm64 -A ARM64
cmake --build build-arm64 --config Release --target Xinput1_4
```

Each build writes `bin/Release/Xinput1_4.dll` under its build directory. PadForge takes that file as `Resources/OpenXInput/<arch>/xinput1_4.dll`.

Ship only that file. The build also produces a `devobj.dll`, which is a link-time stub whose exports return a fill value. Placed beside an application, it replaces the system library for the whole process.

The ARM64 build cross-compiles on an x64 machine that has the MSVC ARM64 build tools. Its export table matches the x64 build, including the ordinal-only entries 100 to 104, 108, and 109 that SDL resolves. The build of 6af3c14 has run on Windows 11 ARM64, where it answered `XInputGetState` (hifihedgehog/SDL#51).

## Licensing

Upstream ships only a Microsoft trademark disclaimer, not an OSS license. This fork inherits that state and adds no new grant. Use at your own risk. See upstream's own disclaimer below.

---

# OpenXInput
A re-implementation of the XInput userspace library for Windows that allows for use of more than 4 XInput devices, while maintaining compatibility with standard XInput.

## Purpose
Standard XInput can only handle 4 devices, but the underlying XUSB driver can handle more. By using OpenXInput, you can bypass this limitation and set your own controller limit at compile-time.

## Usage
See the [wiki](../../wiki).

## Disclaimer
This code is based on Xinput binaries and PDBs and might not be suitable for your business as its standing in the reverse engineering area and is very different in many countries.
For a free to use Windows Xinput like library, you can take a look at my [gamepad library](https://github.com/Nemirtingas/gamepad/blob/d4dd203c6bce54521ac73e8d8fd7653ed2056850/src/gamepad.cpp#L354-L714) or switch to the new [Windows Gaming Input (WGI) APIs](https://learn.microsoft.com/en-us/uwp/api/windows.gaming.input):
