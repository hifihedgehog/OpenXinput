// OpenXInputGetStateSystemV1 (hifihedgehog/SDL#58): the state and the system
// buttons from one gamepad state request, checked against the two calls it
// replaces, XInputGetStateEx and XInputGetSystemButtons, on the same replies.
#include <cstddef>
#include <type_traits>
#include "../src/OpenXinput.h"

static_assert(sizeof(OPENXINPUT_STATE_SYSTEM_V1) == 56, "V1 is exactly 56 bytes");
static_assert(offsetof(OPENXINPUT_STATE_SYSTEM_V1, cbSize) == 0, "cbSize offset");
static_assert(offsetof(OPENXINPUT_STATE_SYSTEM_V1, state) == 4, "state offset");
static_assert(offsetof(OPENXINPUT_STATE_SYSTEM_V1, systemButtonsValid) == 20, "systemButtonsValid offset");
static_assert(offsetof(OPENXINPUT_STATE_SYSTEM_V1, systemButtons) == 24, "systemButtons offset");
static_assert(std::is_standard_layout<OPENXINPUT_STATE_SYSTEM_V1>::value, "C-compatible layout");
static_assert(std::is_same<decltype(&OpenXInputGetStateSystemV1), OpenXInputGetStateSystemV1_t*>::value,
    "Header calling convention");
using ExpectedStateSystemQuery = DWORD(WINAPI*)(DWORD, OPENXINPUT_STATE_SYSTEM_V1*);
static_assert(std::is_same<decltype(&OpenXInputGetStateSystemV1), ExpectedStateSystemQuery>::value,
    "V1 parameter types and WINAPI contract");

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

// Compile the real queries and dispatchers in this test translation unit. The
// only device I/O is the gamepad state IOCTL, answered below.
#include "../src/OpenXinput.cpp"

