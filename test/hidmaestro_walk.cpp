// Runs IsHidMaestroInterface, and the two enumerations that ask it, against
// scripted device trees (hifihedgehog/SDL#51). Nothing of Windows' device
// layer is reached. The four cfgmgr32 calls of the walk, the list of XUSB
// interfaces, the device handles and the driver's replies are this file's.
//
// The persona's tree is the one read on Windows 11 ARM64 with HIDMaestro
// 2.3.0 presenting an Xbox Series pad on its USB/IP driver. Windows serves
// the pad with dc1-controller under the xboxgip filter, HidUsb and
// xinputhid, and the XUSB interface is on the HID node, four nodes below the
// emulated host controller, the one node HIDMaestro marks.
//
// Windows' device records on an x64 PC hold the same tree for every Xbox One
// and Series profile HIDMaestro had presented there on USB/IP (product IDs
// 02D1, 02DD, 02E3, 02EA, 02FD, 0B00, 0B05, 0B0A, 0B12, 0B13 and 0B22), and
// the Xbox 360 tree below. The hardware IDs of each node are the ones those
// records give. A Bluetooth pad's tree follows a record of the same PC, with
// a made-up address. The records hold no wired Xbox One or Series pad, so
// the wired pad here is a model: the persona's three nodes under an ordinary
// USB port, whose nodes carry made-up IDs in Windows' naming. The nodes of
// HIDMaestro's own driver follow its PresentationPlan.cs.
//
// 1. The walk reads the interface's node and the four above it, five nodes,
//    and no more. PadForge mirrors that count.
// 2. With the persona as the only XUSB interface, every slot is empty.
// 3. Beside HIDMaestro's interfaces, real pads take the slots from 0 up, and
//    no HIDMaestro interface is opened.
// 4. The battery quick path, which asks interfaces in list order and takes
//    the first answer, skips HIDMaestro's too.
//
// The answers are kept per interface path (hifihedgehog/SDL#67). The
// Bluetooth pad of HIDMaestro 2.4.2 follows its source: an SWD node of its
// driver under the segment a real Bluetooth LE pad's HID child carries, with
// the address 000000000000, and the HID child that carries the XUSB
// interface and HID\HIDMaestro (PresentationPlan.cs, BluetoothSegment,
// DeviceManager.cs and data-driven-devices.md at v2.4.2). No record of one
// exists on the PCs whose records the other trees come from.
//
// 5. A second ask of a path reads no tree, for a yes and for a no, and the
//    2.4.2 pad's first ask is four cfgmgr32 calls.
// 6. Battery reads after the first read no tree while the list holds.
// 7. A list that gains or loses an interface forgets every answer, and a
//    path that comes back with another tree gets that tree's answer.
// 8. A walk that a cfgmgr32 failure cut short keeps nothing, and neither
//    does a list whose detail fails.
// 9. A no read through a usbip-win2 host controller without HIDMaestro's
//    hardware ID is asked again, so the ID's late arrival answers yes.
// 10. Past 64 paths every answer stays right, and an answer read while the
//     answers were forgotten is not kept.

#include "../src/OpenXinputInternal.h"
#include <usbspec.h>
#include <cfgmgr32.h>
#include <wctype.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// The calls OpenXinput.cpp makes on the device tree and on device handles
static CONFIGRET WINAPI Fake_CM_Get_Device_Interface_PropertyW(LPCWSTR path, const DEVPROPKEY* key,
    DEVPROPTYPE* type, PBYTE buffer, PULONG size, ULONG flags);
static CONFIGRET WINAPI Fake_CM_Locate_DevNodeW(PDEVINST node, DEVINSTID_W instance, ULONG flags);
static CONFIGRET WINAPI Fake_CM_Get_DevNode_PropertyW(DEVINST node, const DEVPROPKEY* key,
    DEVPROPTYPE* type, PBYTE buffer, PULONG size, ULONG flags);
static CONFIGRET WINAPI Fake_CM_Get_Parent(PDEVINST parent, DEVINST node, ULONG flags);
static HANDLE WINAPI Fake_CreateFileW(LPCWSTR path, DWORD access, DWORD share,
    LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE templateFile);
static BOOL WINAPI Fake_CloseHandle(HANDLE handle);
static BOOL WINAPI Fake_DuplicateHandle(HANDLE sourceProcess, HANDLE source, HANDLE targetProcess,
    LPHANDLE target, DWORD access, BOOL inherit, DWORD options);

#define CM_Get_Device_Interface_PropertyW Fake_CM_Get_Device_Interface_PropertyW
#define CM_Locate_DevNodeW Fake_CM_Locate_DevNodeW
#define CM_Get_DevNode_PropertyW Fake_CM_Get_DevNode_PropertyW
#define CM_Get_Parent Fake_CM_Get_Parent
#define CreateFileW Fake_CreateFileW
#define CloseHandle Fake_CloseHandle
#define DuplicateHandle Fake_DuplicateHandle

// Compile the real walk and the real enumerations in this translation unit
#include "../src/OpenXinput.cpp"

#undef CM_Get_Device_Interface_PropertyW
#undef CM_Locate_DevNodeW
#undef CM_Get_DevNode_PropertyW
#undef CM_Get_Parent
#undef CreateFileW
#undef CloseHandle
#undef DuplicateHandle

