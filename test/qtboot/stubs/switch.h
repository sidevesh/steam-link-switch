// Just enough of libnx for source/input/pads.c in the PC harness; test/qtboot/pad_host.c implements it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef u32 Result;
#define R_FAILED(rc) ((rc) != 0)
#define R_SUCCEEDED(rc) ((rc) == 0)
#define BITL(n) (1ull << (n))

#define HidNpadButton_A BITL(0)
#define HidNpadButton_Minus BITL(11)
#define HidNpadButton_Plus BITL(10)
#define HidNpadButton_Down BITL(15)
#define HidNpadButton_LeftSL BITL(24)
#define HidNpadButton_RightSR BITL(27)

typedef enum { HidNpadIdType_No1 = 0, HidNpadIdType_Handheld = 0x20 } HidNpadIdType;
typedef enum {
    HidNpadStyleTag_NpadFullKey = 1, HidNpadStyleTag_NpadHandheld = 2, HidNpadStyleTag_NpadJoyDual = 4,
    HidNpadStyleTag_NpadJoyLeft = 8, HidNpadStyleTag_NpadJoyRight = 16,
} HidNpadStyleTag;
#define HidNpadStyleSet_NpadStandard 31
#define HidNpadJoyHoldType_Horizontal 1
#define HidNpadAttribute_IsRightConnected 4
#define AppletFocusState_InFocus 1

typedef struct { int slot; } PadState;
typedef struct { s32 x, y; } HidAnalogStickState;
typedef struct { u32 raw; } HidSixAxisSensorHandle, HidVibrationDeviceHandle;
typedef struct { float amp_low, freq_low, amp_high, freq_high; } HidVibrationValue;
typedef struct { struct { float x, y, z; } acceleration, angular_velocity; } HidSixAxisSensorState;
typedef struct { int unused; } AppletHolder, PadRepeater;

void padConfigureInput(u32 players, u32 styles);
void hidSetNpadJoyHoldType(int type);
void pad_host_init(PadState *pad, int id);
#define padInitialize(pad, ...) pad_host_init(pad, (int[]){ __VA_ARGS__ }[0])
void padUpdate(PadState *pad);
bool padIsConnected(const PadState *pad);
u32 padGetStyleSet(const PadState *pad);
u32 padGetAttributes(const PadState *pad);
u64 padGetButtons(const PadState *pad);
HidAnalogStickState padGetStickPos(const PadState *pad, unsigned stick);
Result hidInitializeVibrationDevices(HidVibrationDeviceHandle *h, s32 n, HidNpadIdType id, HidNpadStyleTag style);
Result hidSendVibrationValues(const HidVibrationDeviceHandle *h, const HidVibrationValue *v, s32 n);
Result hidGetSixAxisSensorHandles(HidSixAxisSensorHandle *h, s32 n, HidNpadIdType id, HidNpadStyleTag style);
Result hidStartSixAxisSensor(HidSixAxisSensorHandle h);
Result hidStopSixAxisSensor(HidSixAxisSensorHandle h);
size_t hidGetSixAxisSensorStates(HidSixAxisSensorHandle h, HidSixAxisSensorState *s, size_t n);
int appletGetFocusState(void);