namespace state_system_test {
static std::atomic<unsigned> ioCalls{0}, otherIoCalls{0}, enumerationCalls{0};
static unsigned checks = 0, failures = 0, cases = 0;

#define CHECK(expression) do { ++checks; if (!(expression)) { ++failures; \
    std::printf("FAIL line=%d expression=%s\n", __LINE__, #expression); } } while (false)

static GamepadState0101 reply0101;
static GamepadState0100 reply0100;

static BOOL WINAPI FakeIo(HANDLE, DWORD code, LPVOID, DWORD, LPVOID out, DWORD outSize, LPDWORD bytes, LPOVERLAPPED)
{
    if (bytes) *bytes = 0;
    if (code != Protocol::IOCTL_XINPUT_GET_GAMEPAD_STATE || !out) {
        ++otherIoCalls;
        SetLastError(ERROR_INVALID_FUNCTION);
        return FALSE;
    }
    ++ioCalls;
    if (outSize == sizeof(reply0101)) {
        std::memcpy(out, &reply0101, sizeof(reply0101));
        if (bytes) *bytes = sizeof(reply0101);
        return TRUE;
    }
    if (outSize == sizeof(reply0100)) {
        std::memcpy(out, &reply0100, sizeof(reply0100));
        if (bytes) *bytes = sizeof(reply0100);
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}
static HANDLE WINAPI RejectCreate(HANDLE, LPCWSTR, PVOID, PVOID, PVOID)
{ ++enumerationCalls; SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
static BOOL WINAPI RejectClass(HANDLE, const GUID*, LPCWSTR, DWORD, LPCWSTR, SIZE_T)
{ ++enumerationCalls; return FALSE; }
static BOOL WINAPI RejectInfo(HANDLE, DWORD, PDO_DEVINFO_DATA)
{ ++enumerationCalls; return FALSE; }
static BOOL WINAPI RejectInterfaces(HANDLE, PDO_DEVINFO_DATA, const GUID*, DWORD, PDO_DEVICE_INTERFACE_DATA)
{ ++enumerationCalls; return FALSE; }
static BOOL WINAPI RejectDetail(HANDLE, PDO_DEVICE_INTERFACE_DATA, PDO_DEVICE_INTERFACE_DETAIL_DATA,
    DWORD, PDWORD, PDO_DEVINFO_DATA)
{ ++enumerationCalls; return FALSE; }
static BOOL WINAPI RejectProperty(HANDLE, PDO_DEVINFO_DATA, const DEVPROPKEY*, DEVPROPTYPE*,
    LPVOID, DWORD, PDWORD, DWORD)
{ ++enumerationCalls; return FALSE; }
static BOOL WINAPI RejectDestroy(HANDLE)
{ ++enumerationCalls; return FALSE; }

static XINPUT_STATE forwardedState;
static DWORD WINAPI Forwarder(DWORD, XINPUT_STATE* state)
{
    *state = forwardedState;
    return ERROR_SUCCESS;
}

static void SetReplies()
{
    std::memset(&reply0101, 0, sizeof(reply0101));
    reply0101.XUSBVersion = XUSB_VERSION_1_1;
    reply0101.status = 1;
    reply0101.dwPacketNumber = 0x1234;
    reply0101.wButtons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_GUIDE | XINPUT_GAMEPAD_DPAD_UP;
    reply0101.bLeftTrigger = 0x80;
    reply0101.bRightTrigger = 0x03;
    reply0101.sThumbLX = -32768;
    reply0101.sThumbLY = 0x0080;
    reply0101.sThumbRX = 0x7F00;
    reply0101.sThumbRY = 0x1122;
    reply0101.bExtraButtons = 0x01;

    std::memset(&reply0100, 0, sizeof(reply0100));
    reply0100.status = 1;
    reply0100.dwPacketNumber = 0x99;
    reply0100.wButtons = XINPUT_GAMEPAD_B;
    reply0100.bLeftTrigger = 0x42;
}

struct Output {
    OPENXINPUT_STATE_SYSTEM_V1 value;
    Output()
    {
        std::memset(&value, 0xa5, sizeof(value));
        value.cbSize = sizeof(value);
    }
    DWORD Query(DWORD slot = 0) { return OpenXInputGetStateSystemV1(slot, &value); }
};

// What the two calls the new one replaces return, one request each
struct OldPair {
    XINPUT_STATE state;
    XINPUT_SYSTEM_BUTTONS buttons;
    DWORD stateResult, buttonsResult;
    void Query(DWORD slot)
    {
        std::memset(&state, 0xa5, sizeof(state));
        std::memset(&buttons, 0xa5, sizeof(buttons));
        stateResult = OpenXInputGetStateEx(slot, &state);
        buttonsResult = OpenXInputGetSystemButtons(slot, &buttons, nullptr);
    }
};

struct Fixture {
    std::array<DeviceInfo_t*, 32> slots{};
    std::array<DeviceInfo_t*, 16> buses{};
    std::array<DeviceInfo_t, 16> records{};
    Fixture()
    {
        InitializeCriticalSection(&g_csGlobalLock);
        g_pDeviceList = slots.data();
        g_pBusDeviceList = buses.data();
        g_dwDeviceListSize = static_cast<DWORD>(slots.size());
        g_IsInitialized = TRUE;
        // No rescan, so a missing device never reaches enumeration
        g_IsCommunicationEnabled = FALSE;
        XInputCore::g_pfnXInputGetState_Override = nullptr;
        XInputInternal::DeviceInfo::OnEnableSettingChanged(TRUE);
        g_pfnDeviceIoControl = FakeIo;
        g_pfnCreateDeviceInfoList = RejectCreate;
        g_pfnGetClassDevs = RejectClass;
        g_pfnEnumDeviceInfo = RejectInfo;
        g_pfnEnumDeviceInterfaces = RejectInterfaces;
        g_pfnGetDeviceInterfaceDetail = RejectDetail;
        g_pfnGetDeviceProperty = RejectProperty;
        g_pfnDestroyDeviceInfoList = RejectDestroy;
        ioCalls = otherIoCalls = enumerationCalls = 0;
        SetReplies();
    }
    ~Fixture()
    {
        CHECK(otherIoCalls == 0);
        CHECK(enumerationCalls == 0);
        bool unlocked = false;
        std::thread verifier([&] {
            unlocked = TryEnterCriticalSection(&g_csGlobalLock) != FALSE;
            if (unlocked) LeaveCriticalSection(&g_csGlobalLock);
        });
        verifier.join();
        CHECK(unlocked);
        for (auto* bus : buses) {
            if (bus) XInputInternal::DeviceInfo::Destroy(bus);
        }
        g_IsInitialized = FALSE;
        g_pDeviceList = nullptr;
        g_pBusDeviceList = nullptr;
        g_dwDeviceListSize = 0;
        XInputCore::g_pfnXInputGetState_Override = nullptr;
        DeleteCriticalSection(&g_csGlobalLock);
    }
    DeviceInfo_t& Add(DWORD slot, BYTE channel, WORD version)
    {
        auto& record = records[slot];
        record = {};
        record.status = DEVICE_STATUS_ACTIVE;
        // This sentinel is never passed to a Windows API: FakeIo takes the I/O
        record.hDevice = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(1));
        record.hGuideWait = INVALID_HANDLE_VALUE;
        record.dwUserIndex = channel;
        record.XUSBVersion = version;
        record.interfaceCount = 1;
        EnterCriticalSection(&g_csGlobalLock);
        CHECK(DeviceList::SetDeviceOnPort(slot, &record) == S_OK);
        LeaveCriticalSection(&g_csGlobalLock);
        return record;
    }
};

// The new call against the old pair on the same reply: one request where
// they make two, and the same state and system buttons
static void SameAsTheOldPair(DWORD slot, const char* what)
{
    Output output;
    OldPair old;
    unsigned before = ioCalls;
    const DWORD result = output.Query(slot);
    const unsigned newRequests = ioCalls - before;
    before = ioCalls;
    old.Query(slot);
    const unsigned oldRequests = ioCalls - before;
    std::printf("  %s: new %u request(s), old %u\n", what, newRequests, oldRequests);
    CHECK(result == ERROR_SUCCESS && old.stateResult == ERROR_SUCCESS && old.buttonsResult == ERROR_SUCCESS);
    CHECK(newRequests == 1 && oldRequests == 2);
    CHECK(output.value.cbSize == sizeof(output.value));
    CHECK(std::memcmp(&output.value.state, &old.state, sizeof(old.state)) == 0);
    CHECK(output.value.systemButtonsValid == 1);
    CHECK(std::memcmp(&output.value.systemButtons, &old.buttons, sizeof(old.buttons)) == 0);
}

static void OneRequest()
{
    Fixture fixture;
    fixture.Add(3, 2, XUSB_VERSION_1_1);
    SameAsTheOldPair(3, "XUSB 1.1, Share and guide down");

    Output output;
    CHECK(output.Query(3) == ERROR_SUCCESS);
    // As XInputGetStateEx: the guide button stays
    CHECK(output.value.state.dwPacketNumber == 0x1234);
    CHECK(output.value.state.Gamepad.wButtons == (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_GUIDE | XINPUT_GAMEPAD_DPAD_UP));
    CHECK(output.value.state.Gamepad.sThumbLX == -32768);
    CHECK(output.value.systemButtons.StandardSystemButtons == XINPUT_GAMEPAD_GUIDE);
    CHECK(output.value.systemButtons.ExtraSystemButtons == XINPUT_GAMEPAD_EXTRAS_SHARE);

    // The Share bit follows each reply, beside the state of that reply
    for (int i = 0; i < 8; ++i) {
        reply0101.dwPacketNumber = 0x2000 + i;
        reply0101.bExtraButtons = (i & 1) ? 0x01 : 0x00;
        reply0101.wButtons = (i & 2) ? XINPUT_GAMEPAD_GUIDE : XINPUT_GAMEPAD_X;
        Output each;
        CHECK(each.Query(3) == ERROR_SUCCESS);
        CHECK(each.value.state.dwPacketNumber == static_cast<DWORD>(0x2000 + i));
        CHECK(each.value.systemButtons.ExtraSystemButtons == ((i & 1) ? XINPUT_GAMEPAD_EXTRAS_SHARE : 0u));
        CHECK(each.value.systemButtons.StandardSystemButtons == ((i & 2) ? XINPUT_GAMEPAD_GUIDE : 0u));
        SameAsTheOldPair(3, "each reply");
    }
}

static void Xusb10()
{
    Fixture fixture;
    fixture.Add(0, 0, XUSB_VERSION_1_0);
    SameAsTheOldPair(0, "XUSB 1.0");
    Output output;
    CHECK(output.Query(0) == ERROR_SUCCESS);
    CHECK(output.value.state.dwPacketNumber == 0x99);
    CHECK(output.value.state.Gamepad.wButtons == XINPUT_GAMEPAD_B);
}

static void DisabledInput()
{
    Fixture fixture;
    fixture.Add(1, 0, XUSB_VERSION_1_1);
    Output live;
    CHECK(live.Query(1) == ERROR_SUCCESS);
    XInputInternal::DeviceInfo::OnEnableSettingChanged(FALSE);
    const unsigned io = ioCalls;
    Output disabled;
    CHECK(disabled.Query(1) == ERROR_SUCCESS);
    CHECK(ioCalls == io);
    CHECK(disabled.value.state.dwPacketNumber == 0x1234 + 1);
    CHECK(disabled.value.state.Gamepad.wButtons == 0);
    CHECK(disabled.value.systemButtonsValid == 1);
    // The same as the disabled pair, which also asks nothing
    OldPair old;
    old.Query(1);
    CHECK(ioCalls == io);
    CHECK(old.stateResult == ERROR_SUCCESS && old.buttonsResult == ERROR_SUCCESS);
    CHECK(std::memcmp(&disabled.value.state, &old.state, sizeof(old.state)) == 0);
    CHECK(std::memcmp(&disabled.value.systemButtons, &old.buttons, sizeof(old.buttons)) == 0);
    XInputInternal::DeviceInfo::OnEnableSettingChanged(TRUE);
}

static void Arguments()
{
    Fixture fixture;
    fixture.Add(0, 0, XUSB_VERSION_1_1);
    CHECK(OpenXInputGetStateSystemV1(0, nullptr) == ERROR_INVALID_PARAMETER);
    for (DWORD size : {0u, 32u, 55u, 57u, 64u}) {
        Output invalid;
        invalid.value.cbSize = size;
        const auto before = invalid.value;
        CHECK(invalid.Query(0) == ERROR_INVALID_PARAMETER);
        CHECK(std::memcmp(&invalid.value, &before, sizeof(before)) == 0);
    }
    for (DWORD slot : {16u, 255u, MAXDWORD}) {
        Output invalid;
        const auto before = invalid.value;
        CHECK(invalid.Query(slot) == ERROR_BAD_ARGUMENTS);
        CHECK(std::memcmp(&invalid.value, &before, sizeof(before)) == 0);
    }
    CHECK(ioCalls == 0);
    Output empty;
    CHECK(empty.Query(5) == ERROR_DEVICE_NOT_CONNECTED);
    CHECK(ioCalls == 0);
}

static void Forwarded()
{
    Fixture fixture;
    fixture.Add(0, 0, XUSB_VERSION_1_1);
    std::memset(&forwardedState, 0, sizeof(forwardedState));
    forwardedState.dwPacketNumber = 77;
    forwardedState.Gamepad.wButtons = XINPUT_GAMEPAD_Y;
    XInputCore::g_pfnXInputGetState_Override = Forwarder;
    Output output;
    CHECK(output.Query(0) == ERROR_SUCCESS);
    CHECK(output.value.state.dwPacketNumber == 77);
    CHECK(output.value.state.Gamepad.wButtons == XINPUT_GAMEPAD_Y);
    // No system buttons come with it, as XInputGetSystemButtons refuses
    CHECK(output.value.systemButtonsValid == 0);
    const BYTE* buttons = reinterpret_cast<const BYTE*>(&output.value.systemButtons);
    for (size_t i = 0; i < sizeof(output.value.systemButtons); ++i) CHECK(buttons[i] == 0);
    OldPair old;
    old.Query(0);
    CHECK(old.stateResult == ERROR_SUCCESS && old.buttonsResult == ERROR_ACCESS_DENIED);
    CHECK(std::memcmp(&output.value.state, &old.state, sizeof(old.state)) == 0);
    CHECK(ioCalls == 0);
}

static void Run(const char* name, void (*test)())
{
    const unsigned before = failures;
    ++cases;
    std::printf("RUN %s\n", name);
    test();
    std::printf("%s %s\n", failures == before ? "PASS" : "FAIL", name);
}
} // namespace state_system_test

int main()
{
    using namespace state_system_test;
    setvbuf(stdout, nullptr, _IONBF, 0);
    Output uninitialized;
    CHECK(uninitialized.Query() != ERROR_SUCCESS);
    Run("one request where XInputGetStateEx and XInputGetSystemButtons make two", OneRequest);
    Run("XUSB 1.0", Xusb10);
    Run("disabled input", DisabledInput);
    Run("arguments and an empty port", Arguments);
    Run("another XInput serves the call", Forwarded);
    std::printf("SUMMARY cases=%u checks=%u failures=%u\n", cases, checks, failures);
    return failures ? 1 : 0;
}