namespace walk_test {

static unsigned checks = 0, failures = 0, cases = 0;

#define CHECK(expression) do { ++checks; if (!(expression)) { ++failures; \
    std::printf("FAIL line=%d expression=%s\n", __LINE__, #expression); } } while (false)

// One device node: its instance ID, its parent and its hardware IDs
struct Node {
    std::wstring instance;
    int parent;                         // an index into nodes, -1 above the root
    std::vector<std::wstring> hardware; // none: the node has no such property
    unsigned reads;                     // times its hardware IDs were handed out
};

// One XUSB device interface: its path, its node and what its driver answers
struct Interface {
    std::wstring path;
    int node;
    WORD vendor, product;
    BYTE batteryLevel;
    unsigned opens, ioctls, batteryAsks, ledWrites;
};

struct FakeHandle {
    int iface;
    bool open;
};

static std::vector<Node> nodes;
static std::vector<Interface> interfaces;
static std::vector<int> listed; // the interfaces Windows lists, in its order
static std::vector<FakeHandle> handles;
static unsigned interfaceLookups, locates, propertyCalls, parentCalls;
static unsigned unknownOpens, badIo, otherIo, doubleCloses, unexpectedListCalls;
static unsigned listPasses;               // the lists the device object calls gave
static std::vector<int> failingIdReads;   // nodes whose hardware IDs cannot be read
static std::vector<int> failingIdData;    // nodes whose IDs' size reads and whose IDs do not
static std::vector<int> failingParents;   // nodes whose parent cannot be read
static int failingDetail;                 // the list member whose detail cannot be read, or -1

static void Reset()
{
    nodes.clear();
    interfaces.clear();
    listed.clear();
    handles.clear();
    interfaceLookups = locates = propertyCalls = parentCalls = 0;
    unknownOpens = badIo = otherIo = doubleCloses = unexpectedListCalls = 0;
    listPasses = 0;
    failingIdReads.clear();
    failingIdData.clear();
    failingParents.clear();
    failingDetail = -1;
    // Each case has its own device tree
    HmCacheForget();
}

// Every cfgmgr32 call the walk made
static unsigned TreeReads()
{
    return interfaceLookups + locates + propertyCalls + parentCalls;
}

static bool Contains(const std::vector<int>& list, int value)
{
    for (int item : list) {
        if (item == value) {
            return true;
        }
    }
    return false;
}

struct Hop {
    const wchar_t* instance;
    std::vector<std::wstring> hardware;
};

// Adds a chain of nodes, the leaf first and the root last. Returns the leaf.
static int AddChain(const std::vector<Hop>& leafFirst)
{
    int parent = -1;
    for (size_t i = leafFirst.size(); i-- > 0;) {
        nodes.push_back({leafFirst[i].instance, parent, leafFirst[i].hardware, 0});
        parent = static_cast<int>(nodes.size()) - 1;
    }
    return parent;
}

static int AddInterface(const wchar_t* path, int node, WORD vendor, WORD product, BYTE batteryLevel)
{
    interfaces.push_back({path, node, vendor, product, batteryLevel, 0, 0, 0, 0});
    return static_cast<int>(interfaces.size()) - 1;
}

// The nodes above a device on an ordinary USB port: a root hub, a PCI host
// controller and the ACPI nodes above it, with made-up IDs
static std::vector<Hop> RealPortParents()
{
    return {
        {L"USB\\ROOT_HUB30\\4&2C1F3A7B&0&0", {L"USB\\ROOT_HUB30&VID8086&PIDA0ED&REV0020", L"USB\\ROOT_HUB30"}},
        {L"PCI\\VEN_8086&DEV_A0ED&SUBSYS_72708086&REV_20\\3&11583659&0&A0", {L"PCI\\VEN_8086&DEV_A0ED&SUBSYS_72708086&REV_20", L"PCI\\VEN_8086&DEV_A0ED"}},
        {L"ACPI\\PNP0A08\\0", {L"ACPI\\VEN_PNP&DEV_0A08", L"ACPI\\PNP0A08", L"*PNP0A08"}},
        {L"ACPI_HAL\\PNP0C08\\0", {L"ACPI_HAL\\PNP0C08", L"*PNP0C08"}},
        {L"ROOT\\ACPI_HAL\\0000", {L"acpiapic"}},
        {L"HTREE\\ROOT\\0", {}},
    };
}

// The usbip-win2 emulated host controller and what is above it. HIDMaestro
// adds its hardware ID after the driver's own.
static std::vector<Hop> EmulatedHostParents(bool stamped)
{
    std::vector<std::wstring> hostIds = {L"ROOT\\USBIP_WIN2\\UDE"};
    if (stamped) {
        hostIds.push_back(L"ROOT\\HIDMAESTRO_UDE");
    }
    return {
        {L"USB\\ROOT_HUB30\\1&2b53a856&0&0", {L"USB\\ROOT_HUB30"}},
        {L"ROOT\\USB\\0000", hostIds},
        {L"HTREE\\ROOT\\0", {}},
    };
}

static std::vector<Hop> Join(std::vector<Hop> lower, const std::vector<Hop>& upper)
{
    lower.insert(lower.end(), upper.begin(), upper.end());
    return lower;
}

// An Xbox One or Series pad on Windows' GIP drivers, under the given
// parents. The XUSB interface is on the HID node.
static std::vector<Hop> GipPad(const wchar_t* hid, const wchar_t* gipChild, const wchar_t* usb,
                               const std::vector<std::wstring>& usbIds, const std::vector<Hop>& parents)
{
    return Join({
        {hid, {L"HID\\VID_045E&PID_02FF&IG_00", L"HID\\VID_045E&UP:0001_U:0005", L"HID_DEVICE_SYSTEM_GAME",
               L"HID_DEVICE_UP:0001_U:0005", L"HID_DEVICE"}},
        {gipChild, {L"USB\\VID_045E&PID_02FF&IG_00"}},
        {usb, usbIds},
    }, parents);
}

static std::vector<wchar_t> MultiString(const std::vector<std::wstring>& values)
{
    std::vector<wchar_t> list;
    for (const auto& value : values) {
        list.insert(list.end(), value.begin(), value.end());
        list.push_back(L'\0');
    }
    list.push_back(L'\0');
    return list;
}

static const ULONG_PTR HandleBase = 0x7E570000;
static const HANDLE ListHandle = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(0x7E560004));

static HANDLE MakeHandle(int iface)
{
    handles.push_back({iface, true});
    return reinterpret_cast<HANDLE>(HandleBase + 4 * handles.size());
}

static FakeHandle* FindHandle(HANDLE handle)
{
    const ULONG_PTR value = reinterpret_cast<ULONG_PTR>(handle);
    if (value <= HandleBase || (value - HandleBase) % 4 != 0) {
        return nullptr;
    }
    const size_t index = (value - HandleBase) / 4 - 1;
    return index < handles.size() ? &handles[index] : nullptr;
}

static unsigned OpenHandles()
{
    unsigned open = 0;
    for (const auto& handle : handles) {
        if (handle.open) {
            ++open;
        }
    }
    return open;
}

// The XUSB driver's replies, by the handle's interface
static BOOL WINAPI FakeIo(HANDLE handle, DWORD code, LPVOID in, DWORD inSize, LPVOID out, DWORD outSize,
    LPDWORD bytes, LPOVERLAPPED)
{
    (void)in;
    (void)inSize;
    if (bytes) *bytes = 0;
    FakeHandle* fake = FindHandle(handle);
    if (!fake || !fake->open) {
        ++badIo;
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    Interface& iface = interfaces[fake->iface];
    ++iface.ioctls;
    if (code == Protocol::IOCTL_XINPUT_GET_INFORMATION && out && outSize == sizeof(OutDeviceInfos_t)) {
        OutDeviceInfos_t info = {};
        info.XUSBVersion = XUSB_VERSION_1_1;
        info.deviceIndex = 1;
        info.vendorId = iface.vendor;
        info.productId = iface.product;
        std::memcpy(out, &info, sizeof(info));
        if (bytes) *bytes = sizeof(info);
        return TRUE;
    }
    if (code == Protocol::IOCTL_XINPUT_GET_GAMEPAD_STATE && out && outSize == sizeof(GamepadState0101)) {
        GamepadState0101 state = {};
        state.XUSBVersion = XUSB_VERSION_1_1;
        state.status = 1;
        state.dwPacketNumber = 0x100u + static_cast<DWORD>(fake->iface);
        // The low byte tells the pads apart
        state.sThumbLX = static_cast<SHORT>(iface.product);
        std::memcpy(out, &state, sizeof(state));
        if (bytes) *bytes = sizeof(state);
        return TRUE;
    }
    if (code == Protocol::IOCTL_XINPUT_GET_LED_STATE && out && outSize == sizeof(OutGetLEDBuffer_t)) {
        OutGetLEDBuffer_t led = {};
        led.XUSBVersion = XUSB_VERSION_1_1;
        led.LEDState = Protocol::LEDState::XINPUT_LED_OFF;
        std::memcpy(out, &led, sizeof(led));
        if (bytes) *bytes = sizeof(led);
        return TRUE;
    }
    if (code == Protocol::IOCTL_XINPUT_SET_GAMEPAD_STATE) {
        ++iface.ledWrites;
        return TRUE;
    }
    if (code == Protocol::IOCTL_XINPUT_GET_BATTERY_INFORMATION && out && outSize == sizeof(GamepadBatteryInformation0102)) {
        GamepadBatteryInformation0102 battery = {};
        battery.XUSBVersion = XUSB_VERSION_1_1;
        battery.BatteryType = BATTERY_TYPE_NIMH;
        battery.BatteryLevel = iface.batteryLevel;
        ++iface.batteryAsks;
        std::memcpy(out, &battery, sizeof(battery));
        if (bytes) *bytes = sizeof(battery);
        return TRUE;
    }
    ++otherIo;
    SetLastError(ERROR_INVALID_FUNCTION);
    return FALSE;
}

// The list of XUSB interfaces, as the device object calls give it
static HANDLE WINAPI ListCreate(HANDLE, LPCWSTR, PVOID, PVOID, PVOID)
{
    return ListHandle;
}

static BOOL WINAPI ListClass(HANDLE list, const GUID* guid, LPCWSTR, DWORD flags, LPCWSTR, SIZE_T)
{
    if (list != ListHandle || !guid || !IsEqualGUID(*guid, Protocol::XUSB_INTERFACE_CLASS_GUID) ||
        flags != (DIGCF_DEVICEINTERFACE | DIGCF_PRESENT)) {
        ++unexpectedListCalls;
        return FALSE;
    }
    ++listPasses;
    return TRUE;
}

static BOOL WINAPI ListInterfaces(HANDLE list, PDO_DEVINFO_DATA, const GUID*, DWORD index, PDO_DEVICE_INTERFACE_DATA data)
{
    if (list != ListHandle || !data) {
        ++unexpectedListCalls;
        return FALSE;
    }
    if (index >= listed.size()) {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }
    data->Flags = 1;
    data->Reserved = index;
    return TRUE;
}

static BOOL WINAPI ListDetail(HANDLE list, PDO_DEVICE_INTERFACE_DATA data, PDO_DEVICE_INTERFACE_DETAIL_DATA detail,
    DWORD size, PDWORD required, PDO_DEVINFO_DATA)
{
    if (list != ListHandle || !data || data->Reserved >= listed.size()) {
        ++unexpectedListCalls;
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (static_cast<int>(data->Reserved) == failingDetail) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    const std::wstring& path = interfaces[listed[data->Reserved]].path;
    const DWORD needed = static_cast<DWORD>(offsetof(DO_DEVICE_INTERFACE_DETAIL_DATA, DevicePath) +
                                            (path.size() + 1) * sizeof(WCHAR));
    if (required) *required = needed;
    if (!detail || size < needed) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    std::memcpy(detail->DevicePath, path.c_str(), (path.size() + 1) * sizeof(WCHAR));
    return TRUE;
}

static BOOL WINAPI ListDestroy(HANDLE list)
{
    if (list != ListHandle) {
        ++unexpectedListCalls;
        return FALSE;
    }
    return TRUE;
}

static BOOL WINAPI RejectInfo(HANDLE, DWORD, PDO_DEVINFO_DATA)
{
    ++unexpectedListCalls;
    return FALSE;
}

static BOOL WINAPI RejectProperty(HANDLE, PDO_DEVINFO_DATA, const DEVPROPKEY*, DEVPROPTYPE*, LPVOID, DWORD, PDWORD, DWORD)
{
    ++unexpectedListCalls;
    return FALSE;
}

// The library's state as XInputCore::Initialize leaves it, with the device
// layer above. An empty slot asked about rescans, as in the loaded DLL.
struct Library {
    std::array<DeviceInfo_t*, 32> slots{};
    std::array<DeviceInfo_t*, 16> buses{};
    Library()
    {
        InitializeCriticalSection(&g_csGlobalLock);
        g_dwSettings = SET_USER_LED_ON_CREATE | DISABLE_USER_LED_ON_DESTROY | DISABLE_VIBRATION_ON_DESTROY;
        g_pDeviceList = slots.data();
        g_pBusDeviceList = buses.data();
        g_dwDeviceListSize = static_cast<DWORD>(slots.size());
        g_pDetailBuffer = nullptr;
        g_dwDetailBufferSize = 0;
        g_pfnDeviceIoControl = FakeIo;
        g_pfnCreateDeviceInfoList = ListCreate;
        g_pfnGetClassDevs = ListClass;
        g_pfnEnumDeviceInfo = RejectInfo;
        g_pfnEnumDeviceInterfaces = ListInterfaces;
        g_pfnGetDeviceInterfaceDetail = ListDetail;
        g_pfnGetDeviceProperty = RejectProperty;
        g_pfnDestroyDeviceInfoList = ListDestroy;
        XInputCore::g_pfnXInputGetState_Override = nullptr;
        XInputCore::g_pfnXInputGetBatteryInformation_Override = nullptr;
        XInputInternal::DeviceInfo::OnEnableSettingChanged(TRUE);
        g_IsCommunicationEnabled = TRUE;
        g_IsInitialized = TRUE;
    }
    ~Library()
    {
        g_IsInitialized = FALSE;
        g_IsCommunicationEnabled = FALSE;
        for (auto*& bus : buses) {
            if (bus) {
                XInputInternal::DeviceInfo::Destroy(bus);
                bus = nullptr;
            }
        }
        for (auto*& slot : slots) {
            if (slot) {
                XInputInternal::DeviceInfo::Destroy(slot);
                slot = nullptr;
            }
        }
        DeviceEnum::Close();
        g_pDeviceList = nullptr;
        g_pBusDeviceList = nullptr;
        g_dwDeviceListSize = 0;
        DeleteCriticalSection(&g_csGlobalLock);
        // Every handle the library took is closed once
        CHECK(OpenHandles() == 0);
        CHECK(doubleCloses == 0);
        CHECK(unknownOpens == 0);
        CHECK(badIo == 0);
        CHECK(otherIo == 0);
        CHECK(unexpectedListCalls == 0);
    }
};

static void Run(const char* name, void (*test)())
{
    ++cases;
    const unsigned before = failures;
    std::printf("RUN %s\n", name);
    Reset();
    test();
    std::printf("%s %s\n", failures == before ? "PASS" : "FAILED", name);
}

// The device tree of the ticket: a HIDMaestro Xbox Series pad on USB/IP
static int AddPersona(bool list)
{
    const int node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\4&107E31D5&0&0000",
                                     L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000FFFBDF0FD306",
                                     L"USB\\VID_045E&PID_0B13\\HM7A1FDF0FD306",
                                     {L"USB\\VID_045E&PID_0B13&REV_0503", L"USB\\VID_045E&PID_0B13"},
                                     EmulatedHostParents(true)));
    const int iface = AddInterface(L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#4&107e31d5&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x0B13, BATTERY_LEVEL_FULL);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

// A real Xbox Series pad on a USB port: the same drivers, another parent
static int AddWiredPad(bool list)
{
    const int node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\8&1B2C3D4E&0&0000",
                                     L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000A1B2C3D4E5F6",
                                     L"USB\\VID_045E&PID_0B12\\3039363031323334353637383930",
                                     {L"USB\\VID_045E&PID_0B12&REV_0503", L"USB\\VID_045E&PID_0B12"},
                                     RealPortParents()));
    const int iface = AddInterface(L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#8&1b2c3d4e&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x0B12, BATTERY_LEVEL_MEDIUM);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

// A real Xbox Series pad over Bluetooth: xinputhid over HID over GATT
static int AddBluetoothPad(bool list)
{
    const int node = AddChain(Join({
        {L"HID\\{00001812-0000-1000-8000-00805F9B34FB}&DEV&VID_045E&PID_0B13&REV_0523&0123456789AB&IG_00\\B&2D3E4F50&1&0000",
         {L"HID\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e_PID&0b13_REV&0523", L"HID\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e_PID&0b13",
          L"HID_DEVICE_SYSTEM_GAME", L"HID_DEVICE_UP:0001_U:0005", L"HID_DEVICE"}},
        {L"BTHLEDEVICE\\{00001812-0000-1000-8000-00805F9B34FB}_DEV_VID&02045E_PID&0B13_REV&0523_0123456789AB\\A&3E4F5061&2&0016",
         {L"BTHLEDevice\\{00001812-0000-1000-8000-00805f9b34fb}_Dev_VID&02045e_PID&0b13_REV&0523", L"BTHLEDevice\\{00001812-0000-1000-8000-00805f9b34fb}"}},
        {L"BTHLE\\DEV_0123456789AB\\9&4F506172&1&0123456789AB", {L"BTHLE\\Dev_0123456789ab"}},
        {L"BTH\\MS_BTHLE\\8&50617283&1&3", {L"BTH\\MS_BTHLE"}},
        {L"USB\\VID_8087&PID_0032\\7&61728394&0&3", {L"USB\\VID_8087&PID_0032&REV_0000", L"USB\\VID_8087&PID_0032"}},
        {L"USB\\VID_05E3&PID_0610\\6&7283A4B5&0&2", {L"USB\\VID_05E3&PID_0610&REV_7651", L"USB\\VID_05E3&PID_0610"}},
    }, RealPortParents()));
    const int iface = AddInterface(L"\\\\?\\HID#{00001812-0000-1000-8000-00805f9b34fb}&Dev&VID_045e&PID_0b13&REV_0523&0123456789ab&IG_00#b&2d3e4f50&1&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x0B13, BATTERY_LEVEL_LOW);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

// An Xbox 360 pad that xusb22 serves: the XUSB interface is on the USB device
static int AddXbox360(const wchar_t* usb, const wchar_t* path, const std::vector<Hop>& parents, bool list)
{
    const int node = AddChain(Join({{usb, {L"USB\\VID_045E&PID_028E&REV_0114", L"USB\\VID_045E&PID_028E"}}}, parents));
    const int iface = AddInterface(path, node, 0x045E, 0x028E, BATTERY_LEVEL_FULL);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

// A HID node under the node HIDMaestro's own driver creates for an Xbox 360
// profile: the node above carries root\HIDMaestro, and neither the HID
// node's IDs nor its path name HIDMaestro (the Root path with a companion in
// HIDMaestro's PresentationPlan.cs)
static int AddOwnDriverPad(bool list)
{
    const int node = AddChain({
        {L"HID\\VID_045E&PID_028E&IG_00\\2&3A4B5C6D&0&0000", {L"HID\\VID_045E&PID_028E&IG_00", L"HID_DEVICE_SYSTEM_GAME", L"HID_DEVICE"}},
        {L"ROOT\\VID_045E&PID_028E&IG_00\\0000", {L"root\\VID_045E&PID_028E&IG_00", L"root\\HIDMaestro"}},
        {L"HTREE\\ROOT\\0", {}},
    });
    const int iface = AddInterface(L"\\\\?\\HID#VID_045E&PID_028E&IG_00#2&3a4b5c6d&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x028E, BATTERY_LEVEL_FULL);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

// The XUSB companion of HIDMaestro's own driver, SWD\HIDMAESTRO, as Windows
// lists it: its path names HIDMaestro, and so do its node's hardware IDs
static int AddOwnDriverCompanion(bool list)
{
    const int node = AddChain({
        {L"SWD\\HIDMAESTRO\\HM_0000", {L"root\\VID_045E&PID_028E&XI_00", L"root\\HIDMaestroXUSB"}},
        {L"HTREE\\ROOT\\0", {}},
    });
    const int iface = AddInterface(L"\\\\?\\SWD#HIDMAESTRO#HM_0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x028E, BATTERY_LEVEL_FULL);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

static bool Walk(int iface)
{
    return IsHidMaestroInterface(interfaces[iface].path.c_str());
}

static unsigned NodesRead()
{
    unsigned read = 0;
    for (const auto& node : nodes) {
        if (node.reads) {
            ++read;
        }
    }
    return read;
}

// 1. The reach of the walk
static void TestReach()
{
    // Seven nodes with the marker on one of them, from the interface's own
    // node (0) to six above it
    for (int marked = 0; marked <= 6; ++marked) {
        Reset();
        // nodes[i] is i above the interface's node
        for (int i = 0; i <= 6; ++i) {
            std::vector<std::wstring> hardware = {L"TEST\\PLAIN_" + std::to_wstring(i)};
            if (i == marked) {
                hardware.push_back(L"ROOT\\HIDMAESTRO_UDE");
            }
            nodes.push_back({L"TEST\\NODE\\" + std::to_wstring(i), (i < 6) ? i + 1 : -1, hardware, 0});
        }
        const int iface = AddInterface(L"\\\\?\\TEST#NODE#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", 0, 0x045E, 0x02FF, 0);
        const bool found = Walk(iface);
        // Five nodes: the interface's own and the four above it
        CHECK(found == (marked <= 4));
        // The walk stops at the marker, and reads no sixth node
        const unsigned expected = (marked <= 4) ? static_cast<unsigned>(marked) + 1 : 5;
        CHECK(NodesRead() == expected);
        CHECK(nodes[5].reads == 0 && nodes[6].reads == 0);
        CHECK(interfaceLookups == 1 && locates == 1);
    }

    // The marker in any letter case, behind other IDs of its node
    Reset();
    int node = AddChain({
        {L"TEST\\LEAF\\0", {L"TEST\\LEAF"}},
        {L"TEST\\PARENT\\0", {L"first-id", L"second-id", L"Root\\hIdMaEsTrO_Ude"}},
    });
    CHECK(Walk(AddInterface(L"\\\\?\\TEST#LEAF#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0, 0, 0)));

    // A name that only resembles the marker is none
    Reset();
    node = AddChain({
        {L"TEST\\LEAF\\0", {L"TEST\\HIDMAESTR", L"TEST\\MAESTRO_HID"}},
        {L"TEST\\PARENT\\0", {L"HID_MAESTRO"}},
    });
    CHECK(!Walk(AddInterface(L"\\\\?\\TEST#LEAF#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0, 0, 0)));

    // A node with no hardware IDs is passed, and the one above it is read
    Reset();
    node = AddChain({
        {L"TEST\\LEAF\\0", {}},
        {L"TEST\\MIDDLE\\0", {}},
        {L"TEST\\TOP\\0", {L"root\\HIDMaestro"}},
    });
    CHECK(Walk(AddInterface(L"\\\\?\\TEST#LEAF#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0, 0, 0)));

    // A tree shorter than the walk ends at its root
    Reset();
    node = AddChain({{L"TEST\\LEAF\\0", {L"TEST\\LEAF"}}, {L"HTREE\\ROOT\\0", {}}});
    CHECK(!Walk(AddInterface(L"\\\\?\\TEST#LEAF#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0, 0, 0)));
    CHECK(parentCalls == 2);

    // A path that names HIDMaestro needs no tree
    Reset();
    CHECK(IsHidMaestroInterface(L"\\\\?\\HID#hidmaestro&Col01#1&2&3#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}"));
    CHECK(interfaceLookups == 0 && locates == 0 && propertyCalls == 0);

    // No path, an empty one, and an interface Windows knows no node for
    Reset();
    CHECK(!IsHidMaestroInterface(nullptr));
    CHECK(!IsHidMaestroInterface(L""));
    CHECK(!IsHidMaestroInterface(L"\\\\?\\TEST#GONE#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}"));
    CHECK(interfaceLookups == 1 && locates == 0);
    nodes.push_back({L"TEST\\ELSEWHERE\\0", -1, {L"root\\HIDMaestro"}, 0});
    interfaces.push_back({L"\\\\?\\TEST#UNPLUGGED#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", -1, 0, 0, 0, 0, 0, 0, 0});
    CHECK(!Walk(0));
}

// 1, on the trees of real drivers
static void TestTrees()
{
    // The ticket's tree: the stamp is four above the interface's node
    int iface = AddPersona(false);
    CHECK(Walk(iface));
    CHECK(NodesRead() == 5);
    CHECK(nodes[interfaces[iface].node].reads == 1);

    // The Xbox 360 form on the same host controller: two above
    Reset();
    iface = AddXbox360(L"USB\\VID_045E&PID_028E\\HM0123456789AB",
                       L"\\\\?\\USB#VID_045E&PID_028E#HM0123456789AB#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                       EmulatedHostParents(true), false);
    CHECK(Walk(iface));
    CHECK(NodesRead() == 3);

    // HIDMaestro's own driver: a HID node below its node, found one above,
    // and its XUSB companion, whose path alone answers
    Reset();
    CHECK(Walk(AddOwnDriverPad(false)));
    CHECK(NodesRead() == 2);
    Reset();
    CHECK(Walk(AddOwnDriverCompanion(false)));
    CHECK(interfaceLookups == 0 && NodesRead() == 0);

    // Real pads: on a USB port, over Bluetooth, and an Xbox 360 pad
    Reset();
    CHECK(!Walk(AddWiredPad(false)));
    CHECK(NodesRead() == 5);
    Reset();
    CHECK(!Walk(AddBluetoothPad(false)));
    Reset();
    CHECK(!Walk(AddXbox360(L"USB\\VID_045E&PID_028E\\1A2B3C4",
                           L"\\\\?\\USB#VID_045E&PID_028E#1A2B3C4#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                           RealPortParents(), false)));

    // A pad attached over usbip-win2 keeps its slot under a host controller
    // HIDMaestro has not stamped, and has none under one it has
    Reset();
    int node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\6&7F8091A2&0&0000",
                               L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000112233445566",
                               L"USB\\VID_045E&PID_0B12\\3039363031323334353637383930",
                               {L"USB\\VID_045E&PID_0B12&REV_0503", L"USB\\VID_045E&PID_0B12"},
                               EmulatedHostParents(false)));
    CHECK(!Walk(AddInterface(L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#6&7f8091a2&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0x045E, 0x0B12, 0)));
    Reset();
    node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\6&7F8091A2&0&0000",
                           L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000112233445566",
                           L"USB\\VID_045E&PID_0B12\\3039363031323334353637383930",
                           {L"USB\\VID_045E&PID_0B12&REV_0503", L"USB\\VID_045E&PID_0B12"},
                           EmulatedHostParents(true)));
    CHECK(Walk(AddInterface(L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#6&7f8091a2&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", node, 0x045E, 0x0B12, 0)));
}

static DWORD State(DWORD slot, XINPUT_STATE* state)
{
    std::memset(state, 0xa5, sizeof(*state));
    return OpenXInputGetState(slot, state);
}

static std::wstring SlotPath(DWORD slot)
{
    OPENXINPUT_DEVICE_IDENTITY_V1 identity = {};
    WCHAR path[512] = {};
    identity.cbSize = sizeof(identity);
    if (OpenXInputGetDeviceIdentityV1(slot, &identity, path, static_cast<DWORD>(std::size(path))) != ERROR_SUCCESS) {
        return L"";
    }
    return path;
}

// 2. The persona alone: XInputGetState answers no slot
static void TestPersonaAlone()
{
    const int persona = AddPersona(true);
    {
        Library library;
        XINPUT_STATE state;
        for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
            CHECK(State(slot, &state) == ERROR_DEVICE_NOT_CONNECTED);
        }
        XINPUT_CAPABILITIES capabilities = {};
        CHECK(OpenXInputGetCapabilities(0, 0, &capabilities) == ERROR_DEVICE_NOT_CONNECTED);
        // Every empty slot asked about listed the interfaces again
        CHECK(listPasses >= XUSER_MAX_COUNT);
        // The list held, so the persona's tree was read once
        CHECK(interfaceLookups == 1 && locates == 1);
    }
    // The interface was classified and never opened
    CHECK(interfaces[persona].opens == 0);
    CHECK(interfaces[persona].ioctls == 0);
    CHECK(handles.empty());
}

// 3. Real pads beside HIDMaestro's interfaces
static void TestRealPadsKeepSlots()
{
    // HIDMaestro's come first in the list, so one that got a slot would take
    // slot 0
    const int persona = AddPersona(true);
    const int persona360 = AddXbox360(L"USB\\VID_045E&PID_028E\\HM0123456789AB",
                                      L"\\\\?\\USB#VID_045E&PID_028E#HM0123456789AB#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                      EmulatedHostParents(true), true);
    const int ownPad = AddOwnDriverPad(true);
    const int ownCompanion = AddOwnDriverCompanion(true);
    const int wired = AddWiredPad(true);
    const int bluetooth = AddBluetoothPad(true);
    const int xbox360 = AddXbox360(L"USB\\VID_045E&PID_028E\\1A2B3C4",
                                   L"\\\\?\\USB#VID_045E&PID_028E#1A2B3C4#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   RealPortParents(), true);
    {
        Library library;
        XINPUT_STATE state;
        CHECK(State(0, &state) == ERROR_SUCCESS);
        CHECK(state.Gamepad.sThumbLX == static_cast<SHORT>(interfaces[wired].product));
        CHECK(State(1, &state) == ERROR_SUCCESS);
        CHECK(state.Gamepad.sThumbLX == static_cast<SHORT>(interfaces[bluetooth].product));
        CHECK(State(2, &state) == ERROR_SUCCESS);
        CHECK(state.Gamepad.sThumbLX == static_cast<SHORT>(interfaces[xbox360].product));
        for (DWORD slot = 3; slot < XUSER_MAX_COUNT; ++slot) {
            CHECK(State(slot, &state) == ERROR_DEVICE_NOT_CONNECTED);
        }
        // Each slot holds the real pad's interface
        CHECK(SlotPath(0) == interfaces[wired].path);
        CHECK(SlotPath(1) == interfaces[bluetooth].path);
        CHECK(SlotPath(2) == interfaces[xbox360].path);
        CHECK(SlotPath(3).empty());
        // The slots hold after the rescans the empty slots caused
        CHECK(State(0, &state) == ERROR_SUCCESS);
        CHECK(state.Gamepad.sThumbLX == static_cast<SHORT>(interfaces[wired].product));
    }
    for (int iface : {persona, persona360, ownPad, ownCompanion}) {
        CHECK(interfaces[iface].opens == 0);
        CHECK(interfaces[iface].ioctls == 0);
        CHECK(interfaces[iface].ledWrites == 0);
    }
    for (int iface : {wired, bluetooth, xbox360}) {
        CHECK(interfaces[iface].opens >= 1);
        // The slot's LED was set once, when the pad took it
        CHECK(interfaces[iface].ledWrites >= 1);
    }
}

// 4. The battery quick path asks interfaces in list order
static void TestQuickPath()
{
    const int persona = AddPersona(true);
    const int bluetooth = AddBluetoothPad(true);
    {
        Library library;
        XINPUT_BATTERY_INFORMATION battery = {};
        // The device type that takes the quick path
        CHECK(OpenXInputGetBatteryInformation(0, XINPUT_DEVTYPE_GAMEPAD, &battery) == ERROR_SUCCESS);
        CHECK(battery.BatteryType == BATTERY_TYPE_NIMH);
        // The real pad's answer, though the persona is listed first
        CHECK(battery.BatteryLevel == interfaces[bluetooth].batteryLevel);
        CHECK(interfaces[bluetooth].batteryLevel != interfaces[persona].batteryLevel);
        // The quick path gave it: the list went on past the persona, and no
        // slot was filled to ask through
        CHECK(SlotPath(0).empty());
        CHECK(interfaces[bluetooth].ledWrites == 0);
    }
    CHECK(interfaces[persona].opens == 0);
    CHECK(interfaces[persona].batteryAsks == 0);
    CHECK(interfaces[bluetooth].opens == 1);
    CHECK(interfaces[bluetooth].batteryAsks == 1);

    // With the persona alone, no interface answers
    Reset();
    const int alone = AddPersona(true);
    {
        Library library;
        XINPUT_BATTERY_INFORMATION battery = {};
        CHECK(OpenXInputGetBatteryInformation(0, XINPUT_DEVTYPE_GAMEPAD, &battery) == ERROR_DEVICE_NOT_CONNECTED);
    }
    CHECK(interfaces[alone].opens == 0);
    CHECK(interfaces[alone].batteryAsks == 0);
}

// PadForge's default profile, xbox-series-xs-bt, on HIDMaestro 2.4.2: the
// HID child xinputhid serves under the SWD node of HIDMaestro's driver. The
// child takes its parent's segment in its path and HID\ forms of its
// parent's hardware IDs.
static int AddBluetoothPersona(bool list)
{
    const int node = AddChain({
        {L"HID\\{00001812-0000-1000-8000-00805F9B34FB}&DEV&VID_045E&PID_0B13&REV_0523&000000000000&IG_00\\1&2B3C4D5E&0&0000",
         {L"HID\\VID_045E&PID_0B13&IG_00", L"HID\\HIDMaestroGamepad", L"HID\\HIDMaestro", L"HID_DEVICE_SYSTEM_GAME",
          L"HID_DEVICE_UP:0001_U:0005", L"HID_DEVICE"}},
        {L"SWD\\{00001812-0000-1000-8000-00805F9B34FB}&DEV&VID_045E&PID_0B13&REV_0523&000000000000&IG_00\\HM_0000",
         {L"root\\VID_045E&PID_0B13&IG_00", L"root\\HIDMaestroGamepad", L"root\\HIDMaestro"}},
        {L"HTREE\\ROOT\\0", {}},
    });
    const int iface = AddInterface(L"\\\\?\\HID#{00001812-0000-1000-8000-00805f9b34fb}&Dev&VID_045e&PID_0b13&REV_0523&000000000000&IG_00#1&2b3c4d5e&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                                   node, 0x045E, 0x0B13, BATTERY_LEVEL_FULL);
    if (list) {
        listed.push_back(iface);
    }
    return iface;
}

static int FindNode(const wchar_t* instance)
{
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].instance == instance) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

static DWORD Battery(XINPUT_BATTERY_INFORMATION* battery)
{
    *battery = {};
    return OpenXInputGetBatteryInformation(0, XINPUT_DEVTYPE_GAMEPAD, battery);
}

// 5. A second ask of a path reads no tree
static void TestKept()
{
    // The 2.4.2 pad: no HIDMaestro in its path, the ID on its own node
    const int persona = AddBluetoothPersona(false);
    CHECK(interfaces[persona].path.find(L"HIDMaestro") == std::wstring::npos);
    CHECK(Walk(persona));
    // The instance ID, the node, and the hardware IDs twice
    CHECK(interfaceLookups == 1 && locates == 1 && propertyCalls == 2 && parentCalls == 0);
    CHECK(nodes[interfaces[persona].node].reads == 1);
    CHECK(Walk(persona));
    CHECK(TreeReads() == 4);

    // A real pad over Bluetooth, whose path differs in the address alone,
    // keeps its no
    const int real = AddBluetoothPad(false);
    CHECK(!Walk(real));
    const unsigned afterWalk = TreeReads();
    CHECK(afterWalk > 4);
    CHECK(!Walk(real));
    CHECK(Walk(persona));
    CHECK(TreeReads() == afterWalk);

    // The same path in other letters is the same interface
    std::wstring upper = interfaces[persona].path;
    for (auto& c : upper) {
        c = static_cast<wchar_t>(towupper(c));
    }
    CHECK(IsHidMaestroInterface(upper.c_str()));
    CHECK(TreeReads() == afterWalk);
}

// 6. Battery reads through the API read the tree once per interface
static void TestQuickPathKept()
{
    const int persona = AddBluetoothPersona(true);
    const int real = AddBluetoothPad(true);
    {
        Library library;
        XINPUT_BATTERY_INFORMATION battery;
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        CHECK(battery.BatteryLevel == interfaces[real].batteryLevel);
        const unsigned first = TreeReads();
        CHECK(first > 0);
        for (int read = 0; read < 3; ++read) {
            CHECK(Battery(&battery) == ERROR_SUCCESS);
            CHECK(battery.BatteryLevel == interfaces[real].batteryLevel);
        }
        // Each read listed the interfaces, and the list held
        CHECK(listPasses == 4);
        CHECK(TreeReads() == first);
    }
    CHECK(interfaces[persona].opens == 0 && interfaces[persona].batteryAsks == 0);
    CHECK(interfaces[real].batteryAsks == 4);
}

// 7. A persona on HIDMaestro's host controller, then a real pad at the same
//    path on a USB port. Asked through the battery quick path, or through
//    the slots, which the main enumeration fills.
static void TestPathComesBack(bool slots)
{
    Reset();
    const wchar_t* path = L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#6&7f8091a2&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}";
    const int onHost = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\6&7F8091A2&0&0000",
                                       L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000112233445566",
                                       L"USB\\VID_045E&PID_0B12\\3039363031323334353637383930",
                                       {L"USB\\VID_045E&PID_0B12&REV_0503", L"USB\\VID_045E&PID_0B12"},
                                       EmulatedHostParents(true)));
    const int moved = AddInterface(path, onHost, 0x045E, 0x0B12, BATTERY_LEVEL_MEDIUM);
    listed.push_back(moved);
    {
        Library library;
        XINPUT_BATTERY_INFORMATION battery;
        XINPUT_STATE state;
        auto ask = [&]() { return slots ? State(0, &state) : Battery(&battery); };
        CHECK(ask() == ERROR_DEVICE_NOT_CONNECTED);
        listed.clear();
        CHECK(ask() == ERROR_DEVICE_NOT_CONNECTED);
        // The persona's nodes are gone
        for (auto& gone : nodes) {
            gone.instance += L"\\REMOVED";
        }
        interfaces[moved].node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\6&7F8091A2&0&0000",
                                                 L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000112233445566",
                                                 L"USB\\VID_045E&PID_0B12\\3039363031323334353637383930",
                                                 {L"USB\\VID_045E&PID_0B12&REV_0503", L"USB\\VID_045E&PID_0B12"},
                                                 RealPortParents()));
        listed.push_back(moved);
        CHECK(ask() == ERROR_SUCCESS);
        if (slots) {
            CHECK(state.Gamepad.sThumbLX == static_cast<SHORT>(interfaces[moved].product));
            CHECK(SlotPath(0) == interfaces[moved].path);
        } else {
            CHECK(battery.BatteryLevel == BATTERY_LEVEL_MEDIUM);
        }
    }
    CHECK(interfaces[moved].opens >= 1);
}

// 7. A list change forgets every answer
static void TestListChange()
{
    const int persona = AddBluetoothPersona(true);
    const int real = AddBluetoothPad(true);
    {
        Library library;
        XINPUT_BATTERY_INFORMATION battery;
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        unsigned reads = TreeReads();

        // An interface joins the list: the next read asks the persona and
        // the real pad again, and the one after asks nothing
        const int wired = AddWiredPad(true);
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        CHECK(TreeReads() > reads);
        reads = TreeReads();
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        CHECK(TreeReads() == reads);

        // It leaves again: asked again
        listed.pop_back();
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        CHECK(TreeReads() > reads);
        CHECK(interfaces[wired].opens == 0);

        // The same members in another order give the same answers
        std::swap(listed[0], listed[1]);
        CHECK(Battery(&battery) == ERROR_SUCCESS);
        CHECK(battery.BatteryLevel == interfaces[real].batteryLevel);
    }
    CHECK(interfaces[persona].opens == 0);

    // A path that leaves and comes back with another tree, through each
    // enumeration alone
    for (int slots = 0; slots < 2; ++slots) {
        TestPathComesBack(slots != 0);
    }
}

// 8. A walk cut short keeps nothing, and a list whose detail fails forgets
static void TestShortWalks()
{
    // The interface is listed before its node can be located
    interfaces.push_back({L"\\\\?\\TEST#EARLY#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}", -1, 0x045E, 0x0B13, 0, 0, 0, 0, 0});
    CHECK(!Walk(0));
    interfaces[0].node = AddChain({{L"TEST\\EARLY\\0", {L"HID\\HIDMaestro"}}, {L"HTREE\\ROOT\\0", {}}});
    CHECK(Walk(0));

    // A node whose hardware IDs cannot be read, on a tree with no marker
    Reset();
    int real = AddBluetoothPad(false);
    const int middle = FindNode(L"BTHLE\\DEV_0123456789AB\\9&4F506172&1&0123456789AB");
    CHECK(middle >= 0);
    failingIdReads.push_back(middle);
    CHECK(!Walk(real));
    unsigned reads = TreeReads();
    CHECK(!Walk(real));
    CHECK(TreeReads() > reads);
    failingIdReads.clear();
    CHECK(!Walk(real));
    reads = TreeReads();
    CHECK(!Walk(real));
    CHECK(TreeReads() == reads);

    // A node whose IDs' size reads and whose IDs then do not
    Reset();
    real = AddBluetoothPad(false);
    failingIdData.push_back(FindNode(L"BTHLE\\DEV_0123456789AB\\9&4F506172&1&0123456789AB"));
    CHECK(!Walk(real));
    reads = TreeReads();
    CHECK(!Walk(real));
    CHECK(TreeReads() > reads);
    failingIdData.clear();

    // A parent that cannot be read before the walk's last node
    Reset();
    real = AddBluetoothPad(false);
    failingParents.push_back(interfaces[real].node);
    CHECK(!Walk(real));
    reads = TreeReads();
    CHECK(!Walk(real));
    CHECK(TreeReads() > reads);
    failingParents.clear();

    // A list whose detail fails is a new list each time
    Reset();
    const int persona = AddBluetoothPersona(true);
    {
        Library library;
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        reads = TreeReads();
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        CHECK(TreeReads() == reads);
        failingDetail = 0;
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        CHECK(TreeReads() > reads);
        reads = TreeReads();
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        CHECK(TreeReads() > reads);
        // Read again whole, the list is new once and then holds
        failingDetail = -1;
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        reads = TreeReads();
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        CHECK(TreeReads() == reads);

        // A path longer than MAX_PATH joins: the detail grows, the list is
        // read whole, and it holds after that
        std::wstring longPath = L"\\\\?\\TEST#" + std::wstring(300, L'L') + L"#0#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}";
        listed.push_back(AddInterface(longPath.c_str(), -1, 0, 0, 0));
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        reads = TreeReads();
        HmCacheListPass(ListHandle);
        CHECK(Walk(persona));
        CHECK(TreeReads() == reads);
    }
}

// 9. HIDMaestro's ID on the usbip-win2 host controller can come after the
//    persona's interface is listed
static void TestUnmarkedHost()
{
    // The Xbox Series form, four below the host controller
    int node = AddChain(GipPad(L"HID\\VID_045E&PID_02FF&IG_00\\6&7F8091A2&0&0000",
                               L"USB\\VID_045E&PID_02FF&IG_00\\00&00&0000112233445566",
                               L"USB\\VID_045E&PID_0B13\\HM7A1FDF0FD306",
                               {L"USB\\VID_045E&PID_0B13&REV_0503", L"USB\\VID_045E&PID_0B13"},
                               EmulatedHostParents(false)));
    int iface = AddInterface(L"\\\\?\\HID#VID_045E&PID_02FF&IG_00#6&7f8091a2&0&0000#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                             node, 0x045E, 0x0B13, 0);
    CHECK(!Walk(iface));
    unsigned reads = TreeReads();
    CHECK(!Walk(iface));
    CHECK(TreeReads() > reads);
    const int host = FindNode(L"ROOT\\USB\\0000");
    CHECK(host >= 0);
    nodes[host].hardware.push_back(L"ROOT\\HIDMAESTRO_UDE");
    CHECK(Walk(iface));
    reads = TreeReads();
    CHECK(Walk(iface));
    CHECK(TreeReads() == reads);

    // The Xbox 360 form, two below
    Reset();
    iface = AddXbox360(L"USB\\VID_045E&PID_028E\\HM0123456789AB",
                       L"\\\\?\\USB#VID_045E&PID_028E#HM0123456789AB#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}",
                       EmulatedHostParents(false), false);
    CHECK(!Walk(iface));
    reads = TreeReads();
    CHECK(!Walk(iface));
    CHECK(TreeReads() > reads);
    nodes[FindNode(L"ROOT\\USB\\0000")].hardware.push_back(L"ROOT\\HIDMAESTRO_UDE");
    CHECK(Walk(iface));
}

// 10. The table's capacity and its generation
static void TestCapacity()
{
    // Seventy real pads, then a persona
    std::vector<int> pads;
    for (int i = 0; i < 70; ++i) {
        const std::wstring index = std::to_wstring(i);
        nodes.push_back({L"TEST\\PAD\\" + index, -1, {L"TEST\\PAD"}, 0});
        pads.push_back(AddInterface((L"\\\\?\\TEST#PAD#" + index + L"#{ec87f1e3-c13b-4100-b5f7-8b84d54260cb}").c_str(),
                                    static_cast<int>(nodes.size()) - 1, 0x045E, 0x0B12, 0));
    }
    const int persona = AddBluetoothPersona(false);
    for (int pad : pads) {
        CHECK(!Walk(pad));
    }
    CHECK(Walk(persona));
    const unsigned first = TreeReads();
    const unsigned perPad = 5; // the instance ID, the node, the IDs twice, the parent
    // The first 64 answers were kept, and the last six and the persona were not
    for (int pad : pads) {
        CHECK(!Walk(pad));
    }
    CHECK(Walk(persona));
    CHECK(TreeReads() == first + 6 * perPad + 4);

    // An answer read while the answers were forgotten is not kept
    Reset();
    const int late = AddBluetoothPersona(false);
    bool isHidMaestro = false;
    DWORD generation = 0;
    CHECK(!HmCacheLookup(interfaces[late].path.c_str(), &isHidMaestro, &generation));
    HmCacheForget();
    HmCacheStore(interfaces[late].path.c_str(), false, generation);
    CHECK(!HmCacheLookup(interfaces[late].path.c_str(), &isHidMaestro, &generation));
    CHECK(Walk(late));

    // A path kept once is kept once, with its first answer
    CHECK(HmCacheLookup(interfaces[late].path.c_str(), &isHidMaestro, &generation) && isHidMaestro);
    HmCacheStore(interfaces[late].path.c_str(), false, generation);
    CHECK(g_hmCacheCount == 1);
    CHECK(HmCacheLookup(interfaces[late].path.c_str(), &isHidMaestro, &generation) && isHidMaestro);
}

} // namespace walk_test

static CONFIGRET WINAPI Fake_CM_Get_Device_Interface_PropertyW(LPCWSTR path, const DEVPROPKEY* key,
    DEVPROPTYPE* type, PBYTE buffer, PULONG size, ULONG flags)
{
    using namespace walk_test;
    (void)flags;
    ++interfaceLookups;
    if (!path || !key || !type || !size || !IsEqualDevPropKey(*key, DEVPKEY_Device_InstanceId)) {
        return CR_INVALID_POINTER;
    }
    for (const auto& iface : interfaces) {
        if (iface.path != path) {
            continue;
        }
        if (iface.node < 0) {
            // The interface is listed, and its node has gone
            const wchar_t gone[] = L"TEST\\GONE\\0";
            if (!buffer || *size < sizeof(gone)) {
                *size = sizeof(gone);
                return CR_BUFFER_SMALL;
            }
            std::memcpy(buffer, gone, sizeof(gone));
            *size = sizeof(gone);
            *type = DEVPROP_TYPE_STRING;
            return CR_SUCCESS;
        }
        const std::wstring& instance = nodes[iface.node].instance;
        const ULONG needed = static_cast<ULONG>((instance.size() + 1) * sizeof(wchar_t));
        *type = DEVPROP_TYPE_STRING;
        if (!buffer || *size < needed) {
            *size = needed;
            return CR_BUFFER_SMALL;
        }
        std::memcpy(buffer, instance.c_str(), needed);
        *size = needed;
        return CR_SUCCESS;
    }
    return CR_NO_SUCH_DEVICE_INTERFACE;
}

static CONFIGRET WINAPI Fake_CM_Locate_DevNodeW(PDEVINST node, DEVINSTID_W instance, ULONG flags)
{
    using namespace walk_test;
    ++locates;
    if (!node || !instance || flags != CM_LOCATE_DEVNODE_NORMAL) {
        return CR_INVALID_POINTER;
    }
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (_wcsicmp(nodes[i].instance.c_str(), instance) == 0) {
            *node = static_cast<DEVINST>(i + 1);
            return CR_SUCCESS;
        }
    }
    return CR_NO_SUCH_DEVNODE;
}

static CONFIGRET WINAPI Fake_CM_Get_DevNode_PropertyW(DEVINST node, const DEVPROPKEY* key,
    DEVPROPTYPE* type, PBYTE buffer, PULONG size, ULONG flags)
{
    using namespace walk_test;
    (void)flags;
    ++propertyCalls;
    if (node == 0 || node > nodes.size() || !key || !type || !size ||
        !IsEqualDevPropKey(*key, DEVPKEY_Device_HardwareIds)) {
        return CR_INVALID_DEVNODE;
    }
    if (Contains(failingIdReads, static_cast<int>(node - 1))) {
        return CR_FAILURE;
    }
    Node& target = nodes[node - 1];
    if (target.hardware.empty()) {
        return CR_NO_SUCH_VALUE;
    }
    const std::vector<wchar_t> list = MultiString(target.hardware);
    const ULONG needed = static_cast<ULONG>(list.size() * sizeof(wchar_t));
    *type = DEVPROP_TYPE_STRING_LIST;
    if (!buffer || *size < needed) {
        *size = needed;
        return CR_BUFFER_SMALL;
    }
    if (Contains(failingIdData, static_cast<int>(node - 1))) {
        return CR_FAILURE;
    }
    std::memcpy(buffer, list.data(), needed);
    *size = needed;
    ++target.reads;
    return CR_SUCCESS;
}

static CONFIGRET WINAPI Fake_CM_Get_Parent(PDEVINST parent, DEVINST node, ULONG flags)
{
    using namespace walk_test;
    (void)flags;
    ++parentCalls;
    if (!parent || node == 0 || node > nodes.size()) {
        return CR_INVALID_DEVNODE;
    }
    if (Contains(failingParents, static_cast<int>(node - 1))) {
        return CR_FAILURE;
    }
    if (nodes[node - 1].parent < 0) {
        return CR_NO_SUCH_DEVNODE;
    }
    *parent = static_cast<DEVINST>(nodes[node - 1].parent + 1);
    return CR_SUCCESS;
}

static HANDLE WINAPI Fake_CreateFileW(LPCWSTR path, DWORD access, DWORD share,
    LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD flags, HANDLE templateFile)
{
    using namespace walk_test;
    (void)access;
    (void)share;
    (void)security;
    (void)disposition;
    (void)flags;
    (void)templateFile;
    for (size_t i = 0; path && i < interfaces.size(); ++i) {
        if (interfaces[i].path == path) {
            ++interfaces[i].opens;
            return MakeHandle(static_cast<int>(i));
        }
    }
    ++unknownOpens;
    SetLastError(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}

static BOOL WINAPI Fake_CloseHandle(HANDLE handle)
{
    using namespace walk_test;
    FakeHandle* fake = FindHandle(handle);
    if (!fake) {
        return CloseHandle(handle);
    }
    if (!fake->open) {
        ++doubleCloses;
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    fake->open = false;
    return TRUE;
}

static BOOL WINAPI Fake_DuplicateHandle(HANDLE sourceProcess, HANDLE source, HANDLE targetProcess,
    LPHANDLE target, DWORD access, BOOL inherit, DWORD options)
{
    using namespace walk_test;
    FakeHandle* fake = FindHandle(source);
    if (!fake) {
        return DuplicateHandle(sourceProcess, source, targetProcess, target, access, inherit, options);
    }
    if (!fake->open || !target) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    // MakeHandle can move the table, so the interface is read first
    const int iface = fake->iface;
    *target = MakeHandle(iface);
    return TRUE;
}

int main()
{
    using namespace walk_test;
    Run("the walk reads five nodes", TestReach);
    Run("the trees of HIDMaestro's forms and of real pads", TestTrees);
    Run("a HIDMaestro Xbox Series pad on USB/IP has no slot", TestPersonaAlone);
    Run("real pads keep their slots beside HIDMaestro's interfaces", TestRealPadsKeepSlots);
    Run("the battery quick path skips HIDMaestro's interfaces", TestQuickPath);
    Run("a second ask of a path reads no tree", TestKept);
    Run("battery reads read the tree once per interface", TestQuickPathKept);
    Run("a list change forgets every answer", TestListChange);
    Run("a walk cut short keeps nothing", TestShortWalks);
    Run("an unmarked usbip-win2 host controller is asked again", TestUnmarkedHost);
    Run("the table's capacity and generation", TestCapacity);
    std::printf("SUMMARY cases=%u checks=%u failures=%u\n", cases, checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
